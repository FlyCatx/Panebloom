// 壁纸缓存、模糊和玻璃材质。主要接口为 ComputeGlassEdgeWeights、ComputeWallpaperLayout、Initialize。
#pragma once

#include <windows.h>
#include <d2d1_1.h>
#include <d2d1effects.h>
#include <wrl/client.h>

#include <cstdint>
#include <array>
#include <filesystem>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "gfx/glass_params.h"
#include "gfx/liquid_glass.h"
#include "gfx/wallpaper_source.h"

#include "gfx/glass_preview.h"
#include "gfx/wallpaper_host.h"

namespace dw::gfx {

// 功能：光源方向作用到四条边法线的权重（0..1）。角度 0° 表示光来自右侧，
// 90° 来自下方（屏幕坐标 y 向下）。用于边缘方向高光，而不是固定水平线。
struct GlassEdgeWeights {
  float left = 0.0f;
  float right = 0.0f;
  float top = 0.0f;
  float bottom = 0.0f;
};
GlassEdgeWeights ComputeGlassEdgeWeights(float angle_degrees);

// 功能：壁纸在监视器物理像素里的显示矩形。tile 为真时按 width/height 重复。
struct WallpaperLayout {
  float x = 0.0f;
  float y = 0.0f;
  float width = 0.0f;
  float height = 0.0f;
  bool tile = false;
};
WallpaperLayout ComputeWallpaperLayout(const WallpaperMonitor& monitor,
                                       const WallpaperImage& image,
                                       const std::vector<WallpaperMonitor>& monitors);

class RenderDevice;
class WallpaperSourceWorker;
class WallpaperFrameCapturer;

// 功能：读取 Windows 桌面壁纸，后台查询/解码，设备线程合成与模糊，缓存可直接
// 绘制的 D2D 位图。
// 结构：来源内容键由监视器几何、显示方式、DPI、来源文件版本、模糊参数和设备代次
// 组成；Prepare 按内容键复用，不因查询序号变化重建；绘制只取只读位图引用。
// 动态壁纸：UpdateLiveWallpaper 从壁纸宿主获取纹理，兼容帧上传一次并共享。
// 宿主不存在或失败时保留静态壁纸路径。
// 线程：Initialize/Prepare/Draw/UpdateLiveWallpaper/Shutdown/OnDeviceChanged
// 只在 UI 线程调用。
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
  bool Prepare(const std::vector<RECT>* visible=nullptr);
  bool settled() const;
  bool available() const { return status_ == "active" || live_active_; }

  // 功能：推进动态壁纸来源（Wallpaper Engine 等桌面壁纸宿主窗口）。内部按
  // 固定间隔节流，只抓取壁纸窗口而不是整屏；失败自动退避并回退静态壁纸。
  // 返回：本拍产生新壁纸帧（玻璃需要重绘）时为 true。
  // 线程：拥有 RenderDevice 的 UI 线程；不进入逐帧绘制回调。
  bool UpdateLiveWallpaper(const std::vector<RECT>& visible);
  bool live_active() const { return live_active_; }
  const char* live_status_code() const { return live_status_.c_str(); }
  const char* live_error() const { return live_error_.c_str(); }
  size_t active_sessions() const { return sessions_.size(); }
  uint64_t live_frame_count() const { return live_frame_count_; }
  // 功能：验收诊断：检测动态壁纸宿主、抓取一帧并写出 PNG 与说明。不改变
  // 产品运行路径；只在 UI 线程、设备可用时调用。
  bool CaptureLiveDiagnostics(const std::filesystem::path& directory,
                              std::string* error) const;

  // 功能：在目标上直接绘制窗口覆盖区域的壁纸切片。
  // 线程：拥有 target 的 UI 线程；不查询、不解码、不等待、不写文件。
  void PrepareWindowBlur(const RECT& area);
  bool Draw(ID2D1RenderTarget* target, const RECT& window_px, float dpi,
            std::string* error, float opacity=1.f, bool live_only=false);

  // 功能：独立 2x2 液态玻璃预览的真实折射。只在设备上下文可用时执行
  // 裁剪 → 高斯 → GlassClone 光学着色；失败返回 false 由调用方回退普通壁纸。
  // 输入仅系统壁纸缓存；不捕获桌面、不使用私有 DWM 入口。
  using GlassParams = dw::gfx::GlassParams;
  // 功能：在绘制事务开始前准备卡片材质；返回可直接合成的位图。
  Microsoft::WRL::ComPtr<ID2D1Bitmap1> PrepareGlass(const RECT& window_px, float dpi,
                     float radius_dip, const GlassParams& params, std::string* error,
                     ui::Color fill={0,0,0,0}) const;
  bool DrawGlass(ID2D1RenderTarget* target, const RECT& window_px, float dpi,
                 float card_width_dip, float card_height_dip, float radius_dip,
                 const GlassParams& params, std::string* error) const;
  // 宽高为物理像素，圆角为 DIP。仅在设备线程生成并复用预览资源。
  bool RenderGlassPreview(int width, int height, float radius, float dpi,
                          GlassPreviewPattern pattern, const GlassParams& params,
                          GlassPreviewFrame* output, std::string* error) const;

  void SetGlassEdgeStyle(ui::GlassEdgeStyle style) { glass_edge_ = style; }
  bool glass_supported() const { return glass_supported_; }
  bool glass_csharp_used() const { return glass_csharp_used_; }
  bool glass_native_used() const { return glass_native_used_; }
  const char* glass_backend() const { return glass_backend_.c_str(); }

