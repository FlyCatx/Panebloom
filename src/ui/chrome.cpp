/*
 * 功能：标题栏布局、红黄绿按钮和边框命中。
 * 主要函数：LayoutChrome、HitTestChrome、DrawChrome、HandleNcCalcSize。
 * 生命周期：只操作调用方 HWND 和 token；不拥有窗口。
 */
#include "ui/chrome.h"

#include <windowsx.h>
#include <winternl.h>

#include <algorithm>

namespace dw::ui {
namespace {

Color PressedDot(const Color& color) {
  return Mix(color, Color{0.0f, 0.0f, 0.0f, 1.0f}, 0.18f);
}

Color SymbolColor(const Color& dot) {
  return Mix(dot, Color{0.0f, 0.0f, 0.0f, 1.0f}, 0.72f);
}

}  // namespace

bool TileBounds(RECT work,int slot,int min_w,int min_h,RECT* result) {
  if (!result || slot<0 || slot>8) return false;
  const LONG x=work.left+(work.right-work.left)/2;
  const LONG y=work.top+(work.bottom-work.top)/2;
  if (slot==0 || slot==4 || slot==6) work.right=x;
  if (slot==1 || slot==5 || slot==7) work.left=x;
  if (slot==2 || slot==4 || slot==5) work.bottom=y;
  if (slot==3 || slot==6 || slot==7) work.top=y;
  if (work.right-work.left<min_w || work.bottom-work.top<min_h) return false;
  *result=work;
  return true;
}

ChromeLayout LayoutChrome(float width, const Tokens& tokens, bool inset) {
  ChromeLayout layout;
  const float dot = tokens.sizes.traffic_dot;
  const float step = tokens.sizes.traffic_step;
  const float hit_width = tokens.sizes.traffic_hit_width;
  const float hit_height = tokens.sizes.traffic_hit_height;
  const float center_y = inset ? 26.f : tokens.sizes.titlebar * 0.5f;
  const float first_center = (inset ? 20.f : 16.f) + dot * 0.5f;
  const float centers[3] = {first_center, first_center + step, first_center + step * 2.0f};
  layout.close = RectF{centers[0] - hit_width * 0.5f, center_y - hit_height * 0.5f,
                       centers[0] + hit_width * 0.5f, center_y + hit_height * 0.5f};
  layout.minimize = RectF{centers[1] - hit_width * 0.5f, center_y - hit_height * 0.5f,
                          centers[1] + hit_width * 0.5f, center_y + hit_height * 0.5f};
  layout.maximize = RectF{centers[2] - hit_width * 0.5f, center_y - hit_height * 0.5f,
                          centers[2] + hit_width * 0.5f, center_y + hit_height * 0.5f};
  layout.group = RectF{layout.close.left, layout.close.top, layout.maximize.right,
                       layout.maximize.bottom};
  layout.titlebar = RectF{0.0f, 0.0f, width, inset ? 52.f : tokens.sizes.titlebar};
  // 标题在整个窗口水平居中，同时与左侧按钮组保持避让。
  layout.title = RectF{layout.group.right + 16.0f, center_y - 12.0f,
                       width - layout.group.right - 16.0f, center_y + 12.0f};
  return layout;
}

ChromeAction HitTestChrome(const ChromeLayout& layout, float x, float y) {
  if (layout.close.Contains(x, y)) return ChromeAction::kClose;
  if (layout.minimize.Contains(x, y)) return ChromeAction::kMinimize;
  if (layout.maximize.Contains(x, y)) return ChromeAction::kMaximize;
  return ChromeAction::kNone;
}

void DrawChrome(Canvas& canvas, const Palette& palette, const Tokens& tokens,
                const ChromeLayout& layout, const std::wstring& title, bool active,
                bool maximized, bool group_hover, ChromeAction hot_action,
                ChromeAction pressed_action) {
  const auto draw_dot = [&](ChromeAction action, const RectF& hit, const Color& color,
                            const RectF& dot_rect) {
    const bool hover = group_hover && hot_action == action;
    const bool pressed = hover && pressed_action == action;
    Color fill = active ? color : tokens.traffic.inactive;
    if (pressed) fill = PressedDot(fill);
    else if (active && hover) fill = Mix(fill, Color{1.0f, 1.0f, 1.0f, 1.0f}, 0.05f);
    const float radius = tokens.sizes.traffic_dot * 0.5f;
    const float center_x = (hit.left + hit.right) * 0.5f;
    const float center_y = (hit.top + hit.bottom) * 0.5f;
    canvas.FillCircle(center_x, center_y, radius, fill);
    if (group_hover) {
      const Color mark = active ? SymbolColor(color) : Color{0.25f, 0.25f, 0.25f, 0.9f};
      if (action == ChromeAction::kClose) {
        canvas.DrawCloseMark(dot_rect, mark, 1.4f);
      } else if (action == ChromeAction::kMinimize) {
        canvas.DrawMinusMark(dot_rect, mark, 1.4f);
      } else {
        canvas.DrawMaximizeMark(dot_rect, mark, 1.2f, maximized);
      }
    }
  };

  const RectF close_dot{layout.close.left + 4.0f, layout.close.top + 6.0f,
                        layout.close.right - 4.0f, layout.close.bottom - 6.0f};
  const RectF min_dot{layout.minimize.left + 4.0f, layout.minimize.top + 6.0f,
                      layout.minimize.right - 4.0f, layout.minimize.bottom - 6.0f};
  const RectF max_dot{layout.maximize.left + 4.0f, layout.maximize.top + 6.0f,
                      layout.maximize.right - 4.0f, layout.maximize.bottom - 6.0f};
  draw_dot(ChromeAction::kClose, layout.close, tokens.traffic.close, close_dot);
  draw_dot(ChromeAction::kMinimize, layout.minimize, tokens.traffic.minimize, min_dot);
  draw_dot(ChromeAction::kMaximize, layout.maximize, tokens.traffic.maximize, max_dot);

  if (title.empty()) return;
  TextStyle title_style = SectionStyle(canvas.tokens());
  title_style.weight = 600;
  title_style.align = TextAlign::kCenter;
  title_style.ellipsis = true;
  canvas.DrawText(title, layout.title, title_style,
                  active ? palette.text : palette.secondary);
}

LRESULT HitTestFrame(HWND hwnd, const ChromeLayout& layout, float x, float y,
                     float height_dip) {
  if (!IsZoomed(hwnd)) {
    const float border = 6.0f;
    const float width = layout.titlebar.right;
    const float height = height_dip;
    const bool left = x < border;
    const bool right = x >= width - border;
    const bool top = y < border;
    const bool bottom = y >= height - border;
    if (top && left) return HTTOPLEFT;
    if (top && right) return HTTOPRIGHT;
    if (bottom && left) return HTBOTTOMLEFT;
    if (bottom && right) return HTBOTTOMRIGHT;
    if (left) return HTLEFT;
    if (right) return HTRIGHT;
    if (top) return HTTOP;
    if (bottom) return HTBOTTOM;
  }
  if (HitTestChrome(layout, x, y) != ChromeAction::kNone) return HTCLIENT;
  if (layout.titlebar.Contains(x, y)) return HTCAPTION;
  return HTCLIENT;
}

LRESULT HandleNcCalcSize(HWND hwnd, WPARAM wparam, LPARAM lparam) {
  if (!wparam) return 0;
  auto* params = reinterpret_cast<NCCALCSIZE_PARAMS*>(lparam);
  if (!params) return 0;
  // 最大化时 Windows 会向窗口矩形外扩一圈边框；贴合工作区避免内容被裁。
  if (IsZoomed(hwnd)) {
    MONITORINFO monitor{};
    monitor.cbSize = sizeof(monitor);
    if (GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &monitor)) {
      params->rgrc[0] = monitor.rcWork;
    }
  }
  return 0;
}

bool IsWindows11OrGreater() {
  using RtlGetVersionFn = LONG(WINAPI*)(OSVERSIONINFOW*);
  HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
  if (!ntdll) return false;
  const auto rtl_get_version =
      reinterpret_cast<RtlGetVersionFn>(GetProcAddress(ntdll, "RtlGetVersion"));
  if (!rtl_get_version) return false;
  OSVERSIONINFOW info{};
  info.dwOSVersionInfoSize = sizeof(info);
  if (rtl_get_version(&info) != 0) return false;
  return info.dwMajorVersion > 10 ||
         (info.dwMajorVersion == 10 && info.dwBuildNumber >= 22000);
}

void ShowSystemMenu(HWND hwnd, int screen_x, int screen_y) {
  if (!hwnd) return;
  HMENU menu = GetSystemMenu(hwnd, FALSE);
  if (!menu) return;
  const UINT command = TrackPopupMenu(
      menu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN | TPM_RIGHTBUTTON, screen_x, screen_y,
      0, hwnd, nullptr);
  if (command != 0) PostMessageW(hwnd, WM_SYSCOMMAND, command, 0);
}

}  // namespace dw::ui
