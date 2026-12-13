/*
 * 功能：GlassClone 液态玻璃材质合成。把监视器壁纸裁成卡片大小的来源位图，
 * 先做预置高斯模糊，再交给 GlassClone D2D 效果做折射/菲涅尔/眩光，最后烘焙
 * 成一张设备像素位图并缓存。
 * 结构：LiquidGlassSource 描述来源 BGRA 与壁纸显示方式；LiquidGlassPreset 是
 * 与克隆工程 84B 常量缓冲对应的光学预设；LiquidGlassMaterial 拥有设备上下文、
 * 效果链和输出缓存。
 * 生命周期：跟在 RenderDevice 之后创建、之前销毁；设备代次变化时释放全部 GPU
 * 资源，下一次 Render 重建。
 * 线程：只在拥有 RenderDevice 的 UI 线程调用；不读文件、不查询壁纸、不等待。
 */
#pragma once

#include <windows.h>
#include <d2d1_1.h>
#include <d3d11.h>
#include <wrl/client.h>

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace dw::gfx {

class RenderDevice;

// 功能：一张已经解码的壁纸来源，以及它在监视器物理像素中的显示矩形。
// 说明：draw_* 与监视器同坐标系；tile 为真时按 draw_width 横向/纵向重复。
// 所有权：bgra 由调用方持有，必须活到 Render 返回。
struct LiquidGlassSource {
  ID3D11Texture2D* texture = nullptr;  // 动态帧由宿主持有，仅在本次烘焙借用。
  const uint8_t* bgra = nullptr;
  uint64_t bytes = 0;
  UINT width = 0;
  UINT height = 0;
  UINT pitch = 0;
  float draw_x = 0.0f;
  float draw_y = 0.0f;
  float draw_width = 0.0f;
  float draw_height = 0.0f;
  bool tile = false;
  // 来源内容版本（壁纸文件 stamp 或动态帧 fingerprint），用于输出缓存键。
  uint64_t stamp = 0;
};

// 功能：克隆工程 GlassClone 的光学预设。长度单位为 DIP，材质内部按监视器 DPI
// 换成设备像素；折射/菲涅尔范围再按卡片短边相对克隆工程 500px 玻璃缩放。
// 默认值取自 clone_d2d.cpp 的固定常量缓冲（gGlassCB）。
struct LiquidGlassPreset {
  float blur = 7.0f;                  // 叠加在折射前的高斯模糊 sigma（DIP）
  float refraction = 60.0f;           // RefThickness（500px 参考玻璃上的 DIP）
  float refraction_factor = 1.7f;     // RefFactor
  float dispersion = 1.0f;            // RefDispersion
  float fresnel_range = 30.0f;
  float fresnel_hardness = 20.0f;
  float fresnel = 20.0f;              // RefFresnelFactor（百分比）
  float glare_range = 0.5f;
  float glare_hardness = 0.0f;
  float glare = 40.0f;                // GlareFactor（百分比）
  float glare_convergence = 10.0f;
  float glare_opposite = 0.0f;
  float glare_angle = 30.0f;
  float tint_r = 0.0f;
  float tint_g = 0.0f;
  float tint_b = 0.0f;
  float tint_alpha = 0.0f;            // 0..1
  float roundness = 3.0f;             // 超椭球指数 2..8
  // 为真时只做裁块 + 高斯模糊，不跑 GlassClone 光学效果（“高斯模糊”模式）。
  bool plain = false;
};

class LiquidGlassMaterial {
 public:
  LiquidGlassMaterial();
  ~LiquidGlassMaterial();
  LiquidGlassMaterial(const LiquidGlassMaterial&) = delete;
  LiquidGlassMaterial& operator=(const LiquidGlassMaterial&) = delete;

  // 功能：绑定设备并注册 D2D 效果；失败时 available() 为 false，调用方回退。
  bool Initialize(RenderDevice* device, std::string* error);
  void Shutdown();
  // 功能：设备重建后调用，释放效果链与输出缓存。
  void OnDeviceChanged();

  bool available() const { return available_; }
  const std::string& last_error() const { return last_error_; }

  // 功能：在 target 上绘制一张 width_dip×height_dip 的玻璃卡片。
  // 参数：monitor_rect/window_px 都是屏幕物理像素；source 给出壁纸像素与显示方式。
  // 返回：成功时卡片左上角落在 target 当前变换的原点；失败写 error 并返回 false。
  // 线程：拥有 target 的 UI 线程；不改变调用方的 D2D 目标（内部恢复）。
  bool Render(ID2D1RenderTarget* target, const RECT& monitor_rect, const RECT& window_px,
              float dpi, float width_dip, float height_dip, float radius_dip,
              const LiquidGlassSource& source, const LiquidGlassPreset& preset,
              std::string* error);
  // 功能：只烘焙卡片位图，不绘制；供需要自己控制混合（背景透明度、离屏预览）的调用方。
  // 返回：位图由材质缓存持有；调用方 ComPtr 保活。失败写 error。
  bool BakeToBitmap(const RECT& monitor_rect, const RECT& window_px, float dpi,
                    float width_dip, float height_dip, float radius_dip,
                    const LiquidGlassSource& source, const LiquidGlassPreset& preset,
                    Microsoft::WRL::ComPtr<ID2D1Bitmap1>* bitmap, float* scale,
                    std::string* error);
  // 功能：把材质烘焙出的位图回读为预乘 BGRA（只用于设置页小图预览）。
  bool ReadbackBitmap(ID2D1Bitmap1* bitmap, std::vector<uint8_t>* bgra, UINT* width,
                      UINT* height, std::string* error);

 private:
  struct CacheEntry {
    Microsoft::WRL::ComPtr<ID2D1Bitmap1> bitmap;
    uint64_t bytes = 0;
  };

  void ReleaseDeviceResources();
  bool EnsureContext(std::string* error);
  bool BuildCrop(const LiquidGlassSource& source, int card_x, int card_y, int width_px,
                 int height_px, std::string* error);
  bool Bake(ID2D1Bitmap1* gpu_crop, const LiquidGlassPreset& preset, float scale, int width_px, int height_px,
            float radius_dip, Microsoft::WRL::ComPtr<ID2D1Bitmap1>* baked,
            std::string* error);
  static std::wstring CacheKey(const LiquidGlassSource& source, const LiquidGlassPreset& preset,
                               float scale, int width_px, int height_px, float radius_dip,
                               int card_x, int card_y);
  bool EvictFor(uint64_t incoming_bytes);
  void DrawCached(ID2D1RenderTarget* target, ID2D1Bitmap1* bitmap, float scale);

  RenderDevice* device_ = nullptr;
  uint64_t generation_ = 0;
  bool available_ = false;
  std::string last_error_;
  Microsoft::WRL::ComPtr<ID2D1DeviceContext> context_;
  Microsoft::WRL::ComPtr<ID2D1Effect> blur_;
  Microsoft::WRL::ComPtr<ID2D1Effect> glass_;
  std::vector<uint8_t> crop_;
  std::map<std::wstring, CacheEntry> cache_;
  uint64_t cache_bytes_ = 0;
  uint64_t cache_budget_ = 32ull * 1024ull * 1024ull;
};

}  // namespace dw::gfx
