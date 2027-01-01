// 系统壁纸查询和后台解码。主要接口为 Start、Stop、Request。
#pragma once

#include <windows.h>
#include <wincodec.h>

#include <condition_variable>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace dw::gfx {

// 功能：一次壁纸来源查询的监视器描述。key 包含来源文件版本、显示方式、
// 监视器矩形和 DPI，用于缓存失效。
struct WallpaperMonitor {
  RECT rect{};
  UINT dpi = 96;
  std::wstring device_path;
  std::wstring wallpaper;
  int position = 10;  // DESKTOP_WALLPAPER_POSITION_*
  COLORREF background = RGB(0, 0, 0);
  std::wstring key;
};

// 功能：后台解码后的壁纸像素（32bpp PBGRA），按来源路径共享给跨屏监视器。
struct WallpaperImage {
  std::wstring path;
  uint64_t stamp = 0;
  UINT width = 0;
  UINT height = 0;
  UINT pitch = 0;
  std::vector<uint8_t> bgra;
  std::string error;
};

struct WallpaperSource {
  uint64_t request_id = 0;
  bool ok = false;
  std::string error;
  std::vector<WallpaperMonitor> monitors;
  std::vector<std::shared_ptr<const WallpaperImage>> images;
};

// 功能：在独立线程查询 IDesktopWallpaper 并用 WIC 解码壁纸为有界 CPU 像素。
// 结构：请求合并为最新一代；完成结果放在单槽，UI 线程调用 Take 取走。
// 线程：Start/Stop/Request/Take 由 UI 线程调用；Run 内部初始化 MTA COM。
// 生命周期：Stop 会等待当前解码返回；Stop 后不再发布新结果。
class WallpaperSourceWorker {
 public:
  WallpaperSourceWorker() = default;
  ~WallpaperSourceWorker();
  WallpaperSourceWorker(const WallpaperSourceWorker&) = delete;
  WallpaperSourceWorker& operator=(const WallpaperSourceWorker&) = delete;

  void Start();
  void Stop();
  // 请求一次刷新；连续请求只保留最新 request_id，不排队解码旧快照。
  void Request(uint64_t request_id);
  // 清除失败缓存，让下一次请求重新解码（手动重试）。
  void RetryFailed();
  // 功能：完成回调在发布结果后触发；回调不得在内部直接做重活。
  void SetCompletionCallback(std::function<void()> callback);
  // 返回尚未取走且比上次更新的完成结果；旧完成不会覆盖新结果。
  bool Take(WallpaperSource* result);

 private:
  struct CacheEntry {
    std::shared_ptr<const WallpaperImage> image;
    uint64_t bytes = 0;
    uint64_t last_used = 0;
    uint64_t retry_after_ms = 0;
  };
  void Run();
  WallpaperSource Build(uint64_t request_id, bool force_retry);
  std::shared_ptr<const WallpaperImage> LoadImage(
      IWICImagingFactory* wic, const std::wstring& path, bool force_retry,
      std::string* error);
  bool EvictFor(uint64_t incoming_bytes, const std::wstring& current_key);

  std::thread thread_;
  std::mutex mutex_;
  std::condition_variable wake_;
  bool started_ = false;
  bool stop_ = false;
  bool com_ok_ = false;
  bool pending_ = false;
  bool retry_failed_ = false;
  uint64_t pending_id_ = 0;
  bool has_result_ = false;
  uint64_t last_taken_ = 0;
  std::function<void()> completion_;
  WallpaperSource result_;
  // 只在工作线程访问；Stop 成功 join 后才销毁。
  std::map<std::wstring, CacheEntry> cache_;
  uint64_t cache_bytes_ = 0;
  uint64_t cache_clock_ = 0;
};

}  // namespace dw::gfx
