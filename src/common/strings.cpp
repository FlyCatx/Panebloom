// 编码转换与字符串工具。主要接口为 DecodeUtf8、EncodeUtf16、CLocale。
#include "common/strings.h"

#include <windows.h>
#include <bcrypt.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <limits>
#include <locale>

namespace dw {
namespace {

bool DecodeUtf8(const char* data, size_t size, std::wstring* out) {
  if (!data && size != 0) return false;
  if (size == 0) {
    out->clear();
    return true;
  }
  const int needed = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, data,
                                         static_cast<int>(size), nullptr, 0);
  if (needed <= 0) return false;
  out->assign(static_cast<size_t>(needed), L'\0');
  const int written = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, data,
                                          static_cast<int>(size), out->data(), needed);
  if (written != needed) return false;
  return true;
}

bool EncodeUtf16(const wchar_t* data, size_t length, std::string* out) {
  if (!data && length != 0) return false;
  if (length == 0) {
    out->clear();
    return true;
  }
  if (length > static_cast<size_t>(std::numeric_limits<int>::max())) return false;
  const int needed = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, data,
                                         static_cast<int>(length), nullptr, 0, nullptr,
                                         nullptr);
  if (needed <= 0) return false;
  out->assign(static_cast<size_t>(needed), '\0');
  const int written = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, data,
                                          static_cast<int>(length), out->data(), needed,
                                          nullptr, nullptr);
  if (written != needed) return false;
  return true;
}

class NumericLocale {
 public:
  NumericLocale() : locale_(_create_locale(LC_NUMERIC, "C")) {}
  ~NumericLocale() {
    if (locale_) _free_locale(locale_);
  }
  NumericLocale(const NumericLocale&) = delete;
  NumericLocale& operator=(const NumericLocale&) = delete;
  _locale_t get() const { return locale_; }

 private:
  _locale_t locale_ = nullptr;
};

const NumericLocale& CLocale() {
  static const NumericLocale locale;
  return locale;
}

}  // namespace

bool IsValidUtf8(const char* data, size_t size) {
  if (!data && size != 0) return false;
  size_t i = 0;
  while (i < size) {
    const unsigned char b = static_cast<unsigned char>(data[i]);
    if (b == 0) return false;
    if (b < 0x80) {
      ++i;
      continue;
    }
    int continuation = 0;
    uint32_t code_point = 0;
    if ((b & 0xE0) == 0xC0) {
      continuation = 1;
      code_point = b & 0x1F;
    } else if ((b & 0xF0) == 0xE0) {
      continuation = 2;
      code_point = b & 0x0F;
    } else if ((b & 0xF8) == 0xF0) {
      continuation = 3;
      code_point = b & 0x07;
    } else {
      return false;
    }
    if (i + static_cast<size_t>(continuation) >= size) return false;
    for (int k = 1; k <= continuation; ++k) {
      const unsigned char c = static_cast<unsigned char>(data[i + k]);
      if ((c & 0xC0) != 0x80) return false;
      code_point = (code_point << 6) | (c & 0x3F);
    }
    if (continuation == 1 && code_point < 0x80) return false;
    if (continuation == 2 && code_point < 0x800) return false;
    if (continuation == 3 && code_point < 0x10000) return false;
    if (code_point > 0x10FFFF) return false;
    if (code_point >= 0xD800 && code_point <= 0xDFFF) return false;
    i += static_cast<size_t>(continuation) + 1;
  }
  return true;
}

bool IsValidUtf8(const std::string& text) { return IsValidUtf8(text.data(), text.size()); }

std::string Utf16ToUtf8(const wchar_t* data, size_t length) {
  std::string result;
  if (!EncodeUtf16(data, length, &result)) return std::string();
  return result;
}

std::string Utf16ToUtf8(const std::wstring& text) {
  return Utf16ToUtf8(text.data(), text.size());
}

std::wstring Utf8ToUtf16(const char* data, size_t length) {
  std::wstring result;
  if (!DecodeUtf8(data, length, &result)) return std::wstring();
  return result;
}

std::wstring Utf8ToUtf16(const std::string& text) {
  return Utf8ToUtf16(text.data(), text.size());
}

std::string ToLowerAscii(std::string text) {
  for (char& c : text) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  return text;
}

std::string TrimAscii(const std::string& text) {
  size_t begin = 0;
  size_t end = text.size();
  while (begin < end && (text[begin] == ' ' || text[begin] == '\t' ||
                         text[begin] == '\r' || text[begin] == '\n')) {
    ++begin;
  }
  while (end > begin && (text[end - 1] == ' ' || text[end - 1] == '\t' ||
                         text[end - 1] == '\r' || text[end - 1] == '\n')) {
    --end;
  }
  return text.substr(begin, end - begin);
}

