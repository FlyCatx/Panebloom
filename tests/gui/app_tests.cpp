#include "support/test_harness.h"

#include <windows.h>

#include <chrono>
#include <thread>
#include "common/json.h"
#include "common/path.h"
#include "common/strings.h"
#include "cJSON.h"

using namespace dw;
using namespace test;

namespace {

std::wstring Quote(const std::wstring& argument) {
  if (argument.find_first_of(L" \t\"") == std::wstring::npos) return argument;
  std::wstring output = L"\"";
  size_t backslashes = 0;
  for (wchar_t c : argument) {
    if (c == L'\\') {
      ++backslashes;
      continue;
    }
    if (c == L'"') {
      output.append(backslashes * 2 + 1, L'\\');
      output.push_back(L'"');
      backslashes = 0;
      continue;
    }
    output.append(backslashes, L'\\');
    backslashes = 0;
    output.push_back(c);
  }
  output.append(backslashes * 2, L'\\');
  output.push_back(L'"');
  return output;
}

struct Child {
  PROCESS_INFORMATION info{};
  bool started = false;
};

bool Spawn(const std::filesystem::path& executable, const std::vector<std::wstring>& arguments,
           Child* child, std::string* error) {
  std::wstring command_line = Quote(executable.wstring());
  for (const auto& argument : arguments) {
    command_line += L" ";
    command_line += Quote(argument);
  }
  std::vector<wchar_t> buffer(command_line.begin(), command_line.end());
  buffer.push_back(L'\0');
  STARTUPINFOW startup{};
  startup.cb = sizeof(startup);
  child->info = PROCESS_INFORMATION{};
  if (!CreateProcessW(executable.c_str(), buffer.data(), nullptr, nullptr, FALSE,
                      CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT, nullptr, nullptr, &startup,
                      &child->info)) {
    if (error) *error = "CreateProcess failed: " + Win32ErrorText(GetLastError());
    return false;
  }
  CloseHandle(child->info.hThread);
  child->info.hThread = nullptr;
  child->started = true;
  return true;
}

int WaitChild(Child* child, int timeout_ms, std::string* log) {
  if (!child || !child->started) return -1;
  const DWORD wait = WaitForSingleObject(child->info.hProcess, timeout_ms);
  if (wait != WAIT_OBJECT_0) {
    TerminateProcess(child->info.hProcess, 99);
    WaitForSingleObject(child->info.hProcess, 3000);
    if (log) *log = "process did not exit";
    return -1;
  }
  DWORD code = 0;
  GetExitCodeProcess(child->info.hProcess, &code);
  CloseHandle(child->info.hProcess);
  child->info.hProcess = nullptr;
  child->started = false;
  return static_cast<int>(code);
}

void CloseChild(Child* child) {
  if (!child || !child->info.hProcess) return;
  if (WaitForSingleObject(child->info.hProcess, 0) == WAIT_TIMEOUT) {
    TerminateProcess(child->info.hProcess, 0);
    WaitForSingleObject(child->info.hProcess, 3000);
  }
  CloseHandle(child->info.hProcess);
  child->info.hProcess = nullptr;
  child->started = false;
}

void WriteTheme(const std::filesystem::path& directory) {
  path::WriteFileAtomic(directory / L"theme.json",
                        "{\n"
                        "  \"schema_version\": 1,\n"
                        "  \"id\": \"dark\",\n"
                        "  \"colors\": {\"surface\":\"#171B22D9\",\"text\":\"#F2F5FAFF\","
                        "\"accent\":\"#4DA3FFFF\",\"muted\":\"#8B96A8FF\"},\n"
                        "  \"typography\": {\"family\":\"Segoe UI\",\"size\":14,\"weight\":400}\n"
                        "}\n",
                        nullptr);
}

void WriteConfig(const std::filesystem::path& directory, int widget_count, bool fixed_style = false) {
  std::string json = "{\"schema_version\":1,\"theme\":\"theme.json\",\"widgets\":[";
  for (int i = 0; i < widget_count; ++i) {
    if (i) json += ",";
    json += "{\"id\":\"w" + std::to_string(i) +
            "\",\"type\":\"text\",\"monitor\":\"primary\",\"anchor\":\"top-left\"," +
            "\"offset\":{\"x\":" + std::to_string(100 + i * 20) + ",\"y\":120}," +
            "\"size\":{\"width\":240,\"height\":100},\"layer\":\"overlay\"," +
            "\"topmost\":true,\"input\":\"drag\",\"draggable\":true,\"max_fps\":1," +
            (fixed_style ? "\"card_style\":\"color\"," : "") +
            "\"settings\":{\"text\":\"app test " + std::to_string(i) +
            "\",\"font_size\":16}}";
  }
  json += "]}";
  path::WriteFileAtomic(directory / L"widget.json", json, nullptr);
}

int DiagnosticsWindowCount(const std::filesystem::path& path) {
  std::string content;
  std::string error;
  if (!path::ReadFileToString(path, 4 * 1024 * 1024, &content, &error)) return -1;
  json::Document document;
  if (!json::Document::Parse(content, json::Limits{}, &document, &error)) return -1;
  const cJSON* windows = cJSON_GetObjectItemCaseSensitive(document.root(), "windows");
  return cJSON_IsArray(windows) ? cJSON_GetArraySize(windows) : -1;
}

int DiagnosticsPresents(const std::filesystem::path& path, const char* widget_id) {
  std::string content;
  std::string error;
  if (!path::ReadFileToString(path, 4 * 1024 * 1024, &content, &error)) return -1;
  json::Document document;
  if (!json::Document::Parse(content, json::Limits{}, &document, &error)) return -1;
  const cJSON* windows = cJSON_GetObjectItemCaseSensitive(document.root(), "windows");
  if (!cJSON_IsArray(windows)) return -1;
  for (const cJSON* window = windows->child; window; window = window->next) {
    const cJSON* id = cJSON_GetObjectItemCaseSensitive(window, "id");
    if (cJSON_IsString(id) && std::string(id->valuestring) == widget_id) {
      const cJSON* presents = cJSON_GetObjectItemCaseSensitive(window, "presents");
      return cJSON_IsNumber(presents) ? static_cast<int>(presents->valuedouble) : -1;
    }
  }
  return -1;
}

std::string ReadLog(const std::filesystem::path& data_dir) {
  std::string content;
  std::string error;
  path::ReadFileToString(data_dir / L"logs" / L"panebloom.log", 4 * 1024 * 1024, &content,
                         &error);
  return content;
}

struct WindowSearch {
  DWORD process_id = 0;
  HWND window = nullptr;
};

BOOL CALLBACK MatchWindow(HWND hwnd, LPARAM lparam) {
  auto* search = reinterpret_cast<WindowSearch*>(lparam);
  DWORD process_id = 0;
  GetWindowThreadProcessId(hwnd, &process_id);
  if (process_id != search->process_id) return TRUE;
  wchar_t class_name[128] = {};
  GetClassNameW(hwnd, class_name, 127);
  if (_wcsicmp(class_name, L"DesktopWidget.WidgetWindow") != 0) return TRUE;
  if (!IsWindowVisible(hwnd)) return TRUE;
  search->window = hwnd;
  return FALSE;
}

BOOL CALLBACK TopLevelCallback(HWND hwnd, LPARAM lparam) {
  auto* search = reinterpret_cast<WindowSearch*>(lparam);
  if (MatchWindow(hwnd, lparam) == FALSE) return FALSE;
  EnumChildWindows(hwnd, MatchWindow, lparam);
  return search->window ? FALSE : TRUE;
}

HWND WaitForAppWindow(DWORD process_id) {
  for (int i = 0; i < 100; ++i) {
    WindowSearch search;
    search.process_id = process_id;
    EnumWindows(TopLevelCallback, reinterpret_cast<LPARAM>(&search));
    if (search.window) return search.window;
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  }
  return nullptr;
}

std::vector<std::wstring> AppArguments(const std::filesystem::path& config,
                                       const std::filesystem::path& data,
                                       const std::filesystem::path& diagnostics) {
  return {L"--config", config.wstring(), L"--schemas", (SourceDir() / L"schemas").wstring(),
          L"--plugins", (BinDir() / L"plugins").wstring(), L"--worker",
          (BinDir() / L"plugin_worker.exe").wstring(), L"--data-dir", data.wstring(),
          L"--no-tray", L"--diagnostics", diagnostics.wstring()};
}

}  // namespace

