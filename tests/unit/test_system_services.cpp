#include <windows.h>

#include <chrono>
#include <condition_variable>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>

#include "support/test_harness.h"
#include "system/system_services.h"

using namespace dw;
using namespace test;

TEST_CASE(FolderServiceEnumeratesSortsAndReportsErrors) {
  const std::filesystem::path root = WorkDir() / "folder-service-test";
  std::error_code ec;
  std::filesystem::remove_all(root, ec);
  std::filesystem::create_directories(root / "zdir", ec);
  std::filesystem::create_directories(root / "adir", ec);
  std::ofstream(root / "b.txt") << "b";
  std::ofstream(root / "a.txt") << "a";

  system::FolderService service;
  std::mutex mutex;
  std::condition_variable condition;
  bool done = false;
  std::string start_error;
  CHECK(service.Start(
      [&] {
        std::lock_guard<std::mutex> lock(mutex);
        done = true;
        condition.notify_all();
      },
      &start_error));
  const auto wait_done = [&]() {
    std::unique_lock<std::mutex> lock(mutex);
    return condition.wait_for(lock, std::chrono::seconds(3), [&] { return done; });
  };
  service.Request(root.string(), true);
  CHECK(wait_done());
  auto snapshot = service.Snapshot(root.string());
  CHECK(snapshot != nullptr);
  if (snapshot) {
    CHECK_EQ(snapshot->entries.size(), static_cast<size_t>(4));
    if (snapshot->entries.size() == 4) {
      CHECK_EQ(snapshot->entries[0].name, std::string("adir"));
      CHECK_EQ(snapshot->entries[1].name, std::string("zdir"));
      CHECK_EQ(snapshot->entries[2].name, std::string("a.txt"));
      CHECK_EQ(snapshot->entries[3].name, std::string("b.txt"));
    }
  }
  CHECK_EQ(system::FolderService::Parent((root / "adir").string()), root.string());

  {
    std::lock_guard<std::mutex> lock(mutex);
    done = false;
  }
  service.Request((root / "missing").string(), true);
  CHECK(wait_done());
  auto missing = service.Snapshot((root / "missing").string());
  CHECK(missing != nullptr);
  if (missing) CHECK(!missing->error.empty());
  service.Stop();
  std::filesystem::remove_all(root, ec);
}

TEST_CASE(ClipboardServiceCapturesClearsAndCopies) {
  HWND host = CreateWindowExW(0, L"STATIC", L"clipboard-test", 0, 0, 0, 0, 0,
                              HWND_MESSAGE, nullptr, nullptr, nullptr);
  CHECK(host != nullptr);
  if (!host) return;
  system::ClipboardService service;
  service.SetHost(host);
  std::string error;
  CHECK(service.SetEnabled(true, &error));
  CHECK(service.enabled());
  if (OpenClipboard(host)) {
    EmptyClipboard();
    const wchar_t* text = L"self-test clipboard";
    const size_t bytes = (wcslen(text) + 1) * sizeof(wchar_t);
    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes);
    CHECK(memory != nullptr);
    if (memory) {
      void* destination = GlobalLock(memory);
      CHECK(destination != nullptr);
      if (destination) {
        memcpy(destination, text, bytes);
        GlobalUnlock(memory);
        CHECK(SetClipboardData(CF_UNICODETEXT, memory) != nullptr);
      }
    }
    CloseClipboard();
  }
  service.HandleMessage(WM_CLIPBOARDUPDATE);
  auto snapshot = service.Snapshot();
  CHECK(snapshot != nullptr);
  CHECK_EQ(snapshot->items.size(), static_cast<size_t>(1));
  if (!snapshot->items.empty()) {
    CHECK_EQ(snapshot->items.front(), std::string("self-test clipboard"));
  }
  service.CopyToClipboard(0);
  service.Clear();
  CHECK_EQ(service.Snapshot()->items.size(), static_cast<size_t>(0));
  CHECK(service.SetEnabled(false, &error));
  DestroyWindow(host);
}
