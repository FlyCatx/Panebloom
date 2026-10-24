/*
 * 功能：在后台线程查询系统壁纸并解码为有界 CPU 像素。
 * 结构：WallpaperSourceWorker 合并请求、保留最新完成结果；WallpaperImage 按来源
 * 文件版本缓存，跨监视器共享。这里不创建 D3D/D2D 资源，也不写缓存文件。
 * 主要函数：Run、Build、LoadImage；QueryWallpaperMonitors 只读公开 API。
 * 生命周期：Stop 期间不再发布结果；析构等待线程退出。
 */
#include "gfx/wallpaper_source.h"

#include <d2d1.h>
#include <shellscalingapi.h>
#include <shobjidl_core.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <set>
#include <utility>

#include "common/path.h"
#include "common/strings.h"
#include "common/time_util.h"
#include "gfx/image_decode.h"

namespace dw::gfx {
namespace {

using Microsoft::WRL::ComPtr;

constexpr UINT kWallpaperMaxDimension = 2048;
constexpr uint64_t kWallpaperMaxPixels = 4ull * 1024ull * 1024ull;
constexpr uint64_t kWallpaperCacheBytes = 64ull * 1024ull * 1024ull;
constexpr uint64_t kFailedRetryMs = 30ull * 1000ull;

std::wstring MakeMonitorKey(const WallpaperMonitor& monitor) {
  std::wstring key = monitor.wallpaper + L"|" + std::to_wstring(monitor.position) + L"|" +
                     std::to_wstring(monitor.background) + L"|" +
                     std::to_wstring(monitor.rect.left) + L"," +
                     std::to_wstring(monitor.rect.top) + L"," +
                     std::to_wstring(monitor.rect.right) + L"," +
                     std::to_wstring(monitor.rect.bottom) + L"|" +
                     std::to_wstring(monitor.dpi);
  if (!monitor.wallpaper.empty()) {
    const std::filesystem::path path(monitor.wallpaper);
    key += L"|" + std::to_wstring(path::FileModifiedTime(path)) + L"|" +
           std::to_wstring(path::FileSize(path));
  }
  return key;
}

// 功能：读取每台监视器的壁纸来源。只使用公开 IDesktopWallpaper；失败时回退到
// SPI_GETDESKWALLPAPER 的主屏壁纸。调用线程必须已初始化 COM。
bool QueryWallpaperMonitors(std::vector<WallpaperMonitor>* monitors, std::string* error) {
  if (!monitors) return false;
  monitors->clear();
  ComPtr<IDesktopWallpaper> desktop;
  const HRESULT created = CoCreateInstance(CLSID_DesktopWallpaper, nullptr, CLSCTX_ALL,
                                           IID_PPV_ARGS(&desktop));
  if (FAILED(created) || !desktop) {
    wchar_t path[MAX_PATH * 4] = {};
    if (SystemParametersInfoW(SPI_GETDESKWALLPAPER, static_cast<UINT>(std::size(path)), path,
                              0)) {
      WallpaperMonitor monitor;
      monitor.rect = RECT{0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
      monitor.dpi = GetDpiForSystem();
      monitor.wallpaper = path;
      monitor.position = 4;  // FILL
      monitor.background = RGB(0, 0, 0);
      monitor.key = MakeMonitorKey(monitor);
      monitors->push_back(std::move(monitor));
      return true;
    }
    if (error) *error = "IDesktopWallpaper is unavailable";
    return false;
  }
  DESKTOP_WALLPAPER_POSITION desktop_position = DWPOS_FILL;
  desktop->GetPosition(&desktop_position);
  const int position = static_cast<int>(desktop_position);
  COLORREF background = RGB(0, 0, 0);
  desktop->GetBackgroundColor(&background);
  UINT count = 0;
  if (FAILED(desktop->GetMonitorDevicePathCount(&count)) || count == 0 || count > 32) {
    if (error) *error = "no desktop monitors";
    return false;
  }
  for (UINT i = 0; i < count; ++i) {
    LPWSTR device_id = nullptr;
    if (FAILED(desktop->GetMonitorDevicePathAt(i, &device_id)) || !device_id) continue;
    RECT rect{};
    if (FAILED(desktop->GetMonitorRECT(device_id, &rect)) || rect.right <= rect.left ||
        rect.bottom <= rect.top) {
      CoTaskMemFree(device_id);
      continue;
    }
    LPWSTR wallpaper = nullptr;
    desktop->GetWallpaper(device_id, &wallpaper);
    WallpaperMonitor monitor;
    monitor.rect = rect;
    monitor.device_path = device_id;
    if (wallpaper) {
      monitor.wallpaper = wallpaper;
      CoTaskMemFree(wallpaper);
    }
    monitor.position = position;
    monitor.background = background;
    HMONITOR handle = MonitorFromRect(&rect, MONITOR_DEFAULTTONEAREST);
    UINT dpi_x = 96;
    UINT dpi_y = 96;
    if (handle && SUCCEEDED(GetDpiForMonitor(handle, MDT_EFFECTIVE_DPI, &dpi_x, &dpi_y))) {
      monitor.dpi = dpi_x;
    } else {
      monitor.dpi = GetDpiForSystem();
    }
    monitor.key = MakeMonitorKey(monitor);
    monitors->push_back(std::move(monitor));
    CoTaskMemFree(device_id);
  }
  return !monitors->empty();
}

}  // namespace

WallpaperSourceWorker::~WallpaperSourceWorker() { Stop(); }

void WallpaperSourceWorker::Start() {
  if (started_) return;
  started_ = true;
  stop_ = false;
  thread_ = std::thread([this] { Run(); });
}

void WallpaperSourceWorker::Stop() {
  if (!started_) return;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    stop_ = true;
  }
  wake_.notify_all();
  if (thread_.joinable()) thread_.join();
  {
    std::lock_guard<std::mutex> lock(mutex_);
    started_ = false;
    has_result_ = false;
    pending_ = false;
    retry_failed_ = false;
    completion_ = nullptr;
    result_ = WallpaperSource{};
  }
  cache_.clear();
  cache_bytes_ = 0;
}

void WallpaperSourceWorker::SetCompletionCallback(std::function<void()> callback) {
  std::lock_guard<std::mutex> lock(mutex_);
  completion_ = std::move(callback);
}

void WallpaperSourceWorker::Request(uint64_t request_id) {
  if (!started_) return;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    pending_ = true;
    pending_id_ = request_id;
  }
  wake_.notify_one();
}

