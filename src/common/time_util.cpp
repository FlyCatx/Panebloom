/*
 * 功能：本地时间与绝对 UTC 毫秒的转换。
 * 结构：使用 Win32 SYSTEMTIME/TzSpecificLocalTimeToSystemTime，
 * 由系统时区数据库处理 DST，不自行假设固定偏移。
 * 主要函数：ParseLocalDateTimeMs、FormatLocalDateTimeMs、FormatDurationHms。
 * 线程：纯函数，不读写共享状态。
 */
#include "common/time_util.h"

#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>

namespace dw {
namespace {

bool ParseIntPart(const std::string& text, size_t offset, size_t length, int* value) {
  if (offset + length > text.size() || length == 0) return false;
  int result = 0;
  for (size_t i = 0; i < length; ++i) {
    const char c = text[offset + i];
    if (c < '0' || c > '9') return false;
    result = result * 10 + (c - '0');
  }
  *value = result;
  return true;
}

bool ToUtcMs(const SYSTEMTIME& local, int64_t* utc_ms) {
  SYSTEMTIME utc{};
  if (!TzSpecificLocalTimeToSystemTime(nullptr, &local, &utc)) return false;
  FILETIME file_time{};
  if (!SystemTimeToFileTime(&utc, &file_time)) return false;
  ULARGE_INTEGER value{};
  value.LowPart = file_time.dwLowDateTime;
  value.HighPart = file_time.dwHighDateTime;
  // FILETIME 起点为 1601-01-01，Unix 纪元差 11644473600 秒。
  const uint64_t unix_100ns = value.QuadPart - 116444736000000000ULL;
  *utc_ms = static_cast<int64_t>(unix_100ns / 10000ULL);
  return true;
}

}  // namespace

bool ParseLocalDateTimeMs(const std::string& text, int64_t* utc_ms) {
  if (!utc_ms) return false;
  const std::string trimmed = [&] {
    size_t begin = 0;
    size_t end = text.size();
    while (begin < end && (text[begin] == ' ' || text[begin] == '\t')) ++begin;
    while (end > begin && (text[end - 1] == ' ' || text[end - 1] == '\t')) --end;
    return text.substr(begin, end - begin);
  }();
  if (trimmed.size() < 16) return false;
  int year = 0;
  int month = 0;
  int day = 0;
  int hour = 0;
  int minute = 0;
  int second = 0;
  if (!ParseIntPart(trimmed, 0, 4, &year) || trimmed[4] != '-' ||
      !ParseIntPart(trimmed, 5, 2, &month) || trimmed[7] != '-' ||
      !ParseIntPart(trimmed, 8, 2, &day)) {
    return false;
  }
  const char separator = trimmed[10];
  if (separator != ' ' && separator != 'T') return false;
  if (!ParseIntPart(trimmed, 11, 2, &hour) || trimmed[13] != ':' ||
      !ParseIntPart(trimmed, 14, 2, &minute)) {
    return false;
  }
  if (trimmed.size() >= 19 && trimmed[16] == ':') {
    if (!ParseIntPart(trimmed, 17, 2, &second)) return false;
  } else if (trimmed.size() != 16) {
    return false;
  }
  const bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
  const int days_in_month[] = {31, leap ? 29 : 28, 31, 30, 31, 30,
                               31, 31, 30, 31, 30, 31};
  if (year < 1601 || year > 9999 || month < 1 || month > 12 || day < 1 ||
      day > days_in_month[month - 1] || hour > 23 || minute > 59 || second > 59) {
    return false;
  }
  SYSTEMTIME local{};
  local.wYear = static_cast<WORD>(year);
  local.wMonth = static_cast<WORD>(month);
  local.wDay = static_cast<WORD>(day);
  local.wHour = static_cast<WORD>(hour);
  local.wMinute = static_cast<WORD>(minute);
  local.wSecond = static_cast<WORD>(second);
  local.wMilliseconds = 0;
  return ToUtcMs(local, utc_ms);
}

std::string FormatLocalDateTimeMs(int64_t utc_ms, bool seconds) {
  if (utc_ms <= 0) return {};
  ULARGE_INTEGER value{};
  value.QuadPart = static_cast<uint64_t>(utc_ms) * 10000ULL + 116444736000000000ULL;
  FILETIME file_time{};
  file_time.dwLowDateTime = value.LowPart;
  file_time.dwHighDateTime = value.HighPart;
  SYSTEMTIME utc{};
  if (!FileTimeToSystemTime(&file_time, &utc)) return {};
  SYSTEMTIME local{};
  if (!SystemTimeToTzSpecificLocalTime(nullptr, &utc, &local)) return {};
  char buffer[64] = {};
  if (seconds) {
    std::snprintf(buffer, sizeof(buffer), "%04u-%02u-%02u %02u:%02u:%02u", local.wYear,
                  local.wMonth, local.wDay, local.wHour, local.wMinute, local.wSecond);
  } else {
    std::snprintf(buffer, sizeof(buffer), "%04u-%02u-%02u %02u:%02u", local.wYear,
                  local.wMonth, local.wDay, local.wHour, local.wMinute);
  }
  return buffer;
}

std::string FormatDurationHms(int64_t milliseconds) {
  const int64_t total_seconds = std::max<int64_t>(0, milliseconds) / 1000;
  const int64_t days = total_seconds / 86400;
  const int64_t hours = (total_seconds % 86400) / 3600;
  const int64_t minutes = (total_seconds % 3600) / 60;
  const int64_t seconds = total_seconds % 60;
  char buffer[64] = {};
  if (days > 0) {
    std::snprintf(buffer, sizeof(buffer), "%lldd %02lld:%02lld:%02lld",
                  static_cast<long long>(days), static_cast<long long>(hours),
                  static_cast<long long>(minutes), static_cast<long long>(seconds));
  } else {
    std::snprintf(buffer, sizeof(buffer), "%02lld:%02lld:%02lld",
                  static_cast<long long>(hours), static_cast<long long>(minutes),
                  static_cast<long long>(seconds));
  }
  return buffer;
}

int64_t LocalDayStartMs(int64_t utc_ms) {
  if (utc_ms <= 0) return 0;
  ULARGE_INTEGER value{};
  value.QuadPart = static_cast<uint64_t>(utc_ms) * 10000ULL + 116444736000000000ULL;
  FILETIME file_time{};
  file_time.dwLowDateTime = value.LowPart;
  file_time.dwHighDateTime = value.HighPart;
  SYSTEMTIME utc{};
  if (!FileTimeToSystemTime(&file_time, &utc)) return 0;
  SYSTEMTIME local{};
  if (!SystemTimeToTzSpecificLocalTime(nullptr, &utc, &local)) return 0;
  local.wHour = 0;
  local.wMinute = 0;
  local.wSecond = 0;
  local.wMilliseconds = 0;
  int64_t result = 0;
  return ToUtcMs(local, &result) ? result : 0;
}

}  // namespace dw
