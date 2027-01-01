// 桌面宿主查找与组件挂接。主要接口为 EnumDesktopWindows、DesktopLayer::FindDesktopHost、DesktopLayer::IconsVisible。
#include "desktop/desktop_layer.h"

#include <ole2.h>
#include <exdisp.h>
#include <servprov.h>
#include <shlguid.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include <vector>

#include "common/log.h"
#include "common/strings.h"

namespace dw::desktop {
namespace {

constexpr UINT kSpawnWorkerMessage = 0x052C;

struct FindState {
  HWND def_view = nullptr;
};

BOOL CALLBACK EnumDesktopWindows(HWND hwnd, LPARAM lparam) {
  auto* state = reinterpret_cast<FindState*>(lparam);
  HWND def_view = FindWindowExW(hwnd, nullptr, L"SHELLDLL_DefView", nullptr);
  if (def_view && IsWindow(def_view)) {
    state->def_view = def_view;
    return FALSE;
  }
  return TRUE;
}

}  // namespace

HWND DesktopLayer::FindDesktopHost(std::wstring* error) {
  HWND progman = FindWindowW(L"Progman", nullptr);
  if (!progman) {
    if (error) *error = L"Progman window not found";
    return nullptr;
  }
  FindState state;
  EnumWindows(EnumDesktopWindows, reinterpret_cast<LPARAM>(&state));
  if (state.def_view) return state.def_view;

  // Ask Explorer to create the WorkerW used for wallpaper-level content. Both
  // the 0xD and 0 variants have shipped in different builds; neither is a
  // documented contract.
  DWORD_PTR result = 0;
  SendMessageTimeoutW(progman, kSpawnWorkerMessage, 0xD, 0, SMTO_NORMAL, 1000, &result);
  SendMessageTimeoutW(progman, kSpawnWorkerMessage, 0, 0, SMTO_NORMAL, 1000, &result);

  EnumWindows(EnumDesktopWindows, reinterpret_cast<LPARAM>(&state));
  if (state.def_view) return state.def_view;
  if (error) *error = L"SHELLDLL_DefView not found after probing Progman";
  return nullptr;
}

std::optional<bool> DesktopLayer::IconsVisible() const {
  if (!IsWindow(parent_)) return std::nullopt;
  const HWND icons = FindWindowExW(parent_, nullptr, L"SysListView32", nullptr);
  if (!IsWindow(icons)) return std::nullopt;
  return (GetWindowLongPtrW(icons, GWL_STYLE) & WS_VISIBLE) != 0;
}

bool DesktopLayer::ToggleIcons() {
  const auto visible = IconsVisible();
  if (!visible) return false;

  using Microsoft::WRL::ComPtr;
  ComPtr<IShellWindows> shells;
  if (FAILED(CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_LOCAL_SERVER,
                              IID_PPV_ARGS(shells.GetAddressOf())))) return false;
  VARIANT desktop{};
  desktop.vt = VT_I4;
  desktop.lVal = CSIDL_DESKTOP;
  VARIANT root{};
  long hwnd = 0;
  ComPtr<IDispatch> dispatch;
  if (FAILED(shells->FindWindowSW(&desktop, &root, SWC_DESKTOP, &hwnd,
                                 SWFO_NEEDDISPATCH, dispatch.GetAddressOf())) || !dispatch) {
    return false;
  }

  ComPtr<IServiceProvider> services;
  ComPtr<IShellBrowser> browser;
  ComPtr<IShellView> view;
  ComPtr<IFolderView2> folder;
  if (FAILED(dispatch.As(&services)) ||
      FAILED(services->QueryService(SID_STopLevelBrowser, IID_PPV_ARGS(browser.GetAddressOf()))) ||
      FAILED(browser->QueryActiveShellView(view.GetAddressOf())) || !view ||
      FAILED(view.As(&folder))) return false;
  return SUCCEEDED(folder->SetCurrentFolderFlags(FWF_NOICONS, *visible ? FWF_NOICONS : 0));
}