bool IEqualsAscii(const std::string& a, const std::string& b) {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i) {
    char ca = a[i];
    char cb = b[i];
    if (ca >= 'A' && ca <= 'Z') ca = static_cast<char>(ca - 'A' + 'a');
    if (cb >= 'A' && cb <= 'Z') cb = static_cast<char>(cb - 'A' + 'a');
    if (ca != cb) return false;
  }
  return true;
}

bool StartsWith(const std::string& text, const std::string& prefix) {
  return text.size() >= prefix.size() && text.compare(0, prefix.size(), prefix) == 0;
}

bool EndsWith(const std::string& text, const std::string& suffix) {
  return text.size() >= suffix.size() &&
         text.compare(text.size() - suffix.size(), suffix.size(), suffix) == 0;
}

std::vector<std::string> SplitAscii(const std::string& text, char separator) {
  std::vector<std::string> parts;
  size_t start = 0;
  for (size_t i = 0; i <= text.size(); ++i) {
    if (i == text.size() || text[i] == separator) {
      parts.push_back(text.substr(start, i - start));
      start = i + 1;
    }
  }
  return parts;
}

std::string FormatV(const char* format, va_list args) {
  va_list copy;
  va_copy(copy, args);
  const int needed = _vscprintf(format, copy);
  va_end(copy);
  if (needed < 0) return std::string();
  std::string result(static_cast<size_t>(needed), '\0');
  _vsnprintf_s(result.data(), result.size() + 1, result.size(), format, args);
  return result;
}

std::string Format(const char* format, ...) {
  va_list args;
  va_start(args, format);
  std::string result = FormatV(format, args);
  va_end(args);
  return result;
}

std::string FormatDouble(double value, int precision) {
  if (!std::isfinite(value)) return "null";
  if (precision < 0) precision = 0;
  if (precision > 17) precision = 17;
  char buffer[64];
  const int written = _snprintf_s(buffer, sizeof(buffer), _TRUNCATE, "%.*f", precision,
                                  value);
  if (written <= 0) return "0";
  std::string result(buffer, static_cast<size_t>(written));
  // Trim trailing zeros after the decimal point, but keep a single digit.
  if (result.find('.') != std::string::npos) {
    while (result.size() > 1 && result.back() == '0') result.pop_back();
    if (result.back() == '.') result.push_back('0');
  }
  return result;
}

bool ParseInt64Strict(const std::string& text, int64_t* value) {
  if (!value || text.empty()) return false;
  errno = 0;
  char* end = nullptr;
  const long long parsed = _strtoi64_l(text.c_str(), &end, 10, CLocale().get());
  if (errno == ERANGE || end != text.c_str() + text.size()) return false;
  *value = static_cast<int64_t>(parsed);
  return true;
}

bool ParseUInt64Strict(const std::string& text, uint64_t* value) {
  if (!value || text.empty() || text[0] == '-') return false;
  errno = 0;
  char* end = nullptr;
  const unsigned long long parsed =
      _strtoui64_l(text.c_str(), &end, 10, CLocale().get());
  if (errno == ERANGE || end != text.c_str() + text.size()) return false;
  *value = static_cast<uint64_t>(parsed);
  return true;
}

bool ParseDoubleStrict(const std::string& text, double* value) {
  if (!value || text.empty()) return false;
  errno = 0;
  char* end = nullptr;
  const double parsed = _strtod_l(text.c_str(), &end, CLocale().get());
  if (errno == ERANGE || end != text.c_str() + text.size() || !std::isfinite(parsed)) {
    return false;
  }
  *value = parsed;
  return true;
}

std::string HexEncode(const void* data, size_t length) {
  static const char kHex[] = "0123456789abcdef";
  const auto* bytes = static_cast<const unsigned char*>(data);
  std::string result;
  result.reserve(length * 2);
  for (size_t i = 0; i < length; ++i) {
    result.push_back(kHex[bytes[i] >> 4]);
    result.push_back(kHex[bytes[i] & 0x0F]);
  }
  return result;
}

