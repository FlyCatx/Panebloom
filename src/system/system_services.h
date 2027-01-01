#pragma once

// 功能：系统类组件的共享服务。音量、媒体、文件夹与剪贴板都在宿主侧进行真实
// 系统访问；组件只读取不可变快照，逐帧绘制不查询设备、不枚举目录、不等待 IPC。
// 线程：Audio 在 UI 线程（COM STA）；Folder/Media 各自拥有 worker；Clipboard
// 在 UI 线程响应 WM_CLIPBOARDUPDATE。

#include <windows.h>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "system/system_snapshots.h"

namespace dw::system {

class AudioService {
 public:
  AudioService();
  ~AudioService();
  AudioService(const AudioService&) = delete;
  AudioService& operator=(const AudioService&) = delete;

  bool Initialize(std::string* error);
  void Refresh();
  bool SetMuted(bool muted, std::string* error);
  bool ToggleMute(std::string* error);
  bool SetVolume(float volume, std::string* error);
  bool supported() const { return supported_; }
  std::shared_ptr<const AudioSnapshot> Snapshot() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
  mutable std::mutex mutex_;
  std::shared_ptr<const AudioSnapshot> snapshot_ = std::make_shared<AudioSnapshot>();
  bool supported_ = false;
  bool com_initialized_ = false;
};

// 功能：内置显示器亮度（WMI ROOT\WMI）。只支持支持 WmiMonitorBrightnessMethods
// 的屏幕；外接显示器通常返回 unsupported，调用方应回退到系统设置。
class BrightnessService {
 public:
  BrightnessService();
  ~BrightnessService();
  BrightnessService(const BrightnessService&) = delete;
  BrightnessService& operator=(const BrightnessService&) = delete;

  bool Initialize(std::string* error);
  bool Refresh(std::string* error);
  bool SetPercent(int percent, std::string* error);
  bool Adjust(int delta, std::string* error);
  bool supported() const { return supported_; }
  std::shared_ptr<const BrightnessSnapshot> Snapshot() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
  mutable std::mutex mutex_;
  std::shared_ptr<const BrightnessSnapshot> snapshot_ =
      std::make_shared<BrightnessSnapshot>();
  bool supported_ = false;
  bool com_initialized_ = false;
};

class FolderService { public:
  using Callback = std::function<void()>;
  FolderService() = default;
  ~FolderService();
  FolderService(const FolderService&) = delete;
  FolderService& operator=(const FolderService&) = delete;

  bool Start(Callback callback, std::string* error);
  void Stop();
  // 请求枚举目录；同一路径已有结果时先返回旧结果，后台刷新。
  void Request(const std::string& path, bool force);
  std::shared_ptr<const FolderSnapshot> Snapshot(const std::string& path) const;
  static std::string Parent(const std::string& path);

 private:
  void Run();
  struct State {
    std::string path;
    uint64_t generation = 0;
    bool force = false;
  };
  mutable std::mutex mutex_;
  std::condition_variable wake_;
  std::thread thread_;
  std::atomic<bool> stop_{false};
  bool running_ = false;
  State pending_;
  uint64_t next_generation_ = 1;
  std::map<std::string, std::shared_ptr<const FolderSnapshot>> cache_;
  Callback callback_;
};

class ClipboardService {
 public:
  using Callback = std::function<void()>;
  ClipboardService() = default;
  ~ClipboardService();
  ClipboardService(const ClipboardService&) = delete;
  ClipboardService& operator=(const ClipboardService&) = delete;

  void SetHost(HWND host) { host_ = host; }
  void SetCallback(Callback callback) { callback_ = std::move(callback); }
  bool SetEnabled(bool enabled, std::string* error);
  bool enabled() const { return enabled_; }
  // 返回 true 表示该消息已被剪贴板监听消费。
  bool HandleMessage(UINT message);
  void Clear();
  void CopyToClipboard(size_t index);
  std::shared_ptr<const ClipboardSnapshot> Snapshot() const;

 private:
  void Capture();

  HWND host_ = nullptr;
  bool enabled_ = false;
  uint64_t generation_ = 0;
  std::vector<std::string> items_;
  Callback callback_;
  mutable std::mutex mutex_;
};

class MediaService {
 public:
  using Callback = std::function<void()>;
  MediaService();
  ~MediaService();
  MediaService(const MediaService&) = delete;
  MediaService& operator=(const MediaService&) = delete;

  bool Start(Callback callback, std::string* error);
  void Stop();
  void SetActive(bool active);
  void SetCacheDir(const std::filesystem::path& cache_dir);
  void Queue(int command,double fraction=0,uint64_t expected=0);
  void TogglePlayPause();
  void Next();
  void Previous();
  void Seek(double fraction);
  std::shared_ptr<const MediaSnapshot> Snapshot() const;

 private:
  struct Impl;
  void Run();
  void PollOnce();
  void ExecuteCommand(int command,uint64_t track,double fraction);



  std::unique_ptr<Impl> impl_;
  std::thread thread_;
  std::atomic<bool> stop_{false};
  std::atomic<bool> active_{false};
  struct Action { int command; uint64_t track; double position; uint64_t sequence; };
  std::vector<Action> pending_;
  uint64_t serial_=0;
  mutable std::mutex mutex_;
  std::shared_ptr<const MediaSnapshot> snapshot_ = std::make_shared<MediaSnapshot>();
  Callback callback_;
  bool running_ = false;
};

}  // namespace dw::system
