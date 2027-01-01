#include "content/organizer_store.h"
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

void Click(int x, int y, HWND probe) {
  MoveCursorExact(x, y);
  std::this_thread::sleep_for(std::chrono::milliseconds(80));
  if (WindowFromPoint(POINT{x, y}) != probe) return;
  mouse_event(MOUSEEVENTF_LEFTDOWN, 0, 0, 0, 0);
  std::this_thread::sleep_for(std::chrono::milliseconds(40));
  mouse_event(MOUSEEVENTF_LEFTUP, 0, 0, 0, 0);
}

void Wheel(int x, int y, HWND probe) {
  MoveCursorExact(x, y);
  std::this_thread::sleep_for(std::chrono::milliseconds(80));
  if (WindowFromPoint(POINT{x, y}) != probe) return;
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

// 在隔离数据中检查真实待办对话框，锁定位置后也必须在同区松手且未拖动时才触发。
TEST_CASE(TodoBlankReleaseCreatesOnceForSecondList) {
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
  const auto run = WorkDir() / Utf8ToUtf16("todo-" + RandomHex(5));
  const auto folder = run / L"config", data = run / L"data";
  std::filesystem::create_directories(data / L"content");
  std::filesystem::copy(SourceDir() / L"tests/fixtures/drag", folder, std::filesystem::copy_options::recursive);
  std::string error;
  CHECK(path::WriteFileAtomic(folder / L"widget.json", R"({
    "schema_version":1,"theme":"theme.json","widgets":[{"id":"todo-test","type":"todo",
    "monitor":"primary","anchor":"top-left","offset":{"x":120,"y":120},"size":{"width":264,"height":264},
    "layer":"overlay","input":"interactive","draggable":false,"settings":{"list_id":"second"}}]})", &error));
  const auto document = data / L"content/content.json";
  CHECK(path::WriteFileAtomic(document, R"({"schema_version":1,"revision":2,"tasks":[],"lists":[
    {"id":"first","name":"One","revision":1,"created_at":1,"updated_at":1},
    {"id":"second","name":"Two","revision":2,"created_at":2,"updated_at":2}]})", &error));
  PROCESS_INFORMATION app{};
  CHECK(Spawn(BinDir() / L"panebloom.exe",
      {L"--config",folder.wstring(),L"--schemas",(SourceDir()/L"schemas").wstring(),
       L"--data-dir",data.wstring(),L"--no-tray",L"--no-live-wallpaper",L"--exit-after",L"16000"}, &app, &error));
  ChildGuard guard{&app};
  const HWND card = WaitForWindow(app.dwProcessId, L"DesktopWidget.WidgetWindow", 9000);
  RECT rect{};
  CHECK(card && GetClientRect(card, &rect));
  const int revision = ReadCount(document, "revision");
  CHECK(revision >= 2);
  const auto blank = MAKELPARAM(rect.right / 2, rect.bottom * 2 / 3);
  const auto down = [&] { CHECK(PostMessageW(card, WM_LBUTTONDOWN, MK_LBUTTON, blank)); };
  const auto up = [&] { CHECK(PostMessageW(card, WM_LBUTTONUP, 0, blank)); };
  const auto dialog = [&](int ms) { return WaitForWindow(app.dwProcessId, L"DesktopWidget.InputDialog", ms); };
  down();
  CHECK(PostMessageW(card, WM_CANCELMODE, 0, 0));
  up();
  down();
  CHECK(PostMessageW(card, WM_CAPTURECHANGED, 0, 0));
  up();
  down();
  CHECK(PostMessageW(card, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(rect.right / 3, rect.bottom / 2)));
  up();
  down();
  CHECK(!dialog(300));
  up();
  const HWND cancel = dialog(2000);
  CHECK(cancel && PostMessageW(cancel, WM_COMMAND, IDCANCEL, 0));
  // 桌面托管的卡片可能始终可用。等待异步取消真正销毁弹窗，再开始下次操作。
  for (int i = 0; i < 100 && (IsWindow(cancel) || !IsWindowEnabled(card)); ++i) Sleep(20);
  CHECK(IsWindowEnabled(card) && !IsWindow(cancel));
  CHECK_EQ(ReadCount(document, "revision"), revision);
  down();
  up();
  const HWND create = dialog(2000);
  CHECK(create && SendDlgItemMessageW(create, 100, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(L"Second task")));
  CHECK(PostMessageW(create, WM_COMMAND, IDOK, 0));
  for (int i = 0; i < 100 && ReadCount(document, "revision") == revision; ++i) Sleep(20);
  std::string saved;
  CHECK(path::ReadFileToString(document, 65536, &saved, &error));
  json::Document parsed;
  CHECK(json::Document::Parse(saved, json::Limits{}, &parsed, &error));
  const auto* tasks = cJSON_GetObjectItemCaseSensitive(parsed.root(), "tasks");
  CHECK_EQ(cJSON_GetArraySize(tasks), 1);
  const auto* list = cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(tasks, 0), "list_id");
  CHECK(cJSON_IsString(list) && std::string(list->valuestring) == "second");
}

