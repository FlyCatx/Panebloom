#pragma once

// 功能：用户主动触发的全屏取色。窗口本身几乎完全透明，不采集桌面为组件素材，
// 只在用户点击时读取一次屏幕像素；Esc 取消，不写入任何文件。
// 线程：只在 UI 线程创建/销毁；回调在点击后同步执行。

#include <windows.h>

#include <cstdint>
#include <functional>

namespace dw::app {

class ColorPickerWindow {
 public:
  ColorPickerWindow() = default;
  ~ColorPickerWindow();
  ColorPickerWindow(const ColorPickerWindow&) = delete;
  ColorPickerWindow& operator=(const ColorPickerWindow&) = delete;

  bool Show(HINSTANCE instance, HWND owner, std::function<void(uint32_t rgb)> on_pick);
  void Destroy();
  bool valid() const { return hwnd_ && IsWindow(hwnd_); }

 private:
  static LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam);
  LRESULT HandleMessage(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam);
  void Pick();

  HWND hwnd_ = nullptr;
  HINSTANCE instance_ = nullptr;
  std::function<void(uint32_t rgb)> on_pick_;
};

}  // namespace dw::app
