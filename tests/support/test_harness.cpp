#include "support/test_harness.h"

#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <vector>

#include "common/path.h"
#include "common/strings.h"

using namespace dw;

namespace test {
namespace {

struct Entry {
  std::string name;
  TestFunction function;
};

std::vector<Entry>& Entries() {
  static std::vector<Entry> entries;
  return entries;
}

std::filesystem::path g_source;
std::filesystem::path g_build;
std::filesystem::path g_bin;
std::filesystem::path g_work;
std::string g_filter;
std::filesystem::path g_json;

std::wstring ArgValue(int argc, wchar_t** argv, const wchar_t* name) {
  for (int i = 1; i + 1 < argc; ++i) {
    if (std::wstring(argv[i]) == name) return argv[i + 1];
  }
  return std::wstring();
}

}  // namespace

void Register(const char* name, TestFunction function) {
  Entries().push_back(Entry{name, function});
}

const std::filesystem::path& SourceDir() { return g_source; }
const std::filesystem::path& BuildDir() { return g_build; }
const std::filesystem::path& BinDir() { return g_bin; }
const std::filesystem::path& WorkDir() { return g_work; }

void Check(bool condition, const char* expression, const char* file, int line) {
  if (condition) return;
  std::ostringstream stream;
  stream << expression << " failed at " << file << ":" << line;
  throw Failure(stream.str());
}

void CheckEqualStrings(const std::string& actual, const std::string& expected,
                       const char* expression, const char* file, int line) {
  if (actual == expected) return;
  std::ostringstream stream;
  stream << expression << " failed at " << file << ":" << line << "\n  actual:   " << actual
         << "\n  expected: " << expected;
  throw Failure(stream.str());
}

int RunAll(int argc, wchar_t** argv) {
  g_source = ArgValue(argc, argv, L"--repo");
  g_build = ArgValue(argc, argv, L"--build");
  g_bin = ArgValue(argc, argv, L"--bin");
  g_work = ArgValue(argc, argv, L"--work");
  g_filter = Utf16ToUtf8(ArgValue(argc, argv, L"--filter"));
  g_json = ArgValue(argc, argv, L"--json");
  if (!g_work.empty()) path::EnsureDirectory(g_work, nullptr);
  int passed = 0;
  int failed = 0;
  std::string output;
  // 统计键只在末尾写入一次；旧实现同时在开头和结尾写 total/passed/failed，
  // 产生重复键，读取方会得到不一致的计数。
  std::string json = "{\"tests\":[";
  bool first_json = true;
  size_t total = 0;
  for (const Entry& entry : Entries()) {
    if (!g_filter.empty() && entry.name.find(g_filter) == std::string::npos) continue;
    ++total;
    std::string message;
    bool ok = true;
    try {
      entry.function();
    } catch (const Failure& failure) {
      ok = false;
      message = failure.what();
    } catch (const std::exception& exception) {
      ok = false;
      message = exception.what();
    } catch (...) {
      ok = false;
      message = "unknown exception";
    }
    if (ok) {
      ++passed;
      output += "[PASS] " + entry.name + "\n";
    } else {
      ++failed;
      output += "[FAIL] " + entry.name + "\n       " + message + "\n";
    }
    if (!first_json) json += ",";
    first_json = false;
    json += "{\"name\":\"" + JsonEscape(entry.name) + "\",\"status\":\"";
    json += ok ? "PASS" : "FAIL";
    json += "\",\"message\":\"" + JsonEscape(message) + "\"}";
  }
  json += "],\"total\":" + std::to_string(total) + ",\"passed\":" + std::to_string(passed) +
          ",\"failed\":" + std::to_string(failed) + "}";
  std::cout << output;
  if (!g_json.empty()) {
    std::string error;
    path::WriteFileAtomic(g_json, json, &error);
  }
  std::cout << "tests: " << total << ", passed: " << passed << ", failed: " << failed
            << std::endl;
  return failed == 0 ? 0 : 1;
}

}  // namespace test

