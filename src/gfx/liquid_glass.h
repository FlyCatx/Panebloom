// UI 线程的壁纸裁块、模糊和贝塞尔边缘光学效果。设备变化时丢弃所有位图和效果。
#pragma once

#include <windows.h>
#include <d2d1_1.h>
#include <d3d11.h>
#include <wrl/client.h>

#include <algorithm>
#include <cstdint>
#include <map>
#include <string>
#include <vector>
#include "ui/tokens.h"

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

// 长度按 DIP 输入，折射强度不影响边缘带宽。保留现有配置的数值范围。
struct LiquidGlassPreset {
  float blur = 5.f;
  ui::GlassEdgeStyle edge;
  ui::Color fill{0,0,0,0};  // 可选底色，先着色再绘边，默认由组件自行合成底板。
  float band_dip = 18.f;
  float refraction = 20.f;
  float refraction_factor = 1.7f;
  float dispersion = 1.f;
  float fresnel = .5f;
  float glare = .5f;
  float glare_angle = 30.f;
  bool plain = false;
};

// 短边和圆角已经是像素，只有绝对上限需要乘 DPI。在内缩圆角收至一点前平滑归零。
inline float GlassBandPx(float short_px, float radius_px, float scale, float band_dip = 18.f) {
  return std::min({short_px * .145f, radius_px * .84f, std::clamp(band_dip,16.f,20.f) * scale});
}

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
  // 返回：调用方 ComPtr 保活；动态位图在两帧后可复用，不能作为长期快照。失败写 error。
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
    uint64_t stamp = 0;
    uint64_t used = 0;
    Microsoft::WRL::ComPtr<ID2D1Bitmap1> previous;  // 动态帧双缓冲，下一帧不能改写当前位图。
  };

  void ReleaseDeviceResources();
  bool EnsureContext(std::string* error);
  bool BuildCrop(const LiquidGlassSource& source, int card_x, int card_y, int width_px,
                 int height_px, std::string* error);
  bool Bake(ID2D1Bitmap1* gpu_crop, const LiquidGlassPreset& preset, float scale, int width_px, int height_px,
            float radius_dip, int pad, Microsoft::WRL::ComPtr<ID2D1Bitmap1>* baked,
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
  uint64_t sequence_ = 0;
  Microsoft::WRL::ComPtr<ID3D11Texture2D> live_crop_;
  uint64_t cache_bytes_ = 0;
  uint64_t cache_budget_ = 32ull * 1024ull * 1024ull;
};

}  // namespace dw::gfx
