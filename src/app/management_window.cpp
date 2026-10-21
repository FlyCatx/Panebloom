#include "app/management_window.h"

#include <commctrl.h>
#include <windowsx.h>

#include <algorithm>
#include <cwchar>
#include <mutex>
#include <string>
#include <vector>

#include "app/input_dialog.h"
#include "app/scene_builder.h"
#include "common/log.h"
#include "common/strings.h"
#include "i18n/localization.h"
#include "window/monitor.h"

#pragma comment(lib, "comctl32.lib")

namespace dw::app {
namespace {

using i18n::S;
using i18n::T;

constexpr wchar_t kWindowClass[] = L"DesktopWidget.ManagementCenter";
constexpr UINT kMsgRefreshDesktop = WM_APP + 30;
constexpr UINT kMsgRefreshPage = WM_APP + 31;
constexpr UINT kMsgRelanguage = WM_APP + 32;

constexpr int kNav = 3000;
constexpr int kStatus = 3001;
constexpr int kWidgetList = 3010;
constexpr int kBtnAddWidget = 3011;
constexpr int kBtnHide = 3012;
constexpr int kBtnShow = 3013;
constexpr int kBtnLocate = 3014;
constexpr int kBtnRename = 3015;
constexpr int kBtnDuplicate = 3016;
constexpr int kBtnRemove = 3017;
constexpr int kNameEdit = 3020;
constexpr int kTab = 3021;
constexpr int kApplyProps = 3022;

constexpr int kContentText = 3101;
constexpr int kNoteEdit = 3102;
constexpr int kTodoCombo = 3103;
constexpr int kTodoNew = 3104;
constexpr int kTodoRename = 3105;
constexpr int kTodoDelete = 3106;
constexpr int kTodoHideDone = 3107;
constexpr int kClockDate = 3109;
constexpr int kClockWeekday = 3110;
constexpr int kClock24 = 3111;
constexpr int kClockSeconds = 3112;
constexpr int kDataTitle = 3113;
constexpr int kDataLayout = 3114;
constexpr int kImagePath = 3115;
constexpr int kNoteDelete = 3120;

constexpr int kFontFamily = 3200;
constexpr int kFontSize = 3201;
constexpr int kTextColor = 3202;
constexpr int kBgColor = 3203;
constexpr int kBgOpacity = 3204;
constexpr int kRadius = 3205;

constexpr int kMonitorCombo = 3300;
constexpr int kAnchorCombo = 3301;
constexpr int kOffsetX = 3302;
constexpr int kOffsetY = 3303;
constexpr int kWidth = 3304;
constexpr int kHeight = 3305;
constexpr int kLocateBtn = 3306;

constexpr int kDraggable = 3400;
constexpr int kReadOnly = 3401;
constexpr int kClickThrough = 3402;

constexpr int kLayerNormal = 3500;
constexpr int kLayerTopmost = 3501;
constexpr int kLayerDesktop = 3502;

constexpr int kAddNote = 3600;
constexpr int kAddTodo = 3601;
constexpr int kAddCalendar = 3602;

constexpr int kEditModeCheck = 3700;
constexpr int kShowAllBtn = 3701;
constexpr int kHideAllBtn = 3702;
constexpr int kResetAppearance = 3703;

constexpr int kExtList = 3800;
constexpr int kExtReset = 3801;
constexpr int kExtOpen = 3802;

constexpr int kLangCombo = 3900;
constexpr int kWeekCombo = 3901;
constexpr int kOpenManager = 3902;
constexpr int kAutostart = 3903;
constexpr int kHotkeyEdit = 3904;
constexpr int kHotkeyApply = 3905;
constexpr int kSuspendClick = 3906;
constexpr int kFindOffscreen = 3907;
constexpr int kShowAll2 = 3908;
constexpr int kHideAll2 = 3909;
constexpr int kOpenData = 3910;

constexpr int kCopyDiag = 4000;
constexpr int kExportDiag = 4001;
constexpr int kOpenConfig = 4002;
constexpr int kTrashList = 4100;
constexpr int kTrashRestore = 4101;
constexpr int kTrashEmpty = 4102;

std::once_flag g_register_once;

std::wstring W(const char* text) { return Utf8ToUtf16(std::string(text)); }
std::wstring WF(S id) { return W(T(id)); }

}  // namespace

ManagementWindow::~ManagementWindow() { Close(); }

bool ManagementWindow::Show(HWND owner, ManagementHost* host, int page, std::string* error) {
  if (!host) {
    if (error) *error = "management center requires a host";
    return false;
  }
  host_ = host;
  owner_ = owner;
  if (hwnd_) {
    if (page >= 0) {
      page_ = std::clamp(page, 0, 5);
    }
    Rebuild();
    ShowWindow(hwnd_, SW_SHOWNORMAL);
    SetForegroundWindow(hwnd_);
    return true;
  }
  std::call_once(g_register_once, [] {
    INITCOMMONCONTROLSEX controls{};
    controls.dwSize = sizeof(controls);
    controls.dwICC = ICC_LISTVIEW_CLASSES | ICC_TAB_CLASSES | ICC_STANDARD_CLASSES;
    InitCommonControlsEx(&controls);
    WNDCLASSEXW window_class{};
    window_class.cbSize = sizeof(window_class);
    window_class.style = CS_HREDRAW | CS_VREDRAW;
    window_class.lpfnWndProc = WindowProc;
    window_class.hInstance = GetModuleHandleW(nullptr);
    window_class.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    window_class.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    window_class.lpszClassName = kWindowClass;
    RegisterClassExW(&window_class);
  });
  dpi_ = owner ? GetDpiForWindow(owner) : GetDpiForSystem();
  if (dpi_ == 0) dpi_ = 96;
  LOGFONTW logfont{};
  logfont.lfHeight = -MulDiv(10, static_cast<int>(dpi_), 72);
  logfont.lfWeight = FW_NORMAL;
  logfont.lfCharSet = DEFAULT_CHARSET;
  wcscpy_s(logfont.lfFaceName, L"Microsoft YaHei UI");
  font_ = CreateFontIndirectW(&logfont);
  logfont.lfWeight = FW_SEMIBOLD;
  logfont.lfHeight = -MulDiv(12, static_cast<int>(dpi_), 72);
  title_font_ = CreateFontIndirectW(&logfont);

  RECT work{};
  SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
  const int width =
      std::min(Scale(1060), static_cast<int>(work.right - work.left) - Scale(40));
  const int height =
      std::min(Scale(740), static_cast<int>(work.bottom - work.top) - Scale(40));
  LogInfo("management.geometry",
          {{"dpi", std::to_string(dpi_)},
           {"work", std::to_string(work.left) + "," + std::to_string(work.top) + "," +
                        std::to_string(work.right) + "," + std::to_string(work.bottom)},
           {"width", std::to_string(width)},
           {"height", std::to_string(height)}});
  page_ = std::clamp(page < 0 ? 0 : page, 0, 5);
  hwnd_ = CreateWindowExW(WS_EX_APPWINDOW, kWindowClass,
                          Utf8ToUtf16(T(S::kAppTitle) + std::string(" - ") +
                                      T(S::kNavDesktop))
                              .c_str(),
                          WS_OVERLAPPEDWINDOW, work.left + (work.right - work.left - width) / 2,
                          work.top + (work.bottom - work.top - height) / 2, width, height,
                          nullptr, nullptr, GetModuleHandleW(nullptr), this);
  if (!hwnd_) {
    if (error) *error = "cannot create management window: " + Win32ErrorText(GetLastError());
    return false;
  }
  {
    // The owner is a message-only window, whose DPI may not match the monitor
    // the management center opens on. Clamp the real window to the work area so
    // the bottom status/apply row can never sit off-screen.
    const auto monitors = window::EnumerateMonitors();
    const window::MonitorInfo* primary = window::ResolveMonitor("primary", monitors);
    if (!primary && !monitors.empty()) primary = &monitors.front();
    if (primary) {
      RECT current{};
      GetWindowRect(hwnd_, &current);
      int actual_width = current.right - current.left;
      int actual_height = current.bottom - current.top;
      const int max_width = static_cast<int>(primary->work.right - primary->work.left) - Scale(30);
      const int max_height = static_cast<int>(primary->work.bottom - primary->work.top) - Scale(30);
      actual_width = std::min(actual_width, max_width);
      actual_height = std::min(actual_height, max_height);
      const int left = primary->work.left + (static_cast<int>(primary->work.right - primary->work.left) - actual_width) / 2;
      const int top = primary->work.top + (static_cast<int>(primary->work.bottom - primary->work.top) - actual_height) / 2;
      SetWindowPos(hwnd_, nullptr, left, top, actual_width, actual_height,
                   SWP_NOZORDER | SWP_NOACTIVATE);
      LogInfo("management.clamped",
              {{"dpi", std::to_string(GetDpiForWindow(hwnd_))},
               {"width", std::to_string(actual_width)},
               {"height", std::to_string(actual_height)},
               {"work_height", std::to_string(primary->work.bottom - primary->work.top)}});
    }
  }
  if (GetDpiForWindow(hwnd_) != dpi_ && GetDpiForWindow(hwnd_) != 0) {
    dpi_ = GetDpiForWindow(hwnd_);
    if (font_) DeleteObject(font_);
    if (title_font_) DeleteObject(title_font_);
    LOGFONTW rescaled{};
    rescaled.lfHeight = -MulDiv(10, static_cast<int>(dpi_), 72);
    rescaled.lfWeight = FW_NORMAL;
    rescaled.lfCharSet = DEFAULT_CHARSET;
    wcscpy_s(rescaled.lfFaceName, L"Microsoft YaHei UI");
    font_ = CreateFontIndirectW(&rescaled);
    rescaled.lfWeight = FW_SEMIBOLD;
    rescaled.lfHeight = -MulDiv(12, static_cast<int>(dpi_), 72);
    title_font_ = CreateFontIndirectW(&rescaled);
  }
  nav_ = CreateWindowExW(WS_EX_CLIENTEDGE, L"LISTBOX", L"",
                         WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | LBS_NOTIFY |
                             LBS_NOINTEGRALHEIGHT,
                         0, 0, 0, 0, hwnd_,
                         reinterpret_cast<HMENU>(static_cast<INT_PTR>(kNav)),
                         GetModuleHandleW(nullptr), nullptr);
  status_ = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_LEFT, 0, 0, 0, 0,
                            hwnd_,
                            reinterpret_cast<HMENU>(static_cast<INT_PTR>(kStatus)),
                            GetModuleHandleW(nullptr), nullptr);
  if (!nav_ || !status_) {
    if (error) *error = "cannot create management center controls";
    DestroyWindow(hwnd_);
    hwnd_ = nullptr;
    return false;
  }
  SetControlFont(nav_);
  SetControlFont(status_);
  Rebuild();
  ShowWindow(hwnd_, SW_SHOWNORMAL);
  SetForegroundWindow(hwnd_);
  LogInfo("management.open", {{"page", std::to_string(page_)}});
  return true;
}

