/*
 * 功能：Windows 桌面壁纸背景的查询、WIC 解码、按显示方式合成和 D2D 高斯模糊。
 * 结构：MonitorDesc 保存来源签名；MonitorTexture 缓存监视器像素尺寸的模糊位图。
 * 主要函数：RefreshIfDue、QueryMonitors、BuildTexture、Draw。
 * 生命周期：位图属于 RenderDevice 代次；设备重建后清空并按需重建。
 * 线程：只在 UI 线程调用；不逐帧读取文件、不采集其他应用窗口。
 */
#include "gfx/wallpaper.h"

#include <d2d1_1helper.h>
#include <d2d1effects.h>
#include <shellscalingapi.h>
#include <shobjidl_core.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <functional>
#include <iterator>

#include "common/log.h"
#include "common/path.h"
#include "common/strings.h"
#include "gfx/render_device.h"

namespace dw::gfx {
namespace {

using Microsoft::WRL::ComPtr;

D2D1_COLOR_F FromColorRef(COLORREF color) {
  D2D1_COLOR_F result{};
  result.r = GetRValue(color) / 255.0f;
  result.g = GetGValue(color) / 255.0f;
  result.b = GetBValue(color) / 255.0f;
  result.a = 1.0f;
  return result;
}

bool DecodeWallpaper(RenderDevice& device, ID2D1RenderTarget* target,
                     const std::wstring& path, ComPtr<ID2D1Bitmap>* bitmap, SIZE* pixels,
                     std::string* error) {
  if (!device.wic_factory()) {
    if (error) *error = "WIC factory is unavailable";
    return false;
  }
  ComPtr<IWICBitmapDecoder> decoder;
  HRESULT hr = device.wic_factory()->CreateDecoderFromFilename(
      path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder);
  if (FAILED(hr)) {
    if (error) *error = "WIC decoder failed: " + HresultText(static_cast<long>(hr));
    return false;
  }
  ComPtr<IWICBitmapFrameDecode> frame;
  hr = decoder->GetFrame(0, &frame);
  if (FAILED(hr)) {
    if (error) *error = "WIC frame failed: " + HresultText(static_cast<long>(hr));
    return false;
  }
  ComPtr<IWICFormatConverter> converter;
  hr = device.wic_factory()->CreateFormatConverter(&converter);
  if (FAILED(hr)) {
    if (error) *error = "WIC converter failed: " + HresultText(static_cast<long>(hr));
    return false;
  }
  hr = converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA,
                             WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom);
  if (FAILED(hr)) {
    if (error) *error = "WIC format conversion failed: " + HresultText(static_cast<long>(hr));
    return false;
  }
  UINT width = 0;
  UINT height = 0;
  converter->GetSize(&width, &height);
  if (width == 0 || height == 0 || width > 32768 || height > 32768) {
    if (error) *error = "wallpaper dimensions are invalid";
    return false;
  }
  if (pixels) {
    pixels->cx = static_cast<LONG>(width);
    pixels->cy = static_cast<LONG>(height);
  }
  const D2D1_BITMAP_PROPERTIES properties = D2D1::BitmapProperties(
      D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.0f,
      96.0f);
  hr = target->CreateBitmapFromWicBitmap(converter.Get(), properties, bitmap->GetAddressOf());
  if (FAILED(hr)) {
    if (error) *error = "D2D wallpaper bitmap failed: " + HresultText(static_cast<long>(hr));
    return false;
  }
  return true;
}

D2D1_RECT_F PixelRectToDip(const RECT& rect, UINT dpi) {
  const float scale = 96.0f / static_cast<float>(std::max<UINT>(48, dpi));
  return D2D1::RectF(rect.left * scale, rect.top * scale, rect.right * scale,
                     rect.bottom * scale);
}

}  // namespace

WallpaperBackdrop::~WallpaperBackdrop() { Shutdown(); }

void WallpaperBackdrop::Initialize(RenderDevice* device) {
  device_ = device;
  if (!device_) {
    status_ = "disabled";
    return;
  }
  assets_root_ = device_->cache_root();
  device_generation_ = device_->generation();
  initialized_ = true;
  needs_refresh_ = true;
  last_refresh_ms_ = 0;
  status_ = "pending";
}

