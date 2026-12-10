#pragma once

#include <windows.h>

#include <filesystem>
#include <string>
#include <vector>

namespace dw::ui {

// 功能：自绘弹出菜单的数据项。label/shortcut 由调用方本地化；command 0 表示
// 分隔之后的纯分组项不会触发命令；submenu 非空时点击或右方向键展开子菜单。
struct MenuItem {
  std::wstring label;
  std::wstring shortcut;
  int command = 0;
  bool disabled = false;
  bool checked = false;
  bool separator = false;
  std::vector<MenuItem> submenu;
};

// 功能：使用 Direct2D/DirectWrite 绘制圆角菜单，支持键盘、滚轮、子菜单和
// 显示器工作区定位。Show 在内部运行模态消息循环，返回选中的 command；取消
// 或点击外部返回 0。所有窗口在返回前销毁并释放鼠标捕获。
// 线程：只在创建调用方窗口的 UI 线程使用；不支持重入。
class PopupMenu {
 public:
  PopupMenu();
  ~PopupMenu();
  PopupMenu(const PopupMenu&) = delete;
  PopupMenu& operator=(const PopupMenu&) = delete;

  int Show(HWND owner, POINT screen_point, std::vector<MenuItem> items, bool dark,
           bool desktop_context = false);
  // 功能：用同一套绘制代码离屏生成示例菜单 PNG，用于透明边缘/DPI/长文字验收。
  bool CapturePreview(const std::filesystem::path& path, bool dark, std::string* error);

 private:
  struct Impl;
  Impl* impl_ = nullptr;
};

}  // namespace dw::ui