void ManagementWindow::Close() {
  if (hwnd_) {
    DestroyWindow(hwnd_);
    hwnd_ = nullptr;
  }
  if (font_) {
    DeleteObject(font_);
    font_ = nullptr;
  }
  if (title_font_) {
    DeleteObject(title_font_);
    title_font_ = nullptr;
  }
  host_ = nullptr;
}

bool ManagementWindow::visible() const {
  return hwnd_ && IsWindowVisible(hwnd_);
}

int ManagementWindow::Scale(int value) const {
  return MulDiv(value, static_cast<int>(dpi_), 96);
}

void ManagementWindow::SetControlFont(HWND control) {
  if (control && font_) {
    SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(font_), TRUE);
  }
}

HWND ManagementWindow::AddPageControl(HWND control, int group) {
  if (!control) return nullptr;
  page_controls_.push_back(control);
  if (group >= 0 && group < 5) groups_[group].push_back(control);
  SetControlFont(control);
  return control;
}

HWND ManagementWindow::AddStatic(const std::wstring& text, int x, int y, int width, int height,
                                 int id, DWORD extra_style, int group) {
  HWND control = CreateWindowExW(
      0, L"STATIC", text.c_str(), WS_CHILD | WS_VISIBLE | SS_LEFT | extra_style, x, y,
      width, height, hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
      GetModuleHandleW(nullptr), nullptr);
  return AddPageControl(control, group);
}

HWND ManagementWindow::AddButton(const std::wstring& text, int x, int y, int width, int height,
                                 int id, int group) {
  HWND control = CreateWindowExW(
      0, L"BUTTON", text.c_str(), WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, x, y,
      width, height, hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
      GetModuleHandleW(nullptr), nullptr);
  return AddPageControl(control, group);
}

