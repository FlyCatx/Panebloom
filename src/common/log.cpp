// 结构化运行日志写入。主要接口为 LogLevelName、ParseLogLevel、Logger::Get。
#include "common/log.h"

#include <windows.h>

#include <cstdio>
#include <cstring>

#include "common/strings.h"

namespace dw {

const char* LogLevelName(LogLevel level) {
  switch (level) {
    case LogLevel::kTrace: return "trace";
    case LogLevel::kDebug: return "debug";
    case LogLevel::kInfo: return "info";
    case LogLevel::kWarn: return "warn";
    case LogLevel::kError: return "error";
    case LogLevel::kCritical: return "critical";
    case LogLevel::kOff: return "off";
  }
  return "unknown";
}

bool ParseLogLevel(const std::string& text, LogLevel* level) {
  if (!level) return false;
  if (IEqualsAscii(text, "trace")) {
    *level = LogLevel::kTrace;
  } else if (IEqualsAscii(text, "debug")) {
    *level = LogLevel::kDebug;
  } else if (IEqualsAscii(text, "info")) {
    *level = LogLevel::kInfo;
  } else if (IEqualsAscii(text, "warn") || IEqualsAscii(text, "warning")) {
    *level = LogLevel::kWarn;
  } else if (IEqualsAscii(text, "error")) {
    *level = LogLevel::kError;
  } else if (IEqualsAscii(text, "critical")) {
    *level = LogLevel::kCritical;
  } else if (IEqualsAscii(text, "off")) {
    *level = LogLevel::kOff;
  } else {
    return false;
  }
  return true;
}

Logger& Logger::Get() {
  static Logger logger;
  return logger;
}

Logger::~Logger() { Close(); }

bool Logger::Open(const std::filesystem::path& file_path, LogLevel minimum,
                  bool echo_console, std::string* error) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (file_) {
    std::fclose(file_);
    file_ = nullptr;
  }
  file_path_ = file_path;
  minimum_ = minimum;
  echo_console_ = echo_console;
  if (file_path.empty()) return true;

  std::error_code ec;
  std::filesystem::create_directories(file_path.parent_path(), ec);
  if (ec) {
    if (error) *error = "cannot create log directory: " + ec.message();
    return false;
  }

  // Rotate a single previous log so a crash loop cannot fill the disk.
  constexpr uint64_t kMaxLogBytes = 8ull * 1024ull * 1024ull;
  uint64_t size = 0;
  try {
    if (std::filesystem::exists(file_path)) size = std::filesystem::file_size(file_path);
  } catch (...) {
    size = 0;
  }
  if (size > kMaxLogBytes) {
    const std::filesystem::path previous = file_path.wstring() + L".1";
    std::error_code ignored;
    std::filesystem::remove(previous, ignored);
    std::filesystem::rename(file_path, previous, ignored);
  }

  if (_wfopen_s(&file_, file_path.c_str(), L"ab") != 0 || !file_) {
    if (error) *error = "cannot open log file";
    return false;
  }
  return true;
}

void Logger::Close() {
  std::lock_guard<std::mutex> lock(mutex_);
  if (file_) {
    std::fflush(file_);
    std::fclose(file_);
    file_ = nullptr;
  }
}

void Logger::SetMinimumLevel(LogLevel level) {
  std::lock_guard<std::mutex> lock(mutex_);
  minimum_ = level;
}

LogLevel Logger::MinimumLevel() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return minimum_;
}

bool Logger::IsEnabled(LogLevel level) const {
  std::lock_guard<std::mutex> lock(mutex_);
  return level >= minimum_ && minimum_ != LogLevel::kOff;
}

void Logger::Write(LogLevel level, const char* event, LogFields fields) {
  if (!event) event = "log";
  std::string line;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!file_ || minimum_ == LogLevel::kOff || level < minimum_) return;
    line.reserve(256);
    line += "{\"ts\":\"";
    line += NowIso8601();
    line += "\",\"level\":\"";
    line += LogLevelName(level);
    line += "\",\"pid\":";
    line += std::to_string(GetCurrentProcessId());
    line += ",\"tid\":";
    line += std::to_string(GetCurrentThreadId());
    line += ",\"seq\":";
    line += std::to_string(++sequence_);
    line += ",\"event\":\"";
    line += JsonEscape(event);
    line += "\"";
    for (const auto& field : fields) {
      if (!field.first) continue;
      line += ",\"";
      line += JsonEscape(field.first);
      line += "\":\"";
      line += JsonEscape(field.second);
      line += "\"";
    }
    line += "}\n";
    std::fwrite(line.data(), 1, line.size(), file_);
    std::fflush(file_);
    recent_.push_back(line);
    while (recent_.size() > 600) recent_.pop_front();
  }
  if (echo_console_) {
    const HANDLE handle = GetStdHandle(STD_ERROR_HANDLE);
    if (handle && handle != INVALID_HANDLE_VALUE) {
      DWORD written = 0;
      WriteFile(handle, line.data(), static_cast<DWORD>(line.size()), &written, nullptr);
    }
  }
  OutputDebugStringA(line.c_str());
}

void Logger::Flush() {
  std::lock_guard<std::mutex> lock(mutex_);
  if (file_) std::fflush(file_);
}

std::string Logger::RecentLines(size_t maximum) const {
  std::lock_guard<std::mutex> lock(mutex_);
  std::string result;
  const size_t count = maximum < recent_.size() ? maximum : recent_.size();
  const size_t start = recent_.size() - count;
  for (size_t i = start; i < recent_.size(); ++i) result += recent_[i];
  return result;
}

std::wstring Logger::FilePath() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return file_path_.wstring();
}

}  // namespace dw
