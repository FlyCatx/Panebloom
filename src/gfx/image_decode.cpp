/*
 * 功能：WIC 图片解码与图片适配矩形的共享实现。
 * 结构：ScenePainter 与编辑器 Canvas 都调用这里，避免两套不一致的节点渲染规则；
 * 后台壁纸来源用 DecodeImageToBgra 在非 UI 线程取得有界 CPU 像素。
 * 主要函数：DecodeImageToBitmap、DecodeImageToBgra、FitImageRect。
 * 线程：Bitmap 版本必须在拥有 target 的线程调用；CPU 版本可由工作线程调用。
 */
#include "gfx/image_decode.h"

#include <d2d1helper.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>

#include "common/strings.h"

namespace dw::gfx {
namespace {

using Microsoft::WRL::ComPtr;

constexpr UINT kMaxImageDimension = 8192;
constexpr uint64_t kMaxImagePixels = 64ull * 1024ull * 1024ull;

}  // namespace

bool DecodeImageToBitmap(IWICImagingFactory* wic, ID2D1RenderTarget* target,
                         const std::filesystem::path& path,
                         ID2D1Bitmap** bitmap, std::string* error) {
  if (!bitmap) {
    if (error) *error = "no bitmap output";
    return false;
  }
  *bitmap = nullptr;
  if (!wic || !target) {
    if (error) *error = "image decoder is unavailable";
    return false;
  }
  ComPtr<IWICBitmapDecoder> decoder;
  HRESULT hr = wic->CreateDecoderFromFilename(
      path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnLoad, &decoder);
  if (FAILED(hr)) {
    if (error) *error = "WIC decoder failed: " + HresultText(static_cast<long>(hr));
    return false;
  }
  ComPtr<IWICBitmapFrameDecode> frame;
  hr = decoder->GetFrame(0, &frame);
  if (FAILED(hr)) {
    if (error) *error = "WIC frame decode failed: " + HresultText(static_cast<long>(hr));
    return false;
  }
  UINT width = 0;
  UINT height = 0;
  hr = frame->GetSize(&width, &height);
  if (FAILED(hr) || width == 0 || height == 0 || width > kMaxImageDimension ||
      height > kMaxImageDimension ||
      static_cast<uint64_t>(width) * height > kMaxImagePixels) {
    if (error) *error = "image dimensions are outside the 8192x8192 / 64 MP limit";
    return false;
  }
  ComPtr<ID2D1Bitmap> created;
  const D2D1_BITMAP_PROPERTIES properties = D2D1::BitmapProperties(
      D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
  hr = target->CreateBitmapFromWicBitmap(frame.Get(), &properties, &created);
  if (FAILED(hr)) {
    if (error) *error = "D2D image bitmap creation failed: " + HresultText(static_cast<long>(hr));
    return false;
  }
  *bitmap = created.Detach();
  return true;
}

bool DecodeImageToBgra(IWICImagingFactory* wic, const std::filesystem::path& path,
                       UINT max_dimension, uint64_t max_pixels, DecodedPixels* pixels,
                       std::string* error) {
  if (!pixels) {
    if (error) *error = "no pixel output";
    return false;
  }
  *pixels = DecodedPixels{};
  if (!wic) {
    if (error) *error = "WIC factory is unavailable";
    return false;
  }
  ComPtr<IWICBitmapDecoder> decoder;
  HRESULT hr = wic->CreateDecoderFromFilename(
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
  hr = wic->CreateFormatConverter(&converter);
  if (FAILED(hr)) {
    if (error) *error = "WIC converter failed: " + HresultText(static_cast<long>(hr));
    return false;
  }
  hr = converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA,
                             WICBitmapDitherTypeNone, nullptr, 0.0,
                             WICBitmapPaletteTypeCustom);
  if (FAILED(hr)) {
    if (error) *error = "WIC format conversion failed: " + HresultText(static_cast<long>(hr));
    return false;
  }
  UINT width = 0;
  UINT height = 0;
  hr = converter->GetSize(&width, &height);
  if (FAILED(hr) || width == 0 || height == 0) {
    if (error) *error = "image dimensions are invalid";
    return false;
  }
  if (width > max_dimension || height > max_dimension ||
      static_cast<uint64_t>(width) * height > max_pixels) {
    if (error) *error = "image exceeds the decode budget";
    return false;
  }
  DecodedPixels decoded;
  decoded.width = width;
  decoded.height = height;
  decoded.pitch = width * 4;
  decoded.bgra.resize(static_cast<size_t>(decoded.pitch) * height);
  hr = converter->CopyPixels(nullptr, decoded.pitch,
                             static_cast<UINT>(decoded.bgra.size()), decoded.bgra.data());
  if (FAILED(hr)) {
    if (error) *error = "WIC pixel copy failed: " + HresultText(static_cast<long>(hr));
    return false;
  }
  *pixels = std::move(decoded);
  return true;
}

bool DecodeImageToBgraScaled(IWICImagingFactory* wic, const std::filesystem::path& path,
                             UINT max_dimension, uint64_t max_pixels,
                             DecodedPixels* pixels, std::string* error) {
  if (!pixels) {
    if (error) *error = "no pixel output";
    return false;
  }
  *pixels = DecodedPixels{};
  if (!wic) {
    if (error) *error = "WIC factory is unavailable";
    return false;
  }
  ComPtr<IWICBitmapDecoder> decoder;
  HRESULT hr = wic->CreateDecoderFromFilename(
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
  hr = wic->CreateFormatConverter(&converter);
  if (FAILED(hr) ||
      FAILED(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA,
                                   WICBitmapDitherTypeNone, nullptr, 0.0,
                                   WICBitmapPaletteTypeCustom))) {
    if (error) *error = "WIC format conversion failed";
    return false;
  }
  UINT width = 0;
  UINT height = 0;
  hr = converter->GetSize(&width, &height);
  if (FAILED(hr) || width == 0 || height == 0) {
    if (error) *error = "image dimensions are invalid";
    return false;
  }
  ComPtr<IWICBitmapSource> source = converter;
  const uint64_t area = static_cast<uint64_t>(width) * height;
  const UINT max_side = max_dimension == 0 ? 2048 : max_dimension;
  const uint64_t max_area = max_pixels == 0 ? 4ull * 1024ull * 1024ull : max_pixels;
  if (width > max_side || height > max_side || area > max_area) {
    const double side_scale = std::min(
        static_cast<double>(max_side) / width, static_cast<double>(max_side) / height);
    const double area_scale = std::sqrt(static_cast<double>(max_area) / area);
    const double scale = std::min(1.0, std::min(side_scale, area_scale));
    const UINT scaled_w = static_cast<UINT>(std::max<uint64_t>(1, static_cast<uint64_t>(width * scale)));
    const UINT scaled_h = static_cast<UINT>(std::max<uint64_t>(1, static_cast<uint64_t>(height * scale)));
    ComPtr<IWICBitmapScaler> scaler;
    hr = wic->CreateBitmapScaler(&scaler);
    if (FAILED(hr) || FAILED(scaler->Initialize(converter.Get(), scaled_w, scaled_h,
                                                WICBitmapInterpolationModeFant))) {
      if (error) *error = "WIC scaler initialization failed";
      return false;
    }
    source = scaler;
    width = scaled_w;
    height = scaled_h;
  }
  DecodedPixels decoded;
  decoded.width = width;
  decoded.height = height;
  decoded.pitch = width * 4;
  decoded.bgra.resize(static_cast<size_t>(decoded.pitch) * height);
  hr = source->CopyPixels(nullptr, decoded.pitch, static_cast<UINT>(decoded.bgra.size()),
                          decoded.bgra.data());
  if (FAILED(hr)) {
    if (error) *error = "WIC pixel copy failed: " + HresultText(static_cast<long>(hr));
    return false;
  }
  *pixels = std::move(decoded);
  return true;
}

D2D1_RECT_F FitImageRect(double x, double y, double width, double height,
                         const std::string& fit, UINT bitmap_width, UINT bitmap_height) {
  const D2D1_RECT_F box = D2D1::RectF(static_cast<float>(x), static_cast<float>(y),
                                      static_cast<float>(x + width),
                                      static_cast<float>(y + height));
  if (width <= 0 || height <= 0 || bitmap_width == 0 || bitmap_height == 0 ||
      fit == "stretch") {
    return box;
  }
  const double bitmap_w = static_cast<double>(bitmap_width);
  const double bitmap_h = static_cast<double>(bitmap_height);
  double draw_width = width;
  double draw_height = height;
  if (fit == "contain") {
    const double scale = std::min(width / bitmap_w, height / bitmap_h);
    draw_width = bitmap_w * scale;
    draw_height = bitmap_h * scale;
  } else {  // none：自然尺寸，由组件边界裁切。
    draw_width = bitmap_w;
    draw_height = bitmap_h;
  }
  const double left = x + (width - draw_width) / 2.0;
  const double top = y + (height - draw_height) / 2.0;
  return D2D1::RectF(static_cast<float>(left), static_cast<float>(top),
                     static_cast<float>(left + draw_width),
                     static_cast<float>(top + draw_height));
}

}  // namespace dw::gfx