HWND ManagementWindow::AddEdit(const std::wstring& text, int x, int y, int width, int height,
                               int id, DWORD style, int group) {
  HWND control = CreateWindowExW(
      WS_EX_CLIENTEDGE, L"EDIT", text.c_str(),
      WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_LEFT | style, x, y, width, height, hwnd_,
      reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
  return AddPageControl(control, group);
}

HWND ManagementWindow::AddCombo(int x, int y, int width, int height, int id, int group) {
  HWND control = CreateWindowExW(
      0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST |
                              WS_VSCROLL,
      x, y, width, height, hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
      GetModuleHandleW(nullptr), nullptr);
  return AddPageControl(control, group);
}

HWND ManagementWindow::AddCheck(const std::wstring& text, int x, int y, int width, int height,
                                int id, int group) {
  HWND control = CreateWindowExW(
      0, L"BUTTON", text.c_str(), WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX, x, y,
      width, height, hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
      GetModuleHandleW(nullptr), nullptr);
  return AddPageControl(control, group);
}

HWND ManagementWindow::AddRadio(const std::wstring& text, int x, int y, int width, int height,
                                int id, int group) {
  HWND control = CreateWindowExW(
      0, L"BUTTON", text.c_str(),
      WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTORADIOBUTTON, x, y, width, height, hwnd_,
      reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
  return AddPageControl(control, group);
}

HWND ManagementWindow::AddListView(int x, int y, int width, int height, int id) {
  HWND control = CreateWindowExW(
      WS_EX_CLIENTEDGE, WC_LISTVIEWW, L"",
      WS_CHILD | WS_VISIBLE | WS_TABSTOP | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS,
      x, y, width, height, hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
      GetModuleHandleW(nullptr), nullptr);
  if (control) {
    ListView_SetExtendedListViewStyle(control, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
    SetControlFont(control);
  }
  return AddPageControl(control, -1);
}

void ManagementWindow::AddEditLabel(const std::wstring& label, HWND edit, int x, int y,
                                    int group) {
  (void)edit;
  AddStatic(label, x, y + Scale(4), Scale(96), Scale(20), 0, SS_RIGHT, group);
}

void ManagementWindow::Rebuild() {
  if (!hwnd_ || rebuilding_) return;
  rebuilding_ = true;
  DestroyPageControls();
  RebuildNav();
  switch (page_) {
    case 0: BuildDesktopPage(); break;
    case 1: BuildAddPage(); break;
    case 2: BuildAppearancePage(); break;
    case 3: BuildExtensionsPage(); break;
    case 4: BuildSettingsPage(); break;
    case 5: BuildAboutPage(); break;
    default: break;
  }
  const S nav_titles[] = {S::kNavDesktop, S::kNavAdd,       S::kNavAppearance,
                          S::kNavExtensions, S::kNavSettings, S::kNavAbout};
  const int title_index = std::clamp(page_, 0, 5);
  const std::wstring window_title = Utf8ToUtf16(
      std::string(i18n::T(S::kAppTitle)) + " - " + i18n::T(nav_titles[title_index]));
  SetWindowTextW(hwnd_, window_title.c_str());
  Layout();
  rebuilding_ = false;
}

void ManagementWindow::DestroyPageControls() {
  for (HWND control : page_controls_) {
    if (control) DestroyWindow(control);
  }
  page_controls_.clear();
  for (auto& group : groups_) group.clear();
  tab_ = nullptr;
  name_edit_ = nullptr;
  widget_list_ = nullptr;
  todo_list_ids_.clear();
  trash_ids_.clear();
}

void ManagementWindow::RebuildNav() {
  if (!nav_) return;
  const bool was_rebuilding = rebuilding_;
  rebuilding_ = true;
  SendMessageW(nav_, LB_RESETCONTENT, 0, 0);
  const S items[] = {S::kNavDesktop, S::kNavAdd,     S::kNavAppearance,
                     S::kNavExtensions, S::kNavSettings, S::kNavAbout};
  for (const S item : items) {
    SendMessageW(nav_, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(WF(item).c_str()));
  }
  SendMessageW(nav_, LB_SETCURSEL, static_cast<WPARAM>(page_), 0);
  rebuilding_ = was_rebuilding;
}

void ManagementWindow::Layout() {
  if (!hwnd_) return;
  RECT client{};
  GetClientRect(hwnd_, &client);
  const int margin = Scale(12);
  const int nav_width = Scale(172);
  const int status_height = Scale(24);
  SetWindowPos(nav_, nullptr, margin, margin, nav_width,
               client.bottom - margin * 2 - status_height - Scale(6), SWP_NOZORDER);
  SetWindowPos(status_, nullptr, margin, client.bottom - margin - status_height,
               client.right - margin * 2, status_height, SWP_NOZORDER);
}

void ManagementWindow::RebuildPage() {
  if (!hwnd_ || rebuilding_) return;
  rebuilding_ = true;
  DestroyPageControls();
  switch (page_) {
    case 0: BuildDesktopPage(); break;
    case 1: BuildAddPage(); break;
    case 2: BuildAppearancePage(); break;
    case 3: BuildExtensionsPage(); break;
    case 4: BuildSettingsPage(); break;
    case 5: BuildAboutPage(); break;
    default: break;
  }
  const S nav_titles[] = {S::kNavDesktop, S::kNavAdd,       S::kNavAppearance,
                          S::kNavExtensions, S::kNavSettings, S::kNavAbout};
  const int title_index = std::clamp(page_, 0, 5);
  const std::wstring window_title = Utf8ToUtf16(
      std::string(i18n::T(S::kAppTitle)) + " - " + i18n::T(nav_titles[title_index]));
  SetWindowTextW(hwnd_, window_title.c_str());
  Layout();
  rebuilding_ = false;
}

void ManagementWindow::SetStatus(const std::wstring& text) {
  if (status_) SetWindowTextW(status_, text.c_str());
}

void ManagementWindow::SetStatusError(const std::string& error) {
  SetStatus(Utf8ToUtf16(i18n::F(S::kStatusSaveFailed, error)));
}

std::wstring ManagementWindow::TypeLabel(config::WidgetType type) const {
  switch (type) {
    case config::WidgetType::kNote: return WF(S::kTypeNote);
    case config::WidgetType::kTodo: return WF(S::kTypeTodo);
    case config::WidgetType::kCalendar: return WF(S::kTypeCalendar);
    case config::WidgetType::kClock: return WF(S::kTypeClock);
    case config::WidgetType::kData: return WF(S::kTypeData);
    case config::WidgetType::kText: return WF(S::kTypeText);
    case config::WidgetType::kRect: return WF(S::kTypeRect);
    case config::WidgetType::kImage: return WF(S::kTypeImage);
    case config::WidgetType::kPlugin: return WF(S::kTypePlugin);
  }
  return WF(S::kTypeUnknown);
}

std::wstring ManagementWindow::DisplayName(const config::Widget& widget) const {
  if (!widget.display_name.empty()) return Utf8ToUtf16(widget.display_name);
  return Utf8ToUtf16(DefaultWidgetName(widget));
}

int ManagementWindow::SelectedWidgetIndex() const {
  if (!host_ || selected_widget_id_.empty()) return -1;
  const auto& widgets = host_->Config().widgets;
  for (size_t i = 0; i < widgets.size(); ++i) {
    if (widgets[i].id == selected_widget_id_) return static_cast<int>(i);
  }
  return -1;
}

std::string ManagementWindow::SelectedWidgetId() const { return selected_widget_id_; }

std::wstring ManagementWindow::ReadWide(int id) const {
  HWND control = GetDlgItem(hwnd_, id);
  if (!control) return {};
  const int length = GetWindowTextLengthW(control);
  if (length <= 0) return {};
  std::vector<wchar_t> buffer(static_cast<size_t>(length) + 1, L'\0');
  GetWindowTextW(control, buffer.data(), length + 1);
  return std::wstring(buffer.data(), static_cast<size_t>(length));
}

std::string ManagementWindow::ReadUtf8(int id) const { return Utf16ToUtf8(ReadWide(id)); }

bool ManagementWindow::ReadNumberField(int id, double* value, std::string* error) const {
  const std::string text = TrimAscii(ReadUtf8(id));
  if (!ParseDoubleStrict(text, value)) {
    if (error) *error = i18n::F(S::kPropInvalidNumber, text.empty() ? "?" : text);
    return false;
  }
  return true;
}

void ManagementWindow::SetComboSelectionByData(HWND combo, int data) {
  if (!combo) return;
  const int count = static_cast<int>(SendMessageW(combo, CB_GETCOUNT, 0, 0));
  for (int i = 0; i < count; ++i) {
    if (static_cast<int>(SendMessageW(combo, CB_GETITEMDATA, i, 0)) == data) {
      SendMessageW(combo, CB_SETCURSEL, i, 0);
      return;
    }
  }
  if (count > 0) SendMessageW(combo, CB_SETCURSEL, 0, 0);
}

int ManagementWindow::ComboSelectedData(HWND combo) const {
  if (!combo) return -1;
  const int index = static_cast<int>(SendMessageW(combo, CB_GETCURSEL, 0, 0));
  if (index < 0) return -1;
  return static_cast<int>(SendMessageW(combo, CB_GETITEMDATA, index, 0));
}

void ManagementWindow::FillMonitorCombo(HWND combo, const std::string& selected) {
  if (!combo) return;
  SendMessageW(combo, CB_RESETCONTENT, 0, 0);
  const int primary_index = static_cast<int>(
      SendMessageW(combo, CB_ADDSTRING, 0,
                   reinterpret_cast<LPARAM>(WF(S::kCommonPrimaryMonitor).c_str())));
  SendMessageW(combo, CB_SETITEMDATA, primary_index, 0);
  const auto monitors = window::EnumerateMonitors();
  int data = 1;
  for (const auto& monitor : monitors) {
    if (monitor.primary) continue;
    const std::wstring name = monitor.device_name;
    const int index = static_cast<int>(
        SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(name.c_str())));
    SendMessageW(combo, CB_SETITEMDATA, index, data++);
  }
  int selected_index = primary_index;
  const std::wstring wide_selected = Utf8ToUtf16(selected);
  if (!wide_selected.empty() && wide_selected != L"primary") {
    const int found = static_cast<int>(SendMessageW(
        combo, CB_FINDSTRINGEXACT, static_cast<WPARAM>(-1),
        reinterpret_cast<LPARAM>(wide_selected.c_str())));
    if (found >= 0) selected_index = found;
  }
  SendMessageW(combo, CB_SETCURSEL, selected_index, 0);
}

void ManagementWindow::FillListCombo(HWND combo, const std::string& selected) {
  if (!combo || !host_) return;
  SendMessageW(combo, CB_RESETCONTENT, 0, 0);
  todo_list_ids_.clear();
  const auto& lists = host_->Content().lists();
  int selected_index = -1;
  for (size_t i = 0; i < lists.size(); ++i) {
    const std::wstring name = Utf8ToUtf16(lists[i].name);
    const int index = static_cast<int>(
        SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(name.c_str())));
    SendMessageW(combo, CB_SETITEMDATA, index, static_cast<LPARAM>(i));
    todo_list_ids_.push_back(lists[i].id);
    if (lists[i].id == selected) selected_index = index;
  }
  if (selected_index < 0 && !lists.empty()) selected_index = 0;
  if (selected_index >= 0) SendMessageW(combo, CB_SETCURSEL, selected_index, 0);
}

void ManagementWindow::BuildDesktopPage() {
  RECT client{};
  GetClientRect(hwnd_, &client);
  const int left = Scale(196);
  const int right = client.right - Scale(12);
  const int top = Scale(12);
  const int bottom = client.bottom - Scale(48);
  const int list_width = std::max(Scale(380), static_cast<int>((right - left) * 0.52));
  widget_list_ = AddListView(left, top, list_width, Scale(232), kWidgetList);
  if (widget_list_) {
    const S column_ids[] = {S::kDeskColumnsName, S::kDeskColumnsType,
                            S::kDeskColumnsStatus, S::kDeskColumnsMonitor};
    const int widths[] = {static_cast<int>(list_width * 0.38),
                          static_cast<int>(list_width * 0.18),
                          static_cast<int>(list_width * 0.18),
                          static_cast<int>(list_width * 0.24)};
    for (int i = 0; i < 4; ++i) {
      LVCOLUMNW column{};
      column.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
      std::wstring text = WF(column_ids[i]);
      column.pszText = text.data();
      column.cx = widths[i];
      column.iSubItem = i;
      ListView_InsertColumn(widget_list_, i, &column);
    }
    list_ids_.clear();
    const auto& widgets = host_->Config().widgets;
    for (size_t i = 0; i < widgets.size(); ++i) {
      const config::Widget& widget = widgets[i];
      const std::wstring name = DisplayName(widget);
      LVITEMW item{};
      item.mask = LVIF_TEXT | LVIF_PARAM;
      item.iItem = static_cast<int>(i);
      item.iSubItem = 0;
      item.pszText = const_cast<wchar_t*>(name.c_str());
      item.lParam = static_cast<LPARAM>(i);
      const int row = ListView_InsertItem(widget_list_, &item);
      std::wstring type = TypeLabel(widget.type);
      ListView_SetItemText(widget_list_, row, 1, type.data());
      std::wstring visible = host_->IsWidgetVisible(widget.id) ? WF(S::kDeskStatusVisible)
                                                              : WF(S::kDeskStatusHidden);
      ListView_SetItemText(widget_list_, row, 2, visible.data());
      std::wstring monitor = widget.monitor == "primary"
                                 ? WF(S::kCommonPrimaryMonitor)
                                 : Utf8ToUtf16(widget.monitor);
      ListView_SetItemText(widget_list_, row, 3, monitor.data());
      list_ids_.push_back(widget.id);
    }
    if (selected_widget_id_.empty() && !list_ids_.empty()) {
      selected_widget_id_ = list_ids_.front();
    }
    int selected_row = -1;
    for (size_t i = 0; i < list_ids_.size(); ++i) {
      if (list_ids_[i] == selected_widget_id_) selected_row = static_cast<int>(i);
    }
    if (selected_row >= 0) {
      ListView_SetItemState(widget_list_, selected_row,
                            LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
      ListView_EnsureVisible(widget_list_, selected_row, FALSE);
    }
  }
  const int buttons_y = top + Scale(240);
  const int gap = Scale(5);
  const int button_width = (list_width - gap * 6) / 7;
  const struct {
    S label;
    int id;
  } buttons[] = {{S::kBtnAdd, kBtnAddWidget},     {S::kBtnShow, kBtnShow},
                 {S::kBtnHide, kBtnHide},          {S::kBtnLocate, kBtnLocate},
                 {S::kBtnRename, kBtnRename},      {S::kBtnDuplicate, kBtnDuplicate},
                 {S::kBtnRemove, kBtnRemove}};
  for (int i = 0; i < 7; ++i) {
    AddButton(WF(buttons[i].label), left + (button_width + gap) * i, buttons_y, button_width,
              Scale(28), buttons[i].id);
  }
  if (list_ids_.empty()) {
    AddStatic(WF(S::kDeskEmpty), left, buttons_y + Scale(38), list_width, Scale(40), 0);
  }

  const int panel_x = left + list_width + Scale(14);
  const int panel_width = right - panel_x;
  const int panel_bottom = bottom;
  AddStatic(WF(S::kPropName), panel_x, top + Scale(4), Scale(40), Scale(20), 0, SS_RIGHT);
  name_edit_ = AddEdit(L"", panel_x + Scale(46), top, panel_width - Scale(46), Scale(24),
                       kNameEdit);
  tab_ = CreateWindowExW(0, WC_TABCONTROLW, L"",
                         WS_CHILD | WS_VISIBLE | WS_TABSTOP | TCS_TABS, panel_x,
                         top + Scale(32), panel_width, panel_bottom - top - Scale(40), hwnd_,
                         reinterpret_cast<HMENU>(static_cast<INT_PTR>(kTab)),
                         GetModuleHandleW(nullptr), nullptr);
  if (tab_) {
    AddPageControl(tab_, -1);
    const S tabs[] = {S::kPropContent, S::kPropAppearance, S::kPropPosition,
                      S::kPropInteraction, S::kPropLayer};
    for (int i = 0; i < 5; ++i) {
      TCITEMW item{};
      item.mask = TCIF_TEXT;
      std::wstring text = WF(tabs[i]);
      item.pszText = text.data();
      TabCtrl_InsertItem(tab_, i, &item);
    }
    TabCtrl_SetCurSel(tab_, property_tab_);
  }
  if (SelectedWidgetIndex() >= 0) {
    PopulatePropertyControls(SelectedWidgetIndex());
    ShowPropertyGroup(property_tab_);
  } else {
    AddStatic(WF(S::kDeskSelectHint), panel_x + Scale(10), top + Scale(76),
              panel_width - Scale(20), Scale(40), 0);
  }
  AddButton(WF(S::kBtnApply), panel_x, panel_bottom - Scale(30), panel_width, Scale(28),
            kApplyProps);
}

void ManagementWindow::ShowPropertyGroup(int group) {
  for (int i = 0; i < 5; ++i) {
    for (HWND control : groups_[i]) {
      ShowWindow(control, i == group ? SW_SHOW : SW_HIDE);
    }
  }
}

void ManagementWindow::PopulatePropertyControls(int widget_index) {
  if (!host_) return;
  const auto& widgets = host_->Config().widgets;
  if (widget_index < 0 || widget_index >= static_cast<int>(widgets.size())) return;
  const config::Widget& widget = widgets[static_cast<size_t>(widget_index)];
  SetWindowTextW(name_edit_, DisplayName(widget).c_str());
  RECT client{};
  GetClientRect(hwnd_, &client);
  const int left = Scale(196);
  const int right = client.right - Scale(12);
  const int top = Scale(12);
  const int list_width = std::max(Scale(380), static_cast<int>((right - left) * 0.52));
  const int panel_x = left + list_width + Scale(14);
  const int panel_width = right - panel_x;
  const int content_x = panel_x + Scale(12);
  const int content_width = panel_width - Scale(24);
  const int first_y = top + Scale(84);
  const int row = Scale(30);

  // Content group.
  int y = first_y;
  switch (widget.type) {
    case config::WidgetType::kNote: {
      const content::Note* note = host_->Content().FindNote(widget.note_id);
      std::wstring preview = note ? Utf8ToUtf16(note->body) : WF(S::kPropNotePreviewEmpty);
      if (preview.size() > 160) preview = preview.substr(0, 160) + L"…";
      if (preview.empty()) preview = WF(S::kPropNotePreviewEmpty);
      AddStatic(preview, content_x, y, content_width, Scale(68), 0,
                SS_LEFT | SS_NOPREFIX, 0);
      AddButton(WF(S::kPropNoteEdit), content_x, y + Scale(74), Scale(140), Scale(28),
                kNoteEdit, 0);
      AddButton(WF(S::kPropNoteDelete), content_x, y + Scale(108), Scale(140), Scale(28),
                kNoteDelete, 0);
      break;
    }
    case config::WidgetType::kTodo: {
      AddStatic(WF(S::kPropTodoList), content_x, y, Scale(96), Scale(22), 0, SS_LEFT, 0);
      HWND combo = AddCombo(content_x + Scale(100), y, content_width - Scale(100), Scale(120),
                            kTodoCombo, 0);
      FillListCombo(combo, widget.list_id);
      AddButton(WF(S::kBtnNewList), content_x, y + Scale(32), Scale(96), Scale(26), kTodoNew,
                0);
      AddButton(WF(S::kBtnRename), content_x + Scale(102), y + Scale(32), Scale(84),
                Scale(26), kTodoRename, 0);
      AddButton(WF(S::kCommonDelete), content_x + Scale(192), y + Scale(32), Scale(84),
                Scale(26), kTodoDelete, 0);
      AddCheck(WF(S::kPropTodoHideDone), content_x, y + Scale(66), content_width, Scale(24),
               kTodoHideDone, 0);
      CheckDlgButton(hwnd_, kTodoHideDone, widget.hide_done ? BST_CHECKED : BST_UNCHECKED);
      break;
    }
    case config::WidgetType::kCalendar:
      AddStatic(WF(S::kPropCalendarHint), content_x, y, content_width, Scale(96), 0,
                SS_LEFT | SS_NOPREFIX, 0);
      break;
    case config::WidgetType::kClock:
      AddCheck(WF(S::kClockShowDate), content_x, y, content_width, Scale(24), kClockDate, 0);
      AddCheck(WF(S::kClockShowWeekday), content_x, y + Scale(28), content_width, Scale(24),
               kClockWeekday, 0);
      AddCheck(WF(S::kClockUse24h), content_x, y + Scale(56), content_width, Scale(24),
               kClock24, 0);
      AddCheck(WF(S::kClockShowSeconds), content_x, y + Scale(84), content_width, Scale(24),
               kClockSeconds, 0);
      CheckDlgButton(hwnd_, kClockDate, widget.clock_show_date ? BST_CHECKED : BST_UNCHECKED);
      CheckDlgButton(hwnd_, kClockWeekday,
                     widget.clock_show_weekday ? BST_CHECKED : BST_UNCHECKED);
      CheckDlgButton(hwnd_, kClock24, widget.clock_24h ? BST_CHECKED : BST_UNCHECKED);
      CheckDlgButton(hwnd_, kClockSeconds,
                     widget.clock_show_seconds ? BST_CHECKED : BST_UNCHECKED);
      break;
    case config::WidgetType::kData: {
      AddStatic(WF(S::kPropName), content_x, y, Scale(60), Scale(22), 0, SS_RIGHT, 0);
      AddEdit(Utf8ToUtf16(widget.text), content_x + Scale(66), y - Scale(2),
              content_width - Scale(66), Scale(24), kDataTitle, ES_AUTOHSCROLL, 0);
      AddStatic(WF(S::kPropLayer), content_x, y + Scale(34), Scale(60), Scale(22), 0,
                SS_RIGHT, 0);
      HWND combo = AddCombo(content_x + Scale(66), y + Scale(32),
                            content_width - Scale(66), Scale(120), kDataLayout, 0);
      SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(WF(S::kDataCompact).c_str()));
      SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(WF(S::kDataDetailed).c_str()));
      SendMessageW(combo, CB_SETITEMDATA, 0, 0);
      SendMessageW(combo, CB_SETITEMDATA, 1, 1);
      SendMessageW(combo, CB_SETCURSEL, widget.data_layout == "detailed" ? 1 : 0, 0);
      break;
    }
    case config::WidgetType::kText: {
      AddStatic(WF(S::kPropContent), content_x, y, content_width, Scale(20), 0, SS_LEFT, 0);
      AddEdit(Utf8ToUtf16(widget.text), content_x, y + Scale(22), content_width, Scale(86),
              kContentText, ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN | WS_VSCROLL, 0);
      break;
    }
    case config::WidgetType::kImage: {
      AddStatic(WF(S::kTypeImage), content_x, y, Scale(60), Scale(22), 0, SS_RIGHT, 0);
      AddEdit(Utf8ToUtf16(widget.image), content_x + Scale(66), y - Scale(2),
              content_width - Scale(66), Scale(24), kImagePath, ES_AUTOHSCROLL, 0);
      break;
    }
    case config::WidgetType::kPlugin:
      AddStatic(Utf8ToUtf16(std::string("plugin_id: ") + widget.plugin_id), content_x, y,
                content_width, Scale(24), 0, SS_LEFT | SS_NOPREFIX, 0);
      break;
    default:
      AddStatic(WF(S::kPropNothing), content_x, y, content_width, Scale(24), 0, SS_LEFT, 0);
      break;
  }

  // Appearance.
  y = first_y;
  AddEditLabel(WF(S::kPropFontFamily), nullptr, content_x, y, 1);
  AddEdit(Utf8ToUtf16(widget.font_family), content_x + Scale(100), y - Scale(2),
          content_width - Scale(100), Scale(24), kFontFamily, ES_AUTOHSCROLL, 1);
  y += row;
  AddEditLabel(WF(S::kPropFontSize), nullptr, content_x, y, 1);
  AddEdit(widget.font_size > 0 ? Utf8ToUtf16(FormatDouble(widget.font_size, 2)) : L"",
          content_x + Scale(100), y - Scale(2), Scale(90), Scale(24), kFontSize,
          ES_AUTOHSCROLL | ES_NUMBER, 1);
  y += row;
  AddEditLabel(WF(S::kPropTextColor), nullptr, content_x, y, 1);
  AddEdit(Utf8ToUtf16(widget.text_color), content_x + Scale(100), y - Scale(2),
          content_width - Scale(100), Scale(24), kTextColor, ES_AUTOHSCROLL, 1);
  y += row;
  AddEditLabel(WF(S::kPropBgColor), nullptr, content_x, y, 1);
  AddEdit(Utf8ToUtf16(widget.background_color), content_x + Scale(100), y - Scale(2),
          content_width - Scale(100), Scale(24), kBgColor, ES_AUTOHSCROLL, 1);
  y += row;
  AddEditLabel(WF(S::kPropBgOpacity), nullptr, content_x, y, 1);
  AddEdit(widget.background_opacity >= 0
              ? Utf8ToUtf16(FormatDouble(widget.background_opacity, 2))
              : L"",
          content_x + Scale(100), y - Scale(2), Scale(90), Scale(24), kBgOpacity,
          ES_AUTOHSCROLL, 1);
  y += row;
  AddEditLabel(WF(S::kPropRadius), nullptr, content_x, y, 1);
  AddEdit(widget.panel_radius >= 0 ? Utf8ToUtf16(FormatDouble(widget.panel_radius, 2)) : L"",
          content_x + Scale(100), y - Scale(2), Scale(90), Scale(24), kRadius,
          ES_AUTOHSCROLL, 1);
  y += row + Scale(4);
  AddStatic(WF(S::kPropApplyHint), content_x, y, content_width, Scale(40), 0,
            SS_LEFT | SS_NOPREFIX, 1);

  // Position.
  y = first_y;
  AddEditLabel(WF(S::kPropMonitor), nullptr, content_x, y, 2);
  HWND monitor_combo = AddCombo(content_x + Scale(100), y - Scale(2),
                                content_width - Scale(100), Scale(120), kMonitorCombo, 2);
  FillMonitorCombo(monitor_combo, widget.monitor);
  y += row;
  AddEditLabel(WF(S::kPropAnchor), nullptr, content_x, y, 2);
  HWND anchor_combo =
      AddCombo(content_x + Scale(100), y - Scale(2), content_width - Scale(100), Scale(200),
               kAnchorCombo, 2);
  const S anchors[] = {S::kAnchorTopLeft, S::kAnchorTopCenter, S::kAnchorTopRight,
                       S::kAnchorCenterLeft, S::kAnchorCenter, S::kAnchorCenterRight,
                       S::kAnchorBottomLeft, S::kAnchorBottomCenter, S::kAnchorBottomRight};
  for (int i = 0; i < 9; ++i) {
    const int index = static_cast<int>(SendMessageW(
        anchor_combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(WF(anchors[i]).c_str())));
    SendMessageW(anchor_combo, CB_SETITEMDATA, index, i);
  }
  SendMessageW(anchor_combo, CB_SETCURSEL, static_cast<WPARAM>(widget.anchor), 0);
  y += row;
  AddEditLabel(WF(S::kPropOffsetX), nullptr, content_x, y, 2);
  AddEdit(Utf8ToUtf16(FormatDouble(widget.offset_x, 2)), content_x + Scale(100), y - Scale(2),
          Scale(90), Scale(24), kOffsetX, ES_AUTOHSCROLL, 2);
  AddEditLabel(WF(S::kPropOffsetY), nullptr, content_x + Scale(200), y, 2);
  AddEdit(Utf8ToUtf16(FormatDouble(widget.offset_y, 2)),
          content_x + Scale(300), y - Scale(2), Scale(90), Scale(24), kOffsetY,
          ES_AUTOHSCROLL, 2);
  y += row;
  AddEditLabel(WF(S::kPropWidth), nullptr, content_x, y, 2);
  AddEdit(Utf8ToUtf16(FormatDouble(widget.width, 2)), content_x + Scale(100), y - Scale(2),
          Scale(90), Scale(24), kWidth, ES_AUTOHSCROLL, 2);
  AddEditLabel(WF(S::kPropHeight), nullptr, content_x + Scale(200), y, 2);
  AddEdit(Utf8ToUtf16(FormatDouble(widget.height, 2)),
          content_x + Scale(300), y - Scale(2), Scale(90), Scale(24), kHeight,
          ES_AUTOHSCROLL, 2);
  y += row + Scale(6);
  AddButton(WF(S::kBtnLocate), content_x, y, Scale(100), Scale(28), kLocateBtn, 2);

  // Interaction.
  y = first_y;
  AddCheck(WF(S::kPropDraggable), content_x, y, content_width, Scale(24), kDraggable, 3);
  AddCheck(WF(S::kPropReadOnly), content_x, y + Scale(30), content_width, Scale(24), kReadOnly,
           3);
  AddCheck(WF(S::kPropClickThrough), content_x, y + Scale(60), content_width, Scale(24),
           kClickThrough, 3);
  CheckDlgButton(hwnd_, kDraggable, widget.draggable ? BST_CHECKED : BST_UNCHECKED);
  CheckDlgButton(hwnd_, kReadOnly,
                 widget.content_readonly ? BST_CHECKED : BST_UNCHECKED);
  CheckDlgButton(hwnd_, kClickThrough,
                 widget.click_through ? BST_CHECKED : BST_UNCHECKED);
  AddStatic(WF(S::kPropApplyHint), content_x, y + Scale(96), content_width, Scale(48), 0,
            SS_LEFT | SS_NOPREFIX, 3);

  // Layer.
  y = first_y;
  AddRadio(WF(S::kPropLayerOverlay), content_x, y, content_width, Scale(24), kLayerNormal, 4);
  AddRadio(WF(S::kPropLayerTopmost), content_x, y + Scale(30), content_width, Scale(24),
           kLayerTopmost, 4);
  AddRadio(WF(S::kPropLayerDesktop), content_x, y + Scale(60), content_width, Scale(24),
           kLayerDesktop, 4);
  if (widget.layer == config::LayerMode::kDesktop) {
    CheckRadioButton(hwnd_, kLayerNormal, kLayerDesktop, kLayerDesktop);
  } else if (widget.topmost) {
    CheckRadioButton(hwnd_, kLayerNormal, kLayerDesktop, kLayerTopmost);
  } else {
    CheckRadioButton(hwnd_, kLayerNormal, kLayerDesktop, kLayerNormal);
  }
}

