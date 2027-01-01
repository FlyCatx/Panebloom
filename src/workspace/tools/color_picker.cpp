// 颜色选取与预览。主要接口为 ColorPickerWindow::Show、ColorPickerWindow::Destroy、ColorPickerWindow::Pick。
#include "workspace/tools/color_picker.h"

namespace dw::app {
namespace {
constexpr wchar_t kPickerClass[] = L"DesktopWidget.ColorPicker";
}

ColorPickerWindow::~ColorPickerWindow() { Destroy(); }

bool ColorPickerWindow::Show(HINSTANCE instance, HWND owner,
                             std::function<void(uint32_t rgb)> on_pick) {
  if (valid()) return true;
  instance_ = instance;
  on_pick_ = std::move(on_pick);
  static bool registered = false;
  if (!registered) {
    WNDCLASSEXW window_class{};
    window_class.cbSize = sizeof(window_class);
    window_class.lpfnWndProc = WindowProc;
    window_class.hInstance = instance;
    window_class.hCursor = LoadCursorW(nullptr, IDC_CROSS);
    window_class.lpszClassName = kPickerClass;
    RegisterClassExW(&window_class);
    registered = true;
  }
  const int x = GetSystemMetrics(SM_XVIRTUALSCREEN);
  const int y = GetSystemMetrics(SM_YVIRTUALSCREEN);
  const int width = GetSystemMetrics(SM_CXVIRTUALSCREEN);
  const int height = GetSystemMetrics(SM_CYVIRTUALSCREEN);
  hwnd_ = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_LAYERED, kPickerClass,
                          L"", WS_POPUP, x, y, width, height, owner, nullptr, instance, this);
  if (!hwnd_) return false;
  SetLayeredWindowAttributes(hwnd_, 0, 1, LWA_ALPHA);
  ShowWindow(hwnd_, SW_SHOW);
  SetForegroundWindow(hwnd_);
  SetCapture(hwnd_);
  SetCursor(LoadCursorW(nullptr, IDC_CROSS));
  return true;
}

void ColorPickerWindow::Destroy() {
  if (hwnd_ && IsWindow(hwnd_)) {
    if (GetCapture() == hwnd_) ReleaseCapture();
    DestroyWindow(hwnd_);
  }
  hwnd_ = nullptr;
  on_pick_ = nullptr;
}

void ColorPickerWindow::Pick() {
  if (!hwnd_) return;
  POINT cursor{};
  GetCursorPos(&cursor);
  // 隐藏透明遮罩后再采样，避免读取遮罩自身。
  ShowWindow(hwnd_, SW_HIDE);
  HDC screen = GetDC(nullptr);
  uint32_t rgb = 0;
  if (screen) {
    const COLORREF color = GetPixel(screen, cursor.x, cursor.y);
    ReleaseDC(nullptr, screen);
    if (color != CLR_INVALID) {
      rgb = (static_cast<uint32_t>(GetRValue(color)) << 16) |
            (static_cast<uint32_t>(GetGValue(color)) << 8) |
            static_cast<uint32_t>(GetBValue(color));
    }
  }
  auto callback = std::move(on_pick_);
  Destroy();
  if (callback) callback(rgb);
}

LRESULT CALLBACK ColorPickerWindow::WindowProc(HWND hwnd, UINT message, WPARAM wparam,
                                               LPARAM lparam) {
  if (message == WM_NCCREATE) {
    auto* create = reinterpret_cast<CREATESTRUCTW*>(lparam);
    auto* self = static_cast<ColorPickerWindow*>(create->lpCreateParams);
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    if (self) self->hwnd_ = hwnd;
  }
  auto* self = reinterpret_cast<ColorPickerWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  if (self) return self->HandleMessage(hwnd, message, wparam, lparam);
  return DefWindowProcW(hwnd, message, wparam, lparam);
}

LRESULT ColorPickerWindow::HandleMessage(HWND hwnd, UINT message, WPARAM wparam,
                                         LPARAM lparam) {
  switch (message) {
    case WM_LBUTTONDOWN:
      Pick();
      return 0;
    case WM_KEYDOWN:
      if (wparam == VK_ESCAPE) {
        Destroy();
        return 0;
      }
      return 0;
    case WM_RBUTTONDOWN:
      Destroy();
      return 0;
    case WM_SETCURSOR:
      SetCursor(LoadCursorW(nullptr, IDC_CROSS));
      return TRUE;
    case WM_CLOSE:
      Destroy();
      return 0;
    case WM_DESTROY:
      hwnd_ = nullptr;
      return 0;
    default:
      return DefWindowProcW(hwnd, message, wparam, lparam);
  }
}

}  // namespace dw::app
