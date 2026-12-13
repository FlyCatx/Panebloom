#include "support/test_harness.h"

#include <windows.h>

#include <chrono>
#include <iostream>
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

bool Spawn(const std::filesystem::path& executable, const std::vector<std::wstring>& arguments,
           PROCESS_INFORMATION* process, std::string* error) {
  std::wstring command_line = Quote(executable.wstring());
  for (const auto& argument : arguments) {
    command_line += L" ";
    command_line += Quote(argument);
  }
  std::vector<wchar_t> buffer(command_line.begin(), command_line.end());
  buffer.push_back(L'\0');
  STARTUPINFOW startup{};
  startup.cb = sizeof(startup);
  *process = PROCESS_INFORMATION{};
  if (!CreateProcessW(executable.c_str(), buffer.data(), nullptr, nullptr, FALSE,
                      CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT, nullptr, nullptr, &startup,
                      process)) {
    if (error) {
      *error = "CreateProcess failed for " + Utf16ToUtf8(executable.wstring()) + ": " +
               Win32ErrorText(GetLastError());
    }
    return false;
  }
  CloseHandle(process->hThread);
  process->hThread = nullptr;
  return true;
}

struct WindowSearch {
  DWORD process_id = 0;
  const wchar_t* class_name = nullptr;
  HWND window = nullptr;
};

BOOL CALLBACK FindWindowCallback(HWND hwnd, LPARAM lparam) {
  auto* search = reinterpret_cast<WindowSearch*>(lparam);
  DWORD process_id = 0;
  GetWindowThreadProcessId(hwnd, &process_id);
  if (process_id == search->process_id && IsWindowVisible(hwnd)) {
    wchar_t class_name[256] = {};
    GetClassNameW(hwnd, class_name, 255);
    if (_wcsicmp(class_name, search->class_name) == 0) {
      search->window = hwnd;
      return FALSE;
    }
  }
  if (EnumChildWindows(hwnd, FindWindowCallback, lparam) == FALSE && search->window) {
    return FALSE;
  }
  return TRUE;
}

HWND WaitForWindow(DWORD process_id, const wchar_t* class_name, int timeout_ms) {
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
  while (std::chrono::steady_clock::now() < deadline) {
    WindowSearch search;
    search.process_id = process_id;
    search.class_name = class_name;
    EnumWindows(FindWindowCallback, reinterpret_cast<LPARAM>(&search));
    if (search.window) return search.window;
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  }
  return nullptr;
}

int ReadCount(const std::filesystem::path& path, const char* key) {
  std::string content;
  std::string error;
  if (!path::ReadFileToString(path, 64 * 1024, &content, &error)) return -1;
  json::Document document;
  if (!json::Document::Parse(content, json::Limits{}, &document, &error)) return -1;
  const cJSON* value = cJSON_GetObjectItemCaseSensitive(document.root(), key);
  if (!cJSON_IsNumber(value)) return -1;
  return static_cast<int>(value->valuedouble);
}

void MoveCursorExact(int x, int y);

void Click(int x, int y) {
  MoveCursorExact(x, y);
  std::this_thread::sleep_for(std::chrono::milliseconds(80));
  mouse_event(MOUSEEVENTF_LEFTDOWN, 0, 0, 0, 0);
  std::this_thread::sleep_for(std::chrono::milliseconds(40));
  mouse_event(MOUSEEVENTF_LEFTUP, 0, 0, 0, 0);
}

void Wheel(int x, int y) {
  MoveCursorExact(x, y);
  std::this_thread::sleep_for(std::chrono::milliseconds(80));
  mouse_event(MOUSEEVENTF_WHEEL, 0, 0, WHEEL_DELTA, 0);
}

void StopProcess(PROCESS_INFORMATION* process) {
  if (!process || !process->hProcess) return;
  if (WaitForSingleObject(process->hProcess, 0) == WAIT_TIMEOUT) {
    TerminateProcess(process->hProcess, 0);
    WaitForSingleObject(process->hProcess, 3000);
  }
  CloseHandle(process->hProcess);
  process->hProcess = nullptr;
}

struct ChildGuard {
  PROCESS_INFORMATION* process = nullptr;
  ~ChildGuard() { StopProcess(process); }
};

