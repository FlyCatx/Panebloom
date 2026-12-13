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

// 功能：把任意来源位图的矩形裁块经高斯模糊与 GlassClone 效果烘焙成一张卡片位图。
// 参数：crop 使用来源像素坐标；output_* 是裁块像素尺寸；radius_px 是玻璃圆角半径；
// blur_px 是设备像素下的高斯 sigma。plain 为真时只保留高斯模糊，不跑光学效果。
// 返回：成功时返回 TARGET 位图；失败写 error。调用方持有返回位图。
// 线程：拥有 context 的 UI 线程；内部保存并恢复目标，不访问壁纸或文件。
// 功能：设置页预览的白色大底 + 黑色文字来源。使用 GDI DIB 生成确定性的
// BGRA 图像，供 GlassClone 折射；不读壁纸、不写文件。
// 参数：width/height 为预览像素尺寸；输出 bgra 为 width*height*4。
bool BuildGlassPreviewSource(int width, int height, std::vector<uint8_t>* bgra,
                             std::string* error) {
  if (!bgra || width < 2 || height < 2) {
    if (error) *error = "invalid glass preview source size";
    return false;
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
  ::DrawTextW(dc, L"液态玻璃", -1, &title, DT_LEFT | DT_SINGLELINE | DT_NOPREFIX);
  SelectObject(dc, body_font);
  RECT body{12, title.bottom + 4, width - 12, height - 8};
  const wchar_t* text =
      L"白色打底，黑色文字铺满整张预览。\n"
      L"较小的液态玻璃叠在正文之上。\n"
      L"文字在玻璃边缘被折射和模糊。\n"
      L"拖动模糊与透明度查看差异。\n"
      L"白色打底，黑色文字铺满整张预览。";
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

// 功能：按圆角矩形覆盖率把玻璃裁块合成到预览底图上；alpha 同时乘透明度。
// 说明：glass 为预乘 BGRA；底图不透明。只用于设置页的小图，不进入组件绘制路径。
// 功能：把设置页/组件的 GlassParams 映射为当前调试版 GlassClone 预设。
// 说明：折射带以 500px 参考玻璃为基准，材质内部按卡片短边再缩放。
LiquidGlassPreset ToLiquidPreset(const GlassParams& params) {
  LiquidGlassPreset preset;
  preset.blur = params.blur;
  preset.refraction = 30.0f + params.refraction * 1.5f;
  preset.refraction_factor = params.ior;
  preset.dispersion = params.dispersion;
  preset.fresnel = params.fresnel * 40.0f;
  preset.glare = params.glare * 80.0f;
  preset.glare_angle = params.light_angle;
  preset.plain = params.plain;
  return preset;
}

void CompositeGlassPreview(uint8_t* base, int base_width, const uint8_t* glass, int glass_width,
                           int glass_height, int left, int top, float radius, float opacity) {
  const float half_w = glass_width * 0.5f;
  const float half_h = glass_height * 0.5f;
  const float clamped_radius = std::clamp(radius, 0.0f, std::min(half_w, half_h));
  for (int y = 0; y < glass_height; ++y) {
    const float py = y + 0.5f - half_h;
    for (int x = 0; x < glass_width; ++x) {
      const float px = x + 0.5f - half_w;
      const float qx = std::fabs(px) - (half_w - clamped_radius);
      const float qy = std::fabs(py) - (half_h - clamped_radius);
      const float outside = std::sqrt(std::max(qx, 0.0f) * std::max(qx, 0.0f) +
                                      std::max(qy, 0.0f) * std::max(qy, 0.0f));
      const float signed_distance = outside + std::min(std::max(qx, qy), 0.0f) -
                                    clamped_radius;
      const float coverage = std::clamp(0.5f - signed_distance, 0.0f, 1.0f);
      if (coverage <= 0.0f) continue;
      const size_t src = (static_cast<size_t>(y) * glass_width + x) * 4;
      const size_t dst = (static_cast<size_t>(top + y) * base_width + left + x) * 4;
      const float alpha = (glass[src + 3] / 255.0f) * coverage * opacity;
      if (alpha <= 0.0f) continue;
      for (int channel = 0; channel < 3; ++channel) {
        base[dst + channel] = static_cast<uint8_t>(std::clamp(
            base[dst + channel] * (1.0f - alpha) + glass[src + channel], 0.0f, 255.0f));
      }
      base[dst + 3] = 255;
    }
  }
}

}  // namespace

bool WallpaperBackdrop::RenderGlassPreview(int width, int height, float radius,
                                           const GlassParams& params, scene::HostImage* output,
                                           std::string* error) const {
  if (!output || width < 16 || height < 16 || width > 1024 || height > 1024) {
    if (error) *error = "invalid glass preview size";
    return false;
  }
  const uint64_t generation = device_ ? device_->generation() : 0;
  const std::wstring key = std::to_wstring(width) + L"x" + std::to_wstring(height) + L"|" +
                           std::to_wstring(static_cast<int>(std::lround(radius))) + L"|" +
                           std::to_wstring(HashGlassParams(params)) + L"|" +
                           std::to_wstring(generation) + L"|v2";
  output->id = 1;
  output->width = static_cast<uint32_t>(width);
  output->height = static_cast<uint32_t>(height);
  output->pitch = static_cast<uint32_t>(width * 4);
  if (key == glass_preview_key_ &&
      glass_preview_bgra_.size() == static_cast<size_t>(width) * height * 4) {
    output->bgra = glass_preview_bgra_;
    return true;
  }

  std::vector<uint8_t> base;
  if (!BuildGlassPreviewSource(width, height, &base, error)) return false;
  // 比白色大底小的玻璃：宽度约 72%，放在标题下方的正文区域，居中；圆角沿用
  // 组件半径并限制在小图范围内。标题保持清晰，正文在玻璃内被折射。
  const int glass_width = std::max(32, std::min(width - 24, width * 72 / 100));
  const int glass_height = std::max(24, std::min(height - 40, height * 60 / 100));
  const int left = (width - glass_width) / 2;
  int top = std::max(34, (height - glass_height) / 2 + 10);
  if (top + glass_height > height - 8) {
    // 小尺寸下仍保证玻璃完整落在白色大底内。
    const int adjusted = std::max(8, height - glass_height - 8);
    top = adjusted;
  }
  const float glass_radius =
      std::clamp(radius, 2.0f, static_cast<float>(std::min(glass_width, glass_height)) * 0.45f);
  LiquidGlassSource glass_source;
  glass_source.bgra = base.data();
  glass_source.bytes = base.size();
  glass_source.width = static_cast<UINT>(width);
  glass_source.height = static_cast<UINT>(height);
  glass_source.pitch = static_cast<UINT>(width * 4);
  glass_source.draw_x = 0.0f;
  glass_source.draw_y = 0.0f;
  glass_source.draw_width = static_cast<float>(width);
  glass_source.draw_height = static_cast<float>(height);
  glass_source.tile = false;
  glass_source.stamp = 1;
  const RECT monitor_rect{0, 0, width, height};
  const RECT glass_rect{left, top, left + glass_width, top + glass_height};
  Microsoft::WRL::ComPtr<ID2D1Bitmap1> baked;
  float baked_scale = 1.0f;
  LiquidGlassPreset preview_preset = ToLiquidPreset(params);
  // 白色底上无 tint 的克隆玻璃几乎只剩边缘；设置页预览加一层很淡的冷色，
  // 让“较小的玻璃”在白色大底上可辨认。
  preview_preset.tint_r = 140.0f;
  preview_preset.tint_g = 155.0f;
  preview_preset.tint_b = 180.0f;
  preview_preset.tint_alpha = 0.16f;
  if (!liquid_glass_.BakeToBitmap(monitor_rect, glass_rect, 96.0f,
                                  static_cast<float>(glass_width),
                                  static_cast<float>(glass_height), glass_radius,
                                  glass_source, preview_preset, &baked,
                                  &baked_scale, error)) {
    return false;
  }
  if (!baked) {
    if (error) *error = "glass preview bake failed";
    return false;
  }
  (void)baked_scale;

  // 回读玻璃裁块：材质用自己的设备上下文承接 TARGET 内容，再按预乘 alpha 合成。
  std::vector<uint8_t> glass_pixels;
  UINT baked_width = 0;
  UINT baked_height = 0;
  if (!liquid_glass_.ReadbackBitmap(baked.Get(), &glass_pixels, &baked_width, &baked_height,
                                    error)) {
    return false;
  }
  if (baked_width != static_cast<UINT>(glass_width) ||
      baked_height != static_cast<UINT>(glass_height)) {
    if (error) *error = "glass preview size mismatch";
    return false;
  }
  CompositeGlassPreview(base.data(), width, glass_pixels.data(), glass_width, glass_height,
                        left, top, glass_radius,
                        std::clamp(params.background_opacity, 0.0f, 1.0f));
  glass_preview_key_ = key;
  glass_preview_bgra_ = base;
  output->bgra = std::move(base);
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
  ++capture_generation_;
  live_capture_failures_ = 0;
  live_frames_.clear();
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
    // 优先尝试壁纸宿主的 WGC 表面，仅在不可用时启用已验证的渲染子窗。
    fallback_window_ = IsWallpaperEngineRenderer(host) ? host.content : nullptr;
    for (HWND candidate : WallpaperCaptureCandidates(host)) {
      if (!capture_supported) break;
      auto capturer = std::make_unique<WallpaperFrameCapturer>();
      std::string error;
      if (!capturer->Open(candidate, device_->d3d_device(), &error)) {
        LogLiveError("wallpaper.live.gpu_unavailable",error);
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
      first_frame_deadline_ = now + 2000;
      live_capturer_ = std::move(capturer);
      live_window_ = candidate;
      live_monitor_rect_ = monitor_rect;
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
  ComPtr<ID3D11Texture2D> texture;
  uint64_t fingerprint = 0;
  std::vector<uint8_t> pixels;
  UINT width = 0;
  UINT height = 0;
  std::string error;
  if (printed_window_) {
    if (printed_frame_.valid()) {
      if (printed_frame_.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready) {
        return false;
      }
      auto frame = printed_frame_.get();
      if (printed_generation_ == capture_generation_) {
        pixels = std::move(frame.pixels);
        width = frame.width;
        height = frame.height;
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
    fingerprint = FrameFingerprint(pixels,width,height,width*4);
    const auto old = live_frames_.find(LiveMonitorKey(live_monitor_rect_));
    if (old!=live_frames_.end() && old->second.fingerprint==fingerprint) return false;
    // 兼容抓帧仅上传一次，所有卡片随后共享同一张 GPU 源纹理。
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width=width;
    desc.Height=height;
    desc.MipLevels=desc.ArraySize=desc.SampleDesc.Count=1;
    desc.Format=DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA initial{pixels.data(),width*4,0};
    if (FAILED(device_->d3d_device()->CreateTexture2D(&desc,&initial,&texture))) return false;
  } else {
    bool updated = false;
    const bool ok = live_capturer_->Poll(device_->immediate_context(), &texture, &width, &height,
                                          &updated, &error);
    if (!ok || (!updated && !live_capturer_->frame_count() && now>=first_frame_deadline_)) {
      RECT bounds{};
      if (fallback_window_ && GetWindowRect(fallback_window_,&bounds) &&
          EqualRect(&bounds,&live_monitor_rect_) && IsWindowVisible(fallback_window_)) {
        live_capturer_.reset();
        live_window_ = printed_window_ = fallback_window_;
        LogInfo("wallpaper.live.fallback",{{"backend","PrintWindow"}});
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
  }
  const auto key = LiveMonitorKey(live_monitor_rect_);
  auto image = std::make_shared<WallpaperImage>();
  image->path = L"live";
  image->bgra = std::move(pixels);
  image->stamp = ++live_stamp_;
  image->width = width;
  image->height = height;
  LiveFrame frame;
  frame.image = std::move(image);
  frame.texture = std::move(texture);
  frame.fingerprint = fingerprint;
  for (const auto& monitor : monitors_) {
    if (EqualRect(&monitor.rect, &live_monitor_rect_)) {
      if (!PrepareLiveBlur(monitor, &frame)) return false;
      break;
    }
  }
  live_frames_[key] = std::move(frame);
  ++live_frame_count_;
  live_active_ = true;
  live_status_ = printed_window_ ? "live-print" : "live-gpu";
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
  // 编辑器/设置页的离屏预览：使用确定性白底黑字样本，不读壁纸。
  if (preview) {
    const int width = window_px.right - window_px.left;
    const int height = window_px.bottom - window_px.top;
    if (!RenderGlassPreview(width, height, radius_dip, params, preview, error)) {
      preview->bgra.clear();
    }
    return nullptr;
  }
  glass_supported_ = false;
  glass_csharp_used_ = false;
  glass_native_used_ = false;
  glass_backend_ = "wallpaper";
  if (!device_ || !initialized_ || (!source_applied_ && live_frames_.empty())) {
    if (error) *error = "wallpaper glass inputs unavailable";
    return nullptr;
  }
  // 唯一组件玻璃路径：当前调试版 GlassClone 材质（裁块 → 高斯 → GlassClone）。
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
    if (liquid_glass_.BakeToBitmap(monitor.rect, window_px, dpi, card_width_dip,
                                   card_height_dip, radius_dip, source,
                                   ToLiquidPreset(params), &bitmap, &scale, error)) {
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