TEST_CASE(AppStartsRendersStaticWidgetOnceAndExits) {
  const std::filesystem::path work = WorkDir() / "app-static";
  std::error_code ec;
  std::filesystem::remove_all(work, ec);
  path::EnsureDirectory(work / L"config", nullptr);
  WriteTheme(work / L"config");
  // 固定全彩样式，避免外部窗口切换造成自动样式的合法重绘。其他场景仍测默认值。
  WriteConfig(work / L"config", 1, true);
  const std::filesystem::path diagnostics = work / L"diagnostics.json";
  std::vector<std::wstring> arguments = AppArguments(work / L"config", work / L"data", diagnostics);
  arguments.push_back(L"--exit-after");
  arguments.push_back(L"4000");
  arguments.push_back(L"--no-live-wallpaper");
  Child child;
  std::string error;
  CHECK(Spawn(BinDir() / L"panebloom.exe", arguments, &child, &error));
  const int exit_code = WaitChild(&child, 15000, &error);
  CHECK_EQ(exit_code, 0);
  CHECK_EQ(DiagnosticsWindowCount(diagnostics), 1);
  const int presents = DiagnosticsPresents(diagnostics, "w0");
  CHECK(presents >= 1);
  CHECK(presents <= 2);
  const std::string log = ReadLog(work / L"data");
  CHECK(log.find("window.created") != std::string::npos);
  CHECK(log.find("app.shutdown.done") != std::string::npos);
}

