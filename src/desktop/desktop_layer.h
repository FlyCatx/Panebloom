#pragma once

#include <windows.h>

#include <optional>
#include <set>
#include <string>

namespace dw::desktop {

// Explorer desktop host is a compatibility backend, not a public Shell contract.
// Bind above the icon ListView so desktop widgets receive pointer input while
// remaining below ordinary top-level application windows.
class DesktopLayer {
 public:
  bool Bind(HWND child);
  void Unbind(HWND child);
  void UnbindAll();
  bool EnsureBound();
  // 功能：读取 Explorer 图标视图的可见状态；宿主不可用时返回空值。
  std::optional<bool> IconsVisible() const;
  // 功能：只切换桌面文件夹视图的图标标志，由控制中心点击触发。
  bool ToggleIcons();
  bool bound(HWND child) const { return children_.count(child) != 0; }
  HWND parent() const { return parent_; }
  const std::wstring& mode() const { return mode_; }
  const std::wstring& last_error() const { return last_error_; }

 private:
  static HWND FindDesktopHost(std::wstring* error);
  bool AttachAll(HWND parent);

  HWND parent_ = nullptr;
  std::set<HWND> children_;
  std::wstring mode_ = L"overlay";
  std::wstring last_error_;
};

}  // namespace dw::desktop
