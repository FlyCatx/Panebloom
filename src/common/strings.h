#pragma once

#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace dw {

// Strict UTF-8 validation: rejects overlong forms, UTF-16 surrogates,
// code points above U+10FFFF, and embedded NUL bytes.
bool IsValidUtf8(const char* data, size_t size);
bool IsValidUtf8(const std::string& text);

std::string Utf16ToUtf8(const wchar_t* data, size_t length);
std::string Utf16ToUtf8(const std::wstring& text);
std::wstring Utf8ToUtf16(const char* data, size_t length);
std::wstring Utf8ToUtf16(const std::string& text);

std::string ToLowerAscii(std::string text);
std::string TrimAscii(const std::string& text);
bool IEqualsAscii(const std::string& a, const std::string& b);
bool StartsWith(const std::string& text, const std::string& prefix);
bool EndsWith(const std::string& text, const std::string& suffix);
std::vector<std::string> SplitAscii(const std::string& text, char separator);

std::string Format(const char* format, ...);
std::string FormatV(const char* format, va_list args);
std::string FormatDouble(double value, int precision = 6);

bool ParseInt64Strict(const std::string& text, int64_t* value);
bool ParseUInt64Strict(const std::string& text, uint64_t* value);
bool ParseDoubleStrict(const std::string& text, double* value);

std::string HexEncode(const void* data, size_t length);
std::string RandomHex(size_t bytes);
uint64_t RandomUint64();

std::string JsonEscape(const std::string& text);

std::string Win32ErrorText(unsigned long code);
std::string HresultText(long hr);

int64_t NowUnixMs();
std::string NowIso8601();

}  // namespace dw
