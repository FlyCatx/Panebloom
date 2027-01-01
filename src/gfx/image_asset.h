// 图片资源加载与版本跟踪。主要接口为 Start、Stop、Request。
#pragma once

#include <windows.h>
#include <d2d1.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#include "gfx/image_decode.h"

namespace dw::gfx {

enum class ImageAssetState { kPending, kReady, kError };

// 功能：一张图片的不可变 CPU 快照。后台线程写像素后以 release 发布 state；
// UI 线程以 acquire 读取，避免读取半完成像素。
// 生命周期：调用方持有 shared_ptr；服务缓存只持弱引用。
struct ImageAsset {
  std::filesystem::path path;
  UINT max_dimension = 2048;
  uint64_t version = 0;
  std::atomic<ImageAssetState> state{ImageAssetState::kPending};
  DecodedPixels pixels;
  std::string error;
  uint64_t error_retry_after_ms = 0;

  bool ready() const { return state.load(std::memory_order_acquire) == ImageAssetState::kReady; }
  ImageAssetState status() const { return state.load(std::memory_order_acquire); }
};

// 功能：后台有界 CPU 解码，UI/图形所有者线程上传到 D2D 位图缓存。
// 结构：单工作线程串行解码；同路径请求合并；失败短 TTL；绘制只读位图。
// 线程：Request/Retry/Acquire/ReleaseTarget 在 UI 线程；Stop 等待工作线程退出。
class ImageAssetService {
 public:
  ImageAssetService() = default;
  ~ImageAssetService();
  ImageAssetService(const ImageAssetService&) = delete;
  ImageAssetService& operator=(const ImageAssetService&) = delete;

  void Start();
  void Stop();

  // 功能：请求一张图片。不在此调用中读文件或解码。
  // 参数：refresh=true 时绕过同路径缓存（文件替换或用户重新选择）。
  std::shared_ptr<ImageAsset> Request(const std::filesystem::path& path,
                                      UINT max_dimension, bool refresh = false);
  // 功能：失败项在 TTL 到期后手动重试。
  void Retry(const std::shared_ptr<ImageAsset>& asset);
  // 功能：取得当前 target 的位图；缺失时从已完成 CPU 快照上传，不访问文件。
  // 返回：未完成/失败/上传失败返回空，并写入 error（可为空）。
  Microsoft::WRL::ComPtr<ID2D1Bitmap> AcquireBitmap(const std::shared_ptr<ImageAsset>& asset,
                                                    ID2D1RenderTarget* target,
                                                    std::string* error);
  // 功能：target 即将销毁或替换时释放其位图；不触碰 CPU 快照。
  void ReleaseTarget(ID2D1RenderTarget* target);
  size_t pending_count() const;
  uint64_t upload_count() const;

 private:
  struct UploadEntry {
    Microsoft::WRL::ComPtr<ID2D1Bitmap> bitmap;
    uint64_t last_used = 0;
  };
  struct TargetCache {
    std::map<const ImageAsset*, UploadEntry> entries;
  };
  void Run();
  std::string KeyFor(const std::filesystem::path& path, UINT max_dimension) const;

  std::thread thread_;
  mutable std::mutex mutex_;
  std::condition_variable wake_;
  bool started_ = false;
  bool stop_ = false;
  std::deque<std::shared_ptr<ImageAsset>> queue_;
  std::map<std::string, std::weak_ptr<ImageAsset>> cache_;
  std::map<std::string, uint64_t> retry_after_;
  std::map<ID2D1RenderTarget*, TargetCache> targets_;
  uint64_t use_counter_ = 0;
  uint64_t upload_count_ = 0;
};

}  // namespace dw::gfx
