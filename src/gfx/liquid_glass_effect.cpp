/*
 * 功能：克隆工程 GlassClone 液态玻璃效果的注册、常量上传与属性绑定。
 * 结构：c_EffectXml 声明属性元数据（顺序即 SetValue 索引）；c_Bindings 与
 * kPropertySpecs 按同一顺序把属性映射到 GlassCloneConstants 字段并做范围钳制。
 * 着色器：third_party/liquidglass_clone/shader_00.cso，由同目录 .rc 以
 * RCDATA/102 编入可执行文件；本文件只读取资源，不访问文件系统。
 * 线程：注册与实例化只在拥有 D2D 设备上下文的 UI 线程；常量缓冲按实例访问。
 * 来源与许可：迁移自本地克隆工程 clone_d2d.cpp（见 third_party/liquidglass_clone/NOTICE.md）。
 */
#include "gfx/liquid_glass_effect.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <mutex>
#include <new>

#include "common/log.h"
#include "common/strings.h"

// 显式带值定义 CLSID：与克隆工程 clone_d2d.cpp 的 GUID 一致。
EXTERN_C const GUID CLSID_GlassCloneEffect = {
    0x7a11c0de, 0x51a5, 0x4b2e, {0x9e, 0x11, 0x6c, 0x10, 0x5e, 0xc1, 0x00, 0x01}};
EXTERN_C const GUID CLSID_GlassClonePixelShader = {
    0x7a11c0de, 0x51a5, 0x4b2e, {0x9e, 0x11, 0x6c, 0x10, 0x5e, 0xc1, 0x00, 0x02}};

