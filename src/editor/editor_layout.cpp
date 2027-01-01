/*
 * 功能：编辑器工具条、画布分栏与属性面板的纯几何布局。
 * 结构：不持有窗口或 D2D 资源，只把 DIP 尺寸转换为可绘制、可命中的矩形。
 * 主要函数：ComputeToolbarLayout、ComputeEditorLayout、ComputeInspectorHits。
 * 线程：纯函数，可在测试或 UI 线程调用；不读写全局状态。
 */
#include "editor/editor_layout.h"

#include <algorithm>
#include <array>

namespace dw::app::editor {
namespace {

constexpr float kButtonWidth = 84.0f;
constexpr float kButtonGap = 6.0f;
constexpr float kButtonHeight = 32.0f;
constexpr float kToolbarTop = 10.0f;
constexpr float kZoomButtonWidth = 28.0f;
constexpr float kZoomTextWidth = 44.0f;
constexpr float kZoomGap = 8.0f;
constexpr float kOverflowWidth = 64.0f;
constexpr float kMinStatusWidth = 120.0f;
constexpr float kInspectorPanelWidth = 280.0f;
constexpr float kTreeWidth = 224.0f;
constexpr float kSideMargin = 16.0f;

// 可放下的命令按此顺序优先直接显示；靠后的命令更容易进入“更多”菜单。
constexpr std::array<int, 7> kActionOrder = {
    kCommandNew, kCommandOpen, kCommandSave, kCommandUndo,
    kCommandRedo, kCommandDeploy, kCommandPreview};

// 按优先级放置按钮，返回下一个可用左边界。放不下的命令写入 overflow。
float LayoutActions(float left, float limit, std::vector<ToolbarButton>* buttons,
                    std::vector<int>* overflow) {
  float x = left;
  for (int id : kActionOrder) {
    if (x + kButtonWidth <= limit) {
      ToolbarButton button;
      button.id = id;
      button.rect = ui::RectF{x, 0.0f, x + kButtonWidth, kButtonHeight};
      buttons->push_back(button);
      x += kButtonWidth + kButtonGap;
    } else {
      overflow->push_back(id);
    }
  }
  return x;
}

}  // namespace

ToolbarLayout ComputeToolbarLayout(const ui::RectF& body, const ToolbarState& state) {
  (void)state;
  ToolbarLayout layout;
  const float top = body.top + kToolbarTop;
  const float bottom = top + kButtonHeight;
  const float left = body.left + kSideMargin;
  const float right_margin = body.right - kSideMargin;

  // 缩放区固定在右侧：[- 28][+ 28][100% 44]，间距 8。
  layout.zoom_text = ui::RectF{right_margin - kZoomTextWidth, top,
                               right_margin, bottom};
  layout.zoom_in = ui::RectF{layout.zoom_text.left - kZoomGap - kZoomButtonWidth, top,
                             layout.zoom_text.left - kZoomGap, bottom};
  layout.zoom_out = ui::RectF{layout.zoom_in.left - kZoomGap - kZoomButtonWidth, top,
                              layout.zoom_in.left - kZoomGap, bottom};
  const float limit = layout.zoom_out.left - 12.0f;

  // 第一次尝试不保留“更多”按钮；只有确实放不下时才预留空间并重排。
  std::vector<ToolbarButton> buttons;
  std::vector<int> hidden;
  float next_left = LayoutActions(left, limit, &buttons, &hidden);
  if (!hidden.empty()) {
    const float reserved = limit - (kOverflowWidth + kButtonGap);
    buttons.clear();
    hidden.clear();
    next_left = LayoutActions(left, reserved, &buttons, &hidden);
    layout.has_overflow = !hidden.empty();
    if (layout.has_overflow) {
      // 极窄宽度下限制右边界，宁可缩短按钮也不覆盖缩放控件。
      const float overflow_right =
          std::max(next_left, std::min(next_left + kOverflowWidth, limit));
      layout.overflow_button = ui::RectF{next_left, top, overflow_right, bottom};
    }
    layout.overflow = hidden;
  }
  float last_right = left;
  for (auto& button : buttons) {
    button.rect.top = top;
    button.rect.bottom = bottom;
    last_right = std::max(last_right, button.rect.right);
    layout.buttons.push_back(button);
  }
  if (layout.has_overflow) last_right = std::max(last_right, layout.overflow_button.right);

  const float status_left = last_right + 12.0f;
  const float status_right = layout.zoom_out.left - 12.0f;
  if (status_right - status_left >= kMinStatusWidth) {
    layout.status = ui::RectF{status_left, top + 6.0f, status_right, bottom - 6.0f};
    layout.status_visible = true;
  }
  return layout;
}

int HitTestToolbar(const ToolbarLayout& layout, float x, float y) {
  for (const auto& button : layout.buttons) {
    if (button.rect.Contains(x, y)) return button.id;
  }
  if (layout.has_overflow && layout.overflow_button.Contains(x, y)) {
    return kCommandOverflow;
  }
  return 0;
}

EditorLayout ComputeEditorLayout(const ui::RectF& body) {
  EditorLayout layout;
  const float content_top = body.top + 64.0f;
  const float content_bottom = body.bottom - 16.0f;
  layout.tree = ui::RectF{body.left + kSideMargin, content_top,
                          body.left + kSideMargin + kTreeWidth, content_bottom};
  // 隐藏属性面板使用窗口宽度阈值；与旧实现一致，不把阈值和画布内容耦合。
  layout.inspector_visible = body.Width() >= 1000.0f;
  layout.inspector = ui::RectF{body.right - kSideMargin - kInspectorPanelWidth, content_top,
                               body.right - kSideMargin, content_bottom};
  const float center_right =
      (layout.inspector_visible ? layout.inspector.left : body.right - kSideMargin) - 12.0f;
  layout.center = ui::RectF{layout.tree.right + 12.0f, content_top, center_right,
                            content_bottom};
  return layout;
}

std::vector<InspectorHit> ComputeInspectorHits(const ui::RectF& inspector, bool visible,
                                               int row_count) {
  std::vector<InspectorHit> hits;
  if (!visible || row_count <= 0) return hits;
  float y = inspector.top + 50.0f;
  for (int index = 0; index < row_count; ++index) {
    if (y + 40.0f > inspector.bottom) break;
    const ui::RectF value_rect{inspector.left + 16.0f, y + 18.0f,
                               inspector.right - 16.0f, y + 42.0f};
    hits.push_back(InspectorHit{index, value_rect});
    y += 46.0f;
  }
  return hits;
}

int HitTestInspector(const std::vector<InspectorHit>& hits, float x, float y) {
  for (const auto& hit : hits) {
    if (hit.rect.Contains(x, y)) return hit.id;
  }
  return -1;
}

}  // namespace dw::app::editor