void ManagementWindow::ApplyProperties() {
  const int index = SelectedWidgetIndex();
  if (index < 0) {
    SetStatus(WF(S::kDeskSelectHint));
    return;
  }
  config::Widget widget = host_->Config().widgets[static_cast<size_t>(index)];
  widget.display_name = ReadUtf8(kNameEdit);
  std::string error;
  double number = 0;
  if (!ReadNumberField(kOffsetX, &number, &error) || number < -100000 || number > 100000) {
    SetStatusError(error.empty() ? "offset x out of range" : error);
    return;
  }
  widget.offset_x = number;
  if (!ReadNumberField(kOffsetY, &number, &error) || number < -100000 || number > 100000) {
    SetStatusError(error.empty() ? "offset y out of range" : error);
    return;
  }
  widget.offset_y = number;
  if (!ReadNumberField(kWidth, &number, &error) || number < 16 || number > 4096) {
    SetStatusError(error.empty() ? "width out of range" : error);
    return;
  }
  widget.width = number;
  if (!ReadNumberField(kHeight, &number, &error) || number < 16 || number > 4096) {
    SetStatusError(error.empty() ? "height out of range" : error);
    return;
  }
  widget.height = number;
  const int anchor_data = ComboSelectedData(GetDlgItem(hwnd_, kAnchorCombo));
  if (anchor_data >= 0) widget.anchor = static_cast<config::Anchor>(anchor_data);
  const int monitor_data = ComboSelectedData(GetDlgItem(hwnd_, kMonitorCombo));
  const std::wstring monitor = ReadWide(kMonitorCombo);
  if (monitor_data == 0) {
    widget.monitor = "primary";
  } else if (!monitor.empty()) {
    widget.monitor = Utf16ToUtf8(monitor);
  }

  widget.font_family = ReadUtf8(kFontFamily);
  const std::string font_size_text = TrimAscii(ReadUtf8(kFontSize));
  if (font_size_text.empty()) {
    widget.font_size = 0;
  } else {
    double size = 0;
    if (!ParseDoubleStrict(font_size_text, &size) || size < 6 || size > 256) {
      SetStatusError(i18n::F(S::kPropInvalidNumber, font_size_text));
      return;
    }
    widget.font_size = size;
  }
  const std::string text_color = TrimAscii(ReadUtf8(kTextColor));
  config::Color color;
  if (!text_color.empty() && !config::ParseColorHex(text_color, &color)) {
    SetStatusError("text_color must be #RRGGBBAA");
    return;
  }
  widget.text_color = text_color;
  const std::string background_color = TrimAscii(ReadUtf8(kBgColor));
  if (!background_color.empty() && !config::ParseColorHex(background_color, &color)) {
    SetStatusError("background_color must be #RRGGBBAA");
    return;
  }
  widget.background_color = background_color;
  const std::string bg_opacity = TrimAscii(ReadUtf8(kBgOpacity));
  if (bg_opacity.empty()) {
    widget.background_opacity = -1;
  } else {
    double opacity = 0;
    if (!ParseDoubleStrict(bg_opacity, &opacity) || opacity < 0 || opacity > 1) {
      SetStatusError(i18n::F(S::kPropInvalidNumber, bg_opacity));
      return;
    }
    widget.background_opacity = opacity;
  }
  const std::string radius = TrimAscii(ReadUtf8(kRadius));
  if (radius.empty()) {
    widget.panel_radius = -1;
  } else {
    double value = 0;
    if (!ParseDoubleStrict(radius, &value) || value < 0 || value > 128) {
      SetStatusError(i18n::F(S::kPropInvalidNumber, radius));
      return;
    }
    widget.panel_radius = value;
  }

  widget.draggable = IsDlgButtonChecked(hwnd_, kDraggable) == BST_CHECKED;
  widget.content_readonly = IsDlgButtonChecked(hwnd_, kReadOnly) == BST_CHECKED;
  widget.click_through = IsDlgButtonChecked(hwnd_, kClickThrough) == BST_CHECKED;
  if (IsDlgButtonChecked(hwnd_, kLayerDesktop) == BST_CHECKED) {
    widget.layer = config::LayerMode::kDesktop;
    widget.topmost = false;
  } else if (IsDlgButtonChecked(hwnd_, kLayerTopmost) == BST_CHECKED) {
    widget.layer = config::LayerMode::kOverlay;
    widget.topmost = true;
  } else {
    widget.layer = config::LayerMode::kOverlay;
    widget.topmost = false;
  }

  switch (widget.type) {
    case config::WidgetType::kText:
      widget.text = ReadUtf8(kContentText);
      break;
    case config::WidgetType::kTodo: {
      const int list_index = ComboSelectedData(GetDlgItem(hwnd_, kTodoCombo));
      if (list_index >= 0 && list_index < static_cast<int>(todo_list_ids_.size())) {
        widget.list_id = todo_list_ids_[static_cast<size_t>(list_index)];
      }
      widget.hide_done = IsDlgButtonChecked(hwnd_, kTodoHideDone) == BST_CHECKED;
      break;
    }
    case config::WidgetType::kClock:
      widget.clock_show_date = IsDlgButtonChecked(hwnd_, kClockDate) == BST_CHECKED;
      widget.clock_show_weekday = IsDlgButtonChecked(hwnd_, kClockWeekday) == BST_CHECKED;
      widget.clock_24h = IsDlgButtonChecked(hwnd_, kClock24) == BST_CHECKED;
      widget.clock_show_seconds = IsDlgButtonChecked(hwnd_, kClockSeconds) == BST_CHECKED;
      break;
    case config::WidgetType::kData:
      widget.text = ReadUtf8(kDataTitle);
      widget.data_layout =
          ComboSelectedData(GetDlgItem(hwnd_, kDataLayout)) == 1 ? "detailed" : "compact";
      break;
    case config::WidgetType::kImage:
      widget.image = ReadUtf8(kImagePath);
      break;
    default:
      break;
  }

  if (!host_->ApplyWidget(widget, &error)) {
    SetStatusError(error);
    return;
  }
  SetStatus(WF(S::kStatusSaved));
  PostMessageW(hwnd_, kMsgRefreshPage, 0, 0);
}

