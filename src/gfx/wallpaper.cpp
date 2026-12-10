/*
 * 功能：壁纸背景的来源应用、内容键缓存和 D2D 位图准备。
 * 结构：后台线程只查来源和 CPU 解码；本文件在设备线程上传、合成、模糊，按
 * 来源内容键缓存可直接绘制的位图。Draw 只读缓存引用，不做 PNG/回读。
 * 主要函数：Prepare、BuildTexture、Draw。
 * 生命周期：位图属于 RenderDevice 代次；设备变化清空重建。
 * 线程：除后台来源外只在 UI 线程；Prepare 与 Draw 不并发。
 */
#include "gfx/wallpaper.h"

#include "scene/scene.h"

#include <d2d1_1helper.h>
#include <d2d1effects.h>
#include <wrl/client.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <fstream>
#include <mutex>
#include <set>
#include <thread>
#include <utility>

#include "common/log.h"
#include "common/path.h"
#include "common/strings.h"
#include "gfx/render_device.h"
#include "gfx/wallpaper_host.h"
#include "gfx/wallpaper_source.h"
#include "gfx/window_capture.h"

namespace dw::gfx {
namespace {

constexpr double kPi = 3.14159265358979323846;
// 动态壁纸抓取间隔与降采样上限：玻璃只需要低频背景更新，限制 CPU 读回与
// C# 材质重算的频率，避免与视频壁纸帧率绑定。
constexpr int64_t kLiveCaptureIntervalMs = 115;
constexpr UINT kLiveMaxWidth = 960;
constexpr UINT kLiveMaxHeight = 600;
constexpr int64_t kLiveRetryIntervalMs = 4000;

}  // namespace

GlassEdgeWeights ComputeGlassEdgeWeights(float angle_degrees) {
  GlassEdgeWeights weights;
  if (!std::isfinite(angle_degrees)) return weights;
  const double radians = angle_degrees * kPi / 180.0;
  const double light_x = std::cos(radians);
  const double light_y = std::sin(radians);
  // 四条边朝外的法线：右(+x)、下(+y)、左(-x)、上(-y)。只有朝向光源的边亮。
  weights.right = static_cast<float>(std::clamp(light_x, 0.0, 1.0));
  weights.left = static_cast<float>(std::clamp(-light_x, 0.0, 1.0));
  weights.bottom = static_cast<float>(std::clamp(light_y, 0.0, 1.0));
  weights.top = static_cast<float>(std::clamp(-light_y, 0.0, 1.0));
  return weights;
}

namespace {

using Microsoft::WRL::ComPtr;

constexpr float kBlurSigma = 18.0f;
constexpr float kBackdropScale = 1.0f;
struct GlassFrame {
  int32_t width, height, source_width, source_height, source_pitch;
  float card_x, card_y, draw_x, draw_y, draw_width, draw_height;
  float step_x, step_y;
  float radius, refraction, dispersion, blur, tint, highlight, light_angle;
  uint32_t background_bgra;
  int32_t tile, light_mode;
};
static_assert(sizeof(GlassFrame) == 92);
using GlassRenderer = int(__cdecl*)(const uint8_t*, uint64_t, uint8_t*, uint64_t,
                                    const GlassFrame*);

HMODULE GetGlassLibrary() {
  static std::once_flag once;
  static HMODULE module = nullptr;
  std::call_once(once, [] {
    std::array<wchar_t, 32768> path{};
    const DWORD length = GetModuleFileNameW(nullptr, path.data(),
                                             static_cast<DWORD>(path.size()));
    if (length == 0 || length >= path.size()) return;
    std::wstring library(path.data(), length);
    const size_t separator = library.find_last_of(L"\\/");
    if (separator == std::wstring::npos) return;
    library.resize(separator + 1);
    library += L"GlassMaterial.dll";
    module = LoadLibraryExW(library.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR |
                                                     LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
  });
  return module;
}

GlassRenderer GetGlassRenderer(const char* entry) {
  const HMODULE module = GetGlassLibrary();
  return module ? reinterpret_cast<GlassRenderer>(GetProcAddress(module, entry)) : nullptr;
}

D2D1_COLOR_F FromColorRef(COLORREF color) {
  D2D1_COLOR_F result{};
  result.r = GetRValue(color) / 255.0f;
  result.g = GetGValue(color) / 255.0f;
  result.b = GetBValue(color) / 255.0f;
  result.a = 1.0f;
  return result;
}

D2D1_RECT_F PixelRectToDip(const RECT& rect, UINT dpi) {
  const float scale = 96.0f / static_cast<float>(std::max<UINT>(48, dpi));
  return D2D1::RectF(rect.left * scale, rect.top * scale, rect.right * scale,
                     rect.bottom * scale);
}

size_t CountWallpaperMonitors(const std::vector<WallpaperMonitor>& monitors) {
  size_t count = 0;
  for (const auto& monitor : monitors) {
    if (!monitor.wallpaper.empty()) ++count;
  }
  return count;
}

// 功能：读取窗口类名，用于动态壁纸诊断与日志（不参与绘制）。
std::wstring WindowClassName(HWND window) {
  wchar_t buffer[256] = {};
  const int length = GetClassNameW(window, buffer, 255);
  return std::wstring(buffer, static_cast<size_t>(std::max(0, length)));
}

}  // namespace

WallpaperBackdrop::WallpaperBackdrop() = default;

WallpaperBackdrop::~WallpaperBackdrop() { Shutdown(); }

uint64_t WallpaperBackdrop::EstimateBytes(const RECT& rect) {
  const int64_t width = std::max<int64_t>(1, rect.right - rect.left);
  const int64_t height = std::max<int64_t>(1, rect.bottom - rect.top);
  return static_cast<uint64_t>(width) * static_cast<uint64_t>(height) * 4ull;
}

void WallpaperBackdrop::SetCompletionCallback(std::function<void()> callback) {
  completion_ = std::move(callback);
  if (worker_) {
    worker_->SetCompletionCallback([this] {
      if (completion_) completion_();
    });
  }
}

void WallpaperBackdrop::Initialize(RenderDevice* device) {
  Shutdown();
  device_ = device;
  if (!device_) {
    status_ = "disabled";
    return;
  }
  device_generation_ = device_->generation();
  initialized_ = true;
  needs_refresh_ = true;
  source_applied_ = false;
  applied_request_id_ = 0;
  next_request_id_ = 0;
  status_ = "pending";
  textures_.clear();
  resident_bytes_ = 0;
  worker_ = std::make_unique<WallpaperSourceWorker>();
  if (completion_) {
    worker_->SetCompletionCallback([this] {
      if (completion_) completion_();
    });
  }
  worker_->Start();
  worker_->Request(++next_request_id_);
  last_request_ms_ = static_cast<uint64_t>(NowUnixMs());
  needs_refresh_ = false;
}

void WallpaperBackdrop::Shutdown() {
  CloseLiveCapture();
  if (worker_) {
    worker_->SetCompletionCallback(nullptr);
    worker_->Stop();
    worker_.reset();
  }
  textures_.clear();
  glass_scratch_.clear();
  glass_frames_.clear();
  glass_frame_bytes_ = 0;
  monitors_.clear();
  active_keys_.clear();
  source_ = WallpaperSource{};
  source_applied_ = false;
  resident_bytes_ = 0;
  testing_source_ = false;
  initialized_ = false;
  needs_refresh_ = false;
  status_ = "disabled";
  live_frames_.clear();
  live_downsampler_.reset();
  live_active_ = false;
  live_status_ = "static";
  live_error_.clear();
  live_frame_count_ = 0;
  live_stamp_ = 0;
  live_last_capture_ms_ = 0;
  live_next_retry_ms_ = 0;
}

void WallpaperBackdrop::OnDeviceChanged() {
  CloseLiveCapture();
  live_downsampler_.reset();
  live_frames_.clear();
  live_active_ = false;
  live_status_ = "static";
  live_last_capture_ms_ = 0;
  live_next_retry_ms_ = 0;
  glass_context_.Reset();
  glass_context_generation_ = 0;
  glass_supported_ = false;
  glass_csharp_used_ = false;
  glass_frames_.clear();
  glass_frame_bytes_ = 0;
  textures_.clear();
  resident_bytes_ = 0;
  active_keys_.clear();
  if (device_) device_generation_ = device_->generation();
  if (initialized_) status_ = "pending";
  needs_refresh_ = false;
}

void WallpaperBackdrop::RetryNow() {
  if (!worker_ || testing_source_) {
    needs_refresh_ = true;
    return;
  }
  worker_->RetryFailed();
  worker_->Request(++next_request_id_);
  last_request_ms_ = static_cast<uint64_t>(NowUnixMs());
  needs_refresh_ = false;
}

void WallpaperBackdrop::SetSourceForTesting(WallpaperSource source) {
  if (worker_) {
    worker_->Stop();
    worker_.reset();
  }
  testing_source_ = true;
  needs_refresh_ = false;
  ApplySource(std::move(source));
}

bool WallpaperBackdrop::InjectLiveFrameForTesting(const std::vector<uint8_t>& bgra,
                                                  UINT width, UINT height) {
  if (!initialized_ || width == 0 || height == 0 || monitors_.empty()) return false;
  if (bgra.size() < static_cast<size_t>(width) * height * 4) return false;
  auto image = std::make_shared<WallpaperImage>();
  image->path = L"live-injected";
  image->stamp = ++live_stamp_;
  image->width = width;
  image->height = height;
  image->pitch = width * 4;
  image->bgra = bgra;
  LiveFrame frame;
  frame.image = std::move(image);
  PrepareLiveBlur(monitors_.front(), &frame);
  live_frames_[LiveMonitorKey(monitors_.front().rect)] = std::move(frame);
  live_active_ = true;
  live_status_ = "live-injected";
  live_error_.clear();
  return true;
}

void WallpaperBackdrop::ApplySource(WallpaperSource source) {
  // request_id 可变化而内容不变；卡片缓存键仍按 monitor.key 复用。
  applied_request_id_ = std::max(applied_request_id_, source.request_id);
  source_ = std::move(source);
  source_applied_ = true;
  monitors_ = source_.monitors;
  if (!source_.ok) {
    status_ = source_.error.find("COM") != std::string::npos ? "source_failed"
                                                             : "no_wallpaper";
    last_error_ = source_.error;
  } else {
    const size_t with_wallpaper = CountWallpaperMonitors(monitors_);
    status_ = with_wallpaper > 0 ? "pending" : "no_wallpaper";
    last_error_.clear();
    LogInfo("wallpaper.source",
            {{"request", std::to_string(source_.request_id)},
             {"monitors", std::to_string(monitors_.size())},
             {"with_wallpaper", std::to_string(with_wallpaper)},
             {"images", std::to_string(source_.images.size())}});
  }
}

bool WallpaperBackdrop::Prepare() {
  if (!initialized_ || !device_) return false;
  bool changed = false;
  if (!testing_source_) {
    const uint64_t now = static_cast<uint64_t>(NowUnixMs());
    if (needs_refresh_ || now - last_request_ms_ >= 5000) {
      needs_refresh_ = false;
      last_request_ms_ = now;
      if (worker_) worker_->Request(++next_request_id_);
    }
    WallpaperSource incoming;
    // 只接受比已应用结果更新的完成快照；慢解码不会被周期查询永久拒绝，
    // 因为完成后只要序号更新就会应用。查询序号不参与内容缓存键。
    if (worker_ && worker_->Take(&incoming) &&
        incoming.request_id > applied_request_id_) {
      ApplySource(std::move(incoming));
      changed = true;
    }
  }
  if (!source_applied_) return changed;
  if (device_->generation() != device_generation_) {
    textures_.clear();
    resident_bytes_ = 0;
    device_generation_ = device_->generation();
    changed = true;
  }

  active_keys_.clear();
  size_t with_wallpaper = 0;
  size_t ready = 0;
  size_t failed = 0;
  bool budget_limited = false;
  for (const auto& monitor : monitors_) {
    if (monitor.wallpaper.empty()) continue;
    ++with_wallpaper;
    const std::wstring key = TextureKey(monitor);
    const auto existing = textures_.find(key);
    if (existing != textures_.end()) {
      existing->second->last_used = ++use_counter_;
      active_keys_.push_back(key);
      ++ready;
      continue;
    }
    const WallpaperImage* image = FindImage(monitor);
    if (!image || !image->error.empty() || image->bgra.empty()) {
      ++failed;
      if (image && !image->error.empty()) last_error_ = image->error;
      continue;
    }
    const uint64_t bytes = EstimateBytes(monitor.rect);
    if (!EvictFor(bytes)) {
      budget_limited = true;
      continue;
    }
    auto entry = std::make_shared<BackdropEntry>();
    entry->rect = monitor.rect;
    entry->key = key;
    entry->bytes = bytes;
    entry->last_used = ++use_counter_;
    std::string error;
    if (!BuildTexture(monitor, *image, entry.get(), &error)) {
      ++failed;
      last_error_ = error;
      LogWarn("wallpaper.build_failed", {{"error", error}});
      continue;
    }
    textures_[key] = entry;
    resident_bytes_ += bytes;
    ++build_count_;
    active_keys_.push_back(key);
    ++ready;
    changed = true;
  }

  // 退休本代不再引用的位图；仍被当前帧 shared_ptr 持有的实例在帧结束后释放。
  std::set<std::wstring> active(active_keys_.begin(), active_keys_.end());
  for (auto it = textures_.begin(); it != textures_.end();) {
    if (active.count(it->first) == 0) {
      resident_bytes_ -= std::min(resident_bytes_, it->second->bytes);
      it = textures_.erase(it);
    } else {
      ++it;
    }
  }

  if (with_wallpaper > 0) {
    const char* next_status = ready > 0 ? "active" : (failed > 0 ? "decode_failed"
                                                                : "no_wallpaper");
    if (budget_limited && ready == 0) next_status = "budget_limited";
    if (status_ != next_status) {
      status_ = next_status;
      changed = true;
    }
  } else {
    status_ = "no_wallpaper";
  }
  return changed;
}

bool WallpaperBackdrop::settled() const {
  return source_applied_ && status_ != "pending";
}

bool WallpaperBackdrop::EvictFor(uint64_t incoming_bytes) {
  if (resident_bytes_ + incoming_bytes <= budget_bytes_) return true;
  std::set<std::wstring> active(active_keys_.begin(), active_keys_.end());
  while (resident_bytes_ + incoming_bytes > budget_bytes_) {
    auto victim = textures_.end();
    for (auto it = textures_.begin(); it != textures_.end(); ++it) {
      if (active.count(it->first) != 0) continue;
      if (victim == textures_.end() ||
          it->second->last_used < victim->second->last_used) {
        victim = it;
      }
    }
    if (victim == textures_.end()) return false;  // 无可用淘汰项：拒绝新增。
    resident_bytes_ -= std::min(resident_bytes_, victim->second->bytes);
    textures_.erase(victim);
  }
  return true;
}

std::wstring WallpaperBackdrop::TextureKey(const WallpaperMonitor& monitor) const {
  std::wstring key = monitor.key;
  key += L"|sigma=" + std::to_wstring(static_cast<int>(kBlurSigma * 100.0f));
  key += L"|scale=" + std::to_wstring(static_cast<int>(kBackdropScale * 100.0f));
  key += L"|device=" +
         std::to_wstring(device_ ? device_->generation() : device_generation_);
  return key;
}

const WallpaperImage* WallpaperBackdrop::FindImage(const WallpaperMonitor& monitor) const {
  std::wstring wallpaper = monitor.position == 5 ? std::wstring() : monitor.wallpaper;
  if (monitor.position == 5) {
    for (const auto& candidate : monitors_) {
      if (!candidate.wallpaper.empty()) {
        wallpaper = candidate.wallpaper;
        break;
      }
    }
  }
  for (const auto& image : source_.images) {
    if (image && image->path == wallpaper) return image.get();
  }
  return nullptr;
}

std::wstring WallpaperBackdrop::LiveMonitorKey(const RECT& rect) const {
  return std::to_wstring(rect.left) + L"," + std::to_wstring(rect.top) + L"," +
         std::to_wstring(rect.right) + L"," + std::to_wstring(rect.bottom);
}

const WallpaperImage* WallpaperBackdrop::FindLiveImage(const WallpaperMonitor& monitor) const {
  const auto found = live_frames_.find(LiveMonitorKey(monitor.rect));
  if (found == live_frames_.end() || !found->second.image) return nullptr;
  return found->second.image.get();
}

// 功能：对降采样的整屏壁纸进行一次高斯模糊，普通材质共用本帧的位图。
bool WallpaperBackdrop::PrepareLiveBlur(const WallpaperMonitor& monitor, LiveFrame* frame) {
  const WallpaperImage& image = *frame->image;
  WallpaperMonitor sample = monitor;
  sample.rect = RECT{0, 0, static_cast<LONG>(image.width), static_cast<LONG>(image.height)};
  sample.dpi = 96;
  sample.position = 2;  // 输入已经按整屏坐标合成。
  BackdropEntry entry;
  std::string error;
  if (!BuildTexture(sample, image, &entry, &error, false)) {
    LogLiveError("wallpaper.live.blur_failed", error);
    return false;
  }
  frame->blurred = std::move(entry.bitmap);
  return true;
}

void WallpaperBackdrop::CloseLiveCapture() {
  live_frames_.clear();
  live_capture_failures_ = 0;
  ++capture_generation_;
  printed_window_ = nullptr;
  if (live_capturer_) {
    live_capturer_->Close();
    live_capturer_.reset();
  }
  live_window_ = nullptr;
}

void WallpaperBackdrop::LogLiveError(const char* event, const std::string& message) {
  if (message == live_last_logged_error_) return;
  live_last_logged_error_ = message;
  LogWarn(event, {{"error", message}});
}

bool WallpaperBackdrop::OpenLiveCapture() {
  if (!device_) return false;
  const int64_t now = NowUnixMs();
  bool capture_supported = true;
  if (!QueryGraphicsCaptureSupported(&capture_supported)) capture_supported = true;
  const std::vector<WallpaperHost> hosts = FindWallpaperHosts();
  if (hosts.empty()) {
    // 没有动态壁纸进程时不要反复探测：状态保持静态并降低重试频率。
    live_status_ = "static";
    live_error_ = "no_dynamic_wallpaper_host";
    live_next_retry_ms_ = now + kLiveRetryIntervalMs;
    LogLiveError("wallpaper.live.unavailable", live_error_);
    return false;
  }
  for (const WallpaperHost& host : hosts) {
    // Wallpaper Engine 的 DX11 子窗口拒绝 WGC，优先读取它本身的合成表面。
    if (IsWallpaperEngineRenderer(host)) {
      MONITORINFO info{};
      info.cbSize = sizeof(info);
      if (GetMonitorInfoW(MonitorFromWindow(host.content, MONITOR_DEFAULTTONULL), &info) &&
          EqualRect(&info.rcMonitor, &host.rect)) {
        printed_window_ = host.content;
        live_window_ = host.content;
        live_monitor_rect_ = info.rcMonitor;
        live_status_ = "connecting";
        live_last_capture_ms_ = 0;
        LogInfo("wallpaper.live.detected", {{"backend", "PrintWindow"},
                                             {"pid", std::to_string(host.process_id)}});
        return true;
      }
    }
    if (!capture_supported) continue;
    for (HWND candidate : WallpaperCaptureCandidates(host)) {
      auto capturer = std::make_unique<WallpaperFrameCapturer>();
      std::string error;
      if (!capturer->Open(candidate, device_->d3d_device(), &error)) {
        live_error_ = error;
        continue;
      }
      MONITORINFO info{};
      info.cbSize = sizeof(info);
      RECT monitor_rect{};
      if (GetMonitorInfoW(MonitorFromWindow(candidate, MONITOR_DEFAULTTONEAREST), &info)) {
        monitor_rect = info.rcMonitor;
      } else {
        monitor_rect = host.rect;
      }
      RECT bounds{};
      if (!GetWindowRect(candidate, &bounds) || !EqualRect(&bounds, &monitor_rect)) continue;
      live_capturer_ = std::move(capturer);
      live_window_ = candidate;
      live_monitor_rect_ = monitor_rect;
      if (!live_downsampler_) live_downsampler_ = std::make_unique<WallpaperFrameDownsampler>();
      live_frames_.clear();
      live_status_ = "connecting";
      live_error_.clear();
      live_last_logged_error_.clear();
      live_last_capture_ms_ = 0;
      LogInfo("wallpaper.live.detected",
              {{"class", Utf16ToUtf8(WindowClassName(candidate))},
               {"pid", std::to_string(host.process_id)},
               {"monitor", std::to_string(monitor_rect.right - monitor_rect.left) + "x" +
                               std::to_string(monitor_rect.bottom - monitor_rect.top)}});
      return true;
    }
  }
  live_status_ = "static";
  live_next_retry_ms_ = now + 30000;
  LogLiveError("wallpaper.live.open_failed",
               live_error_.empty() ? std::string("no_usable_host") : live_error_);
  return false;
}

bool WallpaperBackdrop::CaptureLiveDiagnostics(const std::filesystem::path& directory,
                                               std::string* error) const {
  if (!device_) {
    if (error) *error = "render device is not initialized";
    return false;
  }
  std::error_code ec;
  std::filesystem::create_directories(directory, ec);
  if (ec) {
    if (error) *error = "cannot create diagnostics directory";
    return false;
  }
  const std::vector<WallpaperHost> hosts = FindWallpaperHosts();
  bool capture_supported = true;
  const bool support_known = QueryGraphicsCaptureSupported(&capture_supported);
  std::string report = "{\"capture_supported\": ";
  if (!support_known) {
    report += "null";
  } else {
    report += capture_supported ? "true" : "false";
  }
  report += ", \"hosts\": [";
  bool first = true;
  bool captured = false;
  std::string capture_error;
  if (printed_window_ && !live_frames_.empty()) {
    const auto& image = live_frames_.begin()->second.image;
    captured = EncodeBgraPng(image->bgra, image->width, image->height,
                             (directory / L"wallpaper-engine-frame.png").wstring(), &capture_error);
  }
  for (const WallpaperHost& host : hosts) {
    if (!first) report += ",";
    first = false;
    report += "\n  {\"class\": \"";
    report += JsonEscape(Utf16ToUtf8(host.class_name));
    report += "\", \"title\": \"";
    report += JsonEscape(Utf16ToUtf8(host.title));
    report += "\", \"pid\": ";
    report += std::to_string(host.process_id);
    report += ", \"rect\": [";
    report += std::to_string(host.rect.left) + "," + std::to_string(host.rect.top) + "," +
              std::to_string(host.rect.right - host.rect.left) + "," +
              std::to_string(host.rect.bottom - host.rect.top);
    report += "], \"attempts\": [";
    bool first_attempt = true;
    for (HWND candidate : WallpaperCaptureCandidates(host)) {
      if (captured && printed_window_ == host.content) break;
      if (!first_attempt) report += ",";
      first_attempt = false;
      const std::wstring candidate_class = WindowClassName(candidate);
      report += "\n    {\"class\": \"" + JsonEscape(Utf16ToUtf8(candidate_class)) + "\"";
      WallpaperFrameCapturer capturer;
      std::string open_error;
      if (!capturer.Open(candidate, device_->d3d_device(), &open_error)) {
        report += ", \"result\": \"open_failed\", \"error\": \"" +
                  JsonEscape(open_error) + "\"}";
        capture_error = open_error;
        continue;
      }
      ComPtr<ID3D11Texture2D> texture;
      UINT width = 0;
      UINT height = 0;
      bool frame_ready = false;
      std::string poll_error;
      // 有界等待：最多 2 秒取到第一帧，然后立刻关闭会话。
      for (int attempt = 0; attempt < 40 && !frame_ready; ++attempt) {
        bool updated = false;
        if (!capturer.Poll(device_->immediate_context(), &texture, &width, &height, &updated,
                           &poll_error)) {
          break;
        }
        frame_ready = updated;
        if (!frame_ready) std::this_thread::sleep_for(std::chrono::milliseconds(50));
      }
      if (!frame_ready || !texture) {
        report += ", \"result\": \"no_frame\", \"error\": \"" +
                  JsonEscape(poll_error.empty() ? "capture frame timeout" : poll_error) + "\"}";
        capture_error = poll_error.empty() ? "capture frame timeout" : poll_error;
        capturer.Close();
        continue;
      }
      WallpaperFrameDownsampler downsampler;
      std::vector<uint8_t> pixels;
      UINT out_width = 0;
      UINT out_height = 0;
      std::string read_error;
      const bool ok = downsampler.Capture(device_->d3d_device(), device_->immediate_context(),
                                          texture.Get(), kLiveMaxWidth, kLiveMaxHeight,
                                          &pixels, &out_width, &out_height, &read_error);
      const std::filesystem::path png =
          directory / ("live-wallpaper-" + std::to_string(host.process_id) + "-" +
                       std::to_string(reinterpret_cast<uintptr_t>(candidate)) + ".png");
      std::string png_error;
      const bool png_ok =
          ok && EncodeBgraPng(pixels, out_width, out_height, png.wstring(), &png_error);
      capturer.Close();
      report += std::string(", \"result\": \"") + (ok ? "captured" : "read_failed") + "\"";
      report += ", \"width\": " + std::to_string(out_width);
      report += ", \"height\": " + std::to_string(out_height);
      report += ", \"png\": \"" + JsonEscape(Utf16ToUtf8(png.filename().wstring())) + "\"";
      if (!png_ok) report += ", \"png_error\": \"" + JsonEscape(png_error) + "\"";
      report += "}";
      if (png_ok) captured = true;
    }
    report += "\n  ]}";
  }
  report += "\n], \"live_status\": \"" + JsonEscape(live_status_) + "\", \"captured\": ";
  report += captured ? "true" : "false";
  report += ", \"live_frame_count\": " + std::to_string(live_frame_count_);
  report += ", \"error\": \"" + JsonEscape(capture_error) + "\"}\n";
  std::string write_error;
  if (!path::WriteFileAtomic(directory / L"live-wallpaper.json", report, &write_error)) {
    if (error) *error = write_error;
    return false;
  }
  LogInfo("wallpaper.live.diagnostic",
          {{"hosts", std::to_string(hosts.size())},
           {"captured", captured ? "true" : "false"},
           {"error", capture_error}});
  if (!captured) {
    if (error) {
      *error = hosts.empty() ? "no dynamic wallpaper host window" : capture_error;
    }
    return false;
  }
  return true;
}

bool WallpaperBackdrop::UpdateLiveWallpaper() {
  if (!initialized_ || !device_) return false;
  const int64_t now = NowUnixMs();
  RECT current_rect{};
  if (live_window_ && (!IsWindowVisible(live_window_) ||
                      !GetWindowRect(live_window_, &current_rect) ||
                      !EqualRect(&current_rect, &live_monitor_rect_))) {
    const bool changed = live_active_;
    CloseLiveCapture();
    live_active_ = false;
    live_status_ = "static";
    live_error_ = "wallpaper_host_gone";
    live_next_retry_ms_ = now + kLiveRetryIntervalMs;
    LogLiveError("wallpaper.live.host_gone", live_error_);
    return changed;
  }
  if (!live_capturer_ && !printed_window_) {
    if (now < live_next_retry_ms_) return false;
    if (!OpenLiveCapture()) return false;
  }
  if (now - live_last_capture_ms_ < kLiveCaptureIntervalMs) return false;
  live_last_capture_ms_ = now;
  std::vector<uint8_t> pixels;
  UINT out_width = 0;
  UINT out_height = 0;
  std::string error;
  if (printed_window_) {
    if (printed_frame_.valid()) {
      if (printed_frame_.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready) {
        return false;
      }
      auto frame = printed_frame_.get();
      if (printed_generation_ == capture_generation_) {
        pixels = std::move(frame.pixels);
        out_width = frame.width;
        out_height = frame.height;
        if (pixels.empty()) {
          LogLiveError("wallpaper.live.print_empty", "wallpaper renderer returned a flat or empty frame");
          if (++live_capture_failures_ >= 3) {
            const bool changed = live_active_;
            CloseLiveCapture();
            live_active_ = false;
            live_status_ = "static";
            live_error_ = "wallpaper_renderer_empty";
            live_next_retry_ms_ = now + kLiveRetryIntervalMs;
            return changed;
          }
        } else {
          live_capture_failures_ = 0;
        }
      }
    }
    try {
      std::packaged_task<PrintedWallpaperFrame()> task([hwnd = printed_window_] {
        try {
          return PrintWallpaperFrame(hwnd);
        } catch (...) {
          return PrintedWallpaperFrame{};
        }
      });
      auto result = task.get_future();
      std::thread(std::move(task)).detach();
      printed_frame_ = std::move(result);
      printed_generation_ = capture_generation_;
    } catch (...) {
      LogLiveError("wallpaper.live.print_worker", "cannot start wallpaper capture worker");
    }
    if (pixels.empty()) return false;
  } else {
    ComPtr<ID3D11Texture2D> texture;
    UINT width = 0;
    UINT height = 0;
    bool updated = false;
    if (!live_capturer_->Poll(device_->immediate_context(), &texture, &width, &height, &updated,
                             &error)) {
      const bool changed = live_active_;
      CloseLiveCapture();
      live_active_ = false;
      live_status_ = "static";
      live_error_ = error;
      live_next_retry_ms_ = now + kLiveRetryIntervalMs;
      LogLiveError("wallpaper.live.session_end", error);
      return changed;
    }
    if (!updated || !texture) return false;
    if (!live_downsampler_) live_downsampler_ = std::make_unique<WallpaperFrameDownsampler>();
    if (!live_downsampler_->Capture(device_->d3d_device(), device_->immediate_context(),
                                    texture.Get(), kLiveMaxWidth, kLiveMaxHeight, &pixels,
                                    &out_width, &out_height, &error)) {
      live_error_ = error;
      LogLiveError("wallpaper.live.readback_failed", error);
      return false;
    }
  }
  const uint64_t fingerprint = FrameFingerprint(pixels, out_width, out_height, out_width * 4);
  const std::wstring key = LiveMonitorKey(live_monitor_rect_);
  const auto existing = live_frames_.find(key);
  if (existing != live_frames_.end() && existing->second.fingerprint == fingerprint) {
    return false;
  }
  auto image = std::make_shared<WallpaperImage>();
  image->path = L"live";
  image->stamp = ++live_stamp_;
  image->width = out_width;
  image->height = out_height;
  image->pitch = out_width * 4;
  image->bgra = std::move(pixels);
  LiveFrame frame;
  frame.image = std::move(image);
  frame.fingerprint = fingerprint;
  for (const auto& monitor : monitors_) {
    if (EqualRect(&monitor.rect, &live_monitor_rect_)) {
      PrepareLiveBlur(monitor, &frame);
      break;
    }
  }
  live_frames_[key] = std::move(frame);
  ++live_frame_count_;
  LogDebug("wallpaper.live.frame",
           {{"sequence", std::to_string(live_frame_count_)},
            {"monitor_rect", Utf16ToUtf8(key)},
            {"fingerprint", std::to_string(fingerprint)}});
  live_active_ = true;
  live_status_ = "live";
  live_error_.clear();
  if (live_frame_count_ == 1 || live_frame_count_ % 30 == 0) {
    LogInfo("wallpaper.live.frames",
            {{"width", std::to_string(out_width)},
             {"height", std::to_string(out_height)},
             {"frames", std::to_string(live_frame_count_)}});
  }
  return true;
}

bool WallpaperBackdrop::BuildTexture(const WallpaperMonitor& monitor,
                                     const WallpaperImage& image,
                                     BackdropEntry* entry, std::string* error, bool trace_build) {
  if (!device_ || !entry) return false;
  if (image.bgra.empty() || image.width == 0 || image.height == 0) {
    if (error) *error = "wallpaper image is empty";
    return false;
  }
  ComPtr<ID2D1DeviceContext> build;
  HRESULT hr = device_->d2d_device()->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE,
                                                          &build);
  if (FAILED(hr)) {
    if (error) *error = "CreateDeviceContext failed: " + HresultText(static_cast<long>(hr));
    return false;
  }
  const UINT dpi = std::max<UINT>(48, monitor.dpi);
  const int width_px = monitor.rect.right - monitor.rect.left;
  const int height_px = monitor.rect.bottom - monitor.rect.top;
  const float dip_width = width_px * 96.0f / dpi;
  const float dip_height = height_px * 96.0f / dpi;
  const D2D1_PIXEL_FORMAT format =
      D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED);
  ComPtr<ID2D1BitmapRenderTarget> compose;
  hr = build->CreateCompatibleRenderTarget(D2D1::SizeF(dip_width, dip_height),
                                           D2D1::SizeU(static_cast<UINT32>(width_px),
                                                       static_cast<UINT32>(height_px)),
                                           format,
                                           D2D1_COMPATIBLE_RENDER_TARGET_OPTIONS_NONE,
                                           &compose);
  if (FAILED(hr)) {
    if (error) *error = "compatible target failed: " + HresultText(static_cast<long>(hr));
    return false;
  }
  compose->SetDpi(static_cast<float>(dpi), static_cast<float>(dpi));
  const D2D1_BITMAP_PROPERTIES bitmap_properties = D2D1::BitmapProperties(format, 96.0f, 96.0f);
  ComPtr<ID2D1Bitmap> wallpaper_bitmap;
  hr = compose->CreateBitmap(D2D1::SizeU(image.width, image.height), image.bgra.data(),
                             image.pitch, bitmap_properties, &wallpaper_bitmap);
  if (FAILED(hr) || !wallpaper_bitmap) {
    if (error) *error = "wallpaper bitmap upload failed: " + HresultText(static_cast<long>(hr));
    return false;
  }
  compose->BeginDraw();
  compose->Clear(FromColorRef(monitor.background));
  compose->SetTransform(D2D1::Matrix3x2F::Identity());
  const float image_w = static_cast<float>(image.width);
  const float image_h = static_cast<float>(image.height);
  auto draw_at = [&](float left_px, float top_px, float width_value, float height_value) {
    RECT px{static_cast<LONG>(std::lround(left_px)), static_cast<LONG>(std::lround(top_px)),
            static_cast<LONG>(std::lround(left_px + width_value)),
            static_cast<LONG>(std::lround(top_px + height_value))};
    compose->DrawBitmap(wallpaper_bitmap.Get(), PixelRectToDip(px, dpi), 1.0f,
                        D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
  };
  const int position = monitor.position;
  if (position == 2) {  // STRETCH
    draw_at(0, 0, static_cast<float>(width_px), static_cast<float>(height_px));
  } else if (position == 3 || position == 4) {  // FIT / FILL
    const float scale =
        position == 3 ? std::min(width_px / image_w, height_px / image_h)
                      : std::max(width_px / image_w, height_px / image_h);
    const float draw_w = image_w * scale;
    const float draw_h = image_h * scale;
    draw_at((width_px - draw_w) * 0.5f, (height_px - draw_h) * 0.5f, draw_w, draw_h);
  } else if (position == 1) {  // TILE
    for (float y = 0; y < height_px; y += image_h) {
      for (float x = 0; x < width_px; x += image_w) {
        draw_at(x, y, image_w, image_h);
      }
    }
  } else if (position == 5) {  // SPAN
    RECT virtual_rect = monitors_.front().rect;
    for (const auto& candidate : monitors_) {
      virtual_rect.left = std::min(virtual_rect.left, candidate.rect.left);
      virtual_rect.top = std::min(virtual_rect.top, candidate.rect.top);
      virtual_rect.right = std::max(virtual_rect.right, candidate.rect.right);
      virtual_rect.bottom = std::max(virtual_rect.bottom, candidate.rect.bottom);
    }
    const float virtual_w = static_cast<float>(virtual_rect.right - virtual_rect.left);
    const float virtual_h = static_cast<float>(virtual_rect.bottom - virtual_rect.top);
    const float scale = std::max(virtual_w / image_w, virtual_h / image_h);
    const float draw_w = image_w * scale;
    const float draw_h = image_h * scale;
    const float origin_x = virtual_rect.left + (virtual_w - draw_w) * 0.5f;
    const float origin_y = virtual_rect.top + (virtual_h - draw_h) * 0.5f;
    draw_at(origin_x - monitor.rect.left, origin_y - monitor.rect.top, draw_w, draw_h);
  } else {  // CENTER
    draw_at((width_px - image_w) * 0.5f, (height_px - image_h) * 0.5f, image_w, image_h);
  }
  compose->SetTransform(D2D1::Matrix3x2F::Identity());
  const HRESULT compose_end = compose->EndDraw();
  if (FAILED(compose_end)) {
    if (error) *error = "compose EndDraw failed: " + HresultText(static_cast<long>(compose_end));
    return false;
  }
  ComPtr<ID2D1Bitmap> composed;
  if (FAILED(compose->GetBitmap(&composed)) || !composed) {
    if (error) *error = "compose GetBitmap failed";
    return false;
  }
  ComPtr<ID2D1Effect> blur;
  hr = build->CreateEffect(CLSID_D2D1GaussianBlur, &blur);
  if (FAILED(hr) || !blur) {
    if (error) *error = "GaussianBlur effect failed: " + HresultText(static_cast<long>(hr));
    return false;
  }
  blur->SetInput(0, composed.Get());
  blur->SetValue(D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION, kBlurSigma * kBackdropScale);
  blur->SetValue(D2D1_GAUSSIANBLUR_PROP_BORDER_MODE, D2D1_BORDER_MODE_HARD);
  const D2D1_BITMAP_PROPERTIES1 target_properties = D2D1::BitmapProperties1(
      D2D1_BITMAP_OPTIONS_TARGET, format, static_cast<float>(dpi),
      static_cast<float>(dpi));
  ComPtr<ID2D1Bitmap1> target;
  hr = build->CreateBitmap(
      D2D1::SizeU(static_cast<UINT32>(width_px), static_cast<UINT32>(height_px)), nullptr, 0,
      target_properties, &target);
  if (FAILED(hr) || !target) {
    if (error) *error = "blur target bitmap failed: " + HresultText(static_cast<long>(hr));
    return false;
  }
  build->SetDpi(static_cast<float>(dpi), static_cast<float>(dpi));
  build->SetTarget(target.Get());
  build->BeginDraw();
  build->Clear(FromColorRef(monitor.background));
  build->DrawImage(blur.Get(), D2D1_INTERPOLATION_MODE_LINEAR);
  const HRESULT blur_end = build->EndDraw();
  build->SetTarget(nullptr);
  if (FAILED(blur_end)) {
    if (error) *error = "blur EndDraw failed: " + HresultText(static_cast<long>(blur_end));
    return false;
  }
  // GPU 内部复制为可采样位图，保留给绘制直接引用；不做 CPU 回读和 PNG 往返。
  const D2D1_BITMAP_PROPERTIES1 sample_properties = D2D1::BitmapProperties1(
      D2D1_BITMAP_OPTIONS_NONE, format, static_cast<float>(dpi), static_cast<float>(dpi));
  ComPtr<ID2D1Bitmap1> sampled;
  hr = build->CreateBitmap(
      D2D1::SizeU(static_cast<UINT32>(width_px), static_cast<UINT32>(height_px)), nullptr, 0,
      sample_properties, &sampled);
  if (FAILED(hr) || !sampled) {
    if (error) *error = "sample bitmap failed: " + HresultText(static_cast<long>(hr));
    return false;
  }
  hr = sampled->CopyFromBitmap(nullptr, target.Get(), nullptr);
  if (FAILED(hr)) {
    if (error) *error = "GPU copy failed: " + HresultText(static_cast<long>(hr));
    return false;
  }
  entry->bitmap = sampled;
  if (!trace_build) return true;
  LogInfo("wallpaper.texture",
          {{"width", std::to_string(width_px)},
           {"height", std::to_string(height_px)},
           {"dpi", std::to_string(dpi)},
           {"position", std::to_string(monitor.position)},
           {"source_width", std::to_string(image.width)},
           {"source_height", std::to_string(image.height)},
           {"key_bytes", std::to_string(entry->bytes)}});
  return true;
}

bool WallpaperBackdrop::Draw(ID2D1RenderTarget* target, const RECT& window_px, float dpi,
                             std::string* error) const {
  if (!target) {
    if (error) *error = "no render target";
    return false;
  }
  if (!initialized_) return false;
  const float scale = 96.0f / std::max(1.0f, dpi);
  bool drawn = false;
  for (const auto& monitor : monitors_) {
    RECT intersection{};
    if (!IntersectRect(&intersection, &window_px, &monitor.rect)) continue;
    const auto live = live_frames_.find(LiveMonitorKey(monitor.rect));
    const auto cached = textures_.find(TextureKey(monitor));
    ID2D1Bitmap* bitmap = nullptr;
    if (live != live_frames_.end()) bitmap = live->second.blurred.Get();
    if (!bitmap && cached != textures_.end()) bitmap = cached->second->bitmap.Get();
    if (!bitmap) continue;
    const D2D1_RECT_F destination = D2D1::RectF(
        (monitor.rect.left - window_px.left) * scale,
        (monitor.rect.top - window_px.top) * scale,
        (monitor.rect.right - window_px.left) * scale,
        (monitor.rect.bottom - window_px.top) * scale);
    target->DrawBitmap(bitmap, destination, 1.0f,
                       D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
    drawn = true;
  }
  return drawn;
}

Microsoft::WRL::ComPtr<ID2D1Bitmap1> WallpaperBackdrop::PrepareGlass(
    const RECT& window_px, float dpi, float radius_dip, const GlassParams& params,
    std::string* error, scene::HostImage* preview) const {
  if (!preview) {
    glass_supported_ = false;
    glass_csharp_used_ = false;
  }
  if (!device_ || !initialized_ || (!source_applied_ && live_frames_.empty())) {
    if (error) *error = "wallpaper glass inputs unavailable";
    return nullptr;
  }
  const uint64_t device_generation = device_->generation();
  if (glass_context_generation_ != device_generation) {
    glass_context_.Reset();
    glass_frames_.clear();
    glass_frame_bytes_ = 0;
    glass_context_generation_ = 0;
  }
  static const GlassRenderer render = GetGlassRenderer("dw_glass_render_v4");
  if (render) {
    for (const auto& monitor : monitors_) {
      if (window_px.left < monitor.rect.left || window_px.top < monitor.rect.top ||
          window_px.right > monitor.rect.right || window_px.bottom > monitor.rect.bottom) continue;
      // 动态壁纸优先：来源帧是降采样后的监视器快照，按监视器像素映射采样；
      // 没有动态帧时回退到系统静态壁纸及其显示方式。
      const WallpaperImage* live_image = FindLiveImage(monitor);
      const bool live = live_image && !live_image->bgra.empty();
      const WallpaperImage* image = live ? live_image : FindImage(monitor);
      if (!image || image->bgra.empty() || image->width == 0 || image->height == 0) continue;
      const int width = window_px.right - window_px.left;
      const int height = window_px.bottom - window_px.top;
      if (width <= 0 || height <= 0 || width > 2048 || height > 2048) continue;
      GlassFrame frame{};
      // 只降低折射与高斯的分辨率，最终炫光和输出保持物理像素尺寸。
      const float sigma_px = params.blur * dpi / 96.0f;
      const float step = sigma_px >= 24.0f ? 4.0f :
                         (sigma_px >= 6.0f && std::max(width, height) > 160 ? 2.0f : 1.0f);
      frame.width = width;
      frame.height = height;
      frame.step_x = step;
      frame.step_y = step;
      frame.source_width = static_cast<int32_t>(image->width);
      frame.source_height = static_cast<int32_t>(image->height);
      frame.source_pitch = static_cast<int32_t>(image->pitch);
      frame.card_x = static_cast<float>(window_px.left - monitor.rect.left);
      frame.card_y = static_cast<float>(window_px.top - monitor.rect.top);
      const float monitor_width = static_cast<float>(monitor.rect.right - monitor.rect.left);
      const float monitor_height = static_cast<float>(monitor.rect.bottom - monitor.rect.top);
      if (live) {
        frame.draw_width = monitor_width;
        frame.draw_height = monitor_height;
        frame.tile = -1;
        frame.draw_x = 0.0f;
        frame.draw_y = 0.0f;
      } else {
        const float image_width = static_cast<float>(image->width);
        const float image_height = static_cast<float>(image->height);
        frame.draw_width = image_width;
        frame.draw_height = image_height;
        if (monitor.position == 2) {
          frame.draw_width = monitor_width;
          frame.draw_height = monitor_height;
          frame.tile = -1;
        } else if (monitor.position == 3 || monitor.position == 4) {
          const float factor = monitor.position == 3
              ? std::min(monitor_width / image_width, monitor_height / image_height)
              : std::max(monitor_width / image_width, monitor_height / image_height);
          frame.draw_width = image_width * factor;
          frame.draw_height = image_height * factor;
        } else if (monitor.position == 5) {
          RECT virtual_rect = monitors_.front().rect;
          for (const auto& candidate : monitors_) {
            virtual_rect.left = std::min(virtual_rect.left, candidate.rect.left);
            virtual_rect.top = std::min(virtual_rect.top, candidate.rect.top);
            virtual_rect.right = std::max(virtual_rect.right, candidate.rect.right);
            virtual_rect.bottom = std::max(virtual_rect.bottom, candidate.rect.bottom);
          }
          const float virtual_width = static_cast<float>(virtual_rect.right - virtual_rect.left);
          const float virtual_height = static_cast<float>(virtual_rect.bottom - virtual_rect.top);
          const float factor = std::max(virtual_width / image_width, virtual_height / image_height);
          frame.draw_width = image_width * factor;
          frame.draw_height = image_height * factor;
          frame.draw_x = virtual_rect.left + (virtual_width - frame.draw_width) * 0.5f - monitor.rect.left;
          frame.draw_y = virtual_rect.top + (virtual_height - frame.draw_height) * 0.5f - monitor.rect.top;
        }
        if (monitor.position != 5) {
          frame.draw_x = (monitor_width - frame.draw_width) * 0.5f;
          frame.draw_y = (monitor_height - frame.draw_height) * 0.5f;
        }
        if (monitor.position == 1) {
          frame.draw_x = 0;
          frame.draw_y = 0;
          frame.tile = 1;
        }
      }
      const float pixel_scale = dpi / 96.0f;
      frame.radius = radius_dip * pixel_scale;
      frame.refraction = params.refraction * pixel_scale;
      frame.dispersion = params.dispersion * pixel_scale;
      frame.blur = sigma_px;
      frame.tint = params.tint;
      frame.highlight = params.highlight;
      frame.light_angle = params.light_angle;
      frame.background_bgra = static_cast<uint32_t>(GetBValue(monitor.background)) |
                              (static_cast<uint32_t>(GetGValue(monitor.background)) << 8) |
                              (static_cast<uint32_t>(GetRValue(monitor.background)) << 16) |
                              0xff000000u;
      frame.light_mode = params.light_mode ? 1 : 0;
      const std::wstring source_key = (live ? L"live|" : L"static|") + monitor.key + L"|" +
          std::to_wstring(monitor.dpi) + L"|" + std::to_wstring(monitor_width) + L"x" +
          std::to_wstring(monitor_height) + L"|" + std::to_wstring(frame.blur);
      const std::wstring key = source_key +
          L"|" + std::to_wstring(window_px.left) + L"," + std::to_wstring(window_px.top) +
          L"," + std::to_wstring(width) + L"," + std::to_wstring(height) +
          L"|" + std::to_wstring(static_cast<int>(frame.radius * 10)) +
          L"," + std::to_wstring(static_cast<int>(params.refraction * 10)) +
          L"," + std::to_wstring(static_cast<int>(params.dispersion * 10)) +
          L"," + std::to_wstring(static_cast<int>(params.tint * 100)) +
          L"," + std::to_wstring(static_cast<int>(params.highlight * 100)) +
          L"," + std::to_wstring(static_cast<int>(params.light_angle)) +
          L"," + std::to_wstring(frame.light_mode);
      auto found = glass_frames_.find(key);
      if (preview || found == glass_frames_.end() || found->second.source_stamp != image->stamp) {
        const size_t incoming_bytes = static_cast<size_t>(frame.width) * frame.height * 4;
        glass_scratch_.resize(incoming_bytes);
        if (render(image->bgra.data(), image->bgra.size(), glass_scratch_.data(),
                   glass_scratch_.size(), &frame) != 0) break;
        if (preview) {
          // 管理窗口目标独立，交付 CPU 像素供该目标自行上传。
          preview->id = ++glass_use_;
          preview->width = static_cast<uint32_t>(frame.width);
          preview->height = static_cast<uint32_t>(frame.height);
          preview->pitch = preview->width * 4;
          preview->bgra = glass_scratch_;
          return nullptr;
        }
        if (!glass_context_) {
          if (FAILED(device_->d2d_device()->CreateDeviceContext(
                  D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &glass_context_)) || !glass_context_) break;
          glass_context_generation_ = device_generation;
        }
        const D2D1_BITMAP_PROPERTIES1 properties = D2D1::BitmapProperties1(
            D2D1_BITMAP_OPTIONS_NONE,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
            static_cast<float>(monitor.dpi), static_cast<float>(monitor.dpi));
        const UINT32 pitch = static_cast<UINT32>(frame.width * 4);
        if (found != glass_frames_.end()) {
          // 动态帧更新相同的 D2D 资源，不为每个新帧创建卡片纹理。
          if (FAILED(found->second.bitmap->CopyFromMemory(nullptr, glass_scratch_.data(), pitch))) {
            break;
          }
          found->second.source_stamp = image->stamp;
        } else {
          Microsoft::WRL::ComPtr<ID2D1Bitmap1> bitmap;
          if (FAILED(glass_context_->CreateBitmap(D2D1::SizeU(frame.width, frame.height),
                      glass_scratch_.data(), pitch, properties, &bitmap)) || !bitmap) break;
          while (!glass_frames_.empty() &&
                 (glass_frames_.size() >= 16 ||
                  glass_frame_bytes_ + incoming_bytes > 32ull * 1024ull * 1024ull)) {
            const auto oldest = std::min_element(glass_frames_.begin(), glass_frames_.end(),
                [](const auto& a, const auto& b) { return a.second.last_used < b.second.last_used; });
            const D2D1_SIZE_U old_size = oldest->second.bitmap->GetPixelSize();
            glass_frame_bytes_ -= static_cast<uint64_t>(old_size.width) * old_size.height * 4;
            glass_frames_.erase(oldest);
          }
          found = glass_frames_.emplace(key, GlassBitmap{bitmap, image->stamp, 0}).first;
          glass_frame_bytes_ += incoming_bytes;
        }
      }
      found->second.last_used = ++glass_use_;
      glass_supported_ = true;
      glass_csharp_used_ = true;
      return found->second.bitmap;
    }
  }
  if (error) *error = "wallpaper glass preparation failed";
  return nullptr;
}

bool WallpaperBackdrop::DrawGlass(ID2D1RenderTarget* target, const RECT& window_px, float dpi,
                                  float card_width_dip, float card_height_dip, float radius_dip,
                                  const GlassParams& params, std::string* error) const {
  if (!target || !device_) return false;
  const auto prepared = PrepareGlass(window_px, dpi, radius_dip, params, error);
  if (prepared) {
    target->DrawBitmap(prepared.Get(), D2D1::RectF(0, 0, card_width_dip, card_height_dip),
                        1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
    return true;
  }
  return false;
}

}  // namespace dw::gfx