TEST_CASE(AppUiSelfTestEditsLinksList) {
  const std::filesystem::path work = WorkDir() / "app-ui-self-test";
  std::error_code ec;
  std::filesystem::remove_all(work, ec);
  path::EnsureDirectory(work / L"config", nullptr);
  WriteTheme(work / L"config");
  WriteConfig(work / L"config", 1);
  const std::filesystem::path diagnostics = work / L"diagnostics.json";
  std::vector<std::wstring> arguments = AppArguments(work / L"config", work / L"data", diagnostics);
  arguments.push_back(L"--ui-self-test");
  Child child;
  std::string error;
  CHECK(Spawn(BinDir() / L"dw_acceptance_host.exe", arguments, &child, &error));
  const int exit_code = WaitChild(&child, 25000, &error);
  CHECK_EQ(exit_code, 0);
  const std::string log = ReadLog(work / L"data");
  CHECK(log.find("\"event\":\"ui.self_test\"") != std::string::npos);
  CHECK(log.find("\"ok\":\"true\"") != std::string::npos);
}

HWND FindAppHostWindow(DWORD process_id) {
  HWND window = nullptr;
  while ((window = FindWindowExW(HWND_MESSAGE, window, L"DesktopWidget.AppHost", nullptr))) {
    DWORD owner = 0;
    GetWindowThreadProcessId(window, &owner);
    if (owner == process_id) return window;
  }
  return nullptr;
}

