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
    if (!SetParent(child, parent)) {
      all = false;
      LogWarn("desktop.attach_failed",
              {{"child", Format("%p", child)}, {"error", Win32ErrorText(GetLastError())}});
    } else {
      ShowWindow(child, SW_SHOWNOACTIVATE);
    }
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
  if (IsWindow(child)) SetParent(child, nullptr);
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
    last_error_ = error;
    mode_ = L"overlay";
    UnbindAll();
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