bool DesktopLayer::AttachAll(HWND parent) {
  bool all = true;
  const HWND icons = FindWindowExW(parent, nullptr, L"SysListView32", nullptr);
  for (HWND child : children_) {
    if (!IsWindow(child)) continue;
    if (GetAncestor(child, GA_PARENT) == parent) {
      // Explorer 有时会在显示桌面或刷新图标时重排子窗口。
      for (HWND above = GetWindow(child, GW_HWNDPREV); above;
           above = GetWindow(above, GW_HWNDPREV)) {
        if (above != icons) continue;
        all = (SetWindowPos(child, HWND_TOP, 0, 0, 0, 0,
                            SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE) != FALSE) && all;
        break;
      }
      continue;
    }
    RECT rect{};
    GetWindowRect(child, &rect);
    const int width = rect.right - rect.left;
    const int height = rect.bottom - rect.top;
    // SetParent 返回原父窗口；原父为空时返回 NULL 仍可能是成功，因此必须在
    // 调用前清 last error，并同时检查返回值和 GetLastError。
    SetLastError(ERROR_SUCCESS);
    HWND previous = SetParent(child, parent);
    const DWORD set_parent_error = GetLastError();
    if (!previous && set_parent_error != ERROR_SUCCESS) {
      all = false;
      LogWarn("desktop.attach_failed",
              {{"child", Format("%p", child)},
               {"hresult", std::to_string(set_parent_error)},
               {"error", Win32ErrorText(set_parent_error)}});
      continue;
    }
    // SetParent 不修改 style；桌面组件必须是 WS_CHILD，且不能保留 WS_POPUP。
    LONG_PTR style = GetWindowLongPtrW(child, GWL_STYLE);
    style = (style & ~static_cast<LONG_PTR>(WS_POPUP)) | WS_CHILD;
    SetWindowLongPtrW(child, GWL_STYLE, style);
    LONG_PTR ex_style = GetWindowLongPtrW(child, GWL_EXSTYLE);
    ex_style &= ~static_cast<LONG_PTR>(WS_EX_TOPMOST);
    SetWindowLongPtrW(child, GWL_EXSTYLE, ex_style);
    POINT top_left{rect.left, rect.top};
    MapWindowPoints(HWND_DESKTOP, parent, &top_left, 1);
    // DefView 内的 ListView 覆盖整个桌面；子窗口必须排在它上面才能接收输入。
    // 这仍是 Explorer 顶层窗口的子窗口，不会遮挡普通应用窗口。
    SetWindowPos(child, HWND_TOP, top_left.x, top_left.y, width, height,
                 SWP_NOACTIVATE);
    LogInfo("desktop.child.bound",
            {{"child", Format("%p", child)},
             {"parent", Format("%p", parent)},
             {"x", std::to_string(top_left.x)},
             {"y", std::to_string(top_left.y)}});
  }
  return all;
}

bool DesktopLayer::Bind(HWND child) {
  if (!child) return false;
  children_.insert(child);
  if (!parent_ || !IsWindow(parent_)) {
    std::wstring error;
    parent_ = FindDesktopHost(&error);
    if (!parent_) {
      last_error_ = error;
      mode_ = L"unavailable";
      LogWarn("desktop.host.unavailable", {{"error", Utf16ToUtf8(error)}});
      return false;
    }
  }
  if (!AttachAll(parent_)) {
    last_error_ = L"SetParent failed for one or more widgets";
    return false;
  }
  mode_ = L"desktop";
  last_error_.clear();
  LogInfo("desktop.host.bound",
          {{"parent", Format("%p", parent_)}, {"children", std::to_string(children_.size())}});
  return true;
}

void DesktopLayer::Unbind(HWND child) {
  if (!child) return;
  children_.erase(child);
  if (!IsWindow(child)) return;
  RECT rect{};
  GetWindowRect(child, &rect);
  const int width = rect.right - rect.left;
  const int height = rect.bottom - rect.top;
  LONG_PTR style = GetWindowLongPtrW(child, GWL_STYLE);
  style = (style & ~static_cast<LONG_PTR>(WS_CHILD)) | WS_POPUP;
  SetWindowLongPtrW(child, GWL_STYLE, style);
  SetLastError(ERROR_SUCCESS);
  HWND previous = SetParent(child, nullptr);
  const DWORD error = GetLastError();
  if (!previous && error != ERROR_SUCCESS) {
    LogWarn("desktop.detach_failed", {{"error", Win32ErrorText(error)}});
    return;
  }
  SetWindowPos(child, nullptr, rect.left, rect.top, width, height,
               SWP_NOZORDER | SWP_NOACTIVATE);
}

void DesktopLayer::UnbindAll() {
  for (HWND child : children_) {
    if (IsWindow(child)) SetParent(child, nullptr);
  }
  children_.clear();
  parent_ = nullptr;
  mode_ = L"unavailable";
}

bool DesktopLayer::EnsureBound() {
  std::erase_if(children_, [](HWND child) { return !IsWindow(child); });
  if (children_.empty()) return true;
  if (parent_ && IsWindow(parent_)) {
    return AttachAll(parent_);
  }
  // Explorer restarted or the desktop window was recreated.
  LogWarn("desktop.host.lost", {{"children", std::to_string(children_.size())}});
  std::wstring error;
  HWND new_parent = FindDesktopHost(&error);
  if (!new_parent) {
    // 保留 children 注册和窗口模型，后续定时器可以继续重试；清空注册表会
    // 让 Explorer 恢复后无法重建。
    last_error_ = error;
    mode_ = L"unavailable";
    return false;
  }
  parent_ = new_parent;
  if (!AttachAll(parent_)) {
    last_error_ = L"SetParent failed after rebind";
    return false;
  }
  mode_ = L"desktop";
  LogInfo("desktop.host.rebound", {{"parent", Format("%p", parent_)}});
  return true;
}

}  // namespace dw::desktop