TEST_CASE(AppDisplayChangeReflowKeepsWindows) {
  const std::filesystem::path work = WorkDir() / "app-display-change";
  std::error_code ec;
  std::filesystem::remove_all(work, ec);
  path::EnsureDirectory(work / L"config", nullptr);
  WriteTheme(work / L"config");
  WriteConfig(work / L"config", 1);
  const std::filesystem::path diagnostics = work / L"diagnostics.json";
  std::vector<std::wstring> arguments = AppArguments(work / L"config", work / L"data", diagnostics);
  arguments.push_back(L"--exit-after");
  arguments.push_back(L"7000");
  Child child;
  std::string error;
  CHECK(Spawn(BinDir() / L"panebloom.exe", arguments, &child, &error));
  std::this_thread::sleep_for(std::chrono::milliseconds(2200));
  HWND host = FindAppHostWindow(child.info.dwProcessId);
  CHECK(host != nullptr);
  if (host) {
    SendMessageW(host, WM_DISPLAYCHANGE, 0, 0);
    PostMessageW(host, WM_SETTINGCHANGE, SPI_SETWORKAREA, 0);
  }
  std::this_thread::sleep_for(std::chrono::milliseconds(1200));
  CHECK(IsWindow(host) != FALSE);
  const int exit_code = WaitChild(&child, 15000, &error);
  CHECK_EQ(exit_code, 0);
  CHECK_EQ(DiagnosticsWindowCount(diagnostics), 1);
  const std::string log = ReadLog(work / L"data");
  CHECK(log.find("app.shutdown.done") != std::string::npos);
}

TEST_CASE(AppSessionLockAndUnlockPauseRendering) {
  const std::filesystem::path work = WorkDir() / "app-session-lock";
  std::error_code ec;
  std::filesystem::remove_all(work, ec);
  path::EnsureDirectory(work / L"config", nullptr);
  WriteTheme(work / L"config");
  WriteConfig(work / L"config", 1);
  const std::filesystem::path diagnostics = work / L"diagnostics.json";
  std::vector<std::wstring> arguments = AppArguments(work / L"config", work / L"data", diagnostics);
  arguments.push_back(L"--exit-after");
  arguments.push_back(L"7000");
  Child child;
  std::string error;
  CHECK(Spawn(BinDir() / L"panebloom.exe", arguments, &child, &error));
  std::this_thread::sleep_for(std::chrono::milliseconds(2000));
  HWND host = FindAppHostWindow(child.info.dwProcessId);
  CHECK(host != nullptr);
  if (host) {
    SendMessageW(host, WM_WTSSESSION_CHANGE, WTS_SESSION_LOCK, 0);
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
    SendMessageW(host, WM_WTSSESSION_CHANGE, WTS_SESSION_UNLOCK, 0);
  }
  const int exit_code = WaitChild(&child, 15000, &error);
  CHECK_EQ(exit_code, 0);
  const std::string log = ReadLog(work / L"data");
  CHECK(log.find("app.session.locked") != std::string::npos);
  CHECK(log.find("app.session.unlocked") != std::string::npos);
  CHECK(log.find("app.shutdown.done") != std::string::npos);
}

TEST_CASE(AppReloadsValidConfigAndRejectsInvalidCandidate) {
  const std::filesystem::path work = WorkDir() / "app-reload";
  std::error_code ec;
  std::filesystem::remove_all(work, ec);
  path::EnsureDirectory(work / L"config", nullptr);
  WriteTheme(work / L"config");
  WriteConfig(work / L"config", 1);
  const std::filesystem::path diagnostics = work / L"diagnostics.json";
  std::vector<std::wstring> arguments = AppArguments(work / L"config", work / L"data", diagnostics);
  arguments.push_back(L"--exit-after");
  arguments.push_back(L"8000");
  Child child;
  std::string error;
  CHECK(Spawn(BinDir() / L"panebloom.exe", arguments, &child, &error));
  std::this_thread::sleep_for(std::chrono::milliseconds(1800));
  WriteConfig(work / L"config", 2);
  std::this_thread::sleep_for(std::chrono::milliseconds(2200));
  path::WriteFileAtomic(work / L"config" / L"widget.json", "{invalid", nullptr);
  std::this_thread::sleep_for(std::chrono::milliseconds(1800));
  const int exit_code = WaitChild(&child, 15000, &error);
  CHECK_EQ(exit_code, 0);
  CHECK_EQ(DiagnosticsWindowCount(diagnostics), 2);
  const std::string log = ReadLog(work / L"data");
  CHECK(log.find("config.reloaded") != std::string::npos);
  CHECK(log.find("config.reload.rejected") != std::string::npos);
  CHECK(log.find("kept_previous") != std::string::npos);
}

