/*
 * 功能：GlassClone 液态玻璃材质的 动态纹理裁块与静态像素采样、D2D 效果链与输出缓存。
 * 结构：Render 计算卡片裁块与缓存键 → 未命中时按壁纸显示方式做双线性采样 →
 * GaussianBlur（预置叠加）→ GlassClone 自定义效果 → 烘焙成 PREMULTIPLIED 位图。
 * 参数：长度类预设以 DIP 传入，内部乘设备像素比，并按卡片短边相对克隆工程
 * 500px 参考玻璃缩放 RefThickness / RefFresnelRange。
 * 缓存：按来源 stamp、屏幕位置、卡片几何、预设与设备代次复用；16 项/32 MiB 上限。
 * 线程：只在拥有 RenderDevice 的 UI 线程；不读文件、不等待后台线程。
 */
#include "gfx/liquid_glass.h"

#include <d2d1_1helper.h>
#include <d2d1effects.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "common/strings.h"
#include "gfx/liquid_glass_effect.h"
#include "gfx/render_device.h"

namespace dw::gfx {
namespace {

constexpr size_t kMaxCacheEntries = 16;
constexpr int kMaxCardPixels = 4096;
constexpr float kDefaultDpi = 96.0f;
// 克隆工程的玻璃直接贴在未模糊背景上；桌面组件只有玻璃本身。这里不做外扩，
// 让着色器的圆角形状与窗口遮罩逐像素对齐，保留边缘菲涅尔亮边。
constexpr int kOverscanPx = 0;
// 克隆工程固定玻璃为 800×500，折射/菲涅尔长度按短边相对 500px 缩放。
constexpr float kReferenceGlassMin = 500.0f;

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
    last_error_ = "液态玻璃材质缺少渲染设备";
    if (error) *error = last_error_;
    return false;
  }
  const HRESULT hr = RegisterGlassCloneEffect(device_->d2d_factory());
  if (FAILED(hr)) {
    last_error_ = "GlassClone 效果注册失败: " + HresultText(static_cast<long>(hr));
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
  available_ = SUCCEEDED(RegisterGlassCloneEffect(device_->d2d_factory()));
  if (available_) generation_ = device_->generation();
}

void LiquidGlassMaterial::ReleaseDeviceResources() {
  cache_.clear();
  cache_bytes_ = 0;
  glass_.Reset();
  blur_.Reset();
  context_.Reset();
  crop_.clear();
  generation_ = 0;
}

bool LiquidGlassMaterial::EnsureContext(std::string* error) {
  if (!device_) {
    if (error) *error = "液态玻璃材质未绑定设备";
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
    if (error) *error = "壁纸来源尺寸或显示矩形非法";
    return false;
  }
  const int crop_width = width_px + kOverscanPx * 2;
  const int crop_height = height_px + kOverscanPx * 2;
  if (crop_width <= 0 || crop_height <= 0 || crop_width > kMaxCardPixels ||
      crop_height > kMaxCardPixels) {
    if (error) *error = "液态玻璃裁块尺寸超出上限";
    return false;
  }
  crop_.resize(static_cast<size_t>(crop_width) * crop_height * 4);
  const float source_width = static_cast<float>(source.width);
  const float source_height = static_cast<float>(source.height);
  for (int y = 0; y < crop_height; ++y) {
    const float monitor_y = static_cast<float>(card_y - kOverscanPx + y);
    const float sy = SourceAxis(monitor_y, source.draw_y, source.draw_height, source_height,
                                source.tile);
    uint8_t* row = crop_.data() + static_cast<size_t>(y) * crop_width * 4;
    for (int x = 0; x < crop_width; ++x) {
      const float monitor_x = static_cast<float>(card_x - kOverscanPx + x);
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
                               int height_px, float radius_dip,
                               Microsoft::WRL::ComPtr<ID2D1Bitmap1>* baked,
                               std::string* error) {
  if (!baked) return false;
  baked->Reset();
  if (!EnsureContext(error)) return false;
  const int crop_width = width_px + kOverscanPx * 2;
  const int crop_height = height_px + kOverscanPx * 2;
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
      *error = "液态玻璃裁块上传失败: " + HresultText(static_cast<long>(hr));
    }
    return false;
  }
  if (!blur_) {
    hr = context_->CreateEffect(CLSID_D2D1GaussianBlur, &blur_);
    if (FAILED(hr) || !blur_) {
      if (error) {
        *error = "液态玻璃模糊效果创建失败: " + HresultText(static_cast<long>(hr));
      }
      return false;
    }
  }
  if (!glass_ && !preset.plain) {
    hr = CreateGlassCloneEffect(context_.Get(), &glass_, error);
    if (FAILED(hr)) return false;
  }
  const bool use_blur = preset.blur > 0.05f;
  Microsoft::WRL::ComPtr<ID2D1Image> final_input;
  if (use_blur) {
    blur_->SetInput(0, crop.Get());
    blur_->SetValue(D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION, preset.blur * scale);
    blur_->SetValue(D2D1_GAUSSIANBLUR_PROP_BORDER_MODE, D2D1_BORDER_MODE_HARD);
    // 与克隆工程一致：把 GaussianBlur 的 *输出图像* 接到 GlassClone 的输入，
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
    // 克隆工程 cbuffer：BitmapWidth/Height 为输入像素尺寸；ShapeRadius 是短边一半的
    // 比例；RefThickness / RefFresnelRange 是像素长度，按卡片短边相对 500px 缩放。
    const float min_card_px = static_cast<float>(std::min(width_px, height_px));
    const float size_ratio = min_card_px / kReferenceGlassMin;
    const float half_min_crop = std::min(crop_width, crop_height) * 0.5f;
    const float glass_radius_px = radius_dip * scale + static_cast<float>(kOverscanPx);
    const float shape_radius =
        half_min_crop > 1.0f ? std::clamp(glass_radius_px / half_min_crop, 0.0f, 1.0f) : 0.0f;
    const float ref_px = std::max(1.0f, preset.refraction * scale * size_ratio);
    const float fresnel_range_px =
        std::max(0.001f, preset.fresnel_range * scale * size_ratio);
    glass_->SetValue(PROP_RefThickness, ref_px);
    glass_->SetValue(PROP_RefFactor, preset.refraction_factor);
    glass_->SetValue(PROP_RefDispersion, preset.dispersion);
    glass_->SetValue(PROP_RefFresnelRange, fresnel_range_px);
    glass_->SetValue(PROP_RefFresnelHardness, preset.fresnel_hardness);
    glass_->SetValue(PROP_RefFresnelFactor, preset.fresnel);
    glass_->SetValue(PROP_GlareRange, preset.glare_range);
    glass_->SetValue(PROP_GlareHardness, preset.glare_hardness);
    glass_->SetValue(PROP_GlareFactor, preset.glare);
    glass_->SetValue(PROP_GlareConvergence, preset.glare_convergence);
    glass_->SetValue(PROP_GlareOppositeFactor, preset.glare_opposite);
    glass_->SetValue(PROP_GlareAngle, preset.glare_angle);
    glass_->SetValue(PROP_TintR, preset.tint_r);
    glass_->SetValue(PROP_TintG, preset.tint_g);
    glass_->SetValue(PROP_TintB, preset.tint_b);
    glass_->SetValue(PROP_TintA, preset.tint_alpha);
    glass_->SetValue(PROP_ShapeRadius, shape_radius);
    glass_->SetValue(PROP_ShapeRoundness, preset.roundness);
    glass_->SetValue(PROP_BitmapWidth, static_cast<FLOAT>(crop_width));
    glass_->SetValue(PROP_BitmapHeight, static_cast<FLOAT>(crop_height));
    glass_->GetOutput(&output_image);
  }

  const D2D1_BITMAP_PROPERTIES1 target_properties = D2D1::BitmapProperties1(
      D2D1_BITMAP_OPTIONS_TARGET,
      D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
      kDefaultDpi, kDefaultDpi);
  Microsoft::WRL::ComPtr<ID2D1Bitmap1> target;
  hr = context_->CreateBitmap(
      D2D1::SizeU(static_cast<UINT32>(crop_width), static_cast<UINT32>(crop_height)), nullptr,
      0, target_properties, &target);
  if (FAILED(hr) || !target) {
    if (error) {
      *error = "液态玻璃输出位图创建失败: " + HresultText(static_cast<long>(hr));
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
    context_->DrawImage(output_image.Get(), D2D1_INTERPOLATION_MODE_LINEAR,
                        D2D1_COMPOSITE_MODE_SOURCE_COPY);
  }
  const HRESULT end = context_->EndDraw();
  context_->SetTarget(previous.Get());
  if (FAILED(end) || !output_image) {
    if (error) {
      *error = output_image ? "液态玻璃合成 EndDraw 失败: " +
                            HresultText(static_cast<long>(end))
                      : "液态玻璃效果没有输出图像";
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
  add(static_cast<long long>(source.stamp));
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
  add(Quantize(preset.refraction));
  add(Quantize(preset.refraction_factor));
  add(Quantize(preset.dispersion));
  add(Quantize(preset.fresnel_range));
  add(Quantize(preset.fresnel_hardness));
  add(Quantize(preset.fresnel));
  add(Quantize(preset.glare_range));
  add(Quantize(preset.glare_hardness));
  add(Quantize(preset.glare));
  add(Quantize(preset.glare_convergence));
  add(Quantize(preset.glare_opposite));
  add(Quantize(preset.glare_angle));
  add(Quantize(preset.tint_r));
  add(Quantize(preset.tint_g));
  add(Quantize(preset.tint_b));
  add(Quantize(preset.tint_alpha));
  add(Quantize(preset.roundness));
  add(preset.plain ? 1 : 0);
  return key;
}

bool LiquidGlassMaterial::EvictFor(uint64_t incoming_bytes) {
  while (!cache_.empty() &&
         (cache_.size() >= kMaxCacheEntries || cache_bytes_ + incoming_bytes > cache_budget_)) {
    auto oldest = cache_.begin();
    cache_bytes_ -= std::min(cache_bytes_, oldest->second.bytes);
    cache_.erase(oldest);
  }
  return true;
}

void LiquidGlassMaterial::DrawCached(ID2D1RenderTarget* target, ID2D1Bitmap1* bitmap,
                                     float scale) {
  if (!target || !bitmap) return;
  const D2D1_SIZE_U size = bitmap->GetPixelSize();
  const float overscan_dip = static_cast<float>(kOverscanPx) / scale;
  const D2D1_RECT_F destination =
      D2D1::RectF(-overscan_dip, -overscan_dip,
                  -overscan_dip + static_cast<float>(size.width) / scale,
                  -overscan_dip + static_cast<float>(size.height) / scale);
  target->DrawBitmap(bitmap, destination, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
}

// UI 线程从本设备抓帧纹理裁出可见交集。跨屏边缘用钳位画刷延展，避免越界复制。
// 失败时不发布位图，交由宿主回退普通模糊。
static bool CopyLiveCrop(RenderDevice* device, ID2D1DeviceContext* dc,
                         const LiquidGlassSource& source, int x, int y, int w, int h,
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
  ComPtr<ID3D11Texture2D> crop;
  if (FAILED(device->d3d_device()->CreateTexture2D(&desc,nullptr,&crop))) return false;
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
    if (error) *error = "液态玻璃输出为空";
    return false;
  }
  bitmap->Reset();
  if (!available_ || !device_) {
    if (error) *error = "液态玻璃材质不可用";
    return false;
  }
  const int width_px = window_px.right - window_px.left;
  const int height_px = window_px.bottom - window_px.top;
  if (width_px <= 0 || height_px <= 0 || width_px > kMaxCardPixels ||
      height_px > kMaxCardPixels) {
    if (error) *error = "液态玻璃卡片尺寸非法";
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
  if (found == cache_.end()) {
    Microsoft::WRL::ComPtr<ID2D1Bitmap1> gpu_crop;
    if (source.texture) {
      if (!CopyLiveCrop(device_,context_.Get(),source,card_x,card_y,width_px,height_px,&gpu_crop)) {
        if (error) *error="动态壁纸纹理裁切失败";
        return false;
      }
    } else if (!BuildCrop(source, card_x, card_y, width_px, height_px, error)) {
      last_error_ = error ? *error : std::string("液态玻璃裁块失败");
      return false;
    }
    Microsoft::WRL::ComPtr<ID2D1Bitmap1> baked;
    if (!Bake(gpu_crop.Get(), preset, scale, width_px, height_px, radius_dip, &baked, error)) {
      last_error_ = error ? *error : std::string("液态玻璃合成失败");
      return false;
    }
    const uint64_t bytes = static_cast<uint64_t>(width_px + kOverscanPx * 2) *
                           static_cast<uint64_t>(height_px + kOverscanPx * 2) * 4ull;
    EvictFor(bytes);
    CacheEntry entry;
    entry.bitmap = baked;
    entry.bytes = bytes;
    found = cache_.emplace(key, std::move(entry)).first;
    cache_bytes_ += bytes;
  }
  *bitmap = found->second.bitmap;
  if (scale_out) *scale_out = scale;
  last_error_.clear();
  return true;
}

bool LiquidGlassMaterial::ReadbackBitmap(ID2D1Bitmap1* bitmap, std::vector<uint8_t>* bgra,
                                         UINT* width, UINT* height, std::string* error) {
  if (!bitmap || !bgra || !width || !height || !context_) {
    if (error) *error = "液态玻璃回读输入非法";
    return false;
  }
  const D2D1_SIZE_U size = bitmap->GetPixelSize();
  if (size.width == 0 || size.height == 0) {
    if (error) *error = "液态玻璃回读尺寸为零";
    return false;
  }
  const D2D1_BITMAP_PROPERTIES1 properties = D2D1::BitmapProperties1(
      D2D1_BITMAP_OPTIONS_CPU_READ | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
      D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
      kDefaultDpi, kDefaultDpi);
  Microsoft::WRL::ComPtr<ID2D1Bitmap1> staging;
  if (FAILED(context_->CreateBitmap(size, nullptr, 0, properties, &staging)) || !staging ||
      FAILED(staging->CopyFromBitmap(nullptr, bitmap, nullptr))) {
    if (error) *error = "液态玻璃回读位图失败";
    return false;
  }
  D2D1_MAPPED_RECT mapped{};
  if (FAILED(staging->Map(D2D1_MAP_OPTIONS_READ, &mapped))) {
    if (error) *error = "液态玻璃回读映射失败";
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
    if (error) *error = "液态玻璃绘制目标为空";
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