uint64_t RandomUint64() {
  uint64_t value = 0;
  if (BCryptGenRandom(nullptr, reinterpret_cast<PUCHAR>(&value), sizeof(value),
                      BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0) {
    return value;
  }
  LARGE_INTEGER counter{};
  QueryPerformanceCounter(&counter);
  value = static_cast<uint64_t>(counter.QuadPart);
  value ^= static_cast<uint64_t>(GetTickCount64()) << 32;
  value ^= static_cast<uint64_t>(GetCurrentProcessId()) << 16;
  value ^= static_cast<uint64_t>(GetCurrentThreadId());
  return value;
}

std::string RandomHex(size_t bytes) {
  std::string output;
  output.reserve(bytes * 2);
  for (size_t i = 0; i < bytes; ++i) {
    const uint64_t value = RandomUint64();
    output += HexEncode(&value, 1).substr(0, 2);
  }
  return output;
}

std::string JsonEscape(const std::string& text) {
  static const char kHex[] = "0123456789abcdef";
  std::string out;
  out.reserve(text.size() + 8);
  for (unsigned char c : text) {
    switch (c) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\b': out += "\\b"; break;
      case '\f': out += "\\f"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default:
        if (c < 0x20) {
          out += "\\u00";
          out.push_back(kHex[c >> 4]);
          out.push_back(kHex[c & 0x0F]);
        } else {
          out.push_back(static_cast<char>(c));
        }
        break;
    }
  }
  return out;
}

std::string Win32ErrorText(unsigned long code) {
  wchar_t* buffer = nullptr;
  const DWORD length = FormatMessageW(
      FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
          FORMAT_MESSAGE_IGNORE_INSERTS,
      nullptr, code, MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
      reinterpret_cast<LPWSTR>(&buffer), 0, nullptr);
  std::string result;
  if (length && buffer) {
    std::wstring wide(buffer, length);
    result = Utf16ToUtf8(wide);
    while (!result.empty() && (result.back() == '\r' || result.back() == '\n' ||
                               result.back() == ' ')) {
      result.pop_back();
    }
  }
  if (buffer) LocalFree(buffer);
  if (result.empty()) result = Format("Win32 error %lu", code);
  return result;
}

std::string HresultText(long hr) {
  const unsigned long code = static_cast<unsigned long>(hr);
  char code_text[16];
  _snprintf_s(code_text, sizeof(code_text), _TRUNCATE, "0x%08lX", code);
  std::string message;
  wchar_t* buffer = nullptr;
  const DWORD length = FormatMessageW(
      FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
          FORMAT_MESSAGE_IGNORE_INSERTS,
      nullptr, code, MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
      reinterpret_cast<LPWSTR>(&buffer), 0, nullptr);
  if (length && buffer) {
    std::wstring wide(buffer, length);
    message = Utf16ToUtf8(wide);
    while (!message.empty() && (message.back() == '\r' || message.back() == '\n' ||
                                message.back() == ' ')) {
      message.pop_back();
    }
  }
  if (buffer) LocalFree(buffer);
  if (message.empty()) return code_text;
  return std::string(code_text) + " (" + message + ")";
}

int64_t NowUnixMs() {
  FILETIME file_time{};
  GetSystemTimeAsFileTime(&file_time);
  ULARGE_INTEGER value{};
  value.LowPart = file_time.dwLowDateTime;
  value.HighPart = file_time.dwHighDateTime;
  // 100-ns intervals between 1601-01-01 and 1970-01-01.
  constexpr uint64_t kEpochDelta = 116444736000000000ULL;
  return static_cast<int64_t>((value.QuadPart - kEpochDelta) / 10000ULL);
}

std::string NowIso8601() {
  SYSTEMTIME utc{};
  GetSystemTime(&utc);
  SYSTEMTIME local{};
  GetLocalTime(&local);

  FILETIME utc_ft{};
  FILETIME local_ft{};
  SystemTimeToFileTime(&utc, &utc_ft);
  SystemTimeToFileTime(&local, &local_ft);
  ULARGE_INTEGER utc_value{};
  utc_value.LowPart = utc_ft.dwLowDateTime;
  utc_value.HighPart = utc_ft.dwHighDateTime;
  ULARGE_INTEGER local_value{};
  local_value.LowPart = local_ft.dwLowDateTime;
  local_value.HighPart = local_ft.dwHighDateTime;
  const int64_t minutes =
      static_cast<int64_t>((local_value.QuadPart - utc_value.QuadPart) / 600000000LL);
  const int offset_minutes = static_cast<int>(minutes % 1440);
  const char sign = offset_minutes < 0 ? '-' : '+';
  const int abs_offset = offset_minutes < 0 ? -offset_minutes : offset_minutes;

  return Format("%04u-%02u-%02uT%02u:%02u:%02u.%03u%c%02d:%02d", local.wYear,
                local.wMonth, local.wDay, local.wHour, local.wMinute, local.wSecond,
                local.wMilliseconds, sign, abs_offset / 60, abs_offset % 60);
}

}  // namespace dw
