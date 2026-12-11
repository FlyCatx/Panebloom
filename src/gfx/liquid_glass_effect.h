/*
 * 功能：D2D 自定义效果——克隆工程 GlassClone 液态玻璃。迁移自本地逆向克隆工程
 * clone_d2d.cpp 的 GlassEffect：Atlas/裁块 → GaussianBlur → 本效果。
 * 结构：GlassCloneConstants 是 ps_5_0 常量缓冲的逐字段镜像；GlassCloneD2DEffect
 * 实现 ID2D1EffectImpl + ID2D1DrawTransform；属性绑定把卡片尺寸、形状半径、
 * 折射/菲涅尔/眩光参数写入常量缓冲。
 * 生命周期：效果实例属于创建它的 ID2D1DeviceContext；设备代次变化时由材质释放并重建。
 * 着色器字节码从本模块的 RCDATA 资源读取，只读、进程级。
 * 线程：只允许在拥有 D2D 设备上下文的 UI 线程注册和创建。
 * 来源与许可：见 third_party/liquidglass_clone/NOTICE.md。
 */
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
extern const GUID CLSID_GlassCloneEffect;
extern const GUID CLSID_GlassClonePixelShader;
}

namespace dw::gfx {

// 功能：与克隆工程 ps_5_0 cbuffer 逐字段一致的常量缓冲区（84B 有效，96B 对齐）。
// 说明：Exposure 在原始字节码中未使用；pad 补齐到 16 字节整行，字段顺序不可调整。
struct GlassCloneConstants {
  FLOAT RefThickness = 60.0f;
  FLOAT RefFactor = 1.7f;
  FLOAT RefDispersion = 1.0f;
  FLOAT RefFresnelRange = 30.0f;
  FLOAT RefFresnelHardness = 20.0f;
  FLOAT RefFresnelFactor = 20.0f;
  FLOAT GlareRange = 0.5f;
  FLOAT GlareHardness = 0.0f;
  FLOAT GlareFactor = 40.0f;
  FLOAT GlareConvergence = 10.0f;
  FLOAT GlareOppositeFactor = 0.0f;
  FLOAT GlareAngle = 30.0f;
  FLOAT Exposure = 0.0f;
  FLOAT TintR = 0.0f;
  FLOAT TintG = 0.0f;
  FLOAT TintB = 0.0f;
  FLOAT TintA = 0.0f;
  FLOAT ShapeRadius = 0.75f;
  FLOAT ShapeRoundness = 3.0f;
  FLOAT BitmapWidth = 800.0f;
  FLOAT BitmapHeight = 500.0f;
  FLOAT pad[3] = {0.0f, 0.0f, 0.0f};
};
static_assert(sizeof(GlassCloneConstants) == 96, "cbuffer 必须与 ps_5_0 布局一致（96 字节）");

// 功能：属性索引。顺序必须与 liquid_glass_effect.cpp 的 XML、绑定表和范围表一致；
// D2D 用 XML 声明顺序把 SetValue(index) 映射到属性。
enum GlassCloneProperty : UINT32 {
  PROP_RefThickness = 0,
  PROP_RefFactor,
  PROP_RefDispersion,
  PROP_RefFresnelRange,
  PROP_RefFresnelHardness,
  PROP_RefFresnelFactor,
  PROP_GlareRange,
  PROP_GlareHardness,
  PROP_GlareFactor,
  PROP_GlareConvergence,
  PROP_GlareOppositeFactor,
  PROP_GlareAngle,
  PROP_TintR,
  PROP_TintG,
  PROP_TintB,
  PROP_TintA,
  PROP_ShapeRadius,
  PROP_ShapeRoundness,
  PROP_BitmapWidth,
  PROP_BitmapHeight,
  PROP_Count
};

class GlassCloneD2DEffect final : public ID2D1EffectImpl, public ID2D1DrawTransform {
 public:
  static HRESULT CALLBACK FactoryProc(_Outptr_ IUnknown** effect_context);
  // 功能：把 CLSID_GlassCloneEffect 注册到给定工厂；同一工厂只注册一次。
  static HRESULT Register(ID2D1Factory1* factory);

  GlassCloneD2DEffect() = default;
  ~GlassCloneD2DEffect();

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

  // 属性绑定：索引与范围集中在 cpp 的 kPropertySpecs，模板函数统一读写常量缓冲。
  template <UINT32 Property>
  static HRESULT __stdcall GetProperty(const IUnknown* effect, BYTE* data, UINT32 data_size,
                                       UINT32* actual_size);
  template <UINT32 Property>
  static HRESULT __stdcall SetProperty(IUnknown* effect, const BYTE* data, UINT32 data_size);

 private:
  HRESULT LoadPixelShader(ID2D1EffectContext* context);
  HRESULT UploadConstants();

  ULONG ref_count_ = 1;
  Microsoft::WRL::ComPtr<ID2D1EffectContext> context_;
  Microsoft::WRL::ComPtr<ID2D1DrawInfo> draw_info_;
  bool shader_loaded_ = false;
  GlassCloneConstants constants_{};
};

// 功能：进程内注册效果。factory 变化（设备重建会新建工厂）时重新注册；
// 旧工厂由静态引用持有，避免地址复用后误判为“已注册”。
HRESULT RegisterGlassCloneEffect(ID2D1Factory1* factory);

// 功能：在给定设备上下文上创建一个 GlassClone 效果实例。
// 失败：未注册或 D2D 创建失败时返回 HRESULT，并写 error。
HRESULT CreateGlassCloneEffect(ID2D1DeviceContext* context, ID2D1Effect** effect,
                               std::string* error);

}  // namespace dw::gfx