TEST_CASE(DragMovesInteractiveWidget) {
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
  const std::filesystem::path app_path = BinDir() / L"panebloom.exe";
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
  HWND outline=FindWindowExW(GetParent(widget),nullptr,L"Static",L"");
  CHECK(outline!=nullptr);
  // 同一桌面父窗口中，落位框必须排在实际组件之后。
  bool underneath=false;
  for(HWND next=GetWindow(widget,GW_HWNDNEXT);next;next=GetWindow(next,GW_HWNDNEXT))
    if(next==outline){underneath=true;break;}
  CHECK(underneath);
  RECT snap{};CHECK(GetWindowRect(outline,&snap));
  CHECK(std::abs((snap.right-snap.left)-(before.right-before.left))<=1);
  CHECK(std::abs((snap.bottom-snap.top)-(before.bottom-before.top))<=1);
  HRGN ring=CreateRectRgn(0,0,0,0);
  // 内外沿的覆盖度由分层位图决定，不能再用整数区域裁掉半透明像素。
  CHECK(ring!=nullptr);
  const int region=GetWindowRgn(outline,ring);
  DeleteObject(ring);
  CHECK_EQ(region,ERROR);
  constexpr LONG_PTR flags=WS_EX_LAYERED|WS_EX_TRANSPARENT|WS_EX_NOACTIVATE;
  CHECK_EQ(GetWindowLongPtrW(outline,GWL_EXSTYLE)&flags,flags);
  SendMessageW(widget, WM_KEYDOWN, VK_ESCAPE, 0);
  CHECK(GetWindowRect(widget, &preview));
  CHECK(EqualRect(&preview, &before));
  CHECK(!IsWindow(outline));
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
  const std::filesystem::path app_path = BinDir() / L"panebloom.exe";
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
  const int outside_y = rect.top + (rect.bottom - rect.top) / 2;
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
  // 让探针覆盖实际测试区域，焦点被抢时避免误点外部窗口。
  CHECK(SetWindowPos(probe_window, HWND_TOPMOST, outside_x - 48, outside_y - 64,
                     region_x - outside_x + 160, region_y - outside_y + 160, SWP_SHOWWINDOW));
  auto deliver = [&](int x, int y, const char* key, void (*send)(int, int, HWND), int before) {
    for (int attempt = 1; attempt <= 3; ++attempt) {
      SetForegroundWindow(probe_window);
      const HWND target = WindowFromPoint(POINT{x, y});
      if (target == probe_window) {
        send(x, y, probe_window);
        for (int poll = 0; poll < 25; ++poll) {
          std::this_thread::sleep_for(std::chrono::milliseconds(20));
          const int now = ReadCount(counts, key);
          if (now > before) return now;
        }
      } else {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
      }
      std::cerr << "probe attempt=" << attempt << " key=" << key << " before=" << before
                << " left=" << ReadCount(counts, "left") << " wheel=" << ReadCount(counts, "wheel")
                << " target=" << target << " probe=" << probe_window
                << " foreground=" << GetForegroundWindow() << " point=" << x << "," << y << std::endl;
      if (target == widget) break;
    }
    return -1;
  };
  const int left = deliver(outside_x, outside_y, "left", Click, 0);
  CHECK(left > 0);
  CHECK(deliver(outside_x, outside_y, "wheel", Wheel, 0) > 0);
  const int inside = deliver(inside_x, inside_y, "left", Click, left);
  CHECK(inside > left);
  CHECK(deliver(region_x, region_y, "left", Click, inside) > inside);
  CHECK(IsWindow(widget));

  StopProcess(&app);
  StopProcess(&probe);
}