void WallpaperBackdrop::Shutdown() {
  textures_.clear();
  monitors_.clear();
  initialized_ = false;
  needs_refresh_ = true;
  status_ = "disabled";
}

void WallpaperBackdrop::OnDeviceChanged() {
  textures_.clear();
  monitors_.clear();
  if (device_) {
    device_generation_ = device_->generation();
    assets_root_ = device_->cache_root();
  }
  needs_refresh_ = true;
  status_ = "pending";
}

std::wstring WallpaperBackdrop::MonitorKey(const MonitorDesc& monitor) const {
  std::wstring key = monitor.wallpaper + L"|" + std::to_wstring(monitor.position) + L"|" +
                     std::to_wstring(monitor.background) + L"|" +
                     std::to_wstring(monitor.rect.left) + L"," +
                     std::to_wstring(monitor.rect.top) + L"," +
                     std::to_wstring(monitor.rect.right) + L"," +
                     std::to_wstring(monitor.rect.bottom) + L"|" +
                     std::to_wstring(monitor.dpi);
  if (!monitor.wallpaper.empty()) {
    const std::filesystem::path path(monitor.wallpaper);
    key += L"|" + std::to_wstring(path::FileModifiedTime(path)) + L"|" +
           std::to_wstring(path::FileSize(path));
  }
  return key;
}