void ManagementWindow::BuildAddPage() {
  RECT client{};
  GetClientRect(hwnd_, &client);
  const int left = Scale(196);
  const int right = client.right - Scale(12);
  const int top = Scale(16);
  const int width = right - left;
  struct Card {
    S title;
    S desc;
    int id;
  };
  const Card cards[] = {{S::kAddNoteTitle, S::kAddNoteDesc, kAddNote},
                        {S::kAddTodoTitle, S::kAddTodoDesc, kAddTodo},
                        {S::kAddCalendarTitle, S::kAddCalendarDesc, kAddCalendar}};
  int y = top;
  for (const auto& card : cards) {
    HWND title = AddStatic(WF(card.title), left, y, width - Scale(150), Scale(28), 0,
                           SS_LEFT);
    if (title && title_font_) {
      SendMessageW(title, WM_SETFONT, reinterpret_cast<WPARAM>(title_font_), TRUE);
    }
    AddStatic(WF(card.desc), left, y + Scale(30), width - Scale(160), Scale(38), 0,
              SS_LEFT | SS_NOPREFIX);
    AddButton(WF(S::kAddToDesktop), right - Scale(140), y + Scale(24), Scale(140), Scale(32),
              card.id);
    y += Scale(88);
  }
  AddStatic(WF(S::kAddNextBatch), left, y + Scale(6), width, Scale(40), 0,
            SS_LEFT | SS_NOPREFIX);
  AddStatic(WF(S::kAddHint), left, y + Scale(48), width, Scale(40), 0,
            SS_LEFT | SS_NOPREFIX);
}