void WallpaperSourceWorker::RetryFailed() {
  if (!started_) return;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    retry_failed_ = true;
  }
  wake_.notify_one();
}

bool WallpaperSourceWorker::Take(WallpaperSource* result) {
  if (!result) return false;
  std::lock_guard<std::mutex> lock(mutex_);
  // 只接受比已读结果更新的完成；慢的旧查询不能覆盖新结果。
  if (!has_result_ || result_.request_id <= last_taken_) return false;
  *result = result_;
  last_taken_ = result_.request_id;
  return true;
}

bool WallpaperSourceWorker::EvictFor(uint64_t incoming_bytes,
                                     const std::wstring& current_key) {
  if (cache_bytes_ + incoming_bytes <= kWallpaperCacheBytes) return true;
  while (cache_bytes_ + incoming_bytes > kWallpaperCacheBytes) {
    auto victim = cache_.end();
    for (auto it = cache_.begin(); it != cache_.end(); ++it) {
      if (it->first == current_key) continue;
      if (victim == cache_.end() || it->second.last_used < victim->second.last_used) {
        victim = it;
      }
    }
    if (victim == cache_.end()) return false;
    cache_bytes_ -= std::min(cache_bytes_, victim->second.bytes);
    cache_.erase(victim);
  }
  return true;
}

