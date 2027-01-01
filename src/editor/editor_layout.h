#pragma once

#include <vector>

#include "ui/types.h"

namespace dw::app::editor {

// 编辑器命令 ID。绘制、命中、键盘和溢出菜单共用同一组稳定编号。
constexpr int kCommandNew = 1;
constexpr int kCommandOpen = 2;
constexpr int kCommandSave = 3;
constexpr int kCommandUndo = 4;
constexpr int kCommandRedo = 5;
constexpr int kCommandPreview = 6;
constexpr int kCommandDeploy = 7;
constexpr int kCommandZoomOut = 8;
constexpr int kCommandZoomIn = 9;
constexpr int kCommandOverflow = 20;
constexpr int kCommandAddText = 30;
constexpr int kCommandAddRect = 31;
constexpr int kCommandAddImage = 32;
constexpr int kCommandAddData = 33;

// 属性面板行 ID。
constexpr int kInspectorX = 0;
constexpr int kInspectorY = 1;
constexpr int kInspectorWidth = 2;
constexpr int kInspectorHeight = 3;
constexpr int kInspectorText = 4;
constexpr int kInspectorFontSize = 5;
constexpr int kInspectorColor = 6;
constexpr int kInspectorFill = 7;
constexpr int kInspectorBinding = 8;
constexpr int kInspectorImage = 9;

// 功能：工具条按钮与其命中矩形。in_overflow 为 true 的按钮不直接绘制，
// 只出现在“更多”菜单里。
struct ToolbarButton {
  int id = 0;
  ui::RectF rect;
  bool in_overflow = false;
};

// 功能：窄窗口下的工具条几何。按钮按优先级放置，放不下的命令进入溢出菜单；
// 状态文字只在剩余空间足够时显示，绝不与按钮或缩放控件重叠。
struct ToolbarLayout {
  std::vector<ToolbarButton> buttons;
  std::vector<int> overflow;
  ui::RectF overflow_button;
  bool has_overflow = false;
  ui::RectF zoom_out;
  ui::RectF zoom_in;
  ui::RectF zoom_text;
  ui::RectF status;
  bool status_visible = false;
};

struct ToolbarState {
  bool can_undo = false;
  bool can_redo = false;
  bool previewing = false;
};

// 功能：计算工具条布局。body 是标题栏以下的内容区（DIP）。
// 返回：按钮矩形均位于 body 内且互不重叠；所有命令要么可见要么在 overflow 中。
ToolbarLayout ComputeToolbarLayout(const ui::RectF& body, const ToolbarState& state);

// 功能：命中最上层工具条按钮；返回命令 ID，未命中返回 0。
int HitTestToolbar(const ToolbarLayout& layout, float x, float y);

struct EditorLayout {
  ui::RectF tree;
  ui::RectF center;
  ui::RectF inspector;
  bool inspector_visible = false;
};

// 功能：计算图层树、画布与属性面板区域。窄窗口隐藏属性面板，画布占满剩余宽度。
EditorLayout ComputeEditorLayout(const ui::RectF& body);

// 属性面板命中行。visible 为 false 时不产生任何命中，避免隐藏后旧区域残留。
struct InspectorHit {
  int id = 0;
  ui::RectF rect;
};

std::vector<InspectorHit> ComputeInspectorHits(const ui::RectF& inspector, bool visible,
                                               int row_count);

// 返回命中的属性行 ID；未命中返回 -1。
int HitTestInspector(const std::vector<InspectorHit>& hits, float x, float y);

}  // namespace dw::app::editor
