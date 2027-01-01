#pragma once

#include <windows.h>
#include <d2d1_1.h>
#include <wrl/client.h>

#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace dw::ui {

class Canvas;
struct RectF;
struct Color;
enum class MenuMaterial { Glass, Blur, Solid };
enum class MenuPresentation { Standard, Context };

// 功能：在 UI 线程沿弹出层的贝塞尔外形向内绘制一次边光。高对比度沿用系统描边。
void DrawPopupEdge(Canvas& canvas, const RectF& rect, float radius, const Color& fill,
                   bool high_contrast, const Color& border, bool color_picker = false);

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
  // 首行并列工具的数量，仅首项设置，默认逐行布局。
  int toolbar_count = 0;
  // 可选行列调节器。指针由同步 Show 调用者持有，确认前仅修改草稿。
  int* step_value = nullptr;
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

  // 功能：宿主启动时绑定当前应用主题，关闭前清空。仅在打开上下文菜单时求值。
  static void SetContextTheme(std::function<bool()> dark);
  // 根菜单打开时读取一次模式。每层按最终屏幕坐标准备独立底图，实色不请求位图。
  using GlassSource = std::function<Microsoft::WRL::ComPtr<ID2D1Bitmap1>(
      const RECT&, float, float, MenuMaterial, const Color&)>;
  static void SetContextGlass(GlassSource source, std::function<MenuMaterial()> material = {});
  // 宿主在 UI 线程收集可见菜单的采样区域，壁纸变化后按层合并刷新。
  static void AppendWallpaperAreas(std::vector<RECT>& areas);
  static void RequestWallpaperFrames();
  int ShowContext(HWND owner, POINT screen_point, std::vector<MenuItem> items,
                  bool desktop_context = false);
  int Show(HWND owner, POINT screen_point, std::vector<MenuItem> items, bool dark,
           bool desktop_context = false, int anchor_width_dip = 0,
           MenuPresentation presentation = MenuPresentation::Standard);
  // 功能：用同一套绘制代码离屏生成示例菜单 PNG，用于透明边缘/DPI/长文字验收。
  bool CapturePreview(const std::filesystem::path& path, bool dark, std::string* error,
                      std::vector<MenuItem> items = {}, UINT dpi = 0);

 private:
  struct Impl;
  Impl* impl_ = nullptr;
};

}  // namespace dw::ui