bool WallpaperBackdrop::QueryMonitors(std::vector<MonitorDesc>* monitors,
                                      std::string* error) {
  if (!monitors) return false;
  monitors->clear();
  ComPtr<IDesktopWallpaper> desktop;
  HRESULT hr = CoCreateInstance(CLSID_DesktopWallpaper, nullptr, CLSCTX_ALL,
                                IID_PPV_ARGS(&desktop));
  if (FAILED(hr) || !desktop) {
    // 公开 API 不可用时只回退到主屏壁纸路径；不访问私有 DWM 或实时桌面。
    wchar_t path[MAX_PATH * 4] = {};
    if (SystemParametersInfoW(SPI_GETDESKWALLPAPER, static_cast<UINT>(std::size(path)), path,
                              0)) {
      MonitorDesc monitor;
      RECT work{};
      SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
      monitor.rect = RECT{0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
      monitor.dpi = GetDpiForSystem();
      monitor.wallpaper = path;
      monitor.position = 4;  // FILL
      monitor.background = RGB(0, 0, 0);
      monitor.key = MonitorKey(monitor);
      monitors->push_back(std::move(monitor));
      return true;
    }
    if (error) *error = "IDesktopWallpaper is unavailable";
    return false;
  }
  DESKTOP_WALLPAPER_POSITION desktop_position = DWPOS_FILL;
  desktop->GetPosition(&desktop_position);
  const int position = static_cast<int>(desktop_position);
  COLORREF background = RGB(0, 0, 0);
  desktop->GetBackgroundColor(&background);
  UINT count = 0;
  if (FAILED(desktop->GetMonitorDevicePathCount(&count)) || count == 0 || count > 32) {
    if (error) *error = "no desktop monitors";
    return false;
  }
  for (UINT i = 0; i < count; ++i) {
    LPWSTR device_id = nullptr;
    if (FAILED(desktop->GetMonitorDevicePathAt(i, &device_id)) || !device_id) continue;
    RECT rect{};
    const HRESULT rect_result = desktop->GetMonitorRECT(device_id, &rect);
    if (FAILED(rect_result) || rect.right <= rect.left || rect.bottom <= rect.top) {
      CoTaskMemFree(device_id);
      continue;
    }
    LPWSTR wallpaper = nullptr;
    desktop->GetWallpaper(device_id, &wallpaper);
    MonitorDesc monitor;
    monitor.rect = rect;
    monitor.device_path = device_id;
    if (wallpaper) {
      monitor.wallpaper = wallpaper;
      CoTaskMemFree(wallpaper);
    }
    monitor.position = position;
    monitor.background = background;
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    HMONITOR handle = MonitorFromRect(&rect, MONITOR_DEFAULTTONEAREST);
    UINT dpi_x = 96;
    UINT dpi_y = 96;
    if (handle && SUCCEEDED(GetDpiForMonitor(handle, MDT_EFFECTIVE_DPI, &dpi_x, &dpi_y))) {
      monitor.dpi = dpi_x;
    } else {
      monitor.dpi = GetDpiForSystem();
    }
    monitor.key = MonitorKey(monitor);
    monitors->push_back(std::move(monitor));
    CoTaskMemFree(device_id);
  }
  return !monitors->empty();
}

bool WallpaperBackdrop::RefreshIfDue() {
  if (!initialized_ || !device_) return false;
  const uint64_t now = static_cast<uint64_t>(NowUnixMs());
  if (!needs_refresh_ && now - last_refresh_ms_ < 5000) return false;
  needs_refresh_ = false;
  last_refresh_ms_ = now;
  bool changed = false;
  if (device_->generation() != device_generation_) {
    textures_.clear();
    monitors_.clear();
    device_generation_ = device_->generation();
    changed = true;
  }
  std::vector<MonitorDesc> monitors;
  std::string error;
  if (!QueryMonitors(&monitors, &error)) {
    if (!monitors_.empty()) changed = true;
    monitors_.clear();
    textures_.clear();
    status_ = "no_wallpaper";
    last_error_ = error;
    return changed;
  }
  bool has_wallpaper = false;
  for (const auto& monitor : monitors) {
    if (!monitor.wallpaper.empty()) has_wallpaper = true;
  }
  bool monitors_changed = monitors.size() != monitors_.size();
  if (!monitors_changed) {
    for (size_t i = 0; i < monitors.size(); ++i) {
      if (monitors[i].key != monitors_[i].key) {
        monitors_changed = true;
        break;
      }
    }
  }
  if (monitors_changed) {
    textures_.clear();
    monitors_ = std::move(monitors);
    changed = true;
    size_t with_wallpaper = 0;
    for (const auto& monitor : monitors_) {
      if (!monitor.wallpaper.empty()) ++with_wallpaper;
    }
    LogInfo("wallpaper.query",
            {{"monitors", std::to_string(monitors_.size())},
             {"with_wallpaper", std::to_string(with_wallpaper)},
             {"position", std::to_string(monitors_.empty() ? -1 : monitors_.front().position)},
             {"wallpaper", monitors_.empty() ? std::string()
                                              : Utf16ToUtf8(monitors_.front().wallpaper)}});
  }
  if (!has_wallpaper) {
    status_ = "no_wallpaper";
  } else if (status_ != "active") {
    status_ = "pending";
  }
  return changed;
}

bool WallpaperBackdrop::EnsureTexture(const MonitorDesc& monitor, MonitorTexture* texture) {
  if (!texture) return false;
  if (!texture->image.empty() && texture->key == monitor.key) return true;
  const MonitorDesc* span_source = nullptr;
  if (monitor.position == 5) {  // SPAN
    for (const auto& candidate : monitors_) {
      if (!candidate.wallpaper.empty()) {
        span_source = &candidate;
        break;
      }
    }
  }
  std::string error;
  if (!BuildTexture(monitor, span_source, texture, &error)) {
    status_ = "decode_failed";
    last_error_ = error;
    LogWarn("wallpaper.build_failed", {{"error", error}});
    return false;
  }
  texture->rect = monitor.rect;
  texture->key = monitor.key;
  status_ = "active";
  return true;
}

bool WallpaperBackdrop::EncodePng(const std::vector<uint8_t>& pixels, UINT width, UINT height,
                                  UINT pitch, const std::filesystem::path& path,
                                  std::string* error) {
  if (!device_ || !device_->wic_factory()) {
    if (error) *error = "WIC factory is unavailable";
    return false;
  }
  std::string directory_error;
  if (!path::EnsureDirectory(path.parent_path(), &directory_error)) {
    if (error) *error = directory_error;
    return false;
  }
  ComPtr<IWICImagingFactory> wic = device_->wic_factory();
  ComPtr<IWICBitmap> bitmap;
  HRESULT hr = wic->CreateBitmapFromMemory(width, height, GUID_WICPixelFormat32bppPBGRA, pitch,
                                           static_cast<UINT>(pixels.size()),
                                           const_cast<BYTE*>(pixels.data()), &bitmap);
  if (FAILED(hr)) {
    if (error) *error = "WIC memory bitmap failed: " + HresultText(static_cast<long>(hr));
    return false;
  }
  ComPtr<IWICStream> stream;
  hr = wic->CreateStream(&stream);
  if (FAILED(hr)) {
    if (error) *error = "WIC stream failed";
    return false;
  }
  hr = stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE);
  if (FAILED(hr)) {
    if (error) *error = "cannot open wallpaper cache";
    return false;
  }
  ComPtr<IWICBitmapEncoder> encoder;
  hr = wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder);
  if (FAILED(hr)) {
    if (error) *error = "PNG encoder failed";
    return false;
  }
  hr = encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache);
  if (FAILED(hr)) {
    if (error) *error = "PNG encoder init failed";
    return false;
  }
  ComPtr<IWICBitmapFrameEncode> frame;
  hr = encoder->CreateNewFrame(&frame, nullptr);
  if (FAILED(hr) || !frame) {
    if (error) *error = "PNG frame failed";
    return false;
  }
  hr = frame->Initialize(nullptr);
  if (FAILED(hr) || FAILED(frame->SetSize(width, height)) ||
      FAILED(frame->WriteSource(bitmap.Get(), nullptr)) || FAILED(frame->Commit()) ||
      FAILED(encoder->Commit())) {
    if (error) *error = "PNG write failed";
    return false;
  }
  return true;
}

