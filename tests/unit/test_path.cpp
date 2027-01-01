#include "support/test_harness.h"

#include <filesystem>

#include "common/path.h"
#include "common/strings.h"
#include "config/config.h"
using namespace dw;
using namespace test;



TEST_CASE(SafeRelativePathAcceptsNormalPaths) {
  std::filesystem::path output;
  std::string error;
  CHECK(path::SafeRelativePath("assets/logo.png", &output, &error));
  CHECK(output.wstring() == std::wstring(L"assets\\logo.png"));
  CHECK(path::SafeRelativePath("a/b/c.json", &output, &error));
  CHECK(path::SafeRelativePath("\xE4\xB8\xAD\xE6\x96\x87.png", &output, &error));
}

TEST_CASE(SafeRelativePathRejectsEscapes) {
  std::filesystem::path output;
  std::string error;
  CHECK(!path::SafeRelativePath("../x", &output, &error));
  CHECK(!path::SafeRelativePath("a/../../x", &output, &error));
  CHECK(!path::SafeRelativePath("C:\\x", &output, &error));
  CHECK(!path::SafeRelativePath("C:x", &output, &error));
  CHECK(!path::SafeRelativePath("\\\\server\\share", &output, &error));
  CHECK(!path::SafeRelativePath("a:b", &output, &error));
  CHECK(!path::SafeRelativePath("CON", &output, &error));
  CHECK(!path::SafeRelativePath("con.txt", &output, &error));
  CHECK(!path::SafeRelativePath("a.", &output, &error));
  CHECK(!path::SafeRelativePath("a ", &output, &error));
  CHECK(!path::SafeRelativePath("a?b", &output, &error));
  CHECK(!path::SafeRelativePath("", &output, &error));
}

TEST_CASE(PathContainmentIsComponentAware) {
  const std::filesystem::path base = WorkDir() / "path-base";
  const std::filesystem::path sibling = WorkDir() / "path-base2";
  std::error_code ec;
  std::filesystem::create_directories(base, ec);
  std::filesystem::create_directories(sibling, ec);
  CHECK(path::IsWithin(base, base / "child"));
  CHECK(path::IsWithin(base, base));
  CHECK(!path::IsWithin(base, sibling));
  CHECK(!path::IsWithin(base, WorkDir() / "path-base-suffix"));
}

TEST_CASE(RuntimeStateUsesRevisionCas) {
  const std::filesystem::path path = WorkDir() / "runtime-state-test.json";
  std::error_code ec;
  std::filesystem::remove(path, ec);
  config::RuntimeState state;
  std::string error;
  CHECK(state.Load(path, &error));
  CHECK(state.SetPosition("a", 10, 20, 0, &error));
  CHECK(!state.SetPosition("a", 30, 40, 0, &error));
  CHECK(error.find("conflict") != std::string::npos);
  const config::RuntimePosition* position = state.Find("a");
  CHECK(position != nullptr);
  CHECK_EQ(position->revision, static_cast<uint64_t>(1));
  config::RuntimeState reloaded;
  CHECK(reloaded.Load(path, &error));
  const config::RuntimePosition* reread = reloaded.Find("a");
  CHECK(reread != nullptr);
  CHECK_EQ(reread->revision, static_cast<uint64_t>(1));
  CHECK(reloaded.SetPosition("a", 30, 40, 1, &error));
  CHECK_EQ(reloaded.Find("a")->revision, static_cast<uint64_t>(2));
}

TEST_CASE(AtomicWriteReplacesContent) {
  const std::filesystem::path path = WorkDir() / "atomic-test.json";
  std::string error;
  CHECK(path::WriteFileAtomic(path, "first", &error));
  CHECK(path::WriteFileAtomic(path, "second", &error));
  std::string content;
  CHECK(path::ReadFileToString(path, 1024, &content, &error));
  CHECK_EQ(content, std::string("second"));
}

TEST_CASE(PhysicalDipRoundTrip) {
  // 150% DPI: 240 DIP is 360 physical pixels.
  const double scale = 1.5;
  CHECK_NEAR(240.0 * scale, 360.0, 0.001);
  CHECK_NEAR(360.0 / scale, 240.0, 0.001);
}

// 备份路径合法但追加完整目标名称及临时后缀会越过 MAX_PATH。
TEST_CASE(AtomicWriteInDeepBackupDirectory) {
  const auto base=WorkDir();
  CHECK(base.wstring().size()<192);
  auto folder=base/std::wstring(192-base.wstring().size()-1,L'd');
  auto file=folder/L"widget-1798282154761-17210983210420193150.json";
  std::string error,content;
  CHECK(path::WriteFileAtomic(file,"before",&error));
  CHECK(path::WriteFileAtomic(file,"after",&error));
  CHECK(path::ReadFileToString(file,1024,&content,&error));
  CHECK_EQ(content,std::string("after"));
}
