#pragma once

#include <windows.h>

#include <set>
#include <string>

namespace dw::desktop {

// WorkerW is a compatibility backend, not a public Shell contract. This class
// probes it, binds children, detects Explorer restarts and falls back cleanly.
class DesktopLayer {
 public:
  bool Bind(HWND child);
  void Unbind(HWND child);
  void UnbindAll();
  bool EnsureBound();
  bool bound(HWND child) const { return children_.count(child) != 0; }
  HWND parent() const { return parent_; }
  const std::wstring& mode() const { return mode_; }
  const std::wstring& last_error() const { return last_error_; }

 private:
  static HWND FindWorkerW(std::wstring* error);
  bool AttachAll(HWND parent);

  HWND parent_ = nullptr;
  std::set<HWND> children_;
  std::wstring mode_ = L"overlay";
  std::wstring last_error_;
};

}  // namespace dw::desktop
