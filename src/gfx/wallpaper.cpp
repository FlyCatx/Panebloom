/*
 * 功能：壁纸背景的来源应用、内容键缓存和 D2D 位图准备。
 * 结构：后台线程只查来源和 CPU 解码；本文件在设备线程上传、合成、模糊，按
 * 来源内容键缓存可直接绘制的位图。Draw 只读缓存引用，不做 PNG/回读。
 * 主要函数：Prepare、BuildTexture、Draw。
 * 生命周期：位图属于 RenderDevice 代次；设备变化清空重建。
 * 线程：除后台来源外只在 UI 线程；Prepare 与 Draw 不并发。
 */
#include "gfx/wallpaper.h"

#include <d2d1_1helper.h>
#include <d2d1effects.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <set>
#include <utility>

#include "common/log.h"
#include "common/strings.h"
#include "gfx/render_device.h"
#include "gfx/wallpaper_source.h"

namespace dw::gfx {
namespace {

using Microsoft::WRL::ComPtr;

constexpr float kBlurSigma = 18.0f;
constexpr float kBackdropScale = 1.0f;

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
  if (worker_) {
    worker_->SetCompletionCallback(nullptr);
    worker_->Stop();
    worker_.reset();
  }
  textures_.clear();
  monitors_.clear();
  active_keys_.clear();
  source_ = WallpaperSource{};
  source_applied_ = false;
  resident_bytes_ = 0;
  testing_source_ = false;
  initialized_ = false;
  needs_refresh_ = false;
  status_ = "disabled";
}

void WallpaperBackdrop::OnDeviceChanged() {
  glass_context_.Reset();
  glass_map_.Reset();
  glass_map_generation_ = 0;
  glass_supported_ = false;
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

void WallpaperBackdrop::ApplySource(WallpaperSource source) {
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

bool WallpaperBackdrop::BuildTexture(const WallpaperMonitor& monitor,
                                     const WallpaperImage& image,
                                     BackdropEntry* entry, std::string* error) {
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
  if (!initialized_ || !source_applied_ || textures_.empty()) return false;
  const float scale = 96.0f / std::max(1.0f, dpi);
  bool drawn = false;
  for (const auto& monitor : monitors_) {
    RECT intersection{};
    if (!IntersectRect(&intersection, &window_px, &monitor.rect)) continue;
    const auto it = textures_.find(TextureKey(monitor));
    if (it == textures_.end() || !it->second->bitmap) continue;
    const D2D1_RECT_F destination = D2D1::RectF(
        (monitor.rect.left - window_px.left) * scale,
        (monitor.rect.top - window_px.top) * scale,
        (monitor.rect.right - window_px.left) * scale,
        (monitor.rect.bottom - window_px.top) * scale);
    target->DrawBitmap(it->second->bitmap.Get(), destination, 1.0f,
                       D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
    drawn = true;
  }
  return drawn;
}

bool WallpaperBackdrop::EnsureGlassMap(ID2D1DeviceContext* context, UINT width, UINT height,
                                       float radius_px, float max_shift_px) const {
  if (!context || width == 0 || height == 0) return false;
  const uint64_t generation = device_ ? device_->generation() : 0;
  if (glass_map_ && glass_map_width_ == width && glass_map_height_ == height &&
      std::fabs(glass_map_radius_ - radius_px) < 0.5f &&
      std::fabs(glass_map_shift_ - max_shift_px) < 0.25f &&
      glass_map_generation_ == generation) {
    return true;
  }
  width = std::min<UINT>(width, 2048);
  height = std::min<UINT>(height, 2048);
  const float radius =
      std::clamp(radius_px, 0.0f, std::min(static_cast<float>(width), static_cast<float>(height)) *
                                          0.5f);
  const float half_w = width * 0.5f;
  const float half_h = height * 0.5f;
  const float max_shift = std::max(0.5f, max_shift_px);
  const float band = std::max(2.0f, radius * 0.55f);
  std::vector<uint8_t> pixels(static_cast<size_t>(width) * height * 4, 0);
  const auto distance = [&](float x, float y) {
    const float qx = std::fabs(x - half_w) - (half_w - radius);
    const float qy = std::fabs(y - half_h) - (half_h - radius);
    const float outside = std::sqrt(std::max(qx, 0.0f) * std::max(qx, 0.0f) +
                                    std::max(qy, 0.0f) * std::max(qy, 0.0f));
    return outside + std::min(std::max(qx, qy), 0.0f) - radius;
  };
  for (UINT y = 0; y < height; ++y) {
    for (UINT x = 0; x < width; ++x) {
      const float px = x + 0.5f;
      const float py = y + 0.5f;
      const float d = distance(px, py);
      float nx = distance(px + 1.0f, py) - distance(px - 1.0f, py);
      float ny = distance(px, py + 1.0f) - distance(px, py - 1.0f);
      const float length = std::sqrt(nx * nx + ny * ny);
      if (length > 1e-5f) {
        nx /= length;
        ny /= length;
      } else {
        nx = 0;
        ny = 0;
      }
      const float edge = std::clamp(1.0f + d / band, 0.0f, 1.0f);
      const float strength = edge * edge;
      const float shift_x = -nx * strength * max_shift;
      const float shift_y = -ny * strength * max_shift;
      const size_t index = (static_cast<size_t>(y) * width + x) * 4;
      pixels[index + 0] = static_cast<uint8_t>(
          std::clamp(128.0f + shift_x / (2.0f * max_shift) * 255.0f, 0.0f, 255.0f));
      pixels[index + 1] = static_cast<uint8_t>(
          std::clamp(128.0f + shift_y / (2.0f * max_shift) * 255.0f, 0.0f, 255.0f));
      pixels[index + 2] = 128;
      pixels[index + 3] = 255;
    }
  }
  const D2D1_BITMAP_PROPERTIES1 properties = D2D1::BitmapProperties1(
      D2D1_BITMAP_OPTIONS_NONE,
      D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE), 96.0f, 96.0f);
  Microsoft::WRL::ComPtr<ID2D1Bitmap1> map;
  if (FAILED(context->CreateBitmap(D2D1::SizeU(width, height), pixels.data(),
                                   static_cast<UINT32>(width * 4), properties, &map)) ||
      !map) {
    return false;
  }
  glass_map_ = map;
  glass_map_width_ = width;
  glass_map_height_ = height;
  glass_map_radius_ = radius_px;
  glass_map_shift_ = max_shift_px;
  glass_map_generation_ = generation;
  return true;
}

bool WallpaperBackdrop::DrawGlass(ID2D1RenderTarget* target, const RECT& window_px, float dpi,
                                  float card_width_dip, float card_height_dip,
                                  float radius_dip, const GlassParams& params,
                                  std::string* error) const {
  glass_supported_ = false;
  if (!target || !device_ || !initialized_ || !source_applied_ || textures_.empty()) {
    if (error) *error = "wallpaper glass inputs unavailable";
    return false;
  }
  Microsoft::WRL::ComPtr<ID2D1DeviceContext> target_context;
  if (FAILED(target->QueryInterface(IID_PPV_ARGS(&target_context))) || !target_context) {
    if (error) *error = "render target is not a D2D device context";
    return false;
  }
  const float scale = 96.0f / std::max(1.0f, dpi);
  (void)scale;
  for (const auto& monitor : monitors_) {
    RECT intersection{};
    if (!IntersectRect(&intersection, &window_px, &monitor.rect)) continue;
    const auto it = textures_.find(TextureKey(monitor));
    if (it == textures_.end() || !it->second->bitmap) continue;
    Microsoft::WRL::ComPtr<ID2D1Bitmap> source_bitmap = it->second->bitmap;
    const D2D1_SIZE_U source_size = source_bitmap->GetPixelSize();
    const float monitor_scale = static_cast<float>(monitor.dpi) / 96.0f;
    const int card_px_w = std::min<int>(source_size.width,
                                        std::max(1, static_cast<int>(std::lround(
                                                        card_width_dip * monitor_scale))));
    const int card_px_h = std::min<int>(source_size.height,
                                        std::max(1, static_cast<int>(std::lround(
                                                        card_height_dip * monitor_scale))));
    if (glass_context_) {
      const uint64_t current = device_ ? device_->generation() : 0;
      if (glass_context_.Get() && glass_map_generation_ != current) {
        // 设备代次变化后旧上下文与位图不可再用。
      }
    }
    if (!glass_context_) {
      if (FAILED(device_->d2d_device()->CreateDeviceContext(
              D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &glass_context_)) ||
          !glass_context_) {
        if (error) *error = "cannot create glass device context";
        return false;
      }
    }
    ID2D1DeviceContext* context = glass_context_.Get();
    const float max_shift_px =
        std::max(1.0f, params.refraction + params.dispersion);
    if (!EnsureGlassMap(context, static_cast<UINT>(card_px_w), static_cast<UINT>(card_px_h),
                        radius_dip * monitor_scale, max_shift_px)) {
      if (error) *error = "cannot build glass displacement map";
      return false;
    }
    const D2D1_BITMAP_PROPERTIES1 bitmap_properties = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_NONE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        static_cast<float>(monitor.dpi), static_cast<float>(monitor.dpi));
    Microsoft::WRL::ComPtr<ID2D1Bitmap1> card;
    if (FAILED(context->CreateBitmap(D2D1::SizeU(static_cast<UINT32>(card_px_w),
                                                 static_cast<UINT32>(card_px_h)),
                                     nullptr, 0, bitmap_properties, &card)) ||
        !card) {
      if (error) *error = "cannot create glass card bitmap";
      return false;
    }
    const LONG left = std::clamp<LONG>(window_px.left - monitor.rect.left, 0,
                                       std::max<LONG>(0, static_cast<LONG>(source_size.width) - 1));
    const LONG top = std::clamp<LONG>(window_px.top - monitor.rect.top, 0,
                                      std::max<LONG>(0, static_cast<LONG>(source_size.height) - 1));
    D2D1_RECT_U source_rect = D2D1::RectU(
        static_cast<UINT32>(left), static_cast<UINT32>(top),
        static_cast<UINT32>(std::min<LONG>(left + card_px_w, source_size.width)),
        static_cast<UINT32>(std::min<LONG>(top + card_px_h, source_size.height)));
    if (source_rect.right <= source_rect.left || source_rect.bottom <= source_rect.top ||
        FAILED(card->CopyFromBitmap(nullptr, source_bitmap.Get(), &source_rect))) {
      if (error) *error = "cannot copy glass wallpaper region";
      return false;
    }
    Microsoft::WRL::ComPtr<ID2D1Effect> blur;
    Microsoft::WRL::ComPtr<ID2D1Image> blurred_output;
    ID2D1Image* base_input = card.Get();
    if (params.blur > 0.1f) {
      if (FAILED(context->CreateEffect(CLSID_D2D1GaussianBlur, &blur)) || !blur) {
        if (error) *error = "cannot create glass blur effect";
        return false;
      }
      blur->SetInput(0, card.Get());
      blur->SetValue(D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION, params.blur);
      blur->SetValue(D2D1_GAUSSIANBLUR_PROP_BORDER_MODE, D2D1_BORDER_MODE_HARD);
      blur->GetOutput(&blurred_output);
      if (!blurred_output) {
        if (error) *error = "cannot get glass blur output";
        return false;
      }
      base_input = blurred_output.Get();
    }
    const D2D1_BITMAP_PROPERTIES1 target_properties = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        static_cast<float>(monitor.dpi), static_cast<float>(monitor.dpi));
    Microsoft::WRL::ComPtr<ID2D1Bitmap1> combined;
    if (FAILED(context->CreateBitmap(D2D1::SizeU(static_cast<UINT32>(card_px_w),
                                                 static_cast<UINT32>(card_px_h)),
                                     nullptr, 0, target_properties, &combined)) ||
        !combined) {
      if (error) *error = "cannot create glass compose target";
      return false;
    }
    context->SetTarget(combined.Get());
    context->SetDpi(static_cast<float>(monitor.dpi), static_cast<float>(monitor.dpi));
    context->BeginDraw();
    context->Clear(D2D1::ColorF(0, 0, 0, 0));
    context->SetTransform(D2D1::Matrix3x2F::Identity());
    const float base_shift = params.refraction;
    const float dispersion = params.dispersion;
    const float scales[3] = {base_shift + dispersion, base_shift,
                             std::max(0.0f, base_shift - dispersion)};
    bool draw_ok = true;
    for (int channel = 0; channel < 3 && draw_ok; ++channel) {
      Microsoft::WRL::ComPtr<ID2D1Effect> displacement;
      if (FAILED(context->CreateEffect(CLSID_D2D1DisplacementMap, &displacement)) ||
          !displacement) {
        draw_ok = false;
        break;
      }
      displacement->SetInput(0, base_input);
      displacement->SetInput(1, glass_map_.Get());
      displacement->SetValue(D2D1_DISPLACEMENTMAP_PROP_SCALE, scales[channel]);      displacement->SetValue(D2D1_DISPLACEMENTMAP_PROP_X_CHANNEL_SELECT,
                             D2D1_CHANNEL_SELECTOR_R);
      displacement->SetValue(D2D1_DISPLACEMENTMAP_PROP_Y_CHANNEL_SELECT,
                             D2D1_CHANNEL_SELECTOR_G);
      Microsoft::WRL::ComPtr<ID2D1Effect> matrix;
      if (FAILED(context->CreateEffect(CLSID_D2D1ColorMatrix, &matrix)) || !matrix) {
        draw_ok = false;
        break;
      }
      D2D1_MATRIX_5X4_F color = {};
      color._11 = channel == 0 ? 1.0f : 0.0f;
      color._22 = channel == 1 ? 1.0f : 0.0f;
      color._33 = channel == 2 ? 1.0f : 0.0f;
      color._44 = 1.0f / 3.0f;
      matrix->SetValue(D2D1_COLORMATRIX_PROP_COLOR_MATRIX, color);
      matrix->SetInputEffect(0, displacement.Get());
      context->DrawImage(matrix.Get(), D2D1_INTERPOLATION_MODE_LINEAR,
                         D2D1_COMPOSITE_MODE_PLUS);
    }
    const HRESULT end = context->EndDraw();
    context->SetTarget(nullptr);
    if (draw_ok && SUCCEEDED(end)) {
      const D2D1_RECT_F destination = D2D1::RectF(0, 0,
                                                  static_cast<float>(card_px_w) / monitor_scale,
                                                  static_cast<float>(card_px_h) / monitor_scale);
      target->DrawBitmap(combined.Get(), destination, 1.0f,
                         D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
      glass_supported_ = true;
      return true;
    }
    if (error && FAILED(end)) {
      *error = "glass compose EndDraw failed";
    }
  }
  return false;
}

}  // namespace dw::gfx
