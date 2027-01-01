// 路径校验和文件原子写入。主要接口为 FinalPathForExisting、Components、IsReservedName。
#include "common/path.h"

#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <cwchar>
#include <io.h>
#include <vector>

#include "common/strings.h"

namespace dw::path {
namespace {

std::wstring NormalizeWide(const std::wstring& input) {
  if (input.empty()) return input;
  const DWORD required = GetFullPathNameW(input.c_str(), 0, nullptr, nullptr);
  if (required == 0) return input;
  std::wstring buffer(required, L'\0');
  const DWORD written = GetFullPathNameW(input.c_str(), required, buffer.data(), nullptr);
  if (written == 0 || written >= required) return input;
  buffer.resize(written);
  while (buffer.size() > 3 && (buffer.back() == L'\\' || buffer.back() == L'/')) {
    buffer.pop_back();
  }
  return buffer;
}

std::wstring FinalPathForExisting(const std::wstring& path) {
  const HANDLE handle = CreateFileW(path.c_str(), 0,
                                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                    nullptr, OPEN_EXISTING,
                                    FILE_FLAG_BACKUP_SEMANTICS, nullptr);
  if (handle == INVALID_HANDLE_VALUE) return std::wstring();
  const DWORD required = GetFinalPathNameByHandleW(handle, nullptr, 0, FILE_NAME_NORMALIZED);
  std::wstring result;
  if (required > 0) {
    result.resize(required);
    const DWORD written =
        GetFinalPathNameByHandleW(handle, result.data(), required, FILE_NAME_NORMALIZED);
    if (written > 0 && written < required) {
      result.resize(written);
    } else {
      result.clear();
    }
  }
  CloseHandle(handle);
  if (result.rfind(L"\\\\?\\", 0) == 0) {
    result = result.substr(4);
  } else if (result.rfind(L"\\??\\", 0) == 0) {
    result = result.substr(4);
  }
  return NormalizeWide(result);
}

std::vector<std::wstring> Components(const std::wstring& normalized) {
  std::vector<std::wstring> parts;
  std::wstring current;
  for (wchar_t c : normalized) {
    if (c == L'\\' || c == L'/') {
      if (!current.empty()) parts.push_back(current);
      current.clear();
    } else {
      current.push_back(c);
    }
  }
  if (!current.empty()) parts.push_back(current);
  return parts;
}

bool IsReservedName(const std::wstring& name) {
  std::wstring base = name;
  const size_t dot = base.find(L'.');
  if (dot != std::wstring::npos) base = base.substr(0, dot);
  while (!base.empty() && base.back() == L' ') base.pop_back();
  for (wchar_t& c : base) {
    if (c >= L'a' && c <= L'z') c = static_cast<wchar_t>(c - L'a' + L'A');
  }
  if (base == L"CON" || base == L"PRN" || base == L"AUX" || base == L"NUL") return true;
  if (base.size() == 4 && (base.rfind(L"COM", 0) == 0 || base.rfind(L"LPT", 0) == 0)) {
    if (base[3] >= L'1' && base[3] <= L'9') return true;
  }
  return false;
}

}  // namespace

std::filesystem::path ExecutablePath() {
  std::vector<wchar_t> buffer(512);
  for (;;) {
    const DWORD length =
        GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
    if (length == 0) return std::filesystem::path();
    if (length < buffer.size() - 1) {
      return std::filesystem::path(std::wstring(buffer.data(), length));
    }
    buffer.resize(buffer.size() * 2);
  }
}

std::filesystem::path ExecutableDirectory() {
  const std::filesystem::path exe = ExecutablePath();
  return exe.parent_path();
}

std::filesystem::path GetFullPath(const std::filesystem::path& path) {
  return std::filesystem::path(NormalizeWide(path.wstring()));
}

std::wstring ToUtf8(const std::filesystem::path& path) {
  return path.wstring();
}

std::filesystem::path FromUtf8(const std::string& utf8) {
  return std::filesystem::path(Utf8ToUtf16(utf8));
}

bool IsWithin(const std::filesystem::path& base, const std::filesystem::path& candidate) {
  if (base.empty() || candidate.empty()) return false;
  std::wstring base_wide = NormalizeWide(base.wstring());
  std::wstring candidate_wide = NormalizeWide(candidate.wstring());
  if (base_wide.empty() || candidate_wide.empty()) return false;

  const std::wstring final_base = FinalPathForExisting(base_wide);
  if (!final_base.empty()) base_wide = final_base;
  const std::wstring final_candidate = FinalPathForExisting(candidate_wide);
  if (!final_candidate.empty()) candidate_wide = final_candidate;

  if (base_wide == candidate_wide) return true;
  const std::wstring prefix = base_wide + L"\\";
  if (candidate_wide.size() <= prefix.size()) return false;
  return CompareStringOrdinal(candidate_wide.c_str(), static_cast<int>(prefix.size()),
                              prefix.c_str(), static_cast<int>(prefix.size()), TRUE) ==
         CSTR_EQUAL;
}

bool SafeRelativePath(const std::string& utf8, std::filesystem::path* output,
                      std::string* error) {
  auto fail = [&](const char* message) {
    if (error) *error = message;
    return false;
  };
  if (!output) return fail("internal: null output path");
  output->clear();
  if (utf8.empty()) return fail("path is empty");
  if (!IsValidUtf8(utf8)) return fail("path is not valid UTF-8");
  if (utf8.size() > 240) return fail("path is longer than 240 characters");
  if (utf8.find('\0') != std::string::npos) return fail("path contains NUL");
  if (utf8[0] == '\\' || utf8[0] == '/') return fail("absolute paths are not allowed");

  const std::wstring wide = Utf8ToUtf16(utf8);
  if (wide.empty()) return fail("path could not be converted to UTF-16");
  if (wide.find(L':') != std::wstring::npos) {
    return fail("drive letters and alternate data streams are not allowed");
  }
  for (wchar_t c : wide) {
    if (c < 0x20) return fail("path contains a control character");
    if (c == L'<' || c == L'>' || c == L'"' || c == L'|' || c == L'?' || c == L'*') {
      return fail("path contains a forbidden character");
    }
  }

  std::vector<std::wstring> parts;
  std::wstring current;
  for (wchar_t c : wide) {
    if (c == L'\\' || c == L'/') {
      if (current.empty()) {
        if (!parts.empty()) return fail("path contains an empty component");
        return fail("path must not start with a separator");
      }
      parts.push_back(current);
      current.clear();
    } else {
      current.push_back(c);
    }
  }
  if (!current.empty()) parts.push_back(current);
  if (parts.empty()) return fail("path has no components");
  for (const std::wstring& part : parts) {
    if (part == L".") return fail("path contains a '.' component");
    if (part == L"..") return fail("path contains a '..' component");
    if (part.back() == L'.' || part.back() == L' ') {
      return fail("path component ends with a dot or space");
    }
    if (IsReservedName(part)) return fail("path uses a reserved DOS device name");
  }

  std::filesystem::path result(parts[0]);
  for (size_t i = 1; i < parts.size(); ++i) {
    result /= parts[i];
  }
  *output = result;
  return true;
}

bool EnsureDirectory(const std::filesystem::path& path, std::string* error) {
  if (path.empty()) return true;
  std::error_code ec;
  if (std::filesystem::is_directory(path, ec)) return true;
  std::filesystem::create_directories(path, ec);
  if (ec) {
    if (error) *error = "cannot create directory: " + ec.message();
    return false;
  }
  return true;
}

bool ReadFileToString(const std::filesystem::path& path, size_t maximum_bytes,
                      std::string* content, std::string* error) {
  if (!content) return false;
  content->clear();
  FILE* file = nullptr;
  if (_wfopen_s(&file, path.c_str(), L"rb") != 0 || !file) {
    if (error) *error = "cannot open file: " + Utf16ToUtf8(path.wstring());
    return false;
  }
  _fseeki64(file, 0, SEEK_END);
  const int64_t size = _ftelli64(file);
  if (size < 0) {
    std::fclose(file);
    if (error) *error = "cannot determine file size";
    return false;
  }
  if (static_cast<uint64_t>(size) > maximum_bytes) {
    std::fclose(file);
    if (error) *error = "file exceeds the " + std::to_string(maximum_bytes) + " byte limit";
    return false;
  }
  _fseeki64(file, 0, SEEK_SET);
  content->resize(static_cast<size_t>(size));
  if (size > 0) {
    const size_t read = std::fread(content->data(), 1, content->size(), file);
    if (read != content->size()) {
      std::fclose(file);
      content->clear();
      if (error) *error = "short read";
      return false;
    }
  }
  std::fclose(file);
  return true;
}

bool WriteFileAtomic(const std::filesystem::path& path, const std::string& content,
                     std::string* error) {
  std::string directory_error;
  if (!EnsureDirectory(path.parent_path(), &directory_error)) {
    if (error) *error = directory_error;
    return false;
  }
  const std::filesystem::path temporary =
      path.parent_path() /
      (std::wstring(L".dw.tmp.") + std::to_wstring(GetCurrentProcessId()) +
       L"." + std::to_wstring(RandomUint64()));
  FILE* file = nullptr;
  if (_wfopen_s(&file, temporary.c_str(), L"wbx") != 0 || !file) {
    if (error) *error = "cannot create temporary file";
    return false;
  }
  bool ok = true;
  if (!content.empty()) {
    if (std::fwrite(content.data(), 1, content.size(), file) != content.size()) ok = false;
  }
  if (ok && std::fflush(file) != 0) ok = false;
  if (ok && _commit(_fileno(file)) != 0) ok = false;
  if (std::fclose(file) != 0) ok = false;
  if (!ok) {
    std::error_code ignored;
    std::filesystem::remove(temporary, ignored);
    if (error) *error = "failed while writing temporary file";
    return false;
  }
  if (!MoveFileExW(temporary.c_str(), path.c_str(),
                   MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
    const std::string text = Win32ErrorText(GetLastError());
    std::error_code ignored;
    std::filesystem::remove(temporary, ignored);
    if (error) *error = "cannot replace target file: " + text;
    return false;
  }
  return true;
}

bool PathExists(const std::filesystem::path& path) {
  const DWORD attributes = GetFileAttributesW(path.c_str());
  return attributes != INVALID_FILE_ATTRIBUTES;
}

bool IsDirectory(const std::filesystem::path& path) {
  const DWORD attributes = GetFileAttributesW(path.c_str());
  return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY);
}

bool IsReparsePoint(const std::filesystem::path& path) {
  const DWORD attributes = GetFileAttributesW(path.c_str());
  return attributes != INVALID_FILE_ATTRIBUTES &&
         (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
}

uint64_t FileModifiedTime(const std::filesystem::path& path) {
  WIN32_FILE_ATTRIBUTE_DATA data{};
  if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data)) return 0;
  ULARGE_INTEGER value{};
  value.LowPart = data.ftLastWriteTime.dwLowDateTime;
  value.HighPart = data.ftLastWriteTime.dwHighDateTime;
  return value.QuadPart;
}

uint64_t FileSize(const std::filesystem::path& path) {
  WIN32_FILE_ATTRIBUTE_DATA data{};
  if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data)) return 0;
  ULARGE_INTEGER value{};
  value.LowPart = data.nFileSizeLow;
  value.HighPart = data.nFileSizeHigh;
  return value.QuadPart;
}

}  // namespace dw::path
