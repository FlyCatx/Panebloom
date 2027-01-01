// UI 线程裁取静态或动态壁纸，在同一设备上先模糊再折射。按位置与材质缓存输出。
// 动态帧复用裁块纹理及相同窗口的输出。设备重建时统一失效。
#include "i18n/localization.h"
#include "gfx/liquid_glass.h"

#include <d2d1_1helper.h>
#include <d2d1effects.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>

#include "common/strings.h"
#include "gfx/liquid_glass_effect.h"
#include "gfx/render_device.h"

namespace dw::gfx {
namespace {

constexpr size_t kMaxCacheEntries = 16;
constexpr int kMaxCardPixels = 4096;
constexpr float kDefaultDpi = 96.0f;
int Quantize(float value) {
  return static_cast<int>(std::lround(static_cast<double>(value) * 100.0));
}

// 功能：双线性采样 BGRA 来源；越界按边缘钳制。
void SampleBilinear(const LiquidGlassSource& source, float x, float y, float* b, float* g,
                    float* r) {
  const float max_x = static_cast<float>(source.width) - 1.0f;
  const float max_y = static_cast<float>(source.height) - 1.0f;
  x = std::clamp(x, 0.0f, max_x);
  y = std::clamp(y, 0.0f, max_y);
  const int x0 = static_cast<int>(x);
  const int y0 = static_cast<int>(y);
  const int x1 = std::min(x0 + 1, static_cast<int>(source.width) - 1);
  const int y1 = std::min(y0 + 1, static_cast<int>(source.height) - 1);
  const float fx = x - static_cast<float>(x0);
  const float fy = y - static_cast<float>(y0);
  const uint8_t* row0 = source.bgra + static_cast<size_t>(y0) * source.pitch;
  const uint8_t* row1 = source.bgra + static_cast<size_t>(y1) * source.pitch;
  const uint8_t* p00 = row0 + static_cast<size_t>(x0) * 4;
  const uint8_t* p10 = row0 + static_cast<size_t>(x1) * 4;
  const uint8_t* p01 = row1 + static_cast<size_t>(x0) * 4;
  const uint8_t* p11 = row1 + static_cast<size_t>(x1) * 4;
  const float w00 = (1.0f - fx) * (1.0f - fy);
  const float w10 = fx * (1.0f - fy);
  const float w01 = (1.0f - fx) * fy;
  const float w11 = fx * fy;
  *b = p00[0] * w00 + p10[0] * w10 + p01[0] * w01 + p11[0] * w11;
  *g = p00[1] * w00 + p10[1] * w10 + p01[1] * w01 + p11[1] * w11;
  *r = p00[2] * w00 + p10[2] * w10 + p01[2] * w01 + p11[2] * w11;
}

// 功能：把监视器坐标换算到来源像素坐标；tile 时按显示矩形取模。
float SourceAxis(float monitor_px, float draw_origin, float draw_size, float source_size,
                 bool tile) {
  if (draw_size <= 0.0f) return 0.0f;
  float local = monitor_px;
  if (tile) {
    local = std::fmod(local - draw_origin, draw_size);
    if (local < 0.0f) local += draw_size;
    local += draw_origin;
  }
  return (local - draw_origin) * (source_size / draw_size);
}

}  // namespace

LiquidGlassMaterial::LiquidGlassMaterial() = default;

LiquidGlassMaterial::~LiquidGlassMaterial() { Shutdown(); }

bool LiquidGlassMaterial::Initialize(RenderDevice* device, std::string* error) {
  Shutdown();
  device_ = device;
  if (!device_) {
    last_error_ = i18n::T(i18n::S::kGlassNoDevice);
    if (error) *error = last_error_;
    return false;
  }
  const HRESULT hr = RegisterPaneGlassEffect(device_->d2d_factory());
  if (FAILED(hr)) {
    last_error_ = i18n::T(i18n::S::kGlassRegister) + HresultText(static_cast<long>(hr));
    if (error) *error = last_error_;
    return false;
  }
  generation_ = device_->generation();
  available_ = true;
  last_error_.clear();
  return true;
}

void LiquidGlassMaterial::Shutdown() {
  ReleaseDeviceResources();
  device_ = nullptr;
  available_ = false;
}

void LiquidGlassMaterial::OnDeviceChanged() {
  ReleaseDeviceResources();
  if (!device_) {
    available_ = false;
    return;
  }
  available_ = SUCCEEDED(RegisterPaneGlassEffect(device_->d2d_factory()));
  if (available_) generation_ = device_->generation();
}

void LiquidGlassMaterial::ReleaseDeviceResources() {
  cache_.clear();
  cache_bytes_ = 0;
  live_crop_.Reset();
  glass_.Reset();
  blur_.Reset();
  context_.Reset();
  crop_.clear();
  generation_ = 0;
}

bool LiquidGlassMaterial::EnsureContext(std::string* error) {
  if (!device_) {
    if (error) *error = i18n::T(i18n::S::kGlassUnbound);
    return false;
  }
  if (context_) return true;
  const HRESULT hr = device_->d2d_device()->CreateDeviceContext(
      D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &context_);
  if (FAILED(hr) || !context_) {
    if (error) {
      *error = "CreateDeviceContext(glass) failed: " + HresultText(static_cast<long>(hr));
    }
    return false;
  }
  // 统一用 96 DPI：位图 DIP 与设备像素 1:1，着色器的长度参数按像素传入。
  context_->SetDpi(kDefaultDpi, kDefaultDpi);
  return true;
}

bool LiquidGlassMaterial::BuildCrop(const LiquidGlassSource& source, int card_x, int card_y,
                                    int width_px, int height_px, std::string* error) {
  if (!source.bgra || source.width == 0 || source.height == 0 ||
      source.pitch < source.width * 4 ||
      source.bytes < static_cast<uint64_t>(source.pitch) * source.height ||
      source.draw_width <= 0.0f || source.draw_height <= 0.0f) {
    if (error) *error = i18n::T(i18n::S::kGlassSource);
    return false;
  }
  const int crop_width = width_px;
  const int crop_height = height_px;
  if (crop_width <= 0 || crop_height <= 0 || crop_width > kMaxCardPixels ||
      crop_height > kMaxCardPixels) {
    if (error) *error = i18n::T(i18n::S::kGlassCropSize);
    return false;
  }
  crop_.resize(static_cast<size_t>(crop_width) * crop_height * 4);
  const float source_width = static_cast<float>(source.width);
  const float source_height = static_cast<float>(source.height);
  for (int y = 0; y < crop_height; ++y) {
    const float monitor_y = static_cast<float>(card_y + y);
    const float sy = SourceAxis(monitor_y, source.draw_y, source.draw_height, source_height,
                                source.tile);
    uint8_t* row = crop_.data() + static_cast<size_t>(y) * crop_width * 4;
    for (int x = 0; x < crop_width; ++x) {
      const float monitor_x = static_cast<float>(card_x + x);
      const float sx = SourceAxis(monitor_x, source.draw_x, source.draw_width, source_width,
                                  source.tile);
      float b = 0.0f;
      float g = 0.0f;
      float r = 0.0f;
      SampleBilinear(source, sx, sy, &b, &g, &r);
      uint8_t* pixel = row + static_cast<size_t>(x) * 4;
      pixel[0] = static_cast<uint8_t>(std::clamp(std::lround(b), 0L, 255L));
      pixel[1] = static_cast<uint8_t>(std::clamp(std::lround(g), 0L, 255L));
      pixel[2] = static_cast<uint8_t>(std::clamp(std::lround(r), 0L, 255L));
      pixel[3] = 255;
    }
  }
  return true;
}

bool LiquidGlassMaterial::Bake(ID2D1Bitmap1* gpu_crop, const LiquidGlassPreset& preset, float scale, int width_px,
                               int height_px, float radius_dip, int pad,
                               Microsoft::WRL::ComPtr<ID2D1Bitmap1>* baked,
                               std::string* error) {
  if (!baked) return false;

  if (!EnsureContext(error)) return false;
  const int crop_width = width_px + pad * 2;
  const int crop_height = height_px + pad * 2;
  const D2D1_BITMAP_PROPERTIES1 input_properties = D2D1::BitmapProperties1(
      D2D1_BITMAP_OPTIONS_NONE,
      D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
      kDefaultDpi, kDefaultDpi);
  Microsoft::WRL::ComPtr<ID2D1Bitmap1> crop = gpu_crop;
  HRESULT hr = S_OK;
  if (!crop) hr = context_->CreateBitmap(
      D2D1::SizeU(static_cast<UINT32>(crop_width), static_cast<UINT32>(crop_height)),
      crop_.data(), static_cast<UINT32>(crop_width * 4), input_properties, &crop);
  if (FAILED(hr) || !crop) {
    if (error) {
      *error = i18n::T(i18n::S::kGlassUpload) + HresultText(static_cast<long>(hr));
    }
    return false;
  }
  if (!blur_) {
    hr = context_->CreateEffect(CLSID_D2D1GaussianBlur, &blur_);
    if (FAILED(hr) || !blur_) {
      if (error) {
        *error = i18n::T(i18n::S::kGlassBlurCreate) + HresultText(static_cast<long>(hr));
      }
      return false;
    }
  }
  if (!glass_ && !preset.plain) {
    hr = CreatePaneGlassEffect(context_.Get(), &glass_, error);
    if (FAILED(hr)) return false;
  }
  const bool use_blur = preset.blur > 0.05f;
  Microsoft::WRL::ComPtr<ID2D1Image> final_input;
  if (use_blur) {
    blur_->SetInput(0, crop.Get());
    blur_->SetValue(D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION, preset.blur * scale);
    blur_->SetValue(D2D1_GAUSSIANBLUR_PROP_BORDER_MODE, D2D1_BORDER_MODE_HARD);
    // 把 GaussianBlur 的 *输出图像* 接到 PaneGlass 的输入，
    // 而不是 SetInputEffect；后者在 SetSingleTransformNode 的图里不会触发模糊。
    blur_->GetOutput(&final_input);
  } else {
    final_input = crop;
  }
  Microsoft::WRL::ComPtr<ID2D1Image> output_image;
  if (preset.plain) {
    // “高斯模糊”模式：只保留裁块 + 高斯，不跑折射/菲涅尔/眩光。
    output_image = final_input;
  } else {
    glass_->SetInput(0, final_input.Get());
    const float radius = radius_dip * scale;
    const float short_px = float(std::min(width_px, height_px));
    const float band = GlassBandPx(short_px, radius, scale, preset.band_dip);
    // 原 1.7 预设映射为 1.45。滑块控制最大位移，零强度或折射率为一时原位采样。
    const float ior = 1.f + (preset.refraction_factor - 1.f) * (.45f / .7f);
    // 兼容原默认强度，调整折射范围只改变覆盖深度。限制短边偏移，防止对侧采样交叉。
    const float shift = std::min(short_px*.30f, 13.8f*scale *
        std::clamp((1.f - 1.f / ior) * preset.refraction / 2.f, 0.f, 3.8f));
    const float angle = preset.glare_angle * .01745329252f;
    const D2D1_VECTOR_4F shape{float(width_px), float(height_px), radius, float(pad)};
    const D2D1_VECTOR_4F optics{band, shift, .024f * preset.dispersion, scale};
    const D2D1_VECTOR_4F lighting{preset.fresnel, preset.glare, std::sin(angle), std::cos(angle)};
    const auto& e = preset.edge;
    const D2D1_VECTOR_4F edge{e.rim,e.inner,e.width_dip,e.side};
    const auto& c=preset.fill;
    const D2D1_VECTOR_4F fill{c.r,c.g,c.b,c.a};
    if (FAILED(glass_->SetValue(PROP_Fill, fill)) ||
        FAILED(glass_->SetValue(PROP_Edge, edge)) ||
        FAILED(glass_->SetValue(PROP_Shape, shape)) ||
        FAILED(glass_->SetValue(PROP_Optics, optics)) ||
        FAILED(glass_->SetValue(PROP_Lighting, lighting))) {
      if (error) *error = "Cannot set glass constants";
      return false;
    }
    glass_->GetOutput(&output_image);
  }

  const D2D1_BITMAP_PROPERTIES1 target_properties = D2D1::BitmapProperties1(
      D2D1_BITMAP_OPTIONS_TARGET,
      D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
      kDefaultDpi, kDefaultDpi);
  Microsoft::WRL::ComPtr<ID2D1Bitmap1> target = *baked;
  if (!target) hr = context_->CreateBitmap(
      D2D1::SizeU(static_cast<UINT32>(width_px), static_cast<UINT32>(height_px)), nullptr,
      0, target_properties, &target);
  if (FAILED(hr) || !target) {
    if (error) {
      *error = i18n::T(i18n::S::kGlassOutputCreate) + HresultText(static_cast<long>(hr));
    }
    return false;
  }
  Microsoft::WRL::ComPtr<ID2D1Image> previous;
  context_->GetTarget(&previous);
  context_->SetDpi(kDefaultDpi, kDefaultDpi);
  context_->SetTarget(target.Get());
  context_->BeginDraw();
  context_->SetTransform(D2D1::Matrix3x2F::Identity());
  context_->Clear(D2D1::ColorF(0, 0, 0, 0));
  if (output_image) {
    const D2D1_RECT_F region = D2D1::RectF(float(pad), float(pad), float(pad+width_px), float(pad+height_px));
    const auto origin = D2D1::Point2F(0, 0);
    context_->DrawImage(output_image.Get(), &origin, &region, D2D1_INTERPOLATION_MODE_LINEAR,
                        D2D1_COMPOSITE_MODE_SOURCE_COPY);
  }
  const HRESULT end = context_->EndDraw();
  context_->SetTarget(previous.Get());
  if (FAILED(end) || !output_image) {
    if (error) {
      *error = output_image ? i18n::T(i18n::S::kGlassCompose) +
                            HresultText(static_cast<long>(end))
                      : i18n::T(i18n::S::kGlassEmptyEffect);
    }
    return false;
  }
  *baked = target;
  return true;
}

std::wstring LiquidGlassMaterial::CacheKey(const LiquidGlassSource& source,
                                           const LiquidGlassPreset& preset, float scale,
                                           int width_px, int height_px, float radius_dip,
                                           int card_x, int card_y) {
  std::wstring key = L"gc|";
  const auto add = [&key](long long value) {
    key += std::to_wstring(value);
    key += L',';
  };
  add(source.texture ? 1 : 0);
  add(source.width);
  add(source.height);
  add(width_px);
  add(height_px);
  add(Quantize(radius_dip));
  add(Quantize(scale));
  add(card_x);
  add(card_y);
  add(Quantize(source.draw_x));
  add(Quantize(source.draw_y));
  add(Quantize(source.draw_width));
  add(Quantize(source.draw_height));
  add(source.tile ? 1 : 0);
  add(Quantize(preset.blur));
  add(Quantize(preset.band_dip));
  add(Quantize(preset.edge.rim));
  add(Quantize(preset.edge.inner));
  add(Quantize(preset.edge.width_dip));
  add(Quantize(preset.edge.side));
  add(Quantize(preset.fill.r));
  add(Quantize(preset.fill.g));
  add(Quantize(preset.fill.b));
  add(Quantize(preset.fill.a));
  add(Quantize(preset.refraction));
  add(Quantize(preset.refraction_factor));
  add(Quantize(preset.dispersion));
  add(Quantize(preset.fresnel));
  add(Quantize(preset.glare));
  add(Quantize(preset.glare_angle));
  add(preset.plain ? 1 : 0);
  return key;
}

bool LiquidGlassMaterial::EvictFor(uint64_t incoming_bytes) {
  while (!cache_.empty() &&
         (cache_.size() >= kMaxCacheEntries || cache_bytes_ + incoming_bytes > cache_budget_)) {
    auto oldest = std::min_element(cache_.begin(), cache_.end(), [](const auto& a, const auto& b) {
      return a.second.used < b.second.used;
    });
    cache_bytes_ -= std::min(cache_bytes_, oldest->second.bytes);
    cache_.erase(oldest);
  }
  return true;
}

void LiquidGlassMaterial::DrawCached(ID2D1RenderTarget* target, ID2D1Bitmap1* bitmap,
                                     float scale) {
  if (!target || !bitmap) return;
  const D2D1_SIZE_U size = bitmap->GetPixelSize();
  const auto destination = D2D1::RectF(0, 0, size.width / scale, size.height / scale);
  target->DrawBitmap(bitmap, destination, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
}

// UI 线程从本设备抓帧纹理裁出可见交集。跨屏边缘用钳位画刷延展，避免越界复制。
// 失败时不发布位图，交由宿主回退普通模糊。
static bool CopyLiveCrop(RenderDevice* device, ID2D1DeviceContext* dc,
                         const LiquidGlassSource& source, int x, int y, int w, int h,
                         Microsoft::WRL::ComPtr<ID3D11Texture2D>& crop,
                         Microsoft::WRL::ComPtr<ID2D1Bitmap1>* result) {
  using Microsoft::WRL::ComPtr;
  D3D11_TEXTURE2D_DESC desc{};
  source.texture->GetDesc(&desc);
  if (!desc.Width || !desc.Height || desc.Format!=DXGI_FORMAT_B8G8R8A8_UNORM ||
      desc.SampleDesc.Count!=1 || source.draw_width<=0 || source.draw_height<=0) return false;
  const float sx=desc.Width/source.draw_width, sy=desc.Height/source.draw_height;
  D3D11_BOX box{};
  box.left=static_cast<UINT>(std::clamp(std::floor(x*sx),0.f,float(desc.Width)));
  box.top=static_cast<UINT>(std::clamp(std::floor(y*sy),0.f,float(desc.Height)));
  box.right=static_cast<UINT>(std::clamp(std::ceil((x+w)*sx),0.f,float(desc.Width)));
  box.bottom=static_cast<UINT>(std::clamp(std::ceil((y+h)*sy),0.f,float(desc.Height)));
  box.back=1;
  if (box.left>=box.right || box.top>=box.bottom) return false;
  desc.Width=box.right-box.left;
  desc.Height=box.bottom-box.top;
  desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
  D3D11_TEXTURE2D_DESC previous{};
  if (crop) crop->GetDesc(&previous);
  if (previous.Width != desc.Width || previous.Height != desc.Height) {
    crop.Reset();
    if (FAILED(device->d3d_device()->CreateTexture2D(&desc,nullptr,&crop))) return false;
  }
  device->immediate_context()->CopySubresourceRegion(crop.Get(),0,0,0,0,source.texture,0,&box);
  ComPtr<IDXGISurface> surface;
  ComPtr<ID2D1Bitmap1> sample;
  auto props=D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE,
      D2D1::PixelFormat(desc.Format,D2D1_ALPHA_MODE_PREMULTIPLIED),96,96);
  if (FAILED(crop.As(&surface)) ||
      FAILED(dc->CreateBitmapFromDxgiSurface(surface.Get(),&props,&sample))) return false;
  if (sx==1 && sy==1 && desc.Width==UINT(w) && desc.Height==UINT(h)) {
    *result=sample;
    return true;
  }
  props.bitmapOptions=D2D1_BITMAP_OPTIONS_TARGET;
  ComPtr<ID2D1BitmapBrush> brush;
  if (FAILED(dc->CreateBitmap(D2D1::SizeU(w,h),nullptr,0,props,result->GetAddressOf())) ||
      FAILED(dc->CreateBitmapBrush(sample.Get(),&brush))) return false;
  brush->SetTransform(D2D1::Matrix3x2F::Scale(1/sx,1/sy) *
                      D2D1::Matrix3x2F::Translation(box.left/sx-x,box.top/sy-y));
  dc->SetTarget(result->Get());
  dc->BeginDraw();
  dc->Clear(D2D1::ColorF(0,0.f));
  dc->FillRectangle(D2D1::RectF(0,0,float(w),float(h)),brush.Get());
  const HRESULT hr=dc->EndDraw();
  dc->SetTarget(nullptr);
  return SUCCEEDED(hr);
}

bool LiquidGlassMaterial::BakeToBitmap(const RECT& monitor_rect, const RECT& window_px,
                                       float dpi, float width_dip, float height_dip,
                                       float radius_dip, const LiquidGlassSource& source,
                                       const LiquidGlassPreset& preset,
                                       Microsoft::WRL::ComPtr<ID2D1Bitmap1>* bitmap,
                                       float* scale_out, std::string* error) {
  if (!bitmap) {
    if (error) *error = i18n::T(i18n::S::kGlassEmptyOutput);
    return false;
  }
  bitmap->Reset();
  if (!available_ || !device_) {
    if (error) *error = i18n::T(i18n::S::kGlassUnavailable);
    return false;
  }
  const int width_px = window_px.right - window_px.left;
  const int height_px = window_px.bottom - window_px.top;
  if (width_px <= 0 || height_px <= 0 || width_px > kMaxCardPixels ||
      height_px > kMaxCardPixels) {
    if (error) *error = i18n::T(i18n::S::kGlassCardSize);
    return false;
  }
  const float scale = std::clamp(dpi / 96.0f, 0.5f, 4.0f);
  radius_dip = std::clamp(radius_dip, 0.0f, std::min(width_dip, height_dip) * 0.5f);
  const uint64_t generation = device_->generation();
  if (generation_ != generation) {
    ReleaseDeviceResources();
    generation_ = generation;
  }
  if (!EnsureContext(error)) return false;
  const int card_x = window_px.left - monitor_rect.left;
  const int card_y = window_px.top - monitor_rect.top;
  const std::wstring key =
      CacheKey(source, preset, scale, width_px, height_px, radius_dip, card_x, card_y);
  auto found = cache_.find(key);
  if (found == cache_.end() || found->second.stamp != source.stamp) {
    // 只给模糊输入外扩，输出、轮廓和命中区域保持客户区尺寸。
    const int pad = preset.plain ? 0 : std::min({int(std::ceil(2.f * preset.blur * scale)),
        int(std::ceil(32.f * scale)), (kMaxCardPixels - std::max(width_px, height_px)) / 2});
    const int w = width_px + 2*pad, h = height_px + 2*pad;
    Microsoft::WRL::ComPtr<ID2D1Bitmap1> gpu_crop;
    if (source.texture) {
      if (!CopyLiveCrop(device_,context_.Get(),source,card_x-pad,card_y-pad,w,h,live_crop_,&gpu_crop)) {
        if (error) *error=i18n::T(i18n::S::kGlassTextureCrop);
        return false;
      }
    } else if (!BuildCrop(source, card_x-pad, card_y-pad, w, h, error)) {
      last_error_ = error ? *error : std::string(i18n::T(i18n::S::kGlassCrop));
      return false;
    }
    Microsoft::WRL::ComPtr<ID2D1Bitmap1> baked;
    Microsoft::WRL::ComPtr<ID2D1Bitmap1> previous;
    if (found != cache_.end()) {
      if (source.texture) {
        previous = found->second.bitmap;
        baked = found->second.previous;
      }
      cache_bytes_ -= found->second.bytes;
      cache_.erase(found);
    }
    if (!Bake(gpu_crop.Get(), preset, scale, width_px, height_px, radius_dip, pad, std::addressof(baked), error)) {
      last_error_ = error ? *error : std::string(i18n::T(i18n::S::kGlassBake));
      return false;
    }
    const uint64_t single = uint64_t(width_px) * height_px * 4ull;
    if (single * 2 > cache_budget_) previous.Reset();
    const uint64_t bytes = previous ? single * 2 : single;
    if (bytes > cache_budget_) {
      *bitmap = baked;
      if (scale_out) *scale_out = scale;
      return true;
    }
    EvictFor(bytes);
    found = cache_.emplace(key, CacheEntry{baked, bytes, source.stamp, 0, previous}).first;
    cache_bytes_ += bytes;
  }
  found->second.used = ++sequence_;
  *bitmap = found->second.bitmap;
  if (scale_out) *scale_out = scale;
  last_error_.clear();
  return true;
}

bool LiquidGlassMaterial::ReadbackBitmap(ID2D1Bitmap1* bitmap, std::vector<uint8_t>* bgra,
                                         UINT* width, UINT* height, std::string* error) {
  if (!bitmap || !bgra || !width || !height || !context_) {
    if (error) *error = i18n::T(i18n::S::kGlassReadInput);
    return false;
  }
  const D2D1_SIZE_U size = bitmap->GetPixelSize();
  if (size.width == 0 || size.height == 0) {
    if (error) *error = i18n::T(i18n::S::kGlassReadSize);
    return false;
  }
  const D2D1_BITMAP_PROPERTIES1 properties = D2D1::BitmapProperties1(
      D2D1_BITMAP_OPTIONS_CPU_READ | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
      D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
      kDefaultDpi, kDefaultDpi);
  Microsoft::WRL::ComPtr<ID2D1Bitmap1> staging;
  if (FAILED(context_->CreateBitmap(size, nullptr, 0, properties, &staging)) || !staging ||
      FAILED(staging->CopyFromBitmap(nullptr, bitmap, nullptr))) {
    if (error) *error = i18n::T(i18n::S::kGlassReadBitmap);
    return false;
  }
  D2D1_MAPPED_RECT mapped{};
  if (FAILED(staging->Map(D2D1_MAP_OPTIONS_READ, &mapped))) {
    if (error) *error = i18n::T(i18n::S::kGlassReadMap);
    return false;
  }
  bgra->resize(static_cast<size_t>(size.width) * size.height * 4);
  for (UINT row = 0; row < size.height; ++row) {
    std::memcpy(bgra->data() + static_cast<size_t>(row) * size.width * 4,
                mapped.bits + static_cast<size_t>(row) * mapped.pitch,
                static_cast<size_t>(size.width) * 4);
  }
  staging->Unmap();
  *width = size.width;
  *height = size.height;
  return true;
}

bool LiquidGlassMaterial::Render(ID2D1RenderTarget* target, const RECT& monitor_rect,
                                 const RECT& window_px, float dpi, float width_dip,
                                 float height_dip, float radius_dip,
                                 const LiquidGlassSource& source,
                                 const LiquidGlassPreset& preset, std::string* error) {
  if (!target) {
    if (error) *error = i18n::T(i18n::S::kGlassTarget);
    return false;
  }
  Microsoft::WRL::ComPtr<ID2D1Bitmap1> bitmap;
  float scale = 1.0f;
  if (!BakeToBitmap(monitor_rect, window_px, dpi, width_dip, height_dip, radius_dip, source,
                    preset, &bitmap, &scale, error)) {
    return false;
  }
  DrawCached(target, bitmap.Get(), scale);
  return true;
}

}  // namespace dw::gfx