namespace dw::gfx {
namespace {

// 着色器资源 ID 必须与 third_party/liquidglass_clone/liquidglass_clone.rc 一致。
constexpr WORD kShaderResourceId = 102;

// 属性元数据。顺序必须与 GlassCloneProperty、c_Bindings、kPropertySpecs 完全一致。
const wchar_t* const kEffectXml =
    L"<?xml version='1.0'?>"
    L"<Effect>"
    L"<Property name='DisplayName' type='string' value='Glass Clone'/>"
    L"<Property name='Author' type='string' value=''/>"
    L"<Property name='Category' type='string' value='Stylize'/>"
    L"<Property name='Description' type='string' value='Refractive liquid glass clone.'/>"
    L"<Inputs><Input name='Source'/></Inputs>"
    L"<Property name='RefThickness' type='float'><Property name='DisplayName' type='string' value='Refraction thickness'/><Property name='Default' type='float' value='60.0'/></Property>"
    L"<Property name='RefFactor' type='float'><Property name='DisplayName' type='string' value='Refraction factor'/><Property name='Default' type='float' value='1.7'/></Property>"
    L"<Property name='RefDispersion' type='float'><Property name='DisplayName' type='string' value='Dispersion'/><Property name='Default' type='float' value='1.0'/></Property>"
    L"<Property name='RefFresnelRange' type='float'><Property name='DisplayName' type='string' value='Fresnel range'/><Property name='Default' type='float' value='30.0'/></Property>"
    L"<Property name='RefFresnelHardness' type='float'><Property name='DisplayName' type='string' value='Fresnel hardness'/><Property name='Default' type='float' value='20.0'/></Property>"
    L"<Property name='RefFresnelFactor' type='float'><Property name='DisplayName' type='string' value='Fresnel factor'/><Property name='Default' type='float' value='20.0'/></Property>"
    L"<Property name='GlareRange' type='float'><Property name='DisplayName' type='string' value='Glare range'/><Property name='Default' type='float' value='0.5'/></Property>"
    L"<Property name='GlareHardness' type='float'><Property name='DisplayName' type='string' value='Glare hardness'/><Property name='Default' type='float' value='0.0'/></Property>"
    L"<Property name='GlareFactor' type='float'><Property name='DisplayName' type='string' value='Glare factor'/><Property name='Default' type='float' value='40.0'/></Property>"
    L"<Property name='GlareConvergence' type='float'><Property name='DisplayName' type='string' value='Glare convergence'/><Property name='Default' type='float' value='10.0'/></Property>"
    L"<Property name='GlareOppositeFactor' type='float'><Property name='DisplayName' type='string' value='Glare opposite'/><Property name='Default' type='float' value='0.0'/></Property>"
    L"<Property name='GlareAngle' type='float'><Property name='DisplayName' type='string' value='Glare angle'/><Property name='Default' type='float' value='30.0'/></Property>"
    L"<Property name='TintR' type='float'><Property name='DisplayName' type='string' value='Tint R'/><Property name='Default' type='float' value='0.0'/></Property>"
    L"<Property name='TintG' type='float'><Property name='DisplayName' type='string' value='Tint G'/><Property name='Default' type='float' value='0.0'/></Property>"
    L"<Property name='TintB' type='float'><Property name='DisplayName' type='string' value='Tint B'/><Property name='Default' type='float' value='0.0'/></Property>"
    L"<Property name='TintA' type='float'><Property name='DisplayName' type='string' value='Tint alpha'/><Property name='Default' type='float' value='0.0'/></Property>"
    L"<Property name='ShapeRadius' type='float'><Property name='DisplayName' type='string' value='Shape radius'/><Property name='Default' type='float' value='0.75'/></Property>"
    L"<Property name='ShapeRoundness' type='float'><Property name='DisplayName' type='string' value='Shape roundness'/><Property name='Default' type='float' value='3.0'/></Property>"
    L"<Property name='BitmapWidth' type='float'><Property name='DisplayName' type='string' value='Bitmap width'/><Property name='Default' type='float' value='800.0'/></Property>"
    L"<Property name='BitmapHeight' type='float'><Property name='DisplayName' type='string' value='Bitmap height'/><Property name='Default' type='float' value='500.0'/></Property>"
    L"</Effect>";

struct PropertySpec {
  FLOAT GlassCloneConstants::*member;
  FLOAT low;
  FLOAT high;
};

// 范围覆盖克隆工程的固定模板，同时允许桌面组件按卡片尺寸调整。
constexpr PropertySpec kPropertySpecs[] = {
    {&GlassCloneConstants::RefThickness, 1.0f, 4096.0f},
    {&GlassCloneConstants::RefFactor, 1.0f, 10.0f},
    {&GlassCloneConstants::RefDispersion, 0.0f, 100.0f},
    {&GlassCloneConstants::RefFresnelRange, 0.0001f, 10000.0f},
    {&GlassCloneConstants::RefFresnelHardness, 0.0f, 100.0f},
    {&GlassCloneConstants::RefFresnelFactor, 0.0f, 100.0f},
    {&GlassCloneConstants::GlareRange, 0.0f, 1000.0f},
    {&GlassCloneConstants::GlareHardness, 0.0f, 100.0f},
    {&GlassCloneConstants::GlareFactor, 0.0f, 100.0f},
    {&GlassCloneConstants::GlareConvergence, 0.0f, 100.0f},
    {&GlassCloneConstants::GlareOppositeFactor, 0.0f, 100.0f},
    {&GlassCloneConstants::GlareAngle, -360.0f, 360.0f},
    {&GlassCloneConstants::TintR, 0.0f, 255.0f},
    {&GlassCloneConstants::TintG, 0.0f, 255.0f},
    {&GlassCloneConstants::TintB, 0.0f, 255.0f},
    {&GlassCloneConstants::TintA, 0.0f, 1.0f},
    {&GlassCloneConstants::ShapeRadius, 0.0f, 1.0f},
    {&GlassCloneConstants::ShapeRoundness, 2.0f, 8.0f},
    {&GlassCloneConstants::BitmapWidth, 0.0f, 10000.0f},
    {&GlassCloneConstants::BitmapHeight, 0.0f, 10000.0f},
};
static_assert(std::size(kPropertySpecs) == PROP_Count, "属性范围表必须覆盖所有属性");

#define DW_GC_WIDEN(x) L##x
#define DW_GC_NAME(x) DW_GC_WIDEN(#x)
#define DW_GC_BINDING(prop) \
  {DW_GC_NAME(prop), &GlassCloneD2DEffect::SetProperty<PROP_##prop>, \
   &GlassCloneD2DEffect::GetProperty<PROP_##prop>}

// 绑定表顺序必须与 XML / 属性索引一致。
const D2D1_PROPERTY_BINDING kBindings[] = {
    DW_GC_BINDING(RefThickness),
    DW_GC_BINDING(RefFactor),
    DW_GC_BINDING(RefDispersion),
    DW_GC_BINDING(RefFresnelRange),
    DW_GC_BINDING(RefFresnelHardness),
    DW_GC_BINDING(RefFresnelFactor),
    DW_GC_BINDING(GlareRange),
    DW_GC_BINDING(GlareHardness),
    DW_GC_BINDING(GlareFactor),
    DW_GC_BINDING(GlareConvergence),
    DW_GC_BINDING(GlareOppositeFactor),
    DW_GC_BINDING(GlareAngle),
    DW_GC_BINDING(TintR),
    DW_GC_BINDING(TintG),
    DW_GC_BINDING(TintB),
    DW_GC_BINDING(TintA),
    DW_GC_BINDING(ShapeRadius),
    DW_GC_BINDING(ShapeRoundness),
    DW_GC_BINDING(BitmapWidth),
    DW_GC_BINDING(BitmapHeight),
};

#undef DW_GC_BINDING
#undef DW_GC_NAME
#undef DW_GC_WIDEN

}  // namespace

GlassCloneD2DEffect::~GlassCloneD2DEffect() = default;

ULONG GlassCloneD2DEffect::AddRef() { return InterlockedIncrement(&ref_count_); }

ULONG GlassCloneD2DEffect::Release() {
  const ULONG count = InterlockedDecrement(&ref_count_);
  if (count == 0) delete this;
  return count;
}

HRESULT GlassCloneD2DEffect::QueryInterface(REFIID riid, void** object) {
  if (!object) return E_POINTER;
  *object = nullptr;
  // 与克隆工程一致：EffectImpl 返回 this；变换节点接口返回 DrawTransform 子对象。
  if (riid == __uuidof(IUnknown) || riid == __uuidof(ID2D1EffectImpl)) {
    *object = static_cast<ID2D1EffectImpl*>(this);
  } else if (riid == __uuidof(ID2D1DrawTransform) || riid == __uuidof(ID2D1Transform) ||
             riid == __uuidof(ID2D1TransformNode)) {
    *object = static_cast<ID2D1DrawTransform*>(this);
  } else {
    return E_NOINTERFACE;
  }
  AddRef();
  return S_OK;
}

HRESULT CALLBACK GlassCloneD2DEffect::FactoryProc(IUnknown** effect_context) {
  if (!effect_context) return E_POINTER;
  *effect_context = nullptr;
  auto* effect = new (std::nothrow) GlassCloneD2DEffect();
  if (!effect) return E_OUTOFMEMORY;
  *effect_context = static_cast<ID2D1EffectImpl*>(effect);
  return S_OK;
}

HRESULT GlassCloneD2DEffect::Register(ID2D1Factory1* factory) {
  if (!factory) return E_POINTER;
  static std::mutex mutex;
  static Microsoft::WRL::ComPtr<ID2D1Factory1> registered;
  std::lock_guard<std::mutex> lock(mutex);
  if (registered.Get() == factory) return S_OK;
  const HRESULT hr = factory->RegisterEffectFromString(
      CLSID_GlassCloneEffect, kEffectXml, kBindings,
      static_cast<UINT32>(std::size(kBindings)), &GlassCloneD2DEffect::FactoryProc);
  if (SUCCEEDED(hr)) registered = factory;
  return hr;
}

HRESULT RegisterGlassCloneEffect(ID2D1Factory1* factory) {
  const HRESULT hr = GlassCloneD2DEffect::Register(factory);
  if (FAILED(hr)) {
    LogWarn("glass.clone.register", {{"hresult", HresultText(static_cast<long>(hr))}});
  }
  return hr;
}

HRESULT CreateGlassCloneEffect(ID2D1DeviceContext* context, ID2D1Effect** effect,
                               std::string* error) {
  if (!context || !effect) return E_POINTER;
  *effect = nullptr;
  const HRESULT hr = context->CreateEffect(CLSID_GlassCloneEffect, effect);
  if (FAILED(hr)) {
    if (error) {
      *error = "CreateEffect(GlassClone) failed: " + HresultText(static_cast<long>(hr));
    }
    return hr;
  }
  if (!*effect) {
    if (error) *error = "CreateEffect(GlassClone) returned an empty effect";
    return E_FAIL;
  }
  return S_OK;
}

HRESULT GlassCloneD2DEffect::Initialize(ID2D1EffectContext* context,
                                        ID2D1TransformGraph* graph) {
  if (!context || !graph) return E_POINTER;
  context_ = context;
  // 先加载字节码：SetDrawInfo 里的 SetPixelShader 在着色器未加载时会返回
  // 0x80070490（克隆工程日志里的中间失败），提前加载可避免该噪声。
  const HRESULT load = LoadPixelShader(context);
  if (FAILED(load)) return load;
  shader_loaded_ = true;
  return graph->SetSingleTransformNode(static_cast<ID2D1DrawTransform*>(this));
}

HRESULT GlassCloneD2DEffect::PrepareForRender(D2D1_CHANGE_TYPE) {
  if (!draw_info_ || !context_) return E_FAIL;
  if (!shader_loaded_) {
    const HRESULT load = LoadPixelShader(context_.Get());
    if (FAILED(load)) return load;
    shader_loaded_ = true;
  }
  const HRESULT shader =
      draw_info_->SetPixelShader(CLSID_GlassClonePixelShader, D2D1_PIXEL_OPTIONS_NONE);
  if (FAILED(shader)) return shader;
  // 每张卡片的形状/尺寸/光学参数都不同，必须每次上传，不能沿用上一张的常量。
  return draw_info_->SetPixelShaderConstantBuffer(
      reinterpret_cast<const BYTE*>(&constants_), sizeof(constants_));
}

HRESULT GlassCloneD2DEffect::SetGraph(ID2D1TransformGraph*) { return S_OK; }

HRESULT GlassCloneD2DEffect::MapOutputRectToInputRects(const D2D1_RECT_L* output_rect,
                                                       D2D1_RECT_L* input_rects,
                                                       UINT32 input_rect_count) const {
  if (!output_rect || !input_rects || input_rect_count == 0) return E_INVALIDARG;
  for (UINT32 index = 0; index < input_rect_count; ++index) input_rects[index] = *output_rect;
  return S_OK;
}

HRESULT GlassCloneD2DEffect::MapInputRectsToOutputRect(
    const D2D1_RECT_L* input_rects, const D2D1_RECT_L* input_opaque_sub_rects,
    UINT32 input_rect_count, D2D1_RECT_L* output_rect, D2D1_RECT_L* output_opaque_sub_rect) {
  (void)input_opaque_sub_rects;
  if (!input_rects || !output_rect || !output_opaque_sub_rect || input_rect_count == 0) {
    return E_INVALIDARG;
  }
  *output_rect = input_rects[0];
  *output_opaque_sub_rect = D2D1_RECT_L{0, 0, 0, 0};
  return S_OK;
}

HRESULT GlassCloneD2DEffect::MapInvalidRect(UINT32, D2D1_RECT_L input_invalid_rect,
                                            D2D1_RECT_L* output_invalid_rect) const {
  if (!output_invalid_rect) return E_POINTER;
  *output_invalid_rect = input_invalid_rect;
  return S_OK;
}

UINT32 GlassCloneD2DEffect::GetInputCount() const { return 1; }

HRESULT GlassCloneD2DEffect::SetDrawInfo(ID2D1DrawInfo* draw_info) {
  if (!draw_info) return E_POINTER;
  draw_info_ = draw_info;
  // 与克隆工程一致：常量/输入逐帧变化，禁用 draw-info 缓存。
  draw_info_->SetCached(FALSE);
  draw_info_->SetPixelShader(CLSID_GlassClonePixelShader, D2D1_PIXEL_OPTIONS_NONE);
  return S_OK;
}

HRESULT GlassCloneD2DEffect::UploadConstants() {
  if (!draw_info_) return S_FALSE;
  return draw_info_->SetPixelShaderConstantBuffer(
      reinterpret_cast<const BYTE*>(&constants_), sizeof(constants_));
}

HRESULT GlassCloneD2DEffect::LoadPixelShader(ID2D1EffectContext* context) {
  if (!context) return E_POINTER;
  if (context->IsShaderLoaded(CLSID_GlassClonePixelShader)) return S_OK;
  const HMODULE module = GetModuleHandleW(nullptr);
  const HRSRC resource =
      FindResourceW(module, MAKEINTRESOURCEW(kShaderResourceId), RT_RCDATA);
  if (!resource) {
    LogWarn("glass.clone.shader_missing", {{"resource", std::to_string(kShaderResourceId)}});
    return HRESULT_FROM_WIN32(ERROR_RESOURCE_TYPE_NOT_FOUND);
  }
  const DWORD size = SizeofResource(module, resource);
  const HGLOBAL handle = LoadResource(module, resource);
  const void* data = handle ? LockResource(handle) : nullptr;
  if (!data || size < 4) {
    LogWarn("glass.clone.shader_empty",
            {{"resource", std::to_string(kShaderResourceId)},
             {"size", std::to_string(size)}});
    return E_FAIL;
  }
  return context->LoadPixelShader(CLSID_GlassClonePixelShader,
                                  static_cast<const BYTE*>(data), size);
}

template <UINT32 Property>
HRESULT __stdcall GlassCloneD2DEffect::GetProperty(const IUnknown* effect, BYTE* data,
                                                   UINT32 data_size, UINT32* actual_size) {
  if (Property >= PROP_Count || !actual_size) return E_INVALIDARG;
  const auto* self = reinterpret_cast<const GlassCloneD2DEffect*>(effect);
  if (!self) return E_INVALIDARG;
  *actual_size = sizeof(FLOAT);
  if (!data || data_size < sizeof(FLOAT)) return S_OK;
  *reinterpret_cast<FLOAT*>(data) = self->constants_.*(kPropertySpecs[Property].member);
  return S_OK;
}

template <UINT32 Property>
HRESULT __stdcall GlassCloneD2DEffect::SetProperty(IUnknown* effect, const BYTE* data,
                                                   UINT32 data_size) {
  if (Property >= PROP_Count) return E_INVALIDARG;
  auto* self = reinterpret_cast<GlassCloneD2DEffect*>(effect);
  if (!self || !data || data_size < sizeof(FLOAT)) return E_INVALIDARG;
  FLOAT value = *reinterpret_cast<const FLOAT*>(data);
  if (!std::isfinite(value)) return E_INVALIDARG;
  const PropertySpec& spec = kPropertySpecs[Property];
  FLOAT& field = self->constants_.*(spec.member);
  field = std::clamp(value, spec.low, spec.high);
  return S_OK;
}

}  // namespace dw::gfx