void MoveCursorExact(int x, int y) {
  for (int attempt = 0; attempt < 4; ++attempt) {
    SetCursorPos(x, y);
    POINT current{};
    if (GetCursorPos(&current) && current.x == x && current.y == y) return;
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
  }
}

}  // namespace

TEST_CASE(DragMovesInteractiveWidget) {
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
  const std::filesystem::path app_path = BinDir() / L"desktop_widget.exe";
  CHECK(path::PathExists(app_path));
  const std::filesystem::path data_dir = WorkDir() / (L"drag-data-" + Utf8ToUtf16(RandomHex(4)));
  std::error_code ec;
  std::filesystem::remove_all(data_dir, ec);
  const std::filesystem::path fixture_dir = SourceDir() / L"tests" / L"fixtures" / L"drag";
  const std::filesystem::path config_dir = WorkDir() / (L"drag-config-" + Utf8ToUtf16(RandomHex(4)));
  std::filesystem::remove_all(config_dir, ec);
  std::filesystem::copy(fixture_dir, config_dir,
                        std::filesystem::copy_options::recursive |
                            std::filesystem::copy_options::overwrite_existing, ec);
  CHECK(!ec);
  PROCESS_INFORMATION app{};
  std::string error;
  CHECK(Spawn(app_path,
              {L"--config", config_dir.wstring(), L"--schemas", (SourceDir() / L"schemas").wstring(),
               L"--plugins", (BinDir() / L"plugins").wstring(), L"--worker",
               (BinDir() / L"plugin_worker.exe").wstring(), L"--data-dir", data_dir.wstring(),
               L"--no-tray", L"--no-live-wallpaper", L"--exit-after", L"15000"},
              &app, &error));
  ChildGuard guard{&app};
  HWND widget = WaitForWindow(app.dwProcessId, L"DesktopWidget.WidgetWindow", 10000);
  CHECK(widget != nullptr);
  RECT before{};
  GetWindowRect(widget, &before);
  const int center_x = (before.left + before.right) / 2;
  const int center_y = (before.top + before.bottom) / 2;
  const LPARAM center_client = MAKELPARAM((before.right - before.left) / 2,
                                          (before.bottom - before.top) / 2);
  MoveCursorExact(center_x, center_y);
  POINT cursor{};
  CHECK(GetCursorPos(&cursor) && cursor.x == center_x && cursor.y == center_y);
  std::this_thread::sleep_for(std::chrono::milliseconds(120));
  SendMessageW(widget, WM_LBUTTONDOWN, MK_LBUTTON, center_client);
  const LPARAM destination_client = MAKELPARAM(
      (before.right - before.left) / 2 + 400, (before.bottom - before.top) / 2 + 300);
  SendMessageW(widget, WM_MOUSEMOVE, MK_LBUTTON, destination_client);
  RECT preview{};
  CHECK(GetWindowRect(widget, &preview));
  CHECK_EQ(preview.left, before.left + 400);
  CHECK_EQ(preview.top, before.top + 300);
  SendMessageW(widget, WM_KEYDOWN, VK_ESCAPE, 0);
  CHECK(GetWindowRect(widget, &preview));
  CHECK(EqualRect(&preview, &before));
  // 快速松手时没有最后一次 WM_MOUSEMOVE，仍按松手坐标提交。
  MoveCursorExact(center_x, center_y);
  SendMessageW(widget, WM_LBUTTONDOWN, MK_LBUTTON, center_client);
  SendMessageW(widget, WM_LBUTTONUP, 0, destination_client);
  std::this_thread::sleep_for(std::chrono::milliseconds(500));
  HWND moved_widget = WaitForWindow(app.dwProcessId, L"DesktopWidget.WidgetWindow", 1000);
  if (moved_widget) CHECK(moved_widget == widget);
  RECT after{};
  GetWindowRect(widget, &after);
  // 吸附落位后再次验证四角未重新变为矩形，并保留中心的绘制范围。
  HRGN moved_shape = CreateRectRgn(0, 0, 0, 0);
  CHECK(moved_shape != nullptr);
  CHECK_EQ(GetWindowRgn(widget, moved_shape), COMPLEXREGION);
  for (LONG x : {0L, after.right - after.left - 1})
    for (LONG y : {0L, after.bottom - after.top - 1})
      CHECK(!PtInRegion(moved_shape, x, y));
  CHECK(PtInRegion(moved_shape, (after.right - after.left) / 2, (after.bottom - after.top) / 2));
  DeleteObject(moved_shape);
  const int dx = after.left - before.left;
  const int dy = after.top - before.top;
  // 0.2.0 起拖动按网格吸附：位移是合法单元格的整数倍，允许为零（未跨格）
  // 或一个/多个节距；仍然拒绝完全没有响应拖动的情况。
  const double dpi_scale = static_cast<double>(GetDpiForWindow(widget)) / 96.0;
  const int expected_dx = static_cast<int>(400 * dpi_scale);
  const int expected_dy = static_cast<int>(300 * dpi_scale);
  CHECK(dx >= 0 && dx <= expected_dx * 1.6);
  CHECK(dy >= -1 * dpi_scale && dy <= expected_dy * 1.6);
  CHECK(dx != 0 || dy != 0);
  CHECK(WaitForSingleObject(app.hProcess, 0) == WAIT_TIMEOUT);
  MoveCursorExact((after.left + after.right) / 2, (after.top + after.bottom) / 2);
  for (int repeat = 0; repeat < 5; ++repeat) {
    CHECK(PostMessageW(widget, WM_RBUTTONUP, 0, center_client));
    const HWND menu = WaitForWindow(app.dwProcessId, L"DesktopWidget.PopupMenu", 2000);
    CHECK(menu != nullptr);
    CHECK(PostMessageW(menu, WM_KEYDOWN, VK_ESCAPE, 0));
    for (int wait = 0; wait < 30 && IsWindow(menu); ++wait) {
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    CHECK(!IsWindow(menu));
  }
  StopProcess(&app);
}

TEST_CASE(DesktopWidgetStaysBehindForegroundWindow) {
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
  const std::filesystem::path probe_path = BinDir() / L"input_probe.exe";
  const std::filesystem::path app_path = BinDir() / L"desktop_widget.exe";
  CHECK(path::PathExists(probe_path));
  CHECK(path::PathExists(app_path));
  path::EnsureDirectory(WorkDir(), nullptr);
  const std::filesystem::path counts = WorkDir() / L"probe-counts.json";
  std::error_code ec;
  std::filesystem::remove(counts, ec);
  const std::filesystem::path data_dir = WorkDir() / (L"input-data-" + Utf8ToUtf16(RandomHex(4)));
  std::filesystem::remove_all(data_dir, ec);

  PROCESS_INFORMATION probe{};
  std::string error;
  CHECK(Spawn(probe_path,
              {L"--output", counts.wstring(), L"--x", L"0", L"--y", L"0", L"--w", L"800",
               L"--h", L"600", L"--duration", L"15000"},
              &probe, &error));
  ChildGuard probe_guard{&probe};
  HWND probe_window = WaitForWindow(probe.dwProcessId, L"DesktopWidget.InputProbe", 5000);
  CHECK(probe_window != nullptr);
  // The probe stays in front. A desktop-layer widget must never intercept its
  // foreground input, even when the probe overlaps the widget rectangle.
  SetForegroundWindow(probe_window);

  PROCESS_INFORMATION app{};
  const std::filesystem::path fixture_dir = SourceDir() / L"tests" / L"fixtures" / L"input";
  const std::filesystem::path config_dir =
      WorkDir() / (L"input-config-" + Utf8ToUtf16(RandomHex(4)));
  std::filesystem::remove_all(config_dir, ec);
  std::filesystem::copy(fixture_dir, config_dir,
                        std::filesystem::copy_options::recursive |
                            std::filesystem::copy_options::overwrite_existing,
                        ec);
  CHECK(!ec);
  CHECK(Spawn(app_path,
              {L"--config", config_dir.wstring(), L"--schemas", (SourceDir() / L"schemas").wstring(),
               L"--plugins", (BinDir() / L"plugins").wstring(), L"--worker",
               (BinDir() / L"plugin_worker.exe").wstring(), L"--data-dir", data_dir.wstring(),
               L"--no-tray", L"--exit-after", L"12000"},
              &app, &error));
  ChildGuard app_guard{&app};
  HWND widget = WaitForWindow(app.dwProcessId, L"DesktopWidget.WidgetWindow", 10000);
  CHECK(widget != nullptr);
  RECT rect{};
  GetWindowRect(widget, &rect);
  CHECK((GetWindowLongPtrW(widget, GWL_STYLE) & WS_CHILD) != 0);
  HWND parent = GetAncestor(widget, GA_PARENT);
  CHECK(parent != nullptr);
  wchar_t parent_class[128] = {};
  GetClassNameW(parent, parent_class, 127);
  CHECK(_wcsicmp(parent_class, L"SHELLDLL_DefView") == 0);
  const UINT dpi = GetDpiForWindow(widget);
  const double scale = static_cast<double>(dpi) / 96.0;
  const int outside_x = std::max(4, static_cast<int>(rect.left) - static_cast<int>(60 * scale));
  const int outside_y = std::max(4, static_cast<int>(rect.top) - static_cast<int>(60 * scale));
  const int inside_x = rect.left + (rect.right - rect.left) / 2;
  const int inside_y = rect.top + (rect.bottom - rect.top) / 2;
  const int region_x = rect.left + (rect.right - rect.left) * 3 / 4;
  const int region_y = rect.top + (rect.bottom - rect.top) * 3 / 4;
  // 直接检查 Explorer 子窗口命中顺序：桌面图标 ListView 不能盖住组件。
  POINT desktop_point{inside_x, inside_y};
  ScreenToClient(parent, &desktop_point);
  CHECK_EQ(ChildWindowFromPointEx(parent, desktop_point,
                                 CWP_SKIPINVISIBLE | CWP_SKIPTRANSPARENT), widget);
  CHECK_EQ(SendMessageW(widget, WM_NCHITTEST, 0, MAKELPARAM(inside_x, inside_y)),
           static_cast<LRESULT>(HTCLIENT));
  CHECK_EQ(SendMessageW(widget, WM_NCHITTEST, 0, MAKELPARAM(rect.left + 1, rect.top + 1)),
           static_cast<LRESULT>(HTTRANSPARENT));
  // 窗口外包区域剔除四角并保留中心和四条边的中点。
  HRGN shape = CreateRectRgn(0, 0, 0, 0);
  CHECK(shape != nullptr);
  CHECK_EQ(GetWindowRgn(widget, shape), COMPLEXREGION);
  const int right = rect.right - rect.left - 1, bottom = rect.bottom - rect.top - 1;
  for (int x : {0, right}) {
    for (int y : {0, bottom}) CHECK(!PtInRegion(shape, x, y));
    CHECK(PtInRegion(shape, x, bottom / 2));
  }
  for (int y : {0, bottom / 2, bottom}) CHECK(PtInRegion(shape, right / 2, y));
  DeleteObject(shape);
  std::this_thread::sleep_for(std::chrono::milliseconds(600));

  Click(outside_x, outside_y);
  std::this_thread::sleep_for(std::chrono::milliseconds(350));
  if (ReadCount(counts, "left") <= 0) {
    // 打包和并行测试期间控制台窗口可能短暂抢走前台；重新声明探针前台后
    // 再点击一次，避免把环境焦点切换误判为命中失败。
    SetForegroundWindow(probe_window);
    std::this_thread::sleep_for(std::chrono::milliseconds(120));
    Click(outside_x, outside_y);
    std::this_thread::sleep_for(std::chrono::milliseconds(350));
  }
  const int left_after_outside = ReadCount(counts, "left");
  CHECK(left_after_outside > 0);

  Wheel(outside_x, outside_y);
  std::this_thread::sleep_for(std::chrono::milliseconds(350));
  if (ReadCount(counts, "wheel") <= 0) {
    // Wheel routing follows the foreground queue; a concurrent console or
    // shell window can steal it between the click and the wheel. Re-assert the
    // probe once, then require the delivery to succeed.
    SetForegroundWindow(probe_window);
    std::this_thread::sleep_for(std::chrono::milliseconds(120));
    Wheel(outside_x, outside_y);
    std::this_thread::sleep_for(std::chrono::milliseconds(450));
  }
  CHECK(ReadCount(counts, "wheel") > 0);

  Click(inside_x, inside_y);
  std::this_thread::sleep_for(std::chrono::milliseconds(400));
  const int left_after_inside = ReadCount(counts, "left");
  CHECK(left_after_inside > left_after_outside);
  Click(region_x, region_y);
  std::this_thread::sleep_for(std::chrono::milliseconds(400));
  CHECK(ReadCount(counts, "left") > left_after_inside);
  CHECK(IsWindow(widget));

  StopProcess(&app);
  StopProcess(&probe);
}