TEST_CASE(AppControlledGpuRebuildRestoresWindows) {
  const std::filesystem::path work = WorkDir() / "app-rebuild";
  std::error_code ec;
  std::filesystem::remove_all(work, ec);
  path::EnsureDirectory(work / L"config", nullptr);
  WriteTheme(work / L"config");
  WriteConfig(work / L"config", 1);
  const std::filesystem::path diagnostics = work / L"diagnostics.json";
  std::vector<std::wstring> arguments = AppArguments(work / L"config", work / L"data", diagnostics);
  arguments.push_back(L"--simulate-device-rebuild");
  arguments.push_back(L"--exit-after");
  arguments.push_back(L"5000");
  Child child;
  std::string error;
  CHECK(Spawn(BinDir() / L"panebloom.exe", arguments, &child, &error));
  CHECK_EQ(WaitChild(&child, 15000, &error), 0);
  const std::string log = ReadLog(work / L"data");
  CHECK(log.find("gfx.rebuild.controlled") != std::string::npos);
  CHECK(log.find("gfx.rebuild.done") != std::string::npos);
  CHECK_EQ(DiagnosticsWindowCount(diagnostics), 1);
}

TEST_CASE(AppBindsDesktopLayerWhenAvailable) {
  const std::filesystem::path work = WorkDir() / "app-desktop";
  std::error_code ec;
  std::filesystem::remove_all(work, ec);
  path::EnsureDirectory(work / L"config", nullptr);
  WriteTheme(work / L"config");
  path::WriteFileAtomic(
      work / L"config" / L"widget.json",
      "{\"schema_version\":1,\"theme\":\"theme.json\",\"widgets\":["
      "{\"id\":\"desk\",\"type\":\"text\",\"monitor\":\"primary\",\"anchor\":\"top-left\","
      "\"offset\":{\"x\":120,\"y\":120},\"size\":{\"width\":260,\"height\":100},"
      "\"layer\":\"desktop\",\"topmost\":false,\"input\":\"interactive\","
      "\"draggable\":true,\"max_fps\":1,"
      "\"settings\":{\"text\":\"desktop layer\",\"font_size\":16}}]}",
      nullptr);
  std::vector<std::wstring> arguments =
      AppArguments(work / L"config", work / L"data", work / L"diagnostics.json");
  arguments.push_back(L"--exit-after");
  arguments.push_back(L"5000");
  Child child;
  std::string error;
  CHECK(Spawn(BinDir() / L"panebloom.exe", arguments, &child, &error));
  HWND window = WaitForAppWindow(child.info.dwProcessId);
  CHECK(window != nullptr);
  std::this_thread::sleep_for(std::chrono::milliseconds(1500));
  HWND parent = GetAncestor(window, GA_PARENT);
  if (!parent) {
    CloseChild(&child);
    throw Failure("desktop layer has no Explorer desktop host");
  }
  wchar_t class_name[128] = {};
  GetClassNameW(parent, class_name, 127);
  CHECK(_wcsicmp(class_name, L"SHELLDLL_DefView") == 0);
  CHECK_EQ(WaitChild(&child, 15000, &error), 0);
}

