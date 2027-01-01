// 宿主图片异步解码与设备位图缓存。主要接口为 HostImageCache::Start、HostImageCache::Stop、HostImageCache::Request。
#include "i18n/localization.h"
#include "gfx/host_image_cache.h"

#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <chrono>

#include "common/path.h"
#include "common/strings.h"
#include "gfx/image_decode.h"

namespace dw::gfx {
namespace {

constexpr size_t kMaxCachedImages = 4;
constexpr UINT kMaxDimension = 4096;
constexpr uint64_t kMaxPixels = 64ull * 1024ull * 1024ull;

}  // namespace

HostImageCache::~HostImageCache() { Stop(); }

bool HostImageCache::Start(Callback callback, std::string* error) {
  if (running_) return true;
  callback_ = std::move(callback);
  stop_.store(false);
  running_ = true;
  try {
    thread_ = std::thread([this] { Run(); });
  } catch (...) {
    running_ = false;
    if (error) *error = i18n::T(i18n::S::kImageDecodeThread);
    return false;
  }
  if (!thread_.joinable()) {
    running_ = false;
    if (error) *error = i18n::T(i18n::S::kImageDecodeThread);
    return false;
  }
  return true;
}

void HostImageCache::Stop() {
  if (!running_) return;
  stop_.store(true);
  wake_.notify_all();
  if (thread_.joinable()) thread_.join();
  running_ = false;
  std::lock_guard<std::mutex> lock(mutex_);
  cache_.clear();
  pending_.clear();
}

void HostImageCache::Request(const std::string& absolute_path) {
  if (absolute_path.empty() || absolute_path.size() > 32767) return;
  const std::filesystem::path path = path::FromUtf8(absolute_path);
  if (!path.is_absolute()) return;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    pending_.insert(absolute_path);
  }
  wake_.notify_one();
}

std::shared_ptr<const scene::HostImage> HostImageCache::Get(
    const std::string& absolute_path) const {
  std::lock_guard<std::mutex> lock(mutex_);
  const auto found = cache_.find(absolute_path);
  return found == cache_.end() ? nullptr : found->second.image;
}

void HostImageCache::Run() {
  CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  Microsoft::WRL::ComPtr<IWICImagingFactory> wic;
  CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                   IID_PPV_ARGS(wic.GetAddressOf()));
  while (!stop_.load()) {
    std::string request;
    {
      std::unique_lock<std::mutex> lock(mutex_);
      wake_.wait_for(lock, std::chrono::milliseconds(400), [this] {
        return stop_.load() || !pending_.empty();
      });
      if (stop_.load()) break;
      if (pending_.empty()) continue;
      auto it = pending_.begin();
      request = *it;
      pending_.erase(it);
    }
    const std::filesystem::path path = path::FromUtf8(request);
    const uint64_t modified = path::FileModifiedTime(path);
    {
      std::lock_guard<std::mutex> lock(mutex_);
      const auto found = cache_.find(request);
      if (found != cache_.end() && found->second.modified == modified) continue;
    }
    if (!wic) {
      std::lock_guard<std::mutex> lock(mutex_);
      pending_.erase(request);
      continue;
    }
    DecodedPixels decoded;
    std::string decode_error;
    if (!DecodeImageToBgraScaled(wic.Get(), path, kMaxDimension, kMaxPixels, &decoded,
                                 &decode_error)) {
      continue;
    }
    auto image = std::make_shared<scene::HostImage>();
    image->width = decoded.width;
    image->height = decoded.height;
    image->pitch = decoded.pitch;
    image->bgra = std::move(decoded.bgra);
    {
      std::lock_guard<std::mutex> lock(mutex_);
      image->id = next_id_++;
      if (cache_.size() >= kMaxCachedImages) {
        cache_.erase(cache_.begin());
      }
      cache_[request] = Entry{modified, std::move(image)};
    }
    if (callback_) callback_();
  }
  if (wic) wic.Reset();
  CoUninitialize();
}

}  // namespace dw::gfx
