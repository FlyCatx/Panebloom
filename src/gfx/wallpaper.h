#pragma once

#include <windows.h>
#include <d2d1_1.h>
#include <d2d1effects.h>
#include <wrl/client.h>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "gfx/wallpaper_source.h"

namespace dw::gfx {

class RenderDevice;
class WallpaperSourceWorker;

// 功能：读取 Windows 桌面壁纸，后台查询/解码，设备线程合成与模糊，缓存可直接
// 绘制的 D2D 位图。
// 结构：来源内容键由监视器几何、显示方式、DPI、来源文件版本、模糊参数和设备代次
// 组成；Prepare 按内容键复用，不因查询序号变化重建；绘制只取只读位图引用。
// 线程：Initialize/Prepare/Draw/Shutdown/OnDeviceChanged 只在 UI 线程调用。
class WallpaperBackdrop {
 public:
  WallpaperBackdrop();
  ~WallpaperBackdrop();
  WallpaperBackdrop(const WallpaperBackdrop&) = delete;
  WallpaperBackdrop& operator=(const WallpaperBackdrop&) = delete;

  void Initialize(RenderDevice* device);
  void Shutdown();
  void OnDeviceChanged();
  void Invalidate() { needs_refresh_ = true; }
  void SetCompletionCallback(std::function<void()> callback);
  // 功能：清除失败解码缓存并立即发起一次重新查询（用户手动重试）。
  void RetryNow();

  // 功能：推进后台来源并核对当前内容键。只构建缺失键，旧可用帧保留到退休。
  // 返回：有新的可绘制位图或来源变化时为 true。
  bool Prepare();
  bool settled() const;
  bool available() const { return status_ == "active"; }

  // 功能：在目标上直接绘制窗口覆盖区域的壁纸切片。
  // 线程：拥有 target 的 UI 线程；不查询、不解码、不等待、不写文件。
  bool Draw(ID2D1RenderTarget* target, const RECT& window_px, float dpi,
            std::string* error) const;

  // 功能：独立 2x2 液态玻璃预览的真实折射。只在设备上下文可用时执行
  // DisplacementMap + 分通道色散 + 模糊；失败返回 false 由调用方回退普通壁纸。
  // 输入仅系统壁纸缓存；不捕获桌面、不使用私有 DWM 入口。缓存按卡片像素尺寸、
  // 圆角、设备代次复用位移图。
  struct GlassParams {
    float blur = 0.0f;
    float refraction = 10.0f;
    float dispersion = 1.5f;
    float tint = 0.18f;
    float highlight = 0.55f;
    float light_angle = 45.0f;
  };
  bool DrawGlass(ID2D1RenderTarget* target, const RECT& window_px, float dpi,
                 float card_width_dip, float card_height_dip, float radius_dip,
                 const GlassParams& params, std::string* error) const;
  bool glass_supported() const { return glass_supported_; }

  const char* status_code() const { return status_.c_str(); }
  uint64_t build_count() const { return build_count_; }
  uint64_t resident_bytes() const { return resident_bytes_; }

  // 功能：验收用合成来源，绕过后台线程；生产调用不设置。
  void SetSourceForTesting(WallpaperSource source);

 private:
  struct BackdropEntry {
    RECT rect{};
    std::wstring key;
    Microsoft::WRL::ComPtr<ID2D1Bitmap> bitmap;
    uint64_t bytes = 0;
    uint64_t last_used = 0;
  };

  std::wstring TextureKey(const WallpaperMonitor& monitor) const;
  const WallpaperImage* FindImage(const WallpaperMonitor& monitor) const;
  bool BuildTexture(const WallpaperMonitor& monitor, const WallpaperImage& image,
                    BackdropEntry* entry, std::string* error);
  void ApplySource(WallpaperSource source);
  bool EvictFor(uint64_t incoming_bytes);
  static uint64_t EstimateBytes(const RECT& rect);
  bool EnsureGlassMap(ID2D1DeviceContext* context, UINT width, UINT height, float radius_px,
                      float max_shift_px) const;

  RenderDevice* device_ = nullptr;
  std::string status_ = "disabled";
  std::string last_error_;
  bool initialized_ = false;
  bool needs_refresh_ = false;
  bool testing_source_ = false;
  uint64_t device_generation_ = 0;
  uint64_t last_request_ms_ = 0;
  uint64_t next_request_id_ = 0;
  uint64_t applied_request_id_ = 0;
  bool source_applied_ = false;
  uint64_t use_counter_ = 0;
  uint64_t build_count_ = 0;
  uint64_t resident_bytes_ = 0;
  uint64_t budget_bytes_ = 48ull * 1024ull * 1024ull;
  std::function<void()> completion_;
  std::unique_ptr<WallpaperSourceWorker> worker_;
  WallpaperSource source_;
  std::vector<WallpaperMonitor> monitors_;
  std::map<std::wstring, std::shared_ptr<BackdropEntry>> textures_;
  std::vector<std::wstring> active_keys_;
  mutable Microsoft::WRL::ComPtr<ID2D1Bitmap1> glass_map_;
  mutable Microsoft::WRL::ComPtr<ID2D1DeviceContext> glass_context_;
  mutable UINT glass_map_width_ = 0;
  mutable UINT glass_map_height_ = 0;
  mutable float glass_map_radius_ = 0.0f;
  mutable float glass_map_shift_ = 0.0f;
  mutable uint64_t glass_map_generation_ = 0;
  mutable bool glass_supported_ = false;
};

}  // namespace dw::gfx
