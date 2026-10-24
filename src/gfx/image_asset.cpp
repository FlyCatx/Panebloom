/*
 * 功能：图片资源的后台解码、失败 TTL 和目标绑定上传缓存。
 * 结构：单工作线程从队列取 ImageAsset，WIC 解码到有界 CPU 像素；UI 线程在
 * AcquireBitmap 中把已完成像素上传为 ID2D1Bitmap。绘制路径不 stat、不解码。
 * 主要函数：Request、Run、AcquireBitmap、ReleaseTarget。
 * 生命周期：ImageAsset 由调用方 shared_ptr 持有；服务只缓存弱引用。
 * 线程：工作线程只写 CPU 快照；D2D 位图只在拥有 target 的线程创建/释放。
 */
#include "gfx/image_asset.h"

#include <d2d1helper.h>

#include <algorithm>

#include "common/path.h"
#include "common/strings.h"
#include "common/time_util.h"

namespace dw::gfx {
namespace {

constexpr uint64_t kImageFailRetryMs = 2000;
constexpr size_t kMaxQueuedRequests = 64;
constexpr uint64_t kMaxUploadsPerTarget = 64;

}  // namespace

ImageAssetService::~ImageAssetService() { Stop(); }

void ImageAssetService::Start() {
  if (started_) return;
  started_ = true;
  stop_ = false;
  thread_ = std::thread([this] { Run(); });
}

void ImageAssetService::Stop() {
  if (!started_) return;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    stop_ = true;
  }
  wake_.notify_all();
  if (thread_.joinable()) thread_.join();
  std::lock_guard<std::mutex> lock(mutex_);
  started_ = false;
  queue_.clear();
  targets_.clear();
  cache_.clear();
  retry_after_.clear();
}

std::string ImageAssetService::KeyFor(const std::filesystem::path& path,
                                      UINT max_dimension) const {
  return path.string() + "|" + std::to_string(max_dimension);
}

std::shared_ptr<ImageAsset> ImageAssetService::Request(const std::filesystem::path& path,
                                                       UINT max_dimension, bool refresh) {
  const uint64_t now = static_cast<uint64_t>(NowUnixMs());
  std::lock_guard<std::mutex> lock(mutex_);
  const std::string key = KeyFor(path, max_dimension);
  if (!refresh) {
    auto cached = cache_.find(key);
    if (cached != cache_.end()) {
      if (auto asset = cached->second.lock()) {
        const bool failed = asset->status() == ImageAssetState::kError;
        const bool retry_due = failed && now >= asset->error_retry_after_ms;
        if (!failed || !retry_due) return asset;
      }
    }
  }
  auto asset = std::make_shared<ImageAsset>();
  asset->path = path;
  asset->max_dimension = max_dimension == 0 ? 2048 : max_dimension;
  cache_[key] = asset;
  if (queue_.size() < kMaxQueuedRequests) {
    queue_.push_back(asset);
    wake_.notify_one();
  } else {
    asset->error = "image decode queue is full";
    asset->state.store(ImageAssetState::kError, std::memory_order_release);
  }
  return asset;
}

void ImageAssetService::Retry(const std::shared_ptr<ImageAsset>& asset) {
  if (!asset) return;
  std::lock_guard<std::mutex> lock(mutex_);
  if (queue_.size() >= kMaxQueuedRequests) return;
  asset->error.clear();
  asset->error_retry_after_ms = 0;
  asset->state.store(ImageAssetState::kPending, std::memory_order_release);
  queue_.push_back(asset);
  wake_.notify_one();
}

size_t ImageAssetService::pending_count() const {
  std::lock_guard<std::mutex> lock(mutex_);
  size_t pending = 0;
  for (const auto& item : cache_) {
    if (auto asset = item.second.lock()) {
      if (asset->status() == ImageAssetState::kPending) ++pending;
    }
  }
  return pending;
}

uint64_t ImageAssetService::upload_count() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return upload_count_;
}

