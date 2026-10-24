#pragma once

// 功能：宿主图片后台解码缓存。轮播与媒体封面按绝对路径请求，worker 用 WIC
// 解码为 BGRA 并缩放；绘制线程只读取完成结果并上传 GPU，不在逐帧路径 stat/解码。
// 线程：Request/Get 可从 UI 线程调用；解码在独立 worker；回调只用于唤醒 UI。

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>

#include "scene/scene.h"

namespace dw::gfx {

class HostImageCache {
 public:
  using Callback = std::function<void()>;
  HostImageCache() = default;
  ~HostImageCache();
  HostImageCache(const HostImageCache&) = delete;
  HostImageCache& operator=(const HostImageCache&) = delete;

  bool Start(Callback callback, std::string* error);
  void Stop();
  // 功能：请求后台解码；已缓存且文件未修改时直接返回。
  void Request(const std::string& absolute_path);
  // 功能：取已完成结果；未就绪返回空，调用方应继续显示占位。
  std::shared_ptr<const scene::HostImage> Get(const std::string& absolute_path) const;

 private:
  void Run();
  struct Entry {
    uint64_t modified = 0;
    std::shared_ptr<const scene::HostImage> image;
  };
  mutable std::mutex mutex_;
  std::condition_variable wake_;
  std::thread thread_;
  std::atomic<bool> stop_{false};
  bool running_ = false;
  std::set<std::string> pending_;
  std::map<std::string, Entry> cache_;
  Callback callback_;
  uint64_t next_id_ = 1;
};

}  // namespace dw::gfx
