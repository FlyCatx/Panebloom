#include "desktop/desktop_layer.h"

#include <vector>

#include "common/log.h"
#include "common/strings.h"

namespace dw::desktop {
namespace {

constexpr UINT kSpawnWorkerMessage = 0x052C;

struct FindState {
  HWND worker = nullptr;
};

BOOL CALLBACK EnumWorkerWindows(HWND hwnd, LPARAM lparam) {
  auto* state = reinterpret_cast<FindState*>(lparam);
  HWND def_view = FindWindowExW(hwnd, nullptr, L"SHELLDLL_DefView", nullptr);
  if (def_view) {
    HWND worker = FindWindowExW(nullptr, hwnd, L"WorkerW", nullptr);
    if (worker) {
      state->worker = worker;
      return FALSE;
    }
  }
  return TRUE;
}

}  // namespace

HWND DesktopLayer::FindWorkerW(std::wstring* error) {
  HWND progman = FindWindowW(L"Progman", nullptr);
  if (!progman) {
    if (error) *error = L"Progman window not found";
    return nullptr;
  }
  // Ask Explorer to create the WorkerW used for wallpaper-level content. Both
  // the 0xD and 0 variants have shipped in different builds; neither is a
  // documented contract.
  DWORD_PTR result = 0;
  SendMessageTimeoutW(progman, kSpawnWorkerMessage, 0xD, 0, SMTO_NORMAL, 1000, &result);
  SendMessageTimeoutW(progman, kSpawnWorkerMessage, 0, 0, SMTO_NORMAL, 1000, &result);

  FindState state;
  EnumWindows(EnumWorkerWindows, reinterpret_cast<LPARAM>(&state));
  if (state.worker && IsWindow(state.worker)) return state.worker;
  HWND fallback = FindWindowExW(nullptr, progman, L"WorkerW", nullptr);
  if (fallback && IsWindow(fallback)) return fallback;
  if (error) *error = L"WorkerW not found after probing Progman";
  return nullptr;
}

bool DesktopLayer::AttachAll(HWND parent) {
  bool all = true;
  for (HWND child : children_) {
    if (!IsWindow(child)) continue;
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
    // 跨进程父窗口只做必要的坐标更新，避免 SWP_FRAMECHANGED 触发额外的
    // Explorer/DWM 同步等待。
    SetWindowPos(child, nullptr, top_left.x, top_left.y, width, height,
                 SWP_NOZORDER | SWP_NOACTIVATE);
    ShowWindow(child, SW_SHOWNOACTIVATE);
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
  if (!parent_ || !IsWindow(parent_)) {
    std::wstring error;
    parent_ = FindWorkerW(&error);
    if (!parent_) {
      last_error_ = error;
      mode_ = L"overlay";
      LogWarn("desktop.workerw.unavailable", {{"error", Utf16ToUtf8(error)}});
      return false;
    }
  }
  children_.insert(child);
  if (!AttachAll(parent_)) {
    last_error_ = L"SetParent failed for one or more widgets";
    return false;
  }
  mode_ = L"desktop";
  last_error_.clear();
  LogInfo("desktop.workerw.bound",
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
  mode_ = L"overlay";
}

bool DesktopLayer::EnsureBound() {
  if (children_.empty()) return true;
  if (parent_ && IsWindow(parent_)) {
    bool ok = true;
    for (HWND child : children_) {
      if (IsWindow(child) && GetAncestor(child, GA_PARENT) != parent_) {
        if (!SetParent(child, parent_)) ok = false;
      }
    }
    return ok;
  }
  // Explorer restarted or the desktop window was recreated.
  LogWarn("desktop.workerw.lost", {{"children", std::to_string(children_.size())}});
  std::wstring error;
  HWND new_parent = FindWorkerW(&error);
  if (!new_parent) {
    // 保留 children 注册和窗口模型，后续定时器可以继续重试；清空注册表会
    // 让 Explorer 恢复后无法重建。
    last_error_ = error;
    mode_ = L"overlay";
    return false;
  }
  parent_ = new_parent;
  if (!AttachAll(parent_)) {
    last_error_ = L"SetParent failed after rebind";
    return false;
  }
  mode_ = L"desktop";
  LogInfo("desktop.workerw.rebound", {{"parent", Format("%p", parent_)}});
  return true;
}

}  // namespace dw::desktop
