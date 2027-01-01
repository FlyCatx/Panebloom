/*
 * 功能：统一二级面板窗口外壳与内容回调。
 * 结构：内容绘制/命中由调用方提供；本类负责窗口外壳、关闭路径、失去激活、
 * Esc、工作区定位和焦点回归。
 * 生命周期：on_closed 只在第一次关闭时调用；窗口销毁后不再持有内容引用。
 * 线程：只在 UI 线程调用。
 */
#include "ui/secondary_panel_window.h"
#include "ui/ui_standard.h"

#include <algorithm>
#include <cmath>

#include "common/strings.h"
#include "ui/controls.h"

namespace dw::ui {
namespace {

constexpr wchar_t kPanelClass[] = L"DesktopWidget.SecondaryPanel";
constexpr UINT kCloseDelayMessage = WM_APP + 78;

}  // namespace

bool SecondaryPanelWindow::Show(HWND owner, const std::wstring& title,
                                const RECT& physical_rect, UINT dpi,
                                ThemePreference theme, const std::string& accent,
                                Content content, std::function<void()> on_closed,
                                std::string* error) {
  owner_ = owner;
  content_ = std::move(content);
  on_closed_ = std::move(on_closed);
  const UINT safe_dpi = std::max<UINT>(48, dpi);
  Window::Options options;
  options.class_name = kPanelClass;
  options.tiling = content_.full_bleed;
  options.inset_sidebar = content_.full_bleed;
  options.native_children = content_.full_bleed;
  options.title = title;
  options.width_dip = static_cast<int>(
      std::lround((physical_rect.right - physical_rect.left) * 96.0 / safe_dpi));
  options.height_dip = static_cast<int>(
      std::lround((physical_rect.bottom - physical_rect.top) * 96.0 / safe_dpi));
  options.min_width_dip = content_.full_bleed ? content_.minimum : 320;
  options.min_height_dip = content_.full_bleed ? 360 : 240;
  options.close_hides = false;
  options.render_device = nullptr;
  if (!Create(owner, options, error)) return false;
  SetTheme(theme, accent);
  SetWindowPos(hwnd(), nullptr, physical_rect.left, physical_rect.top,
               physical_rect.right - physical_rect.left,
               physical_rect.bottom - physical_rect.top,
               SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
  SetForegroundWindow(hwnd());
  SetFocus(hwnd());
  if (content_.tick) SetTimer(hwnd(), 915, 125, nullptr);
  armed_ = true;
  return true;
}

void SecondaryPanelWindow::Reposition(const RECT& physical_rect, UINT dpi) {
  if (!hwnd()) return;
  (void)dpi;
  SetWindowPos(hwnd(), nullptr, physical_rect.left, physical_rect.top,
               physical_rect.right - physical_rect.left,
               physical_rect.bottom - physical_rect.top,
               SWP_NOZORDER | SWP_NOACTIVATE);
}

void SecondaryPanelWindow::Refresh() {
  if (hwnd()) Invalidate();
}

void SecondaryPanelWindow::ClosePanel() { RequestClose(); }

void SecondaryPanelWindow::OnPaint(Canvas& canvas) {
  const RectF body = body_rect();
  if (content_.full_bleed) {
    if (content_.paint) content_.paint(canvas, body);
    return;
  }
  const Palette& palette = theme().palette;
  const RectF panel = body.Inset(12.0f);
  DrawCard(canvas, palette, panel, tokens().radii.card, false);
  const RectF content_rect{panel.left + 16.0f, panel.top + 16.0f, panel.right - 16.0f,
                           panel.bottom - 16.0f};
  if (content_.paint) content_.paint(canvas, content_rect);
}

bool SecondaryPanelWindow::OnMouseDown(float x, float y, int button) {
  if (button != 0) return false;
  return content_.click ? content_.click(x, y) : false;
}

bool SecondaryPanelWindow::OnKeyDown(UINT virtual_key, UINT repeat_count, UINT flags) {
  (void)repeat_count;
  (void)flags;
  if (content_.key && content_.key(virtual_key)) return true;
  if (virtual_key == VK_ESCAPE) {
    RequestClose();
    return true;
  }
  return false;
}

LRESULT SecondaryPanelWindow::OnMessage(UINT message, WPARAM wparam, LPARAM lparam) {
  if(message==WM_RBUTTONUP && content_.context_menu){
    content_.context_menu(static_cast<short>(LOWORD(lparam))*96.f/dpi(),static_cast<short>(HIWORD(lparam))*96.f/dpi());
    return 0;
  }
  if (message==WM_CTLCOLOREDIT && content_.full_bleed) {
    auto dc=reinterpret_cast<HDC>(wparam);
    SetTextColor(dc,RGB(245,249,255));
    SetBkColor(dc,RGB(22,36,45));
    SetDCBrushColor(dc,RGB(22,36,45));
    return reinterpret_cast<LRESULT>(GetStockObject(DC_BRUSH));
  }
  if (message==WM_MOUSEHWHEEL && content_.wheel) {
    POINT pt{static_cast<short>(LOWORD(lparam)),static_cast<short>(HIWORD(lparam))};
    ScreenToClient(hwnd(),&pt);
    content_.wheel(pt.x*96.f/dpi(),pt.y*96.f/dpi(),GET_WHEEL_DELTA_WPARAM(wparam),true);
    return 1;
  }
  if (message==WM_TIMER && wparam==ui_standard::SidebarMotion::timer && content_.animate) {
    content_.animate();
    return 1;
  }
  if (message == WM_TIMER && wparam == 915 && content_.tick && !IsIconic(hwnd())) {
    content_.tick();
    return 1;
  }
  if (message == WM_ACTIVATE && armed_ && auto_close_ &&
      LOWORD(wparam) == WA_INACTIVE) {
    // 不吞掉点击目标应用的事件；只在本窗口已失去激活后异步关闭。
    PostMessageW(hwnd(), kCloseDelayMessage, 0, 0);
    return 0;
  }
  if (message == kCloseDelayMessage) {
    RequestClose();
    return 1;
  }
  (void)lparam;
  return 0;
}

bool SecondaryPanelWindow::OnClose() {
  RequestClose();
  return true;
}

void SecondaryPanelWindow::OnDestroyed() {
  armed_ = false;
  content_ = Content{};
  if (owner_ && IsWindow(owner_)) SetForegroundWindow(owner_);
  owner_ = nullptr;
}

void SecondaryPanelWindow::RequestClose() {
  if (closing_) return;
  closing_ = true;
  std::function<void()> callback = std::move(on_closed_);
  on_closed_ = nullptr;
  if (callback) callback();
  Destroy();
}

}  // namespace dw::ui