std::shared_ptr<const WallpaperImage> WallpaperSourceWorker::LoadImage(
    IWICImagingFactory* wic, const std::wstring& path, bool force_retry,
    std::string* error) {
  const std::filesystem::path file(path);
  const uint64_t stamp = path::FileModifiedTime(file);
  const std::wstring key =
      path + L"|" + std::to_wstring(stamp) + L"|" + std::to_wstring(path::FileSize(file));
  const uint64_t now = static_cast<uint64_t>(NowUnixMs());
  auto cached = cache_.find(key);
  if (cached != cache_.end()) {
    cached->second.last_used = ++cache_clock_;
    const bool failed = !cached->second.image->error.empty();
    // 成功项直接复用；失败项在短 TTL 内保持错误，TTL 到期或手动重试后重新解码。
    if (!failed) return cached->second.image;
    if (!force_retry && now < cached->second.retry_after_ms) {
      return cached->second.image;
    }
    cache_bytes_ -= std::min(cache_bytes_, cached->second.bytes);
    cache_.erase(cached);
  }
  auto image = std::make_shared<WallpaperImage>();
  image->path = path;
  image->stamp = stamp;
  DecodedPixels decoded;
  std::string decode_error;
  uint64_t retry_after = 0;
  if (!DecodeImageToBgraScaled(wic, file, kWallpaperMaxDimension, kWallpaperMaxPixels,
                               &decoded, &decode_error)) {
    image->error = decode_error;
    if (error) *error = decode_error;
    retry_after = now + kFailedRetryMs;
  } else {
    image->width = decoded.width;
    image->height = decoded.height;
    image->pitch = decoded.pitch;
    image->bgra = std::move(decoded.bgra);
  }
  const uint64_t bytes =
      image->error.empty()
          ? static_cast<uint64_t>(image->pitch) * static_cast<uint64_t>(image->height)
          : 0;
  if (bytes > kWallpaperCacheBytes || !EvictFor(bytes, key)) {
    // 单张图片已超过总预算或没有可淘汰项：不缓存，返回带错误的快照。
    image->error = "wallpaper image exceeds the cache budget";
    if (error) *error = image->error;
    return image;
  }
  std::shared_ptr<const WallpaperImage> stored = image;
  CacheEntry entry;
  entry.image = stored;
  entry.bytes = bytes;
  entry.last_used = ++cache_clock_;
  entry.retry_after_ms = retry_after;
  cache_bytes_ += bytes;
  cache_[key] = std::move(entry);
  return stored;
}

WallpaperSource WallpaperSourceWorker::Build(uint64_t request_id, bool force_retry) {
  WallpaperSource source;
  source.request_id = request_id;
  // Run 初始化 COM 失败时直接发布可见错误，不留下 pending。
  if (!com_ok_) {
    source.ok = false;
    source.error = "COM initialization failed in wallpaper worker";
    return source;
  }
  std::string query_error;
  if (!QueryWallpaperMonitors(&source.monitors, &query_error)) {
    source.ok = false;
    source.error = query_error;
    return source;
  }
  source.ok = true;
  ComPtr<IWICImagingFactory> wic;
  const HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                      IID_PPV_ARGS(&wic));
  if (FAILED(hr) || !wic) {
    source.ok = false;
    source.error = "WIC factory is unavailable";
    return source;
  }
  std::set<const WallpaperImage*> seen;
  std::string decode_error;
  for (const auto& monitor : source.monitors) {
    if (monitor.wallpaper.empty()) continue;
    auto image = LoadImage(wic.Get(), monitor.wallpaper, force_retry, &decode_error);
    if (image && seen.insert(image.get()).second) source.images.push_back(image);
  }
  return source;
}

void WallpaperSourceWorker::Run() {
  const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  const bool owns_com = SUCCEEDED(com);
  com_ok_ = owns_com;
  for (;;) {
    uint64_t request_id = 0;
    bool force_retry = false;
    {
      std::unique_lock<std::mutex> lock(mutex_);
      wake_.wait(lock, [this] { return stop_ || pending_; });
      if (stop_) break;
      request_id = pending_id_;
      pending_ = false;
      force_retry = retry_failed_;
      retry_failed_ = false;
    }
    WallpaperSource built = Build(request_id, force_retry);
    std::function<void()> notify;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (stop_) break;
      // 单槽只保留最新完成结果；更新一代覆盖旧一代。
      if (!has_result_ || built.request_id > result_.request_id) {
        result_ = std::move(built);
        has_result_ = true;
        notify = completion_;
      }
    }
    // 在锁外通知；宿主只投递合并消息，不在此线程做渲染或文件操作。
    if (notify) notify();
  }
  com_ok_ = false;
  if (owns_com) CoUninitialize();
}

}  // namespace dw::gfx
