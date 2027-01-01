#include "i18n/localization.h"
#include "ui/menu.h"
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
    Color fill = active || group_hover ? color : tokens.traffic.inactive;
    if (pressed) fill = PressedDot(fill);
    else if (active && hover) fill = Mix(fill, Color{1.0f, 1.0f, 1.0f, 1.0f}, 0.05f);
    const float radius = tokens.sizes.traffic_dot * 0.5f;
    const float center_x = (hit.left + hit.right) * 0.5f;
    const float center_y = (hit.top + hit.bottom) * 0.5f;
    canvas.FillCircle(center_x, center_y, radius, fill);
    if (group_hover) {
      const Color mark = SymbolColor(color);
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

bool MaximizeBounds(const MONITORINFO& monitor, MINMAXINFO* limits) {
  RECT work{};
  if (!limits || !IntersectRect(&work, &monitor.rcWork, &monitor.rcMonitor)) return false;
  limits->ptMaxPosition = {work.left - monitor.rcMonitor.left, work.top - monitor.rcMonitor.top};
  limits->ptMaxSize = {work.right - work.left, work.bottom - work.top};
  return true;
}

void QueryMaximizeBounds(HWND hwnd, MINMAXINFO* limits) {
  MONITORINFO monitor{};
  monitor.cbSize = sizeof(monitor);
  if (GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &monitor))
    MaximizeBounds(monitor, limits);
}

// 窗口进入最大化后再取一次工作区，兼容停靠栏在状态变化后更新预留边距。
void FitMaximizedWindow(HWND hwnd) {
  if (!IsZoomed(hwnd) || IsIconic(hwnd)) return;
  MONITORINFO monitor{};
  monitor.cbSize = sizeof(monitor);
  RECT current{};
  MINMAXINFO limits{};
  if (!GetWindowRect(hwnd, &current) ||
      !GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &monitor) ||
      !MaximizeBounds(monitor, &limits) || EqualRect(&current, &monitor.rcWork)) return;
  RECT client{};
  if (GetClientRect(hwnd, &client)) {
    MapWindowPoints(hwnd, nullptr, reinterpret_cast<POINT*>(&client), 2);
    if (EqualRect(&client, &monitor.rcWork)) return;
  }
  SetWindowPos(hwnd, nullptr, monitor.rcWork.left, monitor.rcWork.top,
               limits.ptMaxSize.x, limits.ptMaxSize.y,
               SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
}

LRESULT HandleNcCalcSize(HWND hwnd, WPARAM wparam, LPARAM lparam) {
  // 系统或停靠栏可能额外添加不可见的缩放边框，按目标矩形所在屏幕裁切客户区。
  if (!lparam || !IsZoomed(hwnd) || IsIconic(hwnd)) return 0;
  auto* client = wparam ? &reinterpret_cast<NCCALCSIZE_PARAMS*>(lparam)->rgrc[0]
                        : reinterpret_cast<RECT*>(lparam);
  MONITORINFO monitor{};
  monitor.cbSize = sizeof(monitor);
  RECT visible{};
  if (GetMonitorInfoW(MonitorFromRect(client, MONITOR_DEFAULTTONEAREST), &monitor) &&
      IntersectRect(&visible, client, &monitor.rcWork)) *client = visible;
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
  PopupMenu menu;
  const int command = menu.ShowContext(hwnd,{screen_x,screen_y},{
    {i18n::TW(i18n::S::kChromeRestore),L"",SC_RESTORE,!IsZoomed(hwnd)}, {i18n::TW(i18n::S::kTrafficMinimize),L"",SC_MINIMIZE},
    {i18n::TW(i18n::S::kChromeMaximize),L"",SC_MAXIMIZE,IsZoomed(hwnd)!=FALSE},
    {L"",L"",0,false,false,true},{i18n::TW(i18n::S::kAiThinkingOff),L"Alt+F4",SC_CLOSE}});
  if (command != 0) PostMessageW(hwnd, WM_SYSCOMMAND, command, 0);
}

}  // namespace dw::ui
