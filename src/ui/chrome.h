// 标题栏布局、命中测试与系统命令。主要接口为 LayoutChrome、TileBounds、HitTestChrome。
#pragma once

#include <windows.h>

#include <string>

#include "ui/canvas.h"
#include "ui/theme.h"
#include "ui/tokens.h"

namespace dw::ui {

enum class ChromeAction {
  kNone = 0,
  kClose = 1,
  kMinimize = 2,
  kMaximize = 3,
  kMenu = 4,
};

// 功能：以 DIP 表示的红黄绿命中区与标题区。
struct ChromeLayout {
  RectF close;
  RectF minimize;
  RectF maximize;
  RectF group;
  RectF titlebar;
  RectF title;
};

// 功能：按 44 DIP 标题栏、20×24 命中区和 23 DIP 中心距计算布局。
ChromeLayout LayoutChrome(float width, const Tokens& tokens, bool inset = false);
// 按目标显示器工作区计算分屏矩形，拒绝无法容纳最小尺寸的槽位。
bool TileBounds(RECT work,int slot,int min_w,int min_h,RECT* result);

// 功能：返回鼠标位置对应的窗口按钮；标题栏空白返回 kNone。
ChromeAction HitTestChrome(const ChromeLayout& layout, float x, float y);

// 功能：绘制红黄绿按钮、标题和失焦弱化；group_hover 时才显示动作符号。
void DrawChrome(Canvas& canvas, const Palette& palette, const Tokens& tokens,
                const ChromeLayout& layout, const std::wstring& title, bool active,
                bool maximized, bool group_hover, ChromeAction hot_action,
                ChromeAction pressed_action);

// 功能：将系统窗口消息映射为窗口动作之外的命中值。
// 参数：x/y 为 DIP 客户区坐标；height_dip 用于边缘命中。
// 返回：HTCLIENT（按钮）、HTCAPTION、边框命中值，供 WM_NCHITTEST 直接返回。
LRESULT HitTestFrame(HWND hwnd, const ChromeLayout& layout, float x, float y,
                     float height_dip);

// 按目标显示器的实时工作区设置最大化外框，最大位置相对显示器原点。
inline constexpr UINT_PTR kWorkAreaTimer = 0xD709;
bool MaximizeBounds(const MONITORINFO& monitor, MINMAXINFO* limits);
void QueryMaximizeBounds(HWND hwnd, MINMAXINFO* limits);
void FitMaximizedWindow(HWND hwnd);

// 功能：处理 WM_NCCALCSIZE，把客户区扩展到整个窗口；最大化时贴合工作区。
LRESULT HandleNcCalcSize(HWND hwnd, WPARAM wparam, LPARAM lparam);

// 功能：判断当前系统是否 Windows 11 或更高版本。
bool IsWindows11OrGreater();

// 功能：显示系统菜单，保留 Alt+Space 与右键标题栏的窗口操作。
void ShowSystemMenu(HWND hwnd, int screen_x, int screen_y);

}  // namespace dw::ui