bool WallpaperBackdrop::BuildTexture(const MonitorDesc& monitor,
                                     const MonitorDesc* span_source,
                                     MonitorTexture* texture, std::string* error) {
  if (!device_ || !texture) return false;
  const std::wstring wallpaper =
      (monitor.position == 5 && span_source && !span_source->wallpaper.empty())
          ? span_source->wallpaper
          : monitor.wallpaper;
  if (wallpaper.empty()) {
    if (error) *error = "monitor has no wallpaper";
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
  ComPtr<ID2D1Bitmap> wallpaper_bitmap;
  SIZE image_px{};
  if (!DecodeWallpaper(*device_, compose.Get(), wallpaper, &wallpaper_bitmap, &image_px,
                       error)) {
    return false;
  }
  compose->BeginDraw();
  compose->Clear(FromColorRef(monitor.background));
  compose->SetTransform(D2D1::Matrix3x2F::Identity());
  const D2D1_RECT_F monitor_dip = D2D1::RectF(0, 0, dip_width, dip_height);
  const float image_w = static_cast<float>(image_px.cx);
  const float image_h = static_cast<float>(image_px.cy);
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
  blur->SetValue(D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION, 18.0f);
  blur->SetValue(D2D1_GAUSSIANBLUR_PROP_BORDER_MODE, D2D1_BORDER_MODE_HARD);
  const D2D1_BITMAP_PROPERTIES1 target_properties = D2D1::BitmapProperties1(
      D2D1_BITMAP_OPTIONS_TARGET, format, static_cast<float>(dpi),
      static_cast<float>(dpi));
  ComPtr<ID2D1Bitmap1> target;
  hr = build->CreateBitmap(
      D2D1::SizeU(static_cast<UINT32>(width_px), static_cast<UINT32>(height_px)), nullptr, 0,
      target_properties, &target);
  if (FAILED(hr)) {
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
  // 回读模糊位图并缓存为 PNG；场景绘制只解码这个缓存图像。
  const D2D1_BITMAP_PROPERTIES1 cpu_properties = D2D1::BitmapProperties1(
      D2D1_BITMAP_OPTIONS_CPU_READ | D2D1_BITMAP_OPTIONS_CANNOT_DRAW, format,
      static_cast<float>(dpi), static_cast<float>(dpi));
  ComPtr<ID2D1Bitmap1> cpu;
  hr = build->CreateBitmap(
      D2D1::SizeU(static_cast<UINT32>(width_px), static_cast<UINT32>(height_px)), nullptr, 0,
      cpu_properties, &cpu);
  if (FAILED(hr) || !cpu) {
    if (error) *error = "readback bitmap failed: " + HresultText(static_cast<long>(hr));
    return false;
  }
  hr = cpu->CopyFromBitmap(nullptr, target.Get(), nullptr);
  if (FAILED(hr)) {
    if (error) *error = "readback copy failed: " + HresultText(static_cast<long>(hr));
    return false;
  }
  D2D1_MAPPED_RECT mapped{};
  hr = cpu->Map(D2D1_MAP_OPTIONS_READ, &mapped);
  if (FAILED(hr)) {
    if (error) *error = "readback map failed: " + HresultText(static_cast<long>(hr));
    return false;
  }
  const UINT pitch = mapped.pitch;
  std::vector<uint8_t> pixels(static_cast<size_t>(pitch) * height_px);
  std::memcpy(pixels.data(), mapped.bits, pixels.size());
  cpu->Unmap();
  const size_t hash = std::hash<std::wstring>{}(monitor.key);
  char name[64] = {};
  std::snprintf(name, sizeof(name), "%016llx.png",
                static_cast<unsigned long long>(hash));
  const std::string relative = std::string("wallpaper/") + name;
  const std::filesystem::path path = assets_root_ / L"wallpaper" / name;
  if (!EncodePng(pixels, static_cast<UINT>(width_px), static_cast<UINT>(height_px), pitch,
                 path, error)) {
    return false;
  }
  // 缓存上限：只保留最近八张监视器背景，避免壁纸切换持续占用磁盘。
  {
    std::error_code ec;
    std::vector<std::filesystem::path> cached;
    for (const auto& entry : std::filesystem::directory_iterator(path.parent_path(), ec)) {
      if (entry.is_regular_file(ec) && entry.path().extension() == L".png") {
        cached.push_back(entry.path());
      }
    }
    std::sort(cached.begin(), cached.end(), [](const auto& a, const auto& b) {
      std::error_code left_error;
      std::error_code right_error;
      return std::filesystem::last_write_time(a, left_error) <
             std::filesystem::last_write_time(b, right_error);
    });
    while (cached.size() > 8) {
      if (cached.front() != path) std::filesystem::remove(cached.front(), ec);
      cached.erase(cached.begin());
    }
  }
  texture->image = relative;
  texture->key = monitor.key;
  LogInfo("wallpaper.texture",
          {{"width", std::to_string(width_px)},
           {"height", std::to_string(height_px)},
           {"dpi", std::to_string(dpi)},
           {"position", std::to_string(monitor.position)},
           {"path", relative}});
  return true;
}

bool WallpaperBackdrop::GetSlices(const RECT& window_px, float dpi,
                                  std::vector<Slice>* slices) {
  if (!slices) return false;
  slices->clear();
  if (!initialized_ || !device_) return false;
  RefreshIfDue();
  if (monitors_.empty()) {
    if (status_ != "no_wallpaper" && status_ != "decode_failed") status_ = "no_wallpaper";
    return false;
  }
  const float scale = 96.0f / std::max(1.0f, dpi);
  for (const auto& monitor : monitors_) {
    RECT intersection{};
    if (!IntersectRect(&intersection, &window_px, &monitor.rect)) continue;
    MonitorTexture* texture = nullptr;
    for (auto& candidate : textures_) {
      if (candidate.rect.left == monitor.rect.left &&
          candidate.rect.top == monitor.rect.top &&
          candidate.rect.right == monitor.rect.right &&
          candidate.rect.bottom == monitor.rect.bottom) {
        texture = &candidate;
        break;
      }
    }
    if (!texture) {
      textures_.emplace_back();
      texture = &textures_.back();
      texture->rect = monitor.rect;
    }
    if (!EnsureTexture(monitor, texture)) continue;
    Slice slice;
    slice.image = texture->image;
    slice.x = (monitor.rect.left - window_px.left) * scale;
    slice.y = (monitor.rect.top - window_px.top) * scale;
    slice.width = (monitor.rect.right - monitor.rect.left) * scale;
    slice.height = (monitor.rect.bottom - monitor.rect.top) * scale;
    slices->push_back(std::move(slice));
  }
  return !slices->empty();
}

}  // namespace dw::gfx