void ImageAssetService::Run() {
  const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  const bool owns_com = SUCCEEDED(com);
  Microsoft::WRL::ComPtr<IWICImagingFactory> wic;
  std::string wic_error;
  if (owns_com) {
    const HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr,
                                        CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic));
    if (FAILED(hr) || !wic) wic_error = "WIC factory is unavailable";
  } else {
    wic_error = "COM initialization failed in image worker";
  }
  for (;;) {
    std::shared_ptr<ImageAsset> asset;
    {
      std::unique_lock<std::mutex> lock(mutex_);
      wake_.wait(lock, [this] { return stop_ || !queue_.empty(); });
      if (stop_) break;
      asset = queue_.front();
      queue_.pop_front();
    }
    if (!asset) continue;
    if (!wic) {
      asset->error = wic_error;
      asset->error_retry_after_ms =
          static_cast<uint64_t>(NowUnixMs()) + kImageFailRetryMs;
      asset->state.store(ImageAssetState::kError, std::memory_order_release);
      continue;
    }
    DecodedPixels pixels;
    std::string error;
    if (!path::PathExists(asset->path)) {
      error = "image does not exist";
    } else if (!DecodeImageToBgraScaled(wic.Get(), asset->path, asset->max_dimension,
                                         16ull * 1024ull * 1024ull, &pixels, &error)) {
      // error 已由解码器写入。
    }
    if (error.empty()) {
      asset->version = path::FileModifiedTime(asset->path);
      asset->pixels = std::move(pixels);
      asset->error.clear();
      asset->state.store(ImageAssetState::kReady, std::memory_order_release);
    } else {
      asset->pixels = DecodedPixels{};
      asset->error = error;
      asset->error_retry_after_ms =
          static_cast<uint64_t>(NowUnixMs()) + kImageFailRetryMs;
      asset->state.store(ImageAssetState::kError, std::memory_order_release);
    }
  }
  if (owns_com) CoUninitialize();
}

Microsoft::WRL::ComPtr<ID2D1Bitmap> ImageAssetService::AcquireBitmap(
    const std::shared_ptr<ImageAsset>& asset, ID2D1RenderTarget* target,
    std::string* error) {
  if (!asset || !target) return nullptr;
  if (!asset->ready()) {
    if (error) *error = asset->error;
    return nullptr;
  }
  std::lock_guard<std::mutex> lock(mutex_);
  TargetCache& cache = targets_[target];
  auto it = cache.entries.find(asset.get());
  if (it != cache.entries.end()) {
    it->second.last_used = ++use_counter_;
    return it->second.bitmap;
  }
  const D2D1_BITMAP_PROPERTIES properties = D2D1::BitmapProperties(
      D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
      96.0f, 96.0f);
  Microsoft::WRL::ComPtr<ID2D1Bitmap> bitmap;
  const HRESULT hr = target->CreateBitmap(
      D2D1::SizeU(asset->pixels.width, asset->pixels.height), asset->pixels.bgra.data(),
      asset->pixels.pitch, properties, &bitmap);
  if (FAILED(hr) || !bitmap) {
    if (error) *error = "image upload failed";
    return nullptr;
  }
  if (cache.entries.size() >= kMaxUploadsPerTarget) {
    auto victim = cache.entries.begin();
    for (auto candidate = cache.entries.begin(); candidate != cache.entries.end();
         ++candidate) {
      if (candidate->second.last_used < victim->second.last_used) victim = candidate;
    }
    cache.entries.erase(victim);
  }
  UploadEntry entry;
  entry.bitmap = bitmap;
  entry.last_used = ++use_counter_;
  cache.entries[asset.get()] = entry;
  ++upload_count_;
  return bitmap;
}

void ImageAssetService::ReleaseTarget(ID2D1RenderTarget* target) {
  if (!target) return;
  std::lock_guard<std::mutex> lock(mutex_);
  targets_.erase(target);
}

}  // namespace dw::gfx
