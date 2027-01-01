/*
 * 功能：壁纸背景的来源应用、内容键缓存和 D2D 位图准备。
 * 结构：后台线程只查来源和 CPU 解码；本文件在设备线程上传、合成、模糊，按
 * 来源内容键缓存可直接绘制的位图。Draw 只读缓存引用，不做 PNG/回读。
 * 主要函数：Prepare、BuildTexture、Draw。
 * 生命周期：位图属于 RenderDevice 代次；设备变化清空重建。
 * 线程：除后台来源外只在 UI 线程；Prepare 与 Draw 不并发。
 */
#include "gfx/wallpaper.h"

#include "i18n/localization.h"
#include "scene/scene.h"

#include <d2d1_1.h>
#include <d2d1_1helper.h>
#include <d2d1effects.h>
#include <wrl/client.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <mutex>
#include <set>
#include <thread>
#include <utility>

#include "common/log.h"
#include "common/path.h"
#include "common/strings.h"
#include "gfx/liquid_glass.h"
#include "geometry/geometry.h"
#include "gfx/render_device.h"
#include "gfx/wallpaper_host.h"
#include "gfx/wallpaper_source.h"
#include "gfx/window_capture.h"

namespace dw::gfx {
namespace {

constexpr double kPi = 3.14159265358979323846;
// UI 仅轮询已经可用的帧，视频抓取线程独立控制节奏。
constexpr int64_t kLiveCaptureIntervalMs = 12;
constexpr UINT kLiveMaxWidth = 960;
constexpr UINT kLiveMaxHeight = 600;
constexpr int64_t kLiveRetryIntervalMs = 1000;

// 分数缩放下渲染窗口的边缘可能有一两个物理像素的舍入偏差。
// 匹配后仍用显示器矩形作会话键，不能把跨屏窗口当作单屏壁纸。
bool MatchesMonitor(const RECT& bounds, const RECT& monitor) {
  return std::abs(bounds.left - monitor.left) <= 2 &&
         std::abs(bounds.top - monitor.top) <= 2 &&
         std::abs(bounds.right - monitor.right) <= 2 &&
         std::abs(bounds.bottom - monitor.bottom) <= 2;
}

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

WallpaperLayout ComputeWallpaperLayout(const WallpaperMonitor& monitor,
                                       const WallpaperImage& image,
                                       const std::vector<WallpaperMonitor>& monitors) {
  WallpaperLayout layout;
  if (image.width == 0 || image.height == 0) return layout;
  const float monitor_width = static_cast<float>(monitor.rect.right - monitor.rect.left);
  const float monitor_height = static_cast<float>(monitor.rect.bottom - monitor.rect.top);
  const float image_width = static_cast<float>(image.width);
  const float image_height = static_cast<float>(image.height);
  layout.width = image_width;
  layout.height = image_height;
  if (monitor.position == 2) {  // STRETCH
    layout.width = monitor_width;
    layout.height = monitor_height;
  } else if (monitor.position == 3 || monitor.position == 4) {  // FIT / FILL
    const float factor =
        monitor.position == 3
            ? std::min(monitor_width / image_width, monitor_height / image_height)
            : std::max(monitor_width / image_width, monitor_height / image_height);
    layout.width = image_width * factor;
    layout.height = image_height * factor;
  } else if (monitor.position == 5) {  // SPAN
    RECT virtual_rect = monitor.rect;
    for (const auto& candidate : monitors) {
      virtual_rect.left = std::min(virtual_rect.left, candidate.rect.left);
      virtual_rect.top = std::min(virtual_rect.top, candidate.rect.top);
      virtual_rect.right = std::max(virtual_rect.right, candidate.rect.right);
      virtual_rect.bottom = std::max(virtual_rect.bottom, candidate.rect.bottom);
    }
    const float virtual_width = static_cast<float>(virtual_rect.right - virtual_rect.left);
    const float virtual_height = static_cast<float>(virtual_rect.bottom - virtual_rect.top);
    const float factor = std::max(virtual_width / image_width, virtual_height / image_height);
    layout.width = image_width * factor;
    layout.height = image_height * factor;
    layout.x = virtual_rect.left + (virtual_width - layout.width) * 0.5f - monitor.rect.left;
    layout.y = virtual_rect.top + (virtual_height - layout.height) * 0.5f - monitor.rect.top;
  }
  if (monitor.position != 5) {
    layout.x = (monitor_width - layout.width) * 0.5f;
    layout.y = (monitor_height - layout.height) * 0.5f;
  }
  if (monitor.position == 1) {
    layout.x = 0.0f;
    layout.y = 0.0f;
    layout.tile = true;
  }
  return layout;
}

namespace {

using Microsoft::WRL::ComPtr;

constexpr float kBlurSigma = 18.0f;
constexpr float kBackdropScale = 1.0f;

// 仅在切换样张、语言、DPI 或尺寸时生成底图。条纹穿过上下沿，斜线覆盖转角。
bool BuildGlassPreviewSource(int width, int height, GlassPreviewPattern pattern, float scale,
                             std::vector<uint8_t>* bgra, std::string* error) {
  if (!bgra || width < 2 || height < 2) return false;
  if (pattern!=GlassPreviewPattern::Text) {
    bgra->resize(static_cast<size_t>(width)*height*4);
    constexpr uint32_t colors[]={0x151A39,0x45DCBE,0x6675E8,0xFF777D,0xFFCE67,0x362F76};
    for(int y=0;y<height;++y) for(int x=0;x<width;++x) {
      const uint32_t rgb=pattern==GlassPreviewPattern::Stripes ?
          (int(y/(14*scale))%2 ? 0x15171D : 0xF6F6FA) :
          colors[int((x+.78f*y)/(24.f*scale))%6];
      auto* px=bgra->data()+4*(y*width+x);
      px[0]=uint8_t(rgb); px[1]=uint8_t(rgb>>8); px[2]=uint8_t(rgb>>16); px[3]=255;
    }
    return true;
  }
  BITMAPINFO info{};
  info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
  info.bmiHeader.biWidth = width;
  info.bmiHeader.biHeight = -height;
  info.bmiHeader.biPlanes = 1;
  info.bmiHeader.biBitCount = 32;
  info.bmiHeader.biCompression = BI_RGB;
  void* bits = nullptr;
  HDC screen = GetDC(nullptr);
  if (!screen) {
    if (error) *error = "glass preview source dc failed";
    return false;
  }
  HBITMAP bitmap = CreateDIBSection(screen, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
  HDC dc = bitmap ? CreateCompatibleDC(screen) : nullptr;
  if (!bitmap || !bits || !dc) {
    if (bitmap) DeleteObject(bitmap);
    if (dc) DeleteDC(dc);
    ReleaseDC(nullptr, screen);
    if (error) *error = "glass preview source bitmap failed";
    return false;
  }
  HGDIOBJ old_bitmap = SelectObject(dc, bitmap);
  RECT full{0, 0, width, height};
  HBRUSH white = CreateSolidBrush(RGB(255, 255, 255));
  FillRect(dc, &full, white);
  DeleteObject(white);
  SetBkMode(dc, TRANSPARENT);
  SetTextColor(dc, RGB(18, 18, 20));
  const int title_height = std::max(14, height / 7);
  HFONT title_font = CreateFontW(-title_height, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                                 DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                 ANTIALIASED_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei UI");
  HFONT body_font = CreateFontW(-std::max(10, height / 18), 0, 0, 0, FW_NORMAL, FALSE, FALSE,
                                FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                                CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH,
                                L"Microsoft YaHei UI");
  HGDIOBJ old_font = SelectObject(dc, title_font);
  RECT title{12, 10, width - 12, 10 + title_height + 4};
  ::DrawTextW(dc, i18n::TW(i18n::S::kGlassMaterial), -1, &title, DT_LEFT | DT_SINGLELINE | DT_NOPREFIX);
  SelectObject(dc, body_font);
  RECT body{12, title.bottom + 4, width - 12, height - 8};
  const wchar_t* text = i18n::TW(i18n::S::kGlassPreviewBody);
  ::DrawTextW(dc, text, -1, &body, DT_LEFT | DT_WORDBREAK | DT_NOPREFIX);
  bgra->resize(static_cast<size_t>(width) * height * 4);
  std::memcpy(bgra->data(), bits, bgra->size());
  for (size_t index = 3; index < bgra->size(); index += 4) (*bgra)[index] = 255;
  SelectObject(dc, old_font);
  DeleteObject(title_font);
  DeleteObject(body_font);
  SelectObject(dc, old_bitmap);
  DeleteDC(dc);
  DeleteObject(bitmap);
  ReleaseDC(nullptr, screen);
  return true;
}

// 将用户设置收敛到安全范围。着色留给场景底板，不在着色器里重复叠加。
LiquidGlassPreset ToLiquidPreset(const GlassParams& input, ui::GlassEdgeStyle edge) {
  const auto params = ClampGlassParams(input);
  LiquidGlassPreset preset;
  preset.edge = edge;
  preset.band_dip = params.band_dip;
  preset.blur = params.blur;
  preset.refraction = params.refraction;
  preset.refraction_factor = params.ior;
  preset.dispersion = params.dispersion;
  preset.fresnel = params.fresnel;
  preset.glare = params.glare;
  preset.glare_angle = params.light_angle;
  preset.plain = params.plain;
  return preset;
}

}  // namespace

// 样张与组件经过同一材质入口。管理窗口只读设备位图，避免拖动控件时阻塞等待回读。
bool WallpaperBackdrop::RenderGlassPreview(int width, int height, float radius, float dpi,
                                           GlassPreviewPattern pattern, const GlassParams& params,
                                           GlassPreviewFrame* output, std::string* error) const {
  if (!output || !device_ || !initialized_ || width<16 || height<16 ||
      width>1536 || height>1536 || !std::isfinite(dpi) || dpi<48 || dpi>384) return false;
  *output={};
  const auto key=std::to_wstring(width)+L"x"+std::to_wstring(height)+L"|"+
      std::to_wstring(dpi)+L"|"+std::to_wstring(device_->generation())+L"|"+
      std::to_wstring(static_cast<int>(pattern))+L"|"+
      std::to_wstring(static_cast<int>(i18n::CurrentLocale()));
  const float scale=dpi/96.f;
  if (!preview_source_ || key!=glass_preview_key_) {
    std::vector<uint8_t> pixels;
    if (!BuildGlassPreviewSource(width,height,pattern,scale,&pixels,error)) return false;
    Microsoft::WRL::ComPtr<ID2D1DeviceContext> dc;
    Microsoft::WRL::ComPtr<ID2D1Bitmap1> bitmap;
    const auto props=D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED),dpi,dpi);
    if (FAILED(device_->d2d_device()->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE,&dc)) ||
        FAILED(dc->CreateBitmap(D2D1::SizeU(width,height),pixels.data(),width*4,props,&bitmap))) return false;
    preview_source_=std::move(bitmap);
    glass_preview_bgra_=std::move(pixels);
    glass_preview_key_=key;
    ++preview_stamp_;
  }
  // 176 DIP 高的样张保留约 141 DIP 给玻璃，让 16～20 DIP 整段都能显示。
  const int w=width*76/100,h=height*80/100;
  const int x=(width-w)/2,y=(height-h)/2;
  const float r=std::min(radius,.45f*std::min(w,h)/scale);
  LiquidGlassSource source;
  source.bgra=glass_preview_bgra_.data();
  source.bytes=glass_preview_bgra_.size();
  source.width=width; source.height=height; source.pitch=width*4;
  source.draw_width=float(width); source.draw_height=float(height);
  source.stamp=preview_stamp_;
  const auto preset=ToLiquidPreset(params,glass_edge_);
  if (!liquid_glass_.BakeToBitmap({0,0,width,height},{x,y,x+w,y+h},dpi,w/scale,h/scale,r,
      source,preset,std::addressof(output->pane),nullptr,error)) return false;
  output->backdrop=preview_source_;
  output->rect={x/scale,y/scale,(x+w)/scale,(y+h)/scale};
  output->radius=r;
  output->opacity=std::clamp(params.background_opacity,0.f,1.f);
  return true;
}

namespace {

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
  std::string glass_error;
  if (!liquid_glass_.Initialize(device_, &glass_error)) {
    LogWarn("wallpaper.glass.init_failed", {{"error", glass_error}});
  }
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
  liquid_glass_.Shutdown();
  glass_native_used_ = false;
  glass_csharp_used_ = false;
  glass_supported_ = false;
  glass_backend_ = "wallpaper";
  preview_source_.Reset();
  glass_preview_key_.clear();
  glass_preview_bgra_.clear();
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
  live_frames_.clear();
  live_active_ = false;
  live_status_ = "static";
  live_last_capture_ms_ = 0;
  live_next_retry_ms_ = 0;
  liquid_glass_.OnDeviceChanged();
  glass_supported_ = false;
  glass_csharp_used_ = false;
  glass_native_used_ = false;
  glass_backend_ = "wallpaper";
  preview_source_.Reset();
  glass_preview_key_.clear();
  glass_preview_bgra_.clear();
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
  LiveFrame frame;
  D3D11_TEXTURE2D_DESC desc{};
  desc.Width=width;
  desc.Height=height;
  desc.MipLevels=desc.ArraySize=desc.SampleDesc.Count=1;
  desc.Format=DXGI_FORMAT_B8G8R8A8_UNORM;
  desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
  D3D11_SUBRESOURCE_DATA initial{bgra.data(),width*4,0};
  if (FAILED(device_->d3d_device()->CreateTexture2D(&desc,&initial,&frame.texture))) return false;
  frame.image = std::move(image);
  if (!PrepareLiveBlur(monitors_.front(), &frame)) return false;
  live_frames_[LiveMonitorKey(monitors_.front().rect)] = std::move(frame);
  live_active_ = true;
  live_status_ = "live-injected";
  live_error_.clear();
  return true;
}

bool WallpaperBackdrop::ApplySource(WallpaperSource source) {
  // request_id 可变化而内容不变；卡片缓存键仍按 monitor.key 复用。
  applied_request_id_ = std::max(applied_request_id_, source.request_id);
  // 轮询只推进序号。只有全部监视器已就绪且文件、几何、DPI 等内容键
  // 都不变时才复用快照，避免把 active 反复置为 pending 后重绘全部卡片。
  if (source_applied_ && source.ok && source_.ok &&
      (status_ == "active" || status_ == "no_wallpaper") &&
      active_keys_.size() == CountWallpaperMonitors(monitors_) &&
      source.monitors.size() == monitors_.size() &&
      std::equal(monitors_.begin(), monitors_.end(), source.monitors.begin(),
                 [](const WallpaperMonitor& a, const WallpaperMonitor& b) {
                   return !a.key.empty() && a.key == b.key && a.device_path == b.device_path;
                 })) {
    return false;
  }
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
  return true;
}

bool WallpaperBackdrop::Prepare(const std::vector<RECT>* visible) {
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
      changed = ApplySource(std::move(incoming));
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
    RECT overlap{};
    if(visible && std::none_of(visible->begin(),visible->end(),[&](const RECT& r){
      return IntersectRect(&overlap,&monitor.rect,&r)!=FALSE;
    }))continue;
    ++with_wallpaper;
    // 视频屏的普通模糊取自同一动态帧，切回静态来源后再建备用纹理。
    if(live_frames_.contains(LiveMonitorKey(monitor.rect))){
      ++ready;
      continue;
    }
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
    // 普通背景位图 + 原生玻璃未模糊源，两块纹理共同计入预算。
    const uint64_t bytes = EstimateBytes(monitor.rect) * 2ull;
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
  // 整屏模糊按预算缩小，玻璃仍从原生分辨率纹理裁切。
  const double ratio = std::min({1.,double(kLiveMaxWidth)/image.width,double(kLiveMaxHeight)/image.height});
  sample.rect = RECT{0,0,std::max(1L,std::lround(image.width*ratio)),
                         std::max(1L,std::lround(image.height*ratio))};
  sample.dpi = 96;
  sample.position = 2;  // 输入已经按整屏坐标合成。
  BackdropEntry entry;
  std::string error;
  if (!BuildTexture(sample, image, &entry, &error, false, frame->texture.Get())) {
    LogLiveError("wallpaper.live.blur_failed", error);
    return false;
  }
  frame->blurred = std::move(entry.bitmap);
  return true;
}

void WallpaperBackdrop::CloseLiveCapture() {
  fallback_window_ = nullptr;
  printed_window_ = nullptr;
  print_stream_.reset();
  live_capture_failures_ = 0;
  if(polling_rect_) live_frames_.erase(LiveMonitorKey(*polling_rect_));
  else {sessions_.clear();live_frames_.clear();}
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
    if (!polling_rect_ || !MatchesMonitor(host.rect, *polling_rect_)) continue;
    const RECT monitor_rect = *polling_rect_;
    // 优先尝试壁纸宿主的 WGC 表面，仅在不可用时启用已验证的渲染子窗。
    fallback_window_ = IsWallpaperEngineRenderer(host) ? host.content : nullptr;
    for (HWND candidate : WallpaperCaptureCandidates(host)) {
      if (!capture_supported) break;
      // 视频宿主只尝试渲染子窗，无法获得 GPU 帧时仍可回退到原有壁纸兼容路径。
      if (fallback_window_ && host.class_name==L"WPEVideoWallpaper" && candidate!=fallback_window_)continue;
      RECT bounds{};
      if (!GetWindowRect(candidate, &bounds) || !MatchesMonitor(bounds, monitor_rect)) continue;
      auto capturer = std::make_unique<WallpaperFrameCapturer>();
      std::string error;
      if (!capturer->Open(candidate, device_->d3d_device(), &error)) {
        LogLiveError("wallpaper.live.gpu_unavailable",error);
        live_error_ = error;
        continue;
      }
      first_frame_deadline_ = now + 2000;
      live_capturer_ = std::move(capturer);
      live_window_ = candidate;
      live_monitor_rect_ = monitor_rect;
      live_frames_.erase(LiveMonitorKey(monitor_rect));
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
    if (fallback_window_) {
      live_window_ = printed_window_ = fallback_window_;
      live_monitor_rect_ = monitor_rect;
      live_status_ = "connecting";
      live_last_capture_ms_ = 0;
      LogInfo("wallpaper.live.detected", {{"backend", "PrintWindow"},
                                         {"class", Utf16ToUtf8(host.class_name)},
                                         {"pid", std::to_string(host.process_id)}});
      return true;
    }
  }
  live_status_ = "static";
  live_next_retry_ms_ = now + kLiveRetryIntervalMs;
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
  size_t screen=0;
  for(auto& pair:live_frames_){
    const auto& image=pair.second.image;
    if(!image||!pair.second.texture)continue;
    WallpaperFrameDownsampler reader;
    std::vector<uint8_t> pixels;
    UINT width=0,height=0;
    if(!reader.Capture(device_->d3d_device(),device_->immediate_context(),pair.second.texture.Get(),
                       image->width,image->height,&pixels,&width,&height,&capture_error))continue;
    auto name=L"wallpaper-engine-"+std::to_wstring(++screen)+L".png";
    captured=EncodeBgraPng(pixels,width,height,(directory/name).wstring(),&capture_error)||captured;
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

void WallpaperBackdrop::SwapSession(CaptureSession& s) {
  std::swap(live_capturer_,s.live_capturer_);
  std::swap(fallback_window_,s.fallback_window_);
  std::swap(first_frame_deadline_,s.first_frame_deadline_);
  std::swap(print_stream_,s.print_stream_);
  std::swap(printed_window_,s.printed_window_);
  std::swap(live_capture_failures_,s.live_capture_failures_);
  std::swap(live_window_,s.live_window_);
  std::swap(live_monitor_rect_,s.live_monitor_rect_);
  std::swap(live_last_capture_ms_,s.live_last_capture_ms_);
  std::swap(live_next_retry_ms_,s.live_next_retry_ms_);
}
bool WallpaperBackdrop::UpdateLiveWallpaper(const std::vector<RECT>& visible) {
  if(!initialized_||!device_)return false;
  bool changed=false;
  for(const auto& mon:monitors_){
    const auto key=LiveMonitorKey(mon.rect);
    RECT overlap{};
    if(std::none_of(visible.begin(),visible.end(),[&](const RECT& rect){
      return IntersectRect(&overlap,&mon.rect,&rect)!=FALSE;
    })){
      sessions_.erase(key);
      changed=(live_frames_.erase(key)!=0)||changed;
      continue;
    }
    auto& session=sessions_[key];
    polling_rect_=&mon.rect;
    SwapSession(session);
    live_active_=live_frames_.contains(key);
    changed=PollMonitor()||changed;
    SwapSession(session);
    polling_rect_=nullptr;
  }
  for(auto i=sessions_.begin();i!=sessions_.end();){
    if(std::none_of(monitors_.begin(),monitors_.end(),[&](const auto& m){return LiveMonitorKey(m.rect)==i->first;})){
      live_frames_.erase(i->first);i=sessions_.erase(i);changed=true;
    }else ++i;
  }
  live_active_=!live_frames_.empty();
  if(live_active_ && live_status_=="static")live_status_="live-gpu";
  return changed;
}

bool WallpaperBackdrop::PollMonitor() {
  if (!initialized_ || !device_) return false;
  const int64_t now = NowUnixMs();
  RECT current_rect{};
  if (live_window_ && (!IsWindowVisible(live_window_) ||
                      !GetWindowRect(live_window_, &current_rect) ||
                      !MatchesMonitor(current_rect, live_monitor_rect_))) {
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
  ComPtr<ID3D11Texture2D> texture;
  uint64_t fingerprint = 0;
  UINT width = 0;
  UINT height = 0;
  std::string error;
  bool dxgi_print=false;
  if (printed_window_) {
    if(!print_stream_){
      try{print_stream_=std::make_unique<WallpaperPrintStream>(printed_window_,device_->d3d_device(),completion_);}
      catch(...){LogLiveError("wallpaper.live.print_worker","cannot start capture worker");}
      return false;
    }
    PrintedWallpaperFrame sample;
    if(!print_stream_->Poll(&sample))return false;
    live_last_capture_ms_=now;
    if(!sample.pixels&&!sample.surface){
      print_stream_->Request();
      if(++live_capture_failures_<3)return false;
      const bool changed=live_active_;
      CloseLiveCapture();
      live_active_=false;
      live_status_="static";
      live_error_="wallpaper_renderer_empty";
      live_next_retry_ms_=now+kLiveRetryIntervalMs;
      LogLiveError("wallpaper.live.print_empty",live_error_);
      return changed;
    }
    live_capture_failures_=0;
    width=sample.width;height=sample.height;fingerprint=sample.fingerprint;
    const auto old=live_frames_.find(LiveMonitorKey(live_monitor_rect_));
    if(old!=live_frames_.end() && old->second.image->width==width &&
       old->second.image->height==height){
      if(!sample.surface&&old->second.fingerprint==fingerprint){print_stream_->Request();return false;}
      texture=old->second.texture;
    }
    if(!texture){
      D3D11_TEXTURE2D_DESC desc{};
      desc.Width=width;desc.Height=height;
      desc.MipLevels=desc.ArraySize=desc.SampleDesc.Count=1;
      desc.Format=DXGI_FORMAT_B8G8R8A8_UNORM;
      desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
      device_->d3d_device()->CreateTexture2D(&desc,nullptr,&texture);
    }
    dxgi_print=sample.surface!=nullptr;
    if(texture){
      auto ctx=device_->immediate_context();
      if(dxgi_print)ctx->CopyResource(texture.Get(),sample.surface);
      else ctx->UpdateSubresource(texture.Get(),0,nullptr,sample.pixels,width*4,0);
    }
    print_stream_->Request();
    if(!texture)return false;
  } else {
    bool updated = false;
    const bool ok = live_capturer_->Poll(device_->immediate_context(), &texture, &width, &height,
                                          &updated, &error);
    // 首帧之后也可能因切换壁纸丢失帧源。只对已验证的渲染子窗切换后端，
    // 其余静态或暂停中的壁纸保留最后一帧。
    const bool stalled = !updated && (live_capturer_->frame_count() == 0
        ? now >= first_frame_deadline_
        : fallback_window_ && now - live_last_capture_ms_ >= 5000);
    if (!ok || stalled) {
      if (stalled) error = "wallpaper_frame_timeout";
      RECT bounds{};
      if (fallback_window_ && GetWindowRect(fallback_window_,&bounds) &&
          MatchesMonitor(bounds,live_monitor_rect_) && IsWindowVisible(fallback_window_)) {
        live_capturer_.reset();
        live_window_ = printed_window_ = fallback_window_;
        LogInfo("wallpaper.live.fallback",{{"backend","PrintWindow"},{"reason",error}});
        return false;
      }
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
    live_last_capture_ms_=now;
  }
  const auto key = LiveMonitorKey(live_monitor_rect_);
  auto image = std::make_shared<WallpaperImage>();
  image->path = L"live";
  image->pitch = width * 4;
  image->stamp = ++live_stamp_;
  image->width = width;
  image->height = height;
  LiveFrame frame;
  frame.image = std::move(image);
  frame.texture = std::move(texture);
  frame.fingerprint = fingerprint;
  live_frames_[key] = std::move(frame);
  ++live_frame_count_;
  live_active_ = true;
  live_status_ = printed_window_ ? (dxgi_print?"live-dxgi":"live-print") : "live-gpu";
  live_error_.clear();
  if (live_frame_count_ == 1 || live_frame_count_ % 30 == 0) {
    LogInfo("wallpaper.live.frames",
            {{"width", std::to_string(width)},
             {"height", std::to_string(height)},
             {"frames", std::to_string(live_frame_count_)}});
  }
  return true;
}

bool WallpaperBackdrop::BuildTexture(const WallpaperMonitor& monitor,
                                     const WallpaperImage& image,
                                     BackdropEntry* entry, std::string* error, bool trace_build, ID3D11Texture2D* gpu) {
  if (!device_ || !entry) return false;
  if ((!gpu && image.bgra.empty()) || image.width == 0 || image.height == 0) {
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
  if (gpu) {
    ComPtr<IDXGISurface> surface;
    ComPtr<ID2D1Bitmap1> wrapped;
    const auto properties = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE,format,96,96);
    hr = gpu->QueryInterface(IID_PPV_ARGS(&surface));
    if (SUCCEEDED(hr)) hr = build->CreateBitmapFromDxgiSurface(surface.Get(),&properties,&wrapped);
    wallpaper_bitmap = wrapped;
  } else hr = compose->CreateBitmap(D2D1::SizeU(image.width, image.height), image.bgra.data(),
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
  // 动态玻璃直接持有帧纹理，无需另外复制未模糊的中间图。
  if (!gpu) {
    // 原生玻璃需要未模糊的合成源；与模糊位图分开持有，绘制时由 D2D 裁剪/高斯。
    const D2D1_BITMAP_PROPERTIES1 source_properties = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_NONE, format, 96.0f, 96.0f);
    ComPtr<ID2D1Bitmap1> source;
    hr = build->CreateBitmap(
        D2D1::SizeU(static_cast<UINT32>(width_px), static_cast<UINT32>(height_px)), nullptr, 0,
        source_properties, &source);
    if (SUCCEEDED(hr) && source) {
      if (FAILED(source->CopyFromBitmap(nullptr, composed.Get(), nullptr))) {
        source.Reset();
      }
    }
    entry->source = source;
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
  if (gpu) {
    // 已解除目标绑定，位图可直接作为同设备其他上下文的输入。
    entry->bitmap=target;
    return true;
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

void WallpaperBackdrop::PrepareWindowBlur(const RECT& area) {
  for(const auto& monitor:monitors_) {
    RECT overlap{};
    if(!IntersectRect(&overlap,&area,&monitor.rect))continue;
    auto live=live_frames_.find(LiveMonitorKey(monitor.rect));
    if(live!=live_frames_.end() && !live->second.blurred)
      PrepareLiveBlur(monitor,&live->second);
  }
}

bool WallpaperBackdrop::Draw(ID2D1RenderTarget* target, const RECT& window_px, float dpi,
                             std::string* error, float opacity, bool live_only) {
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
    if (live != live_frames_.end()) {
      bitmap=live->second.blurred.Get();
    }
    if (!live_only && !bitmap && cached != textures_.end()) bitmap = cached->second->bitmap.Get();
    if (!bitmap) continue;
    const D2D1_RECT_F destination = D2D1::RectF(
        (monitor.rect.left - window_px.left) * scale,
        (monitor.rect.top - window_px.top) * scale,
        (monitor.rect.right - window_px.left) * scale,
        (monitor.rect.bottom - window_px.top) * scale);
    target->DrawBitmap(bitmap, destination, opacity,
                       D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
    drawn = true;
  }
  return drawn;
}

Microsoft::WRL::ComPtr<ID2D1Bitmap1> WallpaperBackdrop::PrepareGlass(
    const RECT& window_px, float dpi, float radius_dip, const GlassParams& params,
    std::string* error, ui::Color fill) const {
  glass_supported_ = false;
  glass_csharp_used_ = false;
  glass_native_used_ = false;
  glass_backend_ = "wallpaper";
  if (!device_ || !initialized_ || (!source_applied_ && live_frames_.empty())) {
    if (error) *error = "wallpaper glass inputs unavailable";
    return nullptr;
  }
  // 唯一组件玻璃路径： PaneGlass 材质（裁块 → 高斯 → PaneGlass）。
  const float card_width_dip =
      static_cast<float>(window_px.right - window_px.left) * 96.0f / std::max(48.0f, dpi);
  const float card_height_dip =
      static_cast<float>(window_px.bottom - window_px.top) * 96.0f / std::max(48.0f, dpi);
  for (const auto& monitor : monitors_) {
    if (window_px.left < monitor.rect.left || window_px.top < monitor.rect.top ||
        window_px.right > monitor.rect.right || window_px.bottom > monitor.rect.bottom) {
      continue;
    }
    const WallpaperImage* live_image = FindLiveImage(monitor);
    const bool live = live_image != nullptr;
    const WallpaperImage* image = live ? live_image : FindImage(monitor);
    if (!image || (!live && image->bgra.empty()) || image->width == 0 || image->height == 0) continue;
    LiquidGlassSource source;
    source.bgra = image->bgra.data();
    source.bytes = image->bgra.size();
    source.width = image->width;
    source.height = image->height;
    source.pitch = image->pitch;
    if (live) {
      source.texture = live_frames_.at(LiveMonitorKey(monitor.rect)).texture.Get();
      source.draw_x = 0.0f;
      source.draw_y = 0.0f;
      source.draw_width = static_cast<float>(monitor.rect.right - monitor.rect.left);
      source.draw_height = static_cast<float>(monitor.rect.bottom - monitor.rect.top);
    } else {
      const WallpaperLayout layout = ComputeWallpaperLayout(monitor, *image, monitors_);
      source.draw_x = layout.x;
      source.draw_y = layout.y;
      source.draw_width = layout.width;
      source.draw_height = layout.height;
      source.tile = layout.tile;
    }
    source.stamp = image->stamp;
    Microsoft::WRL::ComPtr<ID2D1Bitmap1> bitmap;
    float scale = 1.0f;
    auto preset=ToLiquidPreset(params,glass_edge_);
    preset.fill=fill;
    if (liquid_glass_.BakeToBitmap(monitor.rect, window_px, dpi, card_width_dip,
                                   card_height_dip, radius_dip, source,
                                   preset, &bitmap, &scale, error)) {
      glass_supported_ = true;
      glass_native_used_ = true;
      glass_csharp_used_ = false;
      glass_backend_ = "d2d-effect";
      return bitmap;
    }
  }
  return nullptr;
}

bool WallpaperBackdrop::DrawGlass(ID2D1RenderTarget* target, const RECT& window_px, float dpi,
                                  float card_width_dip, float card_height_dip, float radius_dip,
                                  const GlassParams& params, std::string* error) const {
  if (!target || !device_) return false;
  const auto prepared = PrepareGlass(window_px, dpi, radius_dip, params, error);
  if (prepared) {
    // 原生路径直接烘焙玻璃；背景透明度作为最终混合不透明度。
    target->DrawBitmap(prepared.Get(), D2D1::RectF(0, 0, card_width_dip, card_height_dip),
                       std::clamp(params.background_opacity, 0.0f, 1.0f),
                       D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
    return true;
  }
  return false;
}

}  // namespace dw::gfx