TEST_CASE(AppNewDefaultWidgetsAndManagementCenterStart) {
  const std::filesystem::path work = WorkDir() / "app-default";
  std::error_code ec;
  std::filesystem::remove_all(work, ec);
  path::EnsureDirectory(work / L"config", nullptr);
  std::filesystem::copy_file(SourceDir() / L"config" / L"widget.json",
                             work / L"config" / L"widget.json",
                             std::filesystem::copy_options::overwrite_existing, ec);
  CHECK(!ec);
  std::filesystem::copy_file(SourceDir() / L"config" / L"theme.json",
                             work / L"config" / L"theme.json",
                             std::filesystem::copy_options::overwrite_existing, ec);
  CHECK(!ec);
  const std::filesystem::path diagnostics = work / L"diagnostics.json";
  std::vector<std::wstring> arguments = AppArguments(work / L"config", work / L"data", diagnostics);
  arguments.push_back(L"--open-manager");
  arguments.push_back(L"--exit-after");
  arguments.push_back(L"5000");
  Child child;
  std::string error;
  CHECK(Spawn(BinDir() / L"panebloom.exe", arguments, &child, &error));
  CHECK_EQ(WaitChild(&child, 20000, &error), 0);
  CHECK_EQ(DiagnosticsWindowCount(diagnostics), 7);
  const std::string log = ReadLog(work / L"data");
  CHECK(log.find("management.open") != std::string::npos);
  CHECK(log.find("content.welcome_note.created") != std::string::npos);
  CHECK(path::PathExists(work / L"data" / L"content" / L"content.json"));
  CHECK(path::PathExists(work / L"data" / L"settings.json"));
}

TEST_CASE(AppCapturesManagementAndEditorShellSamples) {
  const std::filesystem::path work = WorkDir() / "app-ui-capture";
  std::error_code ec;
  std::filesystem::remove_all(work, ec);
  path::EnsureDirectory(work / L"config", nullptr);
  std::filesystem::copy_file(SourceDir() / L"config" / L"widget.json",
                             work / L"config" / L"widget.json",
                             std::filesystem::copy_options::overwrite_existing, ec);
  CHECK(!ec);
  std::filesystem::copy_file(SourceDir() / L"config" / L"theme.json",
                             work / L"config" / L"theme.json",
                             std::filesystem::copy_options::overwrite_existing, ec);
  CHECK(!ec);
  const std::filesystem::path shots = work / L"shots";
  path::EnsureDirectory(shots, nullptr);
  std::vector<std::wstring> arguments =
      AppArguments(work / L"config", work / L"data", work / L"diagnostics.json");
  arguments.push_back(L"--capture-ui");
  arguments.push_back(shots.wstring());
  Child child;
  std::string error;
  CHECK(Spawn(BinDir() / L"panebloom.exe", arguments, &child, &error));
  CHECK_EQ(WaitChild(&child, 120000, &error), 0);
  int png_count = 0;
  for (const auto& entry : std::filesystem::directory_iterator(shots, ec)) {
    if (entry.is_regular_file() && entry.path().extension() == L".png") ++png_count;
  }
  // 36 张管理页、90 张小窗口、4 张编辑器、3 张同尺寸参考和 9 张历史状态及 2 张设置页底部截图。
  CHECK_EQ(png_count, 144);
  for (const auto* file : {L"tile-menu.png",L"settings.png",L"about.png",L"history-06-restored.png",
                           L"history-08-branch.png",L"history-09-scroll.png",
                           L"history-services-bottom.png",L"history-about-bottom.png"})
    CHECK(std::filesystem::file_size(shots/file,ec)>0 && !ec);
  for (const auto* theme : {"dark", "light"}) {
    for (int dpi : {96, 120, 144, 168, 192}) {
      const auto name = std::string("responsive-") + theme + "-p1-dpi" + std::to_string(dpi) + ".png";
      CHECK(std::filesystem::file_size(shots / name, ec) > 0 && !ec);
    }
  }
  CHECK(path::PathExists(shots / L"manager-dark-zh-p0.png"));
  CHECK(path::PathExists(shots / L"manager-dark-zh-p6.png"));
  CHECK(path::PathExists(shots / L"manager-dark-zh-p7.png"));
  CHECK(path::PathExists(shots / L"manager-dark-zh-p8.png"));
  CHECK(path::PathExists(shots / L"editor-shell-light-en.png"));
  CHECK(path::PathExists(shots / L"responsive-dark-p2-dpi192.png"));
  const std::string log = ReadLog(work / L"data");
  CHECK(log.find("ui.capture.done") != std::string::npos);
  CHECK(log.find("ui.theme") != std::string::npos);
}