void ManagementWindow::BuildAppearancePage() {
  RECT client{};
  GetClientRect(hwnd_, &client);
  const int left = Scale(196);
  const int right = client.right - Scale(12);
  const int top = Scale(16);
  AddStatic(WF(S::kAppearanceHint), left, top, right - left, Scale(40), 0,
            SS_LEFT | SS_NOPREFIX);
  int y = top + Scale(52);
  AddCheck(WF(S::kAppearanceEditMode), left, y, right - left, Scale(26), kEditModeCheck);
  CheckDlgButton(hwnd_, kEditModeCheck, host_->IsEditMode() ? BST_CHECKED : BST_UNCHECKED);
  y += Scale(38);
  AddButton(WF(S::kAppearanceShowAll), left, y, Scale(150), Scale(30), kShowAllBtn);
  AddButton(WF(S::kAppearanceHideAll), left + Scale(160), y, Scale(150), Scale(30),
            kHideAllBtn);
  y += Scale(46);
  AddStatic(Utf8ToUtf16(i18n::F(S::kAppearanceTheme, host_->Theme().id)), left, y,
            right - left, Scale(24), 0, SS_LEFT | SS_NOPREFIX);
  y += Scale(38);
  AddButton(WF(S::kAppearanceResetSelected), left, y, Scale(190), Scale(30),
            kResetAppearance);
}

void ManagementWindow::BuildExtensionsPage() {
  RECT client{};
  GetClientRect(hwnd_, &client);
  const int left = Scale(196);
  const int right = client.right - Scale(12);
  const int top = Scale(16);
  const int width = right - left;
  AddStatic(WF(S::kExtHint), left, top, width, Scale(36), 0, SS_LEFT | SS_NOPREFIX);
  HWND list = AddListView(left, top + Scale(44), width, Scale(360), kExtList);
  if (list) {
    const S columns[] = {S::kExtColumnsName, S::kExtColumnsVersion, S::kExtColumnsStatus,
                         S::kExtColumnsCapability};
    const int widths[] = {static_cast<int>(width * 0.36), static_cast<int>(width * 0.15),
                          static_cast<int>(width * 0.2), static_cast<int>(width * 0.27)};
    for (int i = 0; i < 4; ++i) {
      LVCOLUMNW column{};
      column.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
      std::wstring text = WF(columns[i]);
      column.pszText = text.data();
      column.cx = widths[i];
      column.iSubItem = i;
      ListView_InsertColumn(list, i, &column);
    }
    const auto plugins = host_->Plugins();
    for (size_t i = 0; i < plugins.size(); ++i) {
      LVITEMW item{};
      item.mask = LVIF_TEXT;
      item.iItem = static_cast<int>(i);
      item.iSubItem = 0;
      std::wstring name = Utf8ToUtf16(plugins[i].id);
      item.pszText = const_cast<wchar_t*>(name.c_str());
      const int row = ListView_InsertItem(list, &item);
      std::wstring version = Utf8ToUtf16(plugins[i].version);
      ListView_SetItemText(list, row, 1, version.data());
      std::wstring status = Utf8ToUtf16(plugins[i].status);
      ListView_SetItemText(list, row, 2, status.data());
      std::wstring capability = Utf8ToUtf16(plugins[i].capability);
      ListView_SetItemText(list, row, 3, capability.data());
    }
  }
  const int buttons_y = top + Scale(414);
  AddButton(WF(S::kExtReset), left, buttons_y, Scale(150), Scale(30), kExtReset);
  AddButton(WF(S::kExtOpenFolder), left + Scale(160), buttons_y, Scale(150), Scale(30),
            kExtOpen);
  AddStatic(WF(S::kExtIsolation), left, buttons_y + Scale(42), width, Scale(40), 0,
            SS_LEFT | SS_NOPREFIX);
}

void ManagementWindow::BuildSettingsPage() {
  RECT client{};
  GetClientRect(hwnd_, &client);
  const int left = Scale(196);
  const int right = client.right - Scale(12);
  const int width = right - left;
  int y = Scale(16);
  AddStatic(WF(S::kSettingsSectionGeneral), left, y, width, Scale(24), 0, SS_LEFT);
  y += Scale(30);
  AddStatic(WF(S::kSettingsLanguage), left, y, Scale(140), Scale(24), 0, SS_RIGHT);
  HWND language = AddCombo(left + Scale(150), y, Scale(220), Scale(160), kLangCombo);
  SendMessageW(language, CB_ADDSTRING, 0,
               reinterpret_cast<LPARAM>(W(i18n::LocaleNativeName(i18n::Locale::kZhCN)).c_str()));
  SendMessageW(language, CB_ADDSTRING, 0,
               reinterpret_cast<LPARAM>(W(i18n::LocaleNativeName(i18n::Locale::kEnUS)).c_str()));
  SendMessageW(language, CB_SETCURSEL,
               i18n::CurrentLocale() == i18n::Locale::kEnUS ? 1 : 0, 0);
  AddStatic(WF(S::kSettingsLanguageNote), left + Scale(150), y + Scale(28), width - Scale(160),
            Scale(36), 0, SS_LEFT | SS_NOPREFIX);
  y += Scale(66);
  AddStatic(WF(S::kSettingsWeekStart), left, y, Scale(140), Scale(24), 0, SS_RIGHT);
  HWND week = AddCombo(left + Scale(150), y, Scale(220), Scale(120), kWeekCombo);
  SendMessageW(week, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(WF(S::kSettingsMonday).c_str()));
  SendMessageW(week, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(WF(S::kSettingsSunday).c_str()));
  SendMessageW(week, CB_SETCURSEL,
               host_->Settings().week_start == calendar::WeekStart::kSunday ? 1 : 0, 0);
  y += Scale(40);
  AddCheck(WF(S::kSettingsOpenManager), left, y, width, Scale(24), kOpenManager);
  CheckDlgButton(hwnd_, kOpenManager,
                 host_->Settings().open_manager_on_start ? BST_CHECKED : BST_UNCHECKED);
  y += Scale(36);
  AddStatic(WF(S::kSettingsSectionStartup), left, y, width, Scale(24), 0, SS_LEFT);
  y += Scale(28);
  AddCheck(WF(S::kSettingsAutostart), left, y, width, Scale(24), kAutostart);
  CheckDlgButton(hwnd_, kAutostart, host_->Settings().autostart ? BST_CHECKED : BST_UNCHECKED);
  y += Scale(26);
  AddStatic(WF(S::kSettingsAutostartNote), left + Scale(20), y, width - Scale(20), Scale(36),
            0, SS_LEFT | SS_NOPREFIX);
  y += Scale(46);
  AddStatic(WF(S::kSettingsSectionRescue), left, y, width, Scale(24), 0, SS_LEFT);
  y += Scale(28);
  AddStatic(WF(S::kSettingsHotkey), left, y, Scale(140), Scale(24), 0, SS_RIGHT);
  AddEdit(Utf8ToUtf16(host_->Settings().edit_shortcut), left + Scale(150), y - Scale(2),
          Scale(180), Scale(24), kHotkeyEdit, ES_AUTOHSCROLL);
  AddButton(WF(S::kSettingsApplyHotkey), left + Scale(340), y - Scale(3), Scale(110),
            Scale(26), kHotkeyApply);
  AddStatic(WF(S::kSettingsHotkeyHint), left + Scale(150), y + Scale(26), width - Scale(160),
            Scale(30), 0, SS_LEFT | SS_NOPREFIX);
  y += Scale(64);
  AddButton(WF(S::kSettingsEscapeClick), left, y, Scale(180), Scale(30), kSuspendClick);
  AddButton(WF(S::kSettingsFindOffscreen), left + Scale(190), y, Scale(170), Scale(30),
            kFindOffscreen);
  AddButton(WF(S::kAppearanceShowAll), left, y + Scale(38), Scale(150), Scale(30),
            kShowAll2);
  AddButton(WF(S::kAppearanceHideAll), left + Scale(160), y + Scale(38), Scale(150),
            Scale(30), kHideAll2);
  AddStatic(Utf8ToUtf16(i18n::F(S::kSettingsDataDir, host_->DataDir())), left,
            y + Scale(78), width, Scale(24), 0, SS_LEFT | SS_NOPREFIX);
  AddButton(WF(S::kSettingsOpenData), left, y + Scale(104), Scale(150), Scale(30),
            kOpenData);
}

void ManagementWindow::BuildAboutPage() {
  RECT client{};
  GetClientRect(hwnd_, &client);
  const int left = Scale(196);
  const int right = client.right - Scale(12);
  const int width = right - left;
  int y = Scale(16);
  const std::string text =
      std::string(T(S::kAboutVersion)) + ": " + host_->Version() + "\n" +
      std::string(T(S::kAboutCommit)) + ": " + host_->Commit() + "\n" +
      std::string(T(S::kAboutBuild)) + ": " + host_->BuildType() + "\n" +
      std::string(T(S::kAboutOs)) + ": " + host_->OsText() + "\n" +
      std::string(T(S::kAboutDataDir)) + ": " + host_->DataDir() + "\n" +
      std::string(T(S::kAboutConfigDir)) + ": " + host_->ConfigDir();
  AddStatic(Utf8ToUtf16(text), left, y, width, Scale(140), 0, SS_LEFT | SS_NOPREFIX);
  y += Scale(150);
  AddButton(WF(S::kAboutCopyDiag), left, y, Scale(160), Scale(30), kCopyDiag);
  AddButton(WF(S::kAboutExportDiag), left + Scale(170), y, Scale(160), Scale(30),
            kExportDiag);
  AddButton(WF(S::kAboutOpenConfig), left + Scale(340), y, Scale(150), Scale(30),
            kOpenConfig);
  y += Scale(48);
  AddStatic(WF(S::kAboutLimitations), left, y, width, Scale(24), 0, SS_LEFT);
  y += Scale(28);
  AddStatic(WF(S::kAboutLimitationsText), left, y, width, Scale(76), 0,
            SS_LEFT | SS_NOPREFIX);
  y += Scale(84);
  AddStatic(WF(S::kAboutNextBatch), left, y, width, Scale(40), 0, SS_LEFT | SS_NOPREFIX);
  y += Scale(48);
  AddStatic(WF(S::kTrashTitle), left, y, width, Scale(24), 0, SS_LEFT);
  y += Scale(26);
  const int trash_height =
      std::max(Scale(90), static_cast<int>(client.bottom) - y - Scale(90));
  HWND trash = CreateWindowExW(
      WS_EX_CLIENTEDGE, L"LISTBOX", L"",
      WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | LBS_NOINTEGRALHEIGHT, left, y, width,
      trash_height, hwnd_,
      reinterpret_cast<HMENU>(static_cast<INT_PTR>(kTrashList)),
      GetModuleHandleW(nullptr), nullptr);
  AddPageControl(trash, -1);
  trash_ids_.clear();
  if (trash) {
    const auto& entries = host_->Content().trash();
    for (size_t i = 0; i < entries.size(); ++i) {
      const content::TrashEntry& entry = entries[i];
      std::wstring kind;
      if (entry.kind == "note") kind = WF(S::kTypeNote);
      else if (entry.kind == "task") kind = WF(S::kTypeTodo);
      else kind = WF(S::kTypeTodo);
      const std::wstring trash_text = L"[" + kind + L"] " + Utf8ToUtf16(entry.title);
      const int index = static_cast<int>(
          SendMessageW(trash, LB_ADDSTRING, 0,
                       reinterpret_cast<LPARAM>(trash_text.c_str())));
      SendMessageW(trash, LB_SETITEMDATA, index, static_cast<LPARAM>(i));
      trash_ids_.push_back(entry.id);
    }
    if (!trash_ids_.empty()) SendMessageW(trash, LB_SETCURSEL, 0, 0);
  }
  y += trash_height + Scale(8);
  AddButton(WF(S::kTrashRestore), left, y, Scale(140), Scale(28), kTrashRestore);
  AddButton(WF(S::kTrashEmpty), left + Scale(150), y, Scale(140), Scale(28), kTrashEmpty);
  AddStatic(WF(S::kTrashEmptyHint), left + Scale(300), y, width - Scale(300), Scale(44), 0,
            SS_LEFT | SS_NOPREFIX);
}

