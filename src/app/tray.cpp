#include "app/tray.h"

#include <cstring>

#include "common/log.h"
#include "common/strings.h"
#include "i18n/localization.h"

namespace dw::app {
namespace {

using i18n::S;
using i18n::T;

constexpr wchar_t kTrayClass[] = L"DesktopWidget.TrayHost";
constexpr UINT kTrayMessage = WM_APP + 60;
constexpr UINT kTrayId = 1;
constexpr UINT kMenuManager = 1000;
constexpr UINT kMenuEdit = 1002;
constexpr UINT kMenuReload = 1001;
constexpr UINT kMenuReset = 1003;
constexpr UINT kMenuOpen = 1004;
constexpr UINT kMenuCopy = 1005;
constexpr UINT kMenuAbout = 1007;
constexpr UINT kMenuExit = 1008;
constexpr UINT kMenuShowAll = 1009;
constexpr UINT kMenuHideAll = 1010;
constexpr UINT kMenuFind = 1011;

std::wstring W(const char* text) { return Utf8ToUtf16(std::string(text)); }
std::wstring WF(S id) { return W(T(id)); }

}  // namespace

TrayIcon::~TrayIcon() { Destroy(); }

bool TrayIcon::Create(HWND owner, std::function<void(TrayCommand)> callback,
                      std::string* error) {
  Destroy();
  callback_ = std::move(callback);
  WNDCLASSEXW window_class{};
  window_class.cbSize = sizeof(window_class);
  window_class.lpfnWndProc = WindowProc;
  window_class.hInstance = GetModuleHandleW(nullptr);
  window_class.lpszClassName = kTrayClass;
  RegisterClassExW(&window_class);
  hwnd_ = CreateWindowExW(0, kTrayClass, L"", 0, 0, 0, 0, 0, owner, nullptr,
                          GetModuleHandleW(nullptr), this);
  if (!hwnd_) {
    if (error) *error = "cannot create tray host window";
    return false;
  }
  icon_ = LoadIconW(nullptr, IDI_APPLICATION);
  NOTIFYICONDATAW data{};
  data.cbSize = sizeof(data);
  data.hWnd = hwnd_;
  data.uID = kTrayId;
  data.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP | NIF_SHOWTIP;
  data.uCallbackMessage = kTrayMessage;
  data.hIcon = icon_;
  wcsncpy_s(data.szTip, tooltip_.c_str(), _TRUNCATE);
  if (!Shell_NotifyIconW(NIM_ADD, &data)) {
    if (error) *error = "Shell_NotifyIcon(NIM_ADD) failed";
    DestroyWindow(hwnd_);
    hwnd_ = nullptr;
    return false;
  }
  data.uVersion = NOTIFYICON_VERSION_4;
  Shell_NotifyIconW(NIM_SETVERSION, &data);
  added_ = true;
  return true;
}

void TrayIcon::Destroy() {
  if (added_) {
    NOTIFYICONDATAW data{};
    data.cbSize = sizeof(data);
    data.hWnd = hwnd_;
    data.uID = kTrayId;
    Shell_NotifyIconW(NIM_DELETE, &data);
    added_ = false;
  }
  if (hwnd_) {
    DestroyWindow(hwnd_);
    hwnd_ = nullptr;
  }
}

void TrayIcon::UpdateTooltip(const std::wstring& tooltip) {
  tooltip_ = tooltip;
  if (!added_) return;
  NOTIFYICONDATAW data{};
  data.cbSize = sizeof(data);
  data.hWnd = hwnd_;
  data.uID = kTrayId;
  data.uFlags = NIF_TIP;
  wcsncpy_s(data.szTip, tooltip_.c_str(), _TRUNCATE);
  Shell_NotifyIconW(NIM_MODIFY, &data);
}

bool TrayIcon::ShowNotification(const std::wstring& title, const std::wstring& body) {
  if (!added_ || !hwnd_) return false;
  NOTIFYICONDATAW data{};
  data.cbSize = sizeof(data);
  data.hWnd = hwnd_;
  data.uID = kTrayId;
  data.uFlags = NIF_INFO;
  data.dwInfoFlags = NIIF_INFO;
  wcsncpy_s(data.szInfoTitle, title.c_str(), _TRUNCATE);
  wcsncpy_s(data.szInfo, body.c_str(), _TRUNCATE);
  return Shell_NotifyIconW(NIM_MODIFY, &data) != FALSE;
}

void TrayIcon::ShowMenu(POINT screen_point) {
  if (!hwnd_) return;
  if (context_menu_) {
    context_menu_(screen_point);
    return;
  }
  HMENU menu = CreatePopupMenu();
  if (!menu) return;
  AppendMenuW(menu, MF_STRING, kMenuManager, WF(S::kTrayOpenManager).c_str());
  AppendMenuW(menu, MF_STRING, kMenuEdit,
              edit_mode_ ? WF(S::kTrayExitEditMode).c_str() : WF(S::kTrayEditMode).c_str());
  AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(menu, MF_STRING, kMenuShowAll, WF(S::kTrayShowAll).c_str());
  AppendMenuW(menu, MF_STRING, kMenuHideAll, WF(S::kTrayHideAll).c_str());
  AppendMenuW(menu, MF_STRING, kMenuFind, WF(S::kTrayFindOffscreen).c_str());
  AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(menu, MF_STRING, kMenuReload, WF(S::kTrayReload).c_str());
  AppendMenuW(menu, MF_STRING, kMenuReset, WF(S::kTrayResetPlugins).c_str());
  AppendMenuW(menu, MF_STRING, kMenuOpen, WF(S::kTrayOpenConfig).c_str());
  AppendMenuW(menu, MF_STRING, kMenuCopy, WF(S::kTrayCopyDiagnostics).c_str());
  AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(menu, MF_STRING, kMenuAbout, WF(S::kTrayAbout).c_str());
  AppendMenuW(menu, MF_STRING, kMenuExit, WF(S::kTrayExit).c_str());
  SetMenuDefaultItem(menu, kMenuManager, FALSE);
  SetForegroundWindow(hwnd_);
  const UINT command = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY,
                                      screen_point.x, screen_point.y, 0, hwnd_, nullptr);
  DestroyMenu(menu);
  PostMessageW(hwnd_, WM_NULL, 0, 0);
  if (!callback_) return;
  switch (command) {
    case kMenuManager: callback_(TrayCommand::kOpenManager); break;
    case kMenuEdit: callback_(TrayCommand::kToggleEditMode); break;
    case kMenuReload: callback_(TrayCommand::kReloadConfig); break;
    case kMenuReset: callback_(TrayCommand::kResetPlugins); break;
    case kMenuOpen: callback_(TrayCommand::kOpenConfig); break;
    case kMenuCopy: callback_(TrayCommand::kCopyDiagnostics); break;
    case kMenuShowAll: callback_(TrayCommand::kShowAll); break;
    case kMenuHideAll: callback_(TrayCommand::kHideAll); break;
    case kMenuFind: callback_(TrayCommand::kFindOffscreen); break;
    case kMenuAbout: callback_(TrayCommand::kAbout); break;
    case kMenuExit: callback_(TrayCommand::kExit); break;
    default: break;
  }
}

LRESULT CALLBACK TrayIcon::WindowProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
  if (message == WM_NCCREATE) {
    auto* create = reinterpret_cast<CREATESTRUCTW*>(lparam);
    auto* self = static_cast<TrayIcon*>(create->lpCreateParams);
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    if (self) self->hwnd_ = hwnd;
  }
  auto* self = reinterpret_cast<TrayIcon*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  if (self) return self->HandleMessage(message, wparam, lparam);
  return DefWindowProcW(hwnd, message, wparam, lparam);
}

LRESULT TrayIcon::HandleMessage(UINT message, WPARAM wparam, LPARAM lparam) {
  if (message == kTrayMessage) {
    const UINT event = LOWORD(lparam);
    if (event == WM_CONTEXTMENU || event == WM_RBUTTONUP) {
      POINT point{};
      GetCursorPos(&point);
      ShowMenu(point);
    } else if (event == WM_LBUTTONUP || event == NIN_SELECT || event == NIN_KEYSELECT) {
      if (callback_) callback_(TrayCommand::kOpenManager);
    }
    return 0;
  }
  if (message == WM_COMMAND) {
    (void)wparam;
    return 0;
  }
  return DefWindowProcW(hwnd_, message, wparam, lparam);
}

}  // namespace dw::app