// 真实宿主中验证收纳边框按网格改变大小，保存非预设跨度，关闭不涉及用户文件。
TEST_CASE(OrganizerBorderSnapsToGrid) {
  auto run=WorkDir()/Utf8ToUtf16("organizer-"+RandomHex(5));
  auto folder=run/L"config";
  std::filesystem::create_directories(run);
  std::filesystem::copy(SourceDir()/L"tests"/L"fixtures"/L"drag",folder,std::filesystem::copy_options::recursive);
  std::string source,error;
  CHECK(path::ReadFileToString(folder/L"widget.json",65536,&source,&error));
  source.replace(source.find("\"text\""),6,"\"organizer\"");
  source.erase(source.find("\"text\": \"drag me\","),std::string("\"text\": \"drag me\",").size());
  CHECK(path::WriteFileAtomic(folder/L"widget.json",source,&error));
  // 测试宿主将退出还原限制在临时目录。用真实文件让第二排也参与绘制。
  auto data=run/L"data";
  std::filesystem::create_directories(data/L"test-desktop");
  dw::organizer::Store fixture;
  fixture.Load(data/L"organizer",data/L"test-desktop");
  for(int i=0;i<12;++i){
    auto file=fixture.desktop/(std::to_wstring(i)+L".txt");
    CHECK(path::WriteFileAtomic(file,"fixture",&error));
    CHECK(fixture.Add("drag-target",file));
  }
  PROCESS_INFORMATION app{};
  CHECK(Spawn(BinDir()/L"dw_acceptance_host.exe",
      {L"--config",folder.wstring(),L"--schemas",(SourceDir()/L"schemas").wstring(),
       L"--plugins",(BinDir()/L"plugins").wstring(),L"--worker",(BinDir()/L"plugin_worker.exe").wstring(),
       L"--data-dir",(run/L"data").wstring(),L"--no-tray",L"--no-live-wallpaper",L"--exit-after",L"12000"},&app,&error));
  ChildGuard guard{&app};
  HWND box=WaitForWindow(app.dwProcessId,L"DesktopWidget.WidgetWindow",9000);
  CHECK(box!=nullptr);
  // 初始化时系统服务可能泵送消息，等待宿主完成初始化再进行同步输入。
  const auto ready=run/L"data"/L"environment.json";
  for(int i=0;i<100&&!std::filesystem::exists(ready);++i)
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  CHECK(std::filesystem::exists(ready));
  RECT before{},after{};
  CHECK(GetWindowRect(box,&before));
  // 标题拖动只改变屏幕位置，取消后按原坐标继续测边框。
  int mid=(before.right-before.left)/2;
  int title=MulDiv(14,int(GetDpiForWindow(box)),96);
  SendMessageW(box,WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(mid,title));
  SendMessageW(box,WM_MOUSEMOVE,MK_LBUTTON,MAKELPARAM(mid+48,title+36));
  CHECK(GetWindowRect(box,&after));
  RECT expected=before;
  OffsetRect(&expected,48,36);
  CHECK(EqualRect(&expected,&after));
  SendMessageW(box,WM_CANCELMODE,0,0);
  CHECK(GetWindowRect(box,&after) && EqualRect(&before,&after));
  int x=before.right-3,y=(before.top+before.bottom)/2;
  auto send=[&](UINT msg,int dx){
    DWORD_PTR result=0;
    return SendMessageTimeoutW(box,msg,msg==WM_LBUTTONUP?0:MK_LBUTTON,
      MAKELPARAM(x+dx-before.left,y-before.top),SMTO_ABORTIFHUNG|SMTO_BLOCK,3000,&result);
  };
  CHECK(send(WM_LBUTTONDOWN,0));
  CHECK(send(WM_MOUSEMOVE,80));
  // 松开前窗口本身应已变宽，取消必须还原且不得写入布局。
  for(int i=0;i<60;++i){
    CHECK(GetWindowRect(box,&after));
    if(after.right>before.right)break;
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  CHECK(after.right>before.right);
  CHECK(send(WM_CANCELMODE,0));
  CHECK(GetWindowRect(box,&after));
  CHECK(EqualRect(&before,&after));
  CHECK(send(WM_LBUTTONDOWN,0));
  CHECK(send(WM_MOUSEMOVE,80));
  CHECK(send(WM_LBUTTONUP,80));
  CHECK(GetWindowRect(box,&after));
  CHECK(after.left==before.left&&after.right>before.right&&after.bottom==before.bottom);
  before=after;
  x=(before.left+before.right)/2;y=before.bottom-2;
  CHECK(send(WM_LBUTTONDOWN,0));
  SendMessageW(box,WM_MOUSEMOVE,MK_LBUTTON,MAKELPARAM(x-before.left,y-before.top+100));
  CHECK(GetWindowRect(box,&after) && after.bottom>before.bottom && after.top==before.top);
  // 使用屏幕固定点回拉，松手时网格未变也必须恢复准确窗口大小。
  CHECK(send(WM_MOUSEMOVE,0));
  CHECK(send(WM_LBUTTONUP,0));
  CHECK(GetWindowRect(box,&after) && EqualRect(&before,&after));
}

TEST_CASE(LargeClockDragPreviewAndCancel) {
  for(auto dims:{std::pair{2,4},std::pair{4,2},std::pair{4,4}}){
    auto run=WorkDir()/Utf8ToUtf16("clock-"+RandomHex(5));
    auto folder=run/L"config";
    std::filesystem::create_directories(run);
    std::filesystem::copy(SourceDir()/L"tests"/L"fixtures"/L"drag",folder,std::filesystem::copy_options::recursive);
    std::string source,error;
    CHECK(path::ReadFileToString(folder/L"widget.json",65536,&source,&error));
    source.replace(source.find("\"text\""),6,"\"clock\"");
    // 用旧尺寸迁移到当前屏幕网格，读取保存结果确保测到目标规格。
    source.resize(source.find("\"settings\""));
    source+="\"settings\":{}}]}";
    source.replace(source.find("320"),3,std::to_string(dims.first*68-8));
    source.replace(source.find("160"),3,std::to_string(dims.second*68-8));
    CHECK(path::WriteFileAtomic(folder/L"widget.json",source,&error));
    PROCESS_INFORMATION app{};
    CHECK(Spawn(BinDir()/L"panebloom.exe",
      {L"--config",folder.wstring(),L"--schemas",(SourceDir()/L"schemas").wstring(),
       L"--data-dir",(run/L"data").wstring(),L"--no-tray",L"--no-live-wallpaper",L"--exit-after",L"12000"},&app,&error));
    ChildGuard guard{&app};
    HWND clock=WaitForWindow(app.dwProcessId,L"DesktopWidget.WidgetWindow",9000);
    CHECK(clock!=nullptr);
    for(int i=0;i<100&&!std::filesystem::exists(run/L"data/environment.json");++i)Sleep(25);
    std::string saved;
    CHECK(path::ReadFileToString(folder/L"widget.json",65536,&saved,&error));
    CHECK(saved.find("\"columns\": "+std::to_string(dims.first)+", \"rows\": "+std::to_string(dims.second)+"}")!=saved.npos);
    RECT before{},moved{};
    CHECK(GetWindowRect(clock,&before));
    int x=(before.right-before.left)/2,y=(before.bottom-before.top)/2;
    SendMessageW(clock,WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(x,y));
    SendMessageW(clock,WM_MOUSEMOVE,MK_LBUTTON,MAKELPARAM(x+48,y+36));
    CHECK(GetWindowRect(clock,&moved));
    CHECK_EQ(moved.left,before.left+48);
    CHECK_EQ(moved.top,before.top+36);
    HWND outline=FindWindowExW(GetParent(clock),nullptr,L"Static",L"");
    CHECK(outline!=nullptr);
    RECT snap{};
    CHECK(GetWindowRect(outline,&snap));
    CHECK(std::abs((snap.right-snap.left)-(before.right-before.left))<=1);
    CHECK(std::abs((snap.bottom-snap.top)-(before.bottom-before.top))<=1);
    // 重定位后系统可以补发鼠标悬停消息，不应改变刚提交的预览位置。
    SendMessageW(clock,WM_MOUSEMOVE,0,MAKELPARAM(x+97,y+50));
    RECT after_hover{};
    CHECK(GetWindowRect(clock,&after_hover) && EqualRect(&moved,&after_hover));
    SendMessageW(clock,WM_KEYDOWN,VK_ESCAPE,0);
    CHECK(GetWindowRect(clock,&moved)&&EqualRect(&moved,&before));
    CHECK(!IsWindow(outline));
  }
}
