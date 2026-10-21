#pragma once

#include <cstdint>
#include <filesystem>
#include <string>

namespace dw::path {

std::filesystem::path ExecutablePath();
std::filesystem::path ExecutableDirectory();
std::filesystem::path GetFullPath(const std::filesystem::path& path);
std::wstring ToUtf8(const std::filesystem::path& path);
std::filesystem::path FromUtf8(const std::string& utf8);

// Component-wise containment check, case-insensitive. Both paths are made
// absolute first. Existing candidates are also resolved through their final
// path so a junction/symlink cannot escape the base directory.
bool IsWithin(const std::filesystem::path& base, const std::filesystem::path& candidate);

// Validates a UTF-8 path relative to a resource root. Rejects absolute paths,
// drive letters, "..", NTFS alternate data streams, reserved DOS device names,
// control characters, wildcards, trailing dots/spaces, and excessive length.
bool SafeRelativePath(const std::string& utf8, std::filesystem::path* output,
                      std::string* error);

bool EnsureDirectory(const std::filesystem::path& path, std::string* error);
bool ReadFileToString(const std::filesystem::path& path, size_t maximum_bytes,
                      std::string* content, std::string* error);
bool WriteFileAtomic(const std::filesystem::path& path, const std::string& content,
                     std::string* error);
bool PathExists(const std::filesystem::path& path);
bool IsDirectory(const std::filesystem::path& path);
bool IsReparsePoint(const std::filesystem::path& path);
uint64_t FileModifiedTime(const std::filesystem::path& path);
uint64_t FileSize(const std::filesystem::path& path);

}  // namespace dw::path