TEST_CASE(AppValidateRejectsInvalidConfiguration) {  const std::filesystem::path work = WorkDir() / "app-validate";
  std::error_code ec;
  std::filesystem::remove_all(work, ec);
  path::EnsureDirectory(work / L"valid", nullptr);
  WriteTheme(work / L"valid");
  WriteConfig(work / L"valid", 1);
  path::EnsureDirectory(work / L"invalid", nullptr);
  WriteTheme(work / L"invalid");
  path::WriteFileAtomic(work / L"invalid" / L"widget.json",
                        "{\"schema_version\":2,\"theme\":\"theme.json\",\"widgets\":[]}", nullptr);

  Child child;
  std::string error;
  CHECK(Spawn(BinDir() / L"panebloom.exe",
              {L"--validate", L"--config", (work / L"valid").wstring(), L"--schemas",
               (SourceDir() / L"schemas").wstring(), L"--data-dir", (work / L"data-valid").wstring()},
              &child, &error));
  CHECK_EQ(WaitChild(&child, 10000, &error), 0);

  CHECK(Spawn(BinDir() / L"panebloom.exe",
              {L"--validate", L"--config", (work / L"invalid").wstring(), L"--schemas",
               (SourceDir() / L"schemas").wstring(), L"--data-dir", (work / L"data-invalid").wstring()},
              &child, &error));
  CHECK_EQ(WaitChild(&child, 10000, &error), 2);
}

// 使用隔离数据启动日历，核对实际客户区与最大化状态，并覆盖停靠区变更通知。
TEST_CASE(CalendarMaximizeTracksWorkAreaAndRestores) {
  const auto work = WorkDir() / ("calendar-" + RandomHex(4));
  path::EnsureDirectory(work / L"config", nullptr);
  WriteTheme(work / L"config");
  WriteConfig(work / L"config", 1);
  auto args = AppArguments(work / L"config", work / L"data", work / L"diagnostics.json");
  args.insert(args.end(), {L"--calendar", L"--exit-after", L"4500", L"--no-live-wallpaper"});
  Child child;
  std::string error;
  CHECK(Spawn(BinDir() / L"panebloom.exe", args, &child, &error));
  HWND calendar = nullptr;
  for (int i = 0; i < 60 && !calendar; ++i) {
    HWND h = nullptr;
    while ((h = FindWindowExW(nullptr, h, L"DesktopWidgetCalendarWindow", nullptr))) {
      DWORD pid = 0;
      GetWindowThreadProcessId(h, &pid);
      if (pid == child.info.dwProcessId && IsWindowVisible(h)) { calendar = h; break; }
    }
    if (!calendar) std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }
  bool maximized = false, restored = false;
  if (calendar && !(GetWindowLongPtrW(calendar, GWL_STYLE) & WS_POPUP)) {
    const auto old = SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    PostMessageW(calendar, WM_SYSCOMMAND, SC_MAXIMIZE, 0);
    PostMessageW(calendar, WM_SETTINGCHANGE, SPI_SETWORKAREA, 0);
    for (int i = 0; i < 30; ++i) {
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
      MONITORINFO monitor{};
      monitor.cbSize = sizeof(monitor);
      RECT client{};
      if (!IsZoomed(calendar) || !GetClientRect(calendar, &client) ||
          !GetMonitorInfoW(MonitorFromWindow(calendar, MONITOR_DEFAULTTONEAREST), &monitor)) continue;
      MapWindowPoints(calendar, nullptr, reinterpret_cast<POINT*>(&client), 2);
      if (EqualRect(&client, &monitor.rcWork)) { maximized = true; break; }
    }
    PostMessageW(calendar, WM_SYSCOMMAND, SC_RESTORE, 0);
    for (int i = 0; i < 20; ++i) {
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
      if (IsWindowVisible(calendar) && !IsZoomed(calendar)) { restored = true; break; }
    }
    if (old) SetThreadDpiAwarenessContext(old);
  }
  CHECK_EQ(WaitChild(&child, 15000, &error), 0);
  CHECK(maximized);
  CHECK(restored);
}
