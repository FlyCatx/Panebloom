// 在 UI 线程注册和创建原生液态玻璃，实例与 D2D 设备上下文同寿命。
#pragma once

#include <windows.h>
#include <d2d1_1.h>
#include <d2d1effecthelpers.h>
#include <d2d1effects.h>
#include <wrl/client.h>

#include <cstdint>
#include <string>

// 效果类 ID 与像素着色器加载句柄（定义在 cpp；句柄不是真实 COM 类）。
extern "C" {
extern const GUID CLSID_PaneGlassEffect;
extern const GUID CLSID_PaneGlassPixelShader;
}

namespace dw::gfx {

// 四行向量分别对应 HLSL 的轮廓、光学、光照与边光常量，单位为物理像素。
enum GlassProperty : UINT32 { PROP_Shape, PROP_Optics, PROP_Lighting, PROP_Edge, PROP_Fill, PROP_Count };

class PaneGlassD2DEffect final : public ID2D1EffectImpl, public ID2D1DrawTransform {
 public:
  static HRESULT CALLBACK FactoryProc(_Outptr_ IUnknown** effect_context);
  // 功能：把 CLSID_PaneGlassEffect 注册到给定工厂；同一工厂只注册一次。
  static HRESULT Register(ID2D1Factory1* factory);

  PaneGlassD2DEffect() = default;
  ~PaneGlassD2DEffect();

  // COM
  IFACEMETHODIMP QueryInterface(REFIID riid, void** object) override;
  IFACEMETHODIMP_(ULONG) AddRef() override;
  IFACEMETHODIMP_(ULONG) Release() override;

  // ID2D1EffectImpl
  IFACEMETHODIMP Initialize(ID2D1EffectContext* context,
                            ID2D1TransformGraph* graph) override;
  IFACEMETHODIMP PrepareForRender(D2D1_CHANGE_TYPE change_type) override;
  IFACEMETHODIMP SetGraph(ID2D1TransformGraph* graph) override;

  // ID2D1Transform
  IFACEMETHODIMP MapOutputRectToInputRects(const D2D1_RECT_L* output_rect,
                                           D2D1_RECT_L* input_rects,
                                           UINT32 input_rect_count) const override;
  IFACEMETHODIMP MapInputRectsToOutputRect(const D2D1_RECT_L* input_rects,
                                           const D2D1_RECT_L* input_opaque_sub_rects,
                                           UINT32 input_rect_count,
                                           D2D1_RECT_L* output_rect,
                                           D2D1_RECT_L* output_opaque_sub_rect) override;
  IFACEMETHODIMP MapInvalidRect(UINT32 input_index, D2D1_RECT_L input_invalid_rect,
                                D2D1_RECT_L* output_invalid_rect) const override;
  IFACEMETHODIMP_(UINT32) GetInputCount() const override;

  // ID2D1DrawTransform
  IFACEMETHODIMP SetDrawInfo(ID2D1DrawInfo* draw_info) override;

  // 绑定表中的向量顺序与 HLSL 常量缓冲行序一致。
  template <UINT32 Property>
  static HRESULT __stdcall GetProperty(const IUnknown* effect, BYTE* data, UINT32 data_size,
                                       UINT32* actual_size);
  template <UINT32 Property>
  static HRESULT __stdcall SetProperty(IUnknown* effect, const BYTE* data, UINT32 data_size);

 private:
  HRESULT LoadPixelShader(ID2D1EffectContext* context);

  ULONG ref_count_ = 1;
  Microsoft::WRL::ComPtr<ID2D1EffectContext> context_;
  Microsoft::WRL::ComPtr<ID2D1DrawInfo> draw_info_;
  bool shader_loaded_ = false;
  D2D1_VECTOR_4F constants_[PROP_Count]{};
};

// 功能：进程内注册效果。factory 变化（设备重建会新建工厂）时重新注册；
// 旧工厂由静态引用持有，避免地址复用后误判为“已注册”。
HRESULT RegisterPaneGlassEffect(ID2D1Factory1* factory);

// 功能：在给定设备上下文上创建一个 PaneGlass 效果实例。
// 失败：未注册或 D2D 创建失败时返回 HRESULT，并写 error。
HRESULT CreatePaneGlassEffect(ID2D1DeviceContext* context, ID2D1Effect** effect,
                               std::string* error);

}  // namespace dw::gfx