  const char* status_code() const { return status_.c_str(); }
  uint64_t build_count() const { return build_count_; }
  uint64_t resident_bytes() const { return resident_bytes_; }

  // 功能：验收用合成来源，绕过后台线程；生产调用不设置。
  void SetSourceForTesting(WallpaperSource source);
  // 功能：验收用动态壁纸帧注入。跳过窗口抓取，只把 BGRA 帧当作最近动态壁纸帧，
  // 用于验证“帧 → C# 玻璃采样 → 组件像素”的渲染链路；生产路径不调用。
  bool InjectLiveFrameForTesting(const std::vector<uint8_t>& bgra, UINT width, UINT height);

 private:
  struct BackdropEntry {
    RECT rect{};
    std::wstring key;
    Microsoft::WRL::ComPtr<ID2D1Bitmap> bitmap;
    // 未模糊的合成源，只供原生玻璃裁剪/高斯使用；普通背景仍读 bitmap。
    Microsoft::WRL::ComPtr<ID2D1Bitmap1> source;
    uint64_t bytes = 0;
    uint64_t last_used = 0;
  };

  std::wstring TextureKey(const WallpaperMonitor& monitor) const;
  const WallpaperImage* FindImage(const WallpaperMonitor& monitor) const;
  // 功能：动态壁纸帧按监视器物理矩形索引；同一时刻只保留最新一帧。
  struct LiveFrame {
    std::shared_ptr<const WallpaperImage> image;
    uint64_t fingerprint = 0;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
    Microsoft::WRL::ComPtr<ID2D1Bitmap> blurred;
  };
  std::wstring LiveMonitorKey(const RECT& rect) const;
  const WallpaperImage* FindLiveImage(const WallpaperMonitor& monitor) const;
  bool PrepareLiveBlur(const WallpaperMonitor& monitor, LiveFrame* frame);
  struct CaptureSession {
  std::unique_ptr<WallpaperFrameCapturer> live_capturer_;
  HWND fallback_window_ = nullptr;
  int64_t first_frame_deadline_ = 0;
  std::unique_ptr<WallpaperPrintStream> print_stream_;
  HWND printed_window_ = nullptr;
  unsigned live_capture_failures_ = 0;

  // 后台抓取只持有 HWND 与自己的结果，不访问设备或 WallpaperBackdrop。
  HWND live_window_ = nullptr;
  RECT live_monitor_rect_{};
  int64_t live_last_capture_ms_ = 0, live_next_retry_ms_ = 0;
  };
  std::map<std::wstring,CaptureSession> sessions_;
  const RECT* polling_rect_ = nullptr;
  bool PollMonitor();
  void SwapSession(CaptureSession& s);
  bool OpenLiveCapture();
  void CloseLiveCapture();
  // 功能：同一失败原因只记录一次，避免无宿主时每个定时器都写日志。
  void LogLiveError(const char* event, const std::string& message);
  bool BuildTexture(const WallpaperMonitor& monitor, const WallpaperImage& image,
                    BackdropEntry* entry, std::string* error, bool trace_build = true,
                    ID3D11Texture2D* gpu = nullptr);
  bool ApplySource(WallpaperSource source);
  bool EvictFor(uint64_t incoming_bytes);
  static uint64_t EstimateBytes(const RECT& rect);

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
  // 普通背景和原生玻璃各持有一份源/模糊纹理；预算按两块纹理估算。
  uint64_t budget_bytes_ = 96ull * 1024ull * 1024ull;
  std::function<void()> completion_;
  std::unique_ptr<WallpaperSourceWorker> worker_;
  WallpaperSource source_;
  std::vector<WallpaperMonitor> monitors_;
  std::map<std::wstring, std::shared_ptr<BackdropEntry>> textures_;
  std::vector<std::wstring> active_keys_;
  mutable bool glass_supported_ = false;
  mutable bool glass_csharp_used_ = false;
  mutable bool glass_native_used_ = false;
  mutable std::string glass_backend_ = "wallpaper";
  // 当前调试版 GlassClone 材质：组件背景与设置页预览共用同一实现。
  ui::GlassEdgeStyle glass_edge_;
  mutable LiquidGlassMaterial liquid_glass_;
  // 仅缓存当前未折射的底图，参数调整复用底图，材质缓存按样张版本区分。
  mutable Microsoft::WRL::ComPtr<ID2D1Bitmap1> preview_source_;
  mutable uint64_t preview_stamp_ = 0;
  mutable std::wstring glass_preview_key_;
  mutable std::vector<uint8_t> glass_preview_bgra_;
  // 动态壁纸：宿主会话、最近帧与诊断状态。只在 UI 线程访问。
  std::unique_ptr<WallpaperFrameCapturer> live_capturer_;
  HWND fallback_window_ = nullptr;
  int64_t first_frame_deadline_ = 0;
  std::unique_ptr<WallpaperPrintStream> print_stream_;
  HWND printed_window_ = nullptr;
  unsigned live_capture_failures_ = 0;

  // 后台抓取只持有 HWND 与自己的结果，不访问设备或 WallpaperBackdrop。
  HWND live_window_ = nullptr;
  RECT live_monitor_rect_{};
  std::map<std::wstring, LiveFrame> live_frames_;
  std::string live_status_ = "static";
  std::string live_error_;
  std::string live_last_logged_error_;
  bool live_active_ = false;
  uint64_t live_frame_count_ = 0;
  uint64_t live_stamp_ = 0;
  int64_t live_last_capture_ms_ = 0;
  int64_t live_next_retry_ms_ = 0;
};

}  // namespace dw::gfx
