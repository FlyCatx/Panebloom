// 结构化运行日志写入。主要接口为 LogLevelName、ParseLogLevel、Get。
#pragma once

#include <cstdint>
#include <deque>
#include <filesystem>
#include <initializer_list>
#include <mutex>
#include <string>
#include <utility>

namespace dw {

enum class LogLevel : int {
  kTrace = 0,
  kDebug = 1,
  kInfo = 2,
  kWarn = 3,
  kError = 4,
  kCritical = 5,
  kOff = 6,
};

const char* LogLevelName(LogLevel level);
bool ParseLogLevel(const std::string& text, LogLevel* level);

using LogFields = std::initializer_list<std::pair<const char*, std::string>>;

class Logger {
 public:
  static Logger& Get();

  bool Open(const std::filesystem::path& file_path, LogLevel minimum, bool echo_console,
            std::string* error);
  void Close();
  void SetMinimumLevel(LogLevel level);
  LogLevel MinimumLevel() const;
  bool IsEnabled(LogLevel level) const;
  void Write(LogLevel level, const char* event, LogFields fields = {});
  void Flush();
  std::string RecentLines(size_t maximum = 400) const;
  std::wstring FilePath() const;

 private:
  Logger() = default;
  ~Logger();
  Logger(const Logger&) = delete;
  Logger& operator=(const Logger&) = delete;

  mutable std::mutex mutex_;
  std::FILE* file_ = nullptr;
  std::filesystem::path file_path_;
  LogLevel minimum_ = LogLevel::kInfo;
  bool echo_console_ = false;
  std::deque<std::string> recent_;
  uint64_t sequence_ = 0;
};

inline void LogInfo(const char* event, LogFields fields = {}) {
  Logger::Get().Write(LogLevel::kInfo, event, fields);
}
inline void LogWarn(const char* event, LogFields fields = {}) {
  Logger::Get().Write(LogLevel::kWarn, event, fields);
}
inline void LogError(const char* event, LogFields fields = {}) {
  Logger::Get().Write(LogLevel::kError, event, fields);
}
inline void LogDebug(const char* event, LogFields fields = {}) {
  Logger::Get().Write(LogLevel::kDebug, event, fields);
}

}  // namespace dw
