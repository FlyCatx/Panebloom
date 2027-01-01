// UI 线程的 D2D 自定义效果。编译时嵌入原生 HLSL，按实例上传三行参数。
#include "gfx/liquid_glass_effect.h"

#include "liquid_glass.h.inc"
#include <cstring>
#include <algorithm>
#include <cmath>
#include <iterator>
#include <mutex>
#include <new>

#include "common/log.h"
#include "common/strings.h"

EXTERN_C const GUID CLSID_PaneGlassEffect = {
    0x4936bf28, 0x51a5, 0x4b2e, {0x9e, 0x11, 0x6c, 0x10, 0x5e, 0xc1, 0x00, 0x01}};
EXTERN_C const GUID CLSID_PaneGlassPixelShader = {
    0x4936bf28, 0x51a5, 0x4b2e, {0x9e, 0x11, 0x6c, 0x10, 0x5e, 0xc1, 0x00, 0x02}};

namespace dw::gfx {
namespace {

const wchar_t* const kEffectXml =
    L"<?xml version='1.0'?>"
    L"<Effect>"
    L"<Property name='DisplayName' type='string' value='PaneBloom Glass'/>"
    L"<Property name='Author' type='string' value=''/>"
    L"<Property name='Category' type='string' value='Stylize'/>"
    L"<Property name='Description' type='string' value='Refractive liquid glass.'/>"
    L"<Inputs><Input name='Source'/></Inputs>"
    L"<Property name='Shape' type='vector4'><Property name='DisplayName' type='string' value='Shape'/></Property>"
    L"<Property name='Optics' type='vector4'><Property name='DisplayName' type='string' value='Optics'/></Property>"
    L"<Property name='Lighting' type='vector4'><Property name='DisplayName' type='string' value='Lighting'/></Property>"
    L"<Property name='Edge' type='vector4'><Property name='DisplayName' type='string' value='Edge'/></Property>"
    L"<Property name='Fill' type='vector4'><Property name='DisplayName' type='string' value='Fill'/></Property>"
    L"</Effect>";

const D2D1_PROPERTY_BINDING kBindings[] = {
    {L"Shape", &PaneGlassD2DEffect::SetProperty<PROP_Shape>, &PaneGlassD2DEffect::GetProperty<PROP_Shape>},
    {L"Optics", &PaneGlassD2DEffect::SetProperty<PROP_Optics>, &PaneGlassD2DEffect::GetProperty<PROP_Optics>},
    {L"Fill", &PaneGlassD2DEffect::SetProperty<PROP_Fill>, &PaneGlassD2DEffect::GetProperty<PROP_Fill>},
    {L"Edge", &PaneGlassD2DEffect::SetProperty<PROP_Edge>, &PaneGlassD2DEffect::GetProperty<PROP_Edge>},
    {L"Lighting", &PaneGlassD2DEffect::SetProperty<PROP_Lighting>, &PaneGlassD2DEffect::GetProperty<PROP_Lighting>},
};

}  // namespace

PaneGlassD2DEffect::~PaneGlassD2DEffect() = default;

ULONG PaneGlassD2DEffect::AddRef() { return InterlockedIncrement(&ref_count_); }

ULONG PaneGlassD2DEffect::Release() {
  const ULONG count = InterlockedDecrement(&ref_count_);
  if (count == 0) delete this;
  return count;
}

HRESULT PaneGlassD2DEffect::QueryInterface(REFIID riid, void** object) {
  if (!object) return E_POINTER;
  *object = nullptr;
  // EffectImpl 返回 this；变换节点接口返回 DrawTransform 子对象。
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

HRESULT CALLBACK PaneGlassD2DEffect::FactoryProc(IUnknown** effect_context) {
  if (!effect_context) return E_POINTER;
  *effect_context = nullptr;
  auto* effect = new (std::nothrow) PaneGlassD2DEffect();
  if (!effect) return E_OUTOFMEMORY;
  *effect_context = static_cast<ID2D1EffectImpl*>(effect);
  return S_OK;
}

HRESULT PaneGlassD2DEffect::Register(ID2D1Factory1* factory) {
  if (!factory) return E_POINTER;
  static std::mutex mutex;
  static Microsoft::WRL::ComPtr<ID2D1Factory1> registered;
  std::lock_guard<std::mutex> lock(mutex);
  if (registered.Get() == factory) return S_OK;
  const HRESULT hr = factory->RegisterEffectFromString(
      CLSID_PaneGlassEffect, kEffectXml, kBindings,
      static_cast<UINT32>(std::size(kBindings)), &PaneGlassD2DEffect::FactoryProc);
  if (SUCCEEDED(hr)) registered = factory;
  return hr;
}

HRESULT RegisterPaneGlassEffect(ID2D1Factory1* factory) {
  const HRESULT hr = PaneGlassD2DEffect::Register(factory);
  if (FAILED(hr)) {
    LogWarn("glass.pane.register", {{"hresult", HresultText(static_cast<long>(hr))}});
  }
  return hr;
}

HRESULT CreatePaneGlassEffect(ID2D1DeviceContext* context, ID2D1Effect** effect,
                               std::string* error) {
  if (!context || !effect) return E_POINTER;
  *effect = nullptr;
  const HRESULT hr = context->CreateEffect(CLSID_PaneGlassEffect, effect);
  if (FAILED(hr)) {
    if (error) {
      *error = "CreateEffect(PaneGlass) failed: " + HresultText(static_cast<long>(hr));
    }
    return hr;
  }
  if (!*effect) {
    if (error) *error = "CreateEffect(PaneGlass) returned an empty effect";
    return E_FAIL;
  }
  return S_OK;
}

HRESULT PaneGlassD2DEffect::Initialize(ID2D1EffectContext* context,
                                        ID2D1TransformGraph* graph) {
  if (!context || !graph) return E_POINTER;
  context_ = context;
  const HRESULT load = LoadPixelShader(context);
  if (FAILED(load)) return load;
  shader_loaded_ = true;
  return graph->SetSingleTransformNode(static_cast<ID2D1DrawTransform*>(this));
}

HRESULT PaneGlassD2DEffect::PrepareForRender(D2D1_CHANGE_TYPE) {
  if (!draw_info_ || !context_) return E_FAIL;
  if (!shader_loaded_) {
    const HRESULT load = LoadPixelShader(context_.Get());
    if (FAILED(load)) return load;
    shader_loaded_ = true;
  }
  const HRESULT shader =
      draw_info_->SetPixelShader(CLSID_PaneGlassPixelShader, D2D1_PIXEL_OPTIONS_NONE);
  if (FAILED(shader)) return shader;
  // 每张卡片的形状/尺寸/光学参数都不同，必须每次上传，不能沿用上一张的常量。
  return draw_info_->SetPixelShaderConstantBuffer(
      reinterpret_cast<const BYTE*>(&constants_), sizeof(constants_));
}

HRESULT PaneGlassD2DEffect::SetGraph(ID2D1TransformGraph*) { return S_OK; }

HRESULT PaneGlassD2DEffect::MapOutputRectToInputRects(const D2D1_RECT_L* output_rect,
                                                       D2D1_RECT_L* input_rects,
                                                       UINT32 input_rect_count) const {
  if (!output_rect || !input_rects || input_rect_count == 0) return E_INVALIDARG;
  // 折射可跨越 D2D 内部分块边界，索取完整输入，避免块间采样断裂。
  const auto& shape = constants_[PROP_Shape];
  input_rects[0] = {0, 0, static_cast<LONG>(shape.x + 2 * shape.w),
                         static_cast<LONG>(shape.y + 2 * shape.w)};
  return S_OK;
}

HRESULT PaneGlassD2DEffect::MapInputRectsToOutputRect(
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

HRESULT PaneGlassD2DEffect::MapInvalidRect(UINT32, D2D1_RECT_L input_invalid_rect,
                                            D2D1_RECT_L* output_invalid_rect) const {
  if (!output_invalid_rect) return E_POINTER;
  (void)input_invalid_rect;
  const auto& shape = constants_[PROP_Shape];
  *output_invalid_rect = {0, 0, static_cast<LONG>(shape.x + 2 * shape.w),
                                static_cast<LONG>(shape.y + 2 * shape.w)};
  return S_OK;
}

UINT32 PaneGlassD2DEffect::GetInputCount() const { return 1; }

HRESULT PaneGlassD2DEffect::SetDrawInfo(ID2D1DrawInfo* draw_info) {
  if (!draw_info) return E_POINTER;
  draw_info_ = draw_info;
  // 常量/输入逐帧变化，禁用 draw-info 缓存。
  draw_info_->SetCached(FALSE);
  return draw_info_->SetPixelShader(CLSID_PaneGlassPixelShader, D2D1_PIXEL_OPTIONS_NONE);
}

HRESULT PaneGlassD2DEffect::LoadPixelShader(ID2D1EffectContext* context) {
  if (!context) return E_POINTER;
  if (context->IsShaderLoaded(CLSID_PaneGlassPixelShader)) return S_OK;
  return context->LoadPixelShader(CLSID_PaneGlassPixelShader, gPaneGlass, sizeof(gPaneGlass));
}

template <UINT32 Property>
HRESULT __stdcall PaneGlassD2DEffect::GetProperty(const IUnknown* effect, BYTE* data,
                                                   UINT32 data_size, UINT32* actual_size) {
  if (Property >= PROP_Count || !actual_size) return E_INVALIDARG;
  const auto* self = reinterpret_cast<const PaneGlassD2DEffect*>(effect);
  if (!self) return E_INVALIDARG;
  *actual_size = sizeof(D2D1_VECTOR_4F);
  if (data && data_size >= *actual_size) std::memcpy(data, &self->constants_[Property], *actual_size);
  return S_OK;
}

template <UINT32 Property>
HRESULT __stdcall PaneGlassD2DEffect::SetProperty(IUnknown* effect, const BYTE* data,
                                                   UINT32 data_size) {
  if (Property >= PROP_Count) return E_INVALIDARG;
  auto* self = reinterpret_cast<PaneGlassD2DEffect*>(effect);
  if (!self || !data || data_size != sizeof(D2D1_VECTOR_4F)) return E_INVALIDARG;
  std::memcpy(&self->constants_[Property], data, data_size);
  return S_OK;
}

}  // namespace dw::gfx
