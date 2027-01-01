#pragma once

// 功能：系统类组件共享的只读快照定义。采样/枚举在后台服务线程完成，UI 只读取
// 不可变快照；渲染路径不打开文件夹、不查询媒体会话、不访问注册表。

#include <cstdint>
#include <string>
#include <vector>

namespace dw::system {

struct FolderEntry {
  std::string name;
  std::string path;
  bool directory = false;
  uint64_t size = 0;
};

struct FolderSnapshot {
  uint64_t generation = 0;
  std::string path;
  bool loading = false;
  bool truncated = false;
  std::string error;
  std::vector<FolderEntry> entries;
};

struct MediaSnapshot {
  uint64_t track = 0;
  uint64_t generation = 0;
  bool has_session = false;
  bool playing = false;
  bool can_play_pause = false;
  bool can_seek = false;
  bool can_next = false;
  bool can_previous = false;
  std::string title;
  std::string artist;
  std::string source_app;
  int64_t position_ms = 0;
  int64_t duration_ms = 0;
  // 当前媒体缩略图的缓存绝对路径；空表示没有封面。仅由 worker 写入，UI 只读。
  std::string cover_path;
  std::string error;
};

struct ClipboardSnapshot {
  uint64_t generation = 0;
  bool enabled = false;
  std::vector<std::string> items;
};

struct AudioSnapshot {
  std::string device;
  uint64_t generation = 0;
  bool valid = false;
  bool muted = false;
  float volume = 0.0f;
  std::string error;
};

// 功能：内置显示器亮度快照。外接显示器或 WMI 不可用时 valid=false。
struct BrightnessSnapshot {
  uint64_t generation = 0;
  bool valid = false;
  int percent = 0;
  std::string error;
};

}  // namespace dw::system
