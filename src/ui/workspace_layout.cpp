#include "ui/workspace_layout.h"

#include <algorithm>
#include <cmath>

namespace dw::ui {
namespace {

bool FiniteRect(float width, float height) {
  return std::isfinite(width) && std::isfinite(height) && width > 0.0f && height > 0.0f;
}

RectF EmptyRect() { return RectF{0.0f, 0.0f, 0.0f, 0.0f}; }

}  // namespace

float EdgeAt(float start, float available, int index, int count) {
  if (count <= 0) return start;
  const int clamped = std::clamp(index, 0, count);
  return start + std::round(static_cast<float>(clamped) * available / static_cast<float>(count));
}

WorkspaceLayout ComputeWorkspace(float width_dip, float height_dip, const WorkspaceSpec& spec,
                                 const WorkspaceTokens& tokens) {
  WorkspaceLayout layout;
  layout.mode = spec.mode;
  if (!FiniteRect(width_dip, height_dip)) {
    layout.client = EmptyRect();
    return layout;
  }
  layout.client = RectF{0.0f, 0.0f, width_dip, height_dip};
  layout.column_edges.assign(static_cast<size_t>(std::max(spec.columns, 1)) + 1, 0.0f);
  layout.row_edges.assign(static_cast<size_t>(std::max(spec.rows, 1)) + 1, 0.0f);

  const float inset = spec.inset;
  layout.top_band = RectF{0.0f, 0.0f, width_dip, tokens.top_band};

  // 全宽形态（时钟）没有侧栏，顶带以下整幅可用。
  if (spec.mode == WorkspaceMode::kFullWidth) {
    layout.frame = RectF{inset, tokens.top_band, width_dip - inset, height_dip - inset};
    layout.content = layout.frame;
    layout.rail = EmptyRect();
    layout.list = EmptyRect();
    layout.title_band = RectF{layout.frame.left, layout.frame.top, layout.frame.right,
                              layout.frame.top + tokens.title_band};
    layout.weekday_row = EmptyRect();
    layout.grid = EmptyRect();
    layout.card_area = RectF{layout.frame.left, height_dip - tokens.card_height - inset,
                             layout.frame.right, height_dip - inset};
    layout.compact = width_dip < 640.0f;
    return layout;
  }

  layout.frame = RectF{inset, tokens.top_band, width_dip - inset, height_dip - inset};

  // 折叠顺序：主区低于列宽下限先收侧栏；仍不足再收列表。用户显式收起优先。
  const float minimum_main = spec.column_min * static_cast<float>(std::max(spec.columns, 1));
  const float rail_width = spec.rail_width;
  const float list_width = spec.list_width;
  bool rail_collapsed = spec.rail_collapsed;
  bool list_collapsed = spec.list_collapsed || spec.mode == WorkspaceMode::kInsetRail;
  if (!rail_collapsed) {
    const float main = layout.frame.Width() - rail_width - spec.content_gap -
                       (list_collapsed ? 0.0f : list_width + spec.content_gap);
    if (main < minimum_main) rail_collapsed = true;
  }
  if (!list_collapsed) {
    const float main = layout.frame.Width() - (rail_collapsed ? 0.0f : rail_width + spec.content_gap) -
                       list_width - spec.content_gap;
    if (main < minimum_main) list_collapsed = true;
  }
  layout.rail_collapsed = rail_collapsed;
  layout.list_collapsed = list_collapsed;

  float cursor = layout.frame.left;
  if (!rail_collapsed) {
    layout.rail = RectF{cursor, layout.frame.top, cursor + rail_width, layout.frame.bottom};
    cursor = layout.rail.right + spec.content_gap;
  } else {
    layout.rail = EmptyRect();
  }
  if (!list_collapsed) {
    layout.list = RectF{cursor, layout.frame.top, cursor + list_width, layout.frame.bottom};
    cursor = layout.list.right + spec.content_gap;
  } else {
    layout.list = EmptyRect();
  }
  layout.content = RectF{cursor, layout.frame.top, layout.frame.right, layout.frame.bottom};

  // 标题带与星期行只属于日历；其余页面按需忽略。
  layout.title_band = RectF{layout.content.left, layout.content.top, layout.content.right,
                            layout.content.top + tokens.title_band};
  layout.weekday_row = RectF{layout.content.left, layout.title_band.bottom,
                             layout.content.right, layout.title_band.bottom + tokens.weekday_row};
  layout.grid = RectF{layout.content.left, layout.weekday_row.bottom, layout.content.right,
                      layout.content.bottom};
  layout.card_area = EmptyRect();

  layout.compact = layout.content.Width() < minimum_main;
  const float available_height = layout.grid.Height();
  const float minimum_height =
      tokens.grid_row_min * static_cast<float>(std::max(spec.rows, 1));
  layout.row_scroll = available_height < minimum_height;
  layout.row_height = layout.row_scroll
                          ? tokens.grid_row_min
                          : available_height / static_cast<float>(std::max(spec.rows, 1));

  // 六周固定 42 格：即使滚动，行边界仍按 row_height 连续给出，滚动变换由页面施加。
  for (int i = 0; i <= std::max(spec.columns, 1); ++i) {
    layout.column_edges[static_cast<size_t>(i)] =
        (i == std::max(spec.columns, 1))
            ? layout.grid.right
            : EdgeAt(layout.grid.left, layout.grid.Width(), i, std::max(spec.columns, 1));
  }
  for (int i = 0; i <= std::max(spec.rows, 1); ++i) {
    layout.row_edges[static_cast<size_t>(i)] =
        layout.grid.top + std::round(layout.row_height * static_cast<float>(i));
  }

  // 滚动槽贴近内容右沿，正文末列不压字：槽宽从内容宽中预留。
  const float scroll = tokens.scroll_width;
  layout.scrollbar = RectF{layout.content.right - scroll, layout.grid.top, layout.content.right,
                           layout.grid.bottom};
  return layout;
}

RectF GridCellRect(const WorkspaceLayout& layout, int index) {
  const int columns = static_cast<int>(layout.column_edges.size()) - 1;
  const int rows = static_cast<int>(layout.row_edges.size()) - 1;
  if (columns <= 0 || rows <= 0 || index < 0 || index >= columns * rows) return EmptyRect();
  const int column = index % columns;
  const int row = index / columns;
  return RectF{layout.column_edges[static_cast<size_t>(column)],
               layout.row_edges[static_cast<size_t>(row)],
               layout.column_edges[static_cast<size_t>(column + 1)],
               layout.row_edges[static_cast<size_t>(row + 1)]};
}

int GridCellAt(const WorkspaceLayout& layout, float x, float y) {
  const int columns = static_cast<int>(layout.column_edges.size()) - 1;
  const int rows = static_cast<int>(layout.row_edges.size()) - 1;
  if (columns <= 0 || rows <= 0) return -1;
  if (!layout.grid.Contains(x, y)) return -1;
  int column = -1;
  for (int i = 0; i < columns; ++i) {
    if (x >= layout.column_edges[static_cast<size_t>(i)] &&
        x < layout.column_edges[static_cast<size_t>(i + 1)]) {
      column = i;
      break;
    }
  }
  int row = -1;
  for (int i = 0; i < rows; ++i) {
    if (y >= layout.row_edges[static_cast<size_t>(i)] &&
        y < layout.row_edges[static_cast<size_t>(i + 1)]) {
      row = i;
      break;
    }
  }
  if (column < 0 || row < 0) return -1;
  return row * columns + column;
}

RectF SegmentRect(float center_x, float top, const std::vector<float>& item_widths,
                  const WorkspaceTokens& tokens) {
  if (item_widths.empty() || !std::isfinite(center_x)) return EmptyRect();
  float total = 0.0f;
  for (float width : item_widths) total += std::max(width, tokens.segment_item_min);
  const float left = std::round(center_x - total * 0.5f);
  return RectF{left, top, left + total, top + tokens.segment_height};
}

std::vector<RectF> SegmentItems(const RectF& track, const std::vector<float>& item_widths,
                                const WorkspaceTokens& tokens) {
  std::vector<RectF> items;
  if (item_widths.empty() || track.Width() <= 0.0f) return items;
  float total = 0.0f;
  for (float width : item_widths) total += std::max(width, tokens.segment_item_min);
  if (total <= 0.0f) return items;

  // 每段按自身宽度吃步长，累计边界统一舍入；最后一段收在轨道右沿。
  items.reserve(item_widths.size());
  float consumed = 0.0f;
  for (size_t i = 0; i < item_widths.size(); ++i) {
    const float step = std::max(item_widths[i], tokens.segment_item_min);
    const float left = track.left + std::round(consumed);
    consumed += step;
    const float right = (i + 1 == item_widths.size())
                            ? track.right
                            : track.left + std::round(consumed);
    items.push_back(RectF{left, track.top, right, track.bottom});
  }
  return items;
}

std::vector<RectF> IconRow(float left, float top, int count, const WorkspaceTokens& tokens) {
  std::vector<RectF> buttons;
  if (count <= 0) return buttons;
  buttons.reserve(static_cast<size_t>(count));
  float cursor = left;
  for (int i = 0; i < count; ++i) {
    buttons.push_back(RectF{cursor, top, cursor + tokens.icon_button, top + tokens.icon_button});
    cursor += tokens.icon_button + tokens.tool_gap;
  }
  return buttons;
}

RectF ToolGroupRect(const std::vector<RectF>& buttons, const WorkspaceTokens& tokens) {
  // 胶囊外扩量固定为 4 DIP；tokens 预留给后续按段高变化调整，当前不读取。
  (void)tokens;
  if (buttons.empty()) return EmptyRect();
  float left = buttons.front().left;
  float top = buttons.front().top;
  float right = buttons.front().right;
  float bottom = buttons.front().bottom;
  for (const RectF& button : buttons) {
    left = std::min(left, button.left);
    top = std::min(top, button.top);
    right = std::max(right, button.right);
    bottom = std::max(bottom, button.bottom);
  }
  // 胶囊比键组外扩 4 DIP，形成共享的一圈细边。
  const float pad = 4.0f;
  return RectF{left - pad, top - pad, right + pad, bottom + pad};
}

RectF ListSeparator(const WorkspaceLayout& layout, const WorkspaceTokens& tokens) {
  if (layout.list.Width() <= 0.0f) return EmptyRect();
  const float center = layout.list.right;
  const float half = tokens.separator_hit * 0.5f;
  return RectF{center - half, layout.list.top, center + half, layout.list.bottom};
}

}  // namespace dw::ui