void ManagementWindow::ApplyWidgetVisibility(bool visible) {
  const std::string id = SelectedWidgetId();
  if (id.empty()) return;
  std::string error;
  if (!host_->SetWidgetVisible(id, visible, &error)) {
    SetStatusError(error);
    return;
  }
  SetStatus(WF(S::kStatusSaved));
  PostMessageW(hwnd_, kMsgRefreshPage, 0, 0);
}

void ManagementWindow::DeleteSelectedWidget() {
  const int index = SelectedWidgetIndex();
  if (index < 0) return;
  const config::Widget& widget = host_->Config().widgets[static_cast<size_t>(index)];
  const std::wstring message =
      Utf8ToUtf16(i18n::F(S::kDeskRemoveConfirm, Utf16ToUtf8(DisplayName(widget))));
  if (MessageBoxW(hwnd_, message.c_str(), WF(S::kDlgDeleteTitle).c_str(),
                  MB_YESNO | MB_ICONQUESTION) != IDYES) {
    return;
  }
  std::string error;
  if (!host_->RemoveWidget(widget.id, &error)) {
    SetStatusError(error);
    return;
  }
  selected_widget_id_.clear();
  SetStatus(WF(S::kStatusSaved));
  RebuildPage();
}

void ManagementWindow::DuplicateSelectedWidget() {
  const std::string id = SelectedWidgetId();
  if (id.empty()) return;
  std::string error;
  if (!host_->DuplicateWidget(id, &error)) {
    SetStatusError(error);
    return;
  }
  const auto& widgets = host_->Config().widgets;
  if (!widgets.empty()) selected_widget_id_ = widgets.back().id;
  SetStatus(WF(S::kStatusSaved));
  RebuildPage();
}

void ManagementWindow::RenameSelectedWidget() {
  if (name_edit_) {
    SetFocus(name_edit_);
    SendMessageW(name_edit_, EM_SETSEL, 0, -1);
    SetStatus(WF(S::kPropApplyHint));
  }
}

void ManagementWindow::AddTodoList() {
  std::vector<InputField> fields;
  fields.push_back({WF(S::kTodoListName), L"", false});
  if (!ShowInputDialog(hwnd_, WF(S::kDlgNewListTitle), &fields)) return;
  const std::string name = Utf16ToUtf8(fields[0].value);
  if (TrimAscii(name).empty()) {
    SetStatus(WF(S::kDlgNameEmpty));
    return;
  }
  std::string id;
  const content::Result result = host_->Content().CreateList(name, &id);
  if (!result.ok() && !result.save_failed()) {
    SetStatusError(result.message);
    return;
  }
  host_->NotifyContentChanged();
  SetStatus(result.save_failed() ? Utf8ToUtf16(i18n::F(S::kStatusSaveFailed, result.message))
                                 : WF(S::kStatusSaved));
  RebuildPage();
}

void ManagementWindow::RenameTodoList() {
  const int selected = ComboSelectedData(GetDlgItem(hwnd_, kTodoCombo));
  if (selected < 0 || selected >= static_cast<int>(todo_list_ids_.size())) return;
  const std::string list_id = todo_list_ids_[static_cast<size_t>(selected)];
  const content::TaskList* list = host_->Content().FindList(list_id);
  if (!list) return;
  std::vector<InputField> fields;
  fields.push_back({WF(S::kTodoListName), Utf8ToUtf16(list->name), false});
  if (!ShowInputDialog(hwnd_, WF(S::kTodoRenameList), &fields)) return;
  const content::Result result =
      host_->Content().RenameList(list_id, list->revision, Utf16ToUtf8(fields[0].value));
  if (!result.ok() && !result.save_failed()) {
    SetStatusError(result.message);
    return;
  }
  host_->NotifyContentChanged();
  SetStatus(result.save_failed() ? Utf8ToUtf16(i18n::F(S::kStatusSaveFailed, result.message))
                                 : WF(S::kStatusSaved));
  RebuildPage();
}

void ManagementWindow::DeleteTodoList() {
  const int selected = ComboSelectedData(GetDlgItem(hwnd_, kTodoCombo));
  if (selected < 0 || selected >= static_cast<int>(todo_list_ids_.size())) return;
  const std::string list_id = todo_list_ids_[static_cast<size_t>(selected)];
  const content::TaskList* list = host_->Content().FindList(list_id);
  if (!list) return;
  const std::wstring message =
      Utf8ToUtf16(i18n::F(S::kTodoListDeleteConfirm, list->name));
  if (MessageBoxW(hwnd_, message.c_str(), WF(S::kDlgDeleteTitle).c_str(),
                  MB_YESNO | MB_ICONQUESTION) != IDYES) {
    return;
  }
  const content::Result result = host_->Content().DeleteList(list_id);
  if (!result.ok() && !result.save_failed()) {
    SetStatusError(result.message);
    return;
  }
  host_->NotifyContentChanged();
  SetStatus(result.save_failed() ? Utf8ToUtf16(i18n::F(S::kStatusSaveFailed, result.message))
                                 : WF(S::kStatusSaved));
  RebuildPage();
}

void ManagementWindow::OnContentChanged() {
  if (hwnd_ && page_ == 0) PostMessageW(hwnd_, kMsgRefreshPage, 0, 0);
}

void ManagementWindow::OnConfigChanged() {
  if (hwnd_ && (page_ == 0 || page_ == 2)) PostMessageW(hwnd_, kMsgRefreshPage, 0, 0);
}

void ManagementWindow::OnLanguageChanged() {
  if (hwnd_) Rebuild();
}

LRESULT CALLBACK ManagementWindow::WindowProc(HWND hwnd, UINT message, WPARAM wparam,
                                              LPARAM lparam) {
  if (message == WM_NCCREATE) {
    auto* create = reinterpret_cast<CREATESTRUCTW*>(lparam);
    auto* self = static_cast<ManagementWindow*>(create->lpCreateParams);
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    if (self) self->hwnd_ = hwnd;
  }
  auto* self = reinterpret_cast<ManagementWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  if (self) return self->HandleMessage(hwnd, message, wparam, lparam);
  return DefWindowProcW(hwnd, message, wparam, lparam);
}

LRESULT ManagementWindow::HandleMessage(HWND hwnd, UINT message, WPARAM wparam,
                                        LPARAM lparam) {
  switch (message) {
    case WM_SIZE:
      if (!rebuilding_) RebuildPage();
      return 0;
    case WM_GETMINMAXINFO: {
      auto* info = reinterpret_cast<MINMAXINFO*>(lparam);
      info->ptMinTrackSize.x = Scale(860);
      info->ptMinTrackSize.y = Scale(600);
      return 0;
    }
    case WM_DPICHANGED: {
      dpi_ = HIWORD(wparam);
      const RECT* suggested = reinterpret_cast<const RECT*>(lparam);
      if (suggested) {
        SetWindowPos(hwnd, nullptr, suggested->left, suggested->top,
                     suggested->right - suggested->left, suggested->bottom - suggested->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
      }
      if (font_) DeleteObject(font_);
      if (title_font_) DeleteObject(title_font_);
      LOGFONTW logfont{};
      logfont.lfHeight = -MulDiv(10, static_cast<int>(dpi_), 72);
      logfont.lfWeight = FW_NORMAL;
      logfont.lfCharSet = DEFAULT_CHARSET;
      wcscpy_s(logfont.lfFaceName, L"Microsoft YaHei UI");
      font_ = CreateFontIndirectW(&logfont);
      logfont.lfWeight = FW_SEMIBOLD;
      logfont.lfHeight = -MulDiv(12, static_cast<int>(dpi_), 72);
      title_font_ = CreateFontIndirectW(&logfont);
      Rebuild();
      return 0;
    }
    case WM_CLOSE:
      ShowWindow(hwnd, SW_HIDE);
      return 0;
    case kMsgRefreshPage:
      RebuildPage();
      return 0;
    case kMsgRefreshDesktop:
      RebuildPage();
      return 0;
    case kMsgRelanguage:
      Rebuild();
      SetStatus(WF(S::kStatusSaved));
      return 0;
    case WM_COMMAND: {
      const int id = LOWORD(wparam);
      const int code = HIWORD(wparam);
      if (id == kNav && code == LBN_SELCHANGE) {
        const int selection = static_cast<int>(SendMessageW(nav_, LB_GETCURSEL, 0, 0));
        if (selection >= 0 && selection != page_) {
          page_ = selection;
          RebuildPage();
        }
        return 0;
      }
      if (id == kLangCombo && code == CBN_SELCHANGE) {
        const int index = static_cast<int>(SendMessageW(GetDlgItem(hwnd, kLangCombo),
                                                       CB_GETCURSEL, 0, 0));
        const i18n::Locale locale =
            index == 1 ? i18n::Locale::kEnUS : i18n::Locale::kZhCN;
        std::string error;
        if (!host_->SetLanguage(locale, &error)) {
          SetStatusError(error);
          SendMessageW(GetDlgItem(hwnd, kLangCombo), CB_SETCURSEL, index == 1 ? 0 : 1, 0);
          return 0;
        }
        PostMessageW(hwnd, kMsgRelanguage, 0, 0);
        return 0;
      }
      if (id == kWeekCombo && code == CBN_SELCHANGE) {
        const int index = static_cast<int>(SendMessageW(GetDlgItem(hwnd, kWeekCombo),
                                                       CB_GETCURSEL, 0, 0));
        host_->Settings().week_start = index == 1 ? calendar::WeekStart::kSunday
                                                  : calendar::WeekStart::kMonday;
        std::string error;
        if (!host_->SaveSettings(&error)) {
          SetStatusError(error);
          return 0;
        }
        host_->NotifySettingsChanged();
        SetStatus(WF(S::kStatusSaved));
        return 0;
      }
      if (id == kOpenManager && code == BN_CLICKED) {
        host_->Settings().open_manager_on_start =
            IsDlgButtonChecked(hwnd, kOpenManager) == BST_CHECKED;
        std::string error;
        if (!host_->SaveSettings(&error)) SetStatusError(error);
        else SetStatus(WF(S::kStatusSaved));
        return 0;
      }
      if (id == kAutostart && code == BN_CLICKED) {
        const bool enabled = IsDlgButtonChecked(hwnd, kAutostart) == BST_CHECKED;
        std::string error;
        if (!host_->SetAutostart(enabled, &error)) {
          SetStatusError(error);
          CheckDlgButton(hwnd, kAutostart, enabled ? BST_UNCHECKED : BST_CHECKED);
        } else {
          SetStatus(WF(S::kStatusSaved));
        }
        return 0;
      }
      if (id == kHotkeyApply && code == BN_CLICKED) {
        std::string error;
        if (!host_->ApplyHotkey(ReadUtf8(kHotkeyEdit), &error)) {
          SetStatusError(error);
        } else {
          SetStatus(WF(S::kSettingsHotkeyOk));
        }
        return 0;
      }
      switch (id) {
        case kBtnAddWidget: page_ = 1; RebuildPage(); return 0;
        case kBtnShow: ApplyWidgetVisibility(true); return 0;
        case kBtnHide: ApplyWidgetVisibility(false); return 0;
        case kBtnLocate:
          if (!SelectedWidgetId().empty()) host_->LocateWidget(SelectedWidgetId());
          return 0;
        case kBtnRename: RenameSelectedWidget(); return 0;
        case kBtnDuplicate: DuplicateSelectedWidget(); return 0;
        case kBtnRemove: DeleteSelectedWidget(); return 0;
        case kApplyProps: ApplyProperties(); return 0;
        case kNoteEdit: {
          const int index = SelectedWidgetIndex();
          if (index >= 0) {
            const auto& widget = host_->Config().widgets[static_cast<size_t>(index)];
            if (!widget.note_id.empty()) {
              host_->OpenNote(widget.note_id, widget.content_readonly);
            }
          }
          return 0;
        }
        case kNoteDelete: {
          const int index = SelectedWidgetIndex();
          if (index < 0) return 0;
          const config::Widget& widget = host_->Config().widgets[static_cast<size_t>(index)];
          if (widget.note_id.empty()) return 0;
          const content::Note* note = host_->Content().FindNote(widget.note_id);
          if (!note) return 0;
          const std::wstring delete_message =
              Utf8ToUtf16(i18n::F(S::kDlgDeleteNoteConfirm,
                                  note->title.empty() ? std::string(T(S::kTypeNote))
                                                      : note->title));
          if (MessageBoxW(hwnd, delete_message.c_str(), WF(S::kDlgDeleteTitle).c_str(),
                          MB_YESNO | MB_ICONQUESTION) != IDYES) {
            return 0;
          }
          const content::Result result = host_->Content().DeleteNote(widget.note_id);
          if (!result.ok() && !result.save_failed()) {
            SetStatusError(result.message);
            return 0;
          }
          host_->NotifyContentChanged();
          SetStatus(WF(S::kStatusSaved));
          RebuildPage();
          return 0;
        }
        case kTrashRestore: {
          HWND list = GetDlgItem(hwnd, kTrashList);
          if (!list) return 0;
          const int selection = static_cast<int>(
              SendMessageW(list, LB_GETCURSEL, 0, 0));
          if (selection < 0 || selection >= static_cast<int>(trash_ids_.size())) return 0;
          const content::Result result =
              host_->Content().RestoreTrash(trash_ids_[static_cast<size_t>(selection)]);
          if (!result.ok() && !result.save_failed()) {
            SetStatusError(result.message);
            return 0;
          }
          host_->NotifyContentChanged();
          SetStatus(WF(S::kStatusSaved));
          RebuildPage();
          return 0;
        }
        case kTrashEmpty:
          if (MessageBoxW(hwnd, WF(S::kTrashEmptyConfirm).c_str(),
                          WF(S::kDlgDeleteTitle).c_str(), MB_YESNO | MB_ICONQUESTION) !=
              IDYES) {
            return 0;
          }
          if (!host_->Content().PurgeTrash().ok()) {
            SetStatusError("could not empty the recycle bin");
          } else {
            host_->NotifyContentChanged();
            SetStatus(WF(S::kStatusSaved));
            RebuildPage();
          }
          return 0;
        case kTodoNew: AddTodoList(); return 0;
        case kTodoRename: RenameTodoList(); return 0;
        case kTodoDelete: DeleteTodoList(); return 0;
        case kAddNote:
        case kAddTodo:
        case kAddCalendar: {
          const config::WidgetType type = id == kAddNote
                                              ? config::WidgetType::kNote
                                              : (id == kAddTodo
                                                     ? config::WidgetType::kTodo
                                                     : config::WidgetType::kCalendar);
          std::string error;
          if (!host_->AddWidget(type, &error)) {
            SetStatusError(error);
            return 0;
          }
          const auto& widgets = host_->Config().widgets;
          if (!widgets.empty()) selected_widget_id_ = widgets.back().id;
          page_ = 0;
          Rebuild();
          SetStatus(WF(S::kStatusSaved));
          return 0;
        }
        case kEditModeCheck: {
          const bool enabled = IsDlgButtonChecked(hwnd, kEditModeCheck) == BST_CHECKED;
          host_->SetEditMode(enabled);
          SetStatus(WF(S::kStatusSaved));
          return 0;
        }
        case kShowAllBtn:
        case kShowAll2:
          host_->SetAllWidgetsVisible(true);
          SetStatus(WF(S::kStatusSaved));
          return 0;
        case kHideAllBtn:
        case kHideAll2:
          host_->SetAllWidgetsVisible(false);
          SetStatus(WF(S::kStatusSaved));
          return 0;
        case kResetAppearance: {
          const int index = SelectedWidgetIndex();
          if (index < 0) {
            SetStatus(WF(S::kAppearanceNoSelection));
            return 0;
          }
          config::Widget widget = host_->Config().widgets[static_cast<size_t>(index)];
          widget.font_family.clear();
          widget.font_size = 0;
          widget.font_weight = 400;
          widget.text_color.clear();
          widget.background_color.clear();
          widget.background_opacity = -1;
          widget.panel_radius = -1;
          widget.padding = -1;
          std::string error;
          if (!host_->ApplyWidget(widget, &error)) SetStatusError(error);
          else SetStatus(WF(S::kStatusSaved));
          return 0;
        }
        case kExtReset:
          host_->ResetPluginCircuits();
          SetStatus(WF(S::kStatusSaved));
          return 0;
        case kExtOpen: host_->OpenPluginFolder(); return 0;
        case kSuspendClick:
          host_->SuspendClickThrough();
          SetStatus(WF(S::kStatusSaved));
          return 0;
        case kFindOffscreen: {
          std::string error;
          if (!host_->FindOffscreen(&error)) SetStatusError(error);
          else SetStatus(WF(S::kStatusSaved));
          return 0;
        }
        case kOpenData: host_->OpenDataFolder(); return 0;
        case kCopyDiag:
          host_->CopyDiagnostics();
          SetStatus(WF(S::kStatusSaved));
          return 0;
        case kExportDiag: {
          std::string path;
          std::string error;
          if (!host_->ExportDiagnostics(&path, &error)) {
            SetStatusError(error);
          } else {
            SetStatus(Utf8ToUtf16(i18n::F(S::kAboutDiagnosticsSaved, path)));
          }
          return 0;
        }
        case kOpenConfig: host_->OpenConfigFolder(); return 0;
        case kLocateBtn:
          if (!SelectedWidgetId().empty()) host_->LocateWidget(SelectedWidgetId());
          return 0;
        default:
          break;
      }
      return 0;
    }
    case WM_NOTIFY: {
      auto* header = reinterpret_cast<NMHDR*>(lparam);
      if (header->idFrom == kTab && header->code == TCN_SELCHANGE) {
        property_tab_ = TabCtrl_GetCurSel(tab_);
        ShowPropertyGroup(property_tab_);
        return 0;
      }
      if (header->idFrom == kWidgetList && header->code == LVN_ITEMCHANGED) {
        if (rebuilding_) return 0;
        auto* item = reinterpret_cast<NMLISTVIEW*>(lparam);
        if (item->uNewState & LVIS_SELECTED && !(item->uOldState & LVIS_SELECTED)) {
          if (item->iItem >= 0 && item->iItem < static_cast<int>(list_ids_.size())) {
            selected_widget_id_ = list_ids_[static_cast<size_t>(item->iItem)];
            PostMessageW(hwnd, kMsgRefreshPage, 0, 0);
          }
        }
        return 0;
      }
      return 0;
    }
    case WM_NCDESTROY:
      SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
      hwnd_ = nullptr;
      return 0;
    default:
      return DefWindowProcW(hwnd, message, wparam, lparam);
  }
}

}  // namespace dw::app
