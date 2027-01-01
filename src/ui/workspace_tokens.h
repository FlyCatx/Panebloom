#pragma once

#include <filesystem>
#include <string>

#include "ui/types.h"

namespace dw::ui {

// 功能：工作区几何与配色。字段默认值即 03-界面设计 §2.2 的首轮建议值，单位为
// DIP；实测偏差只改 resources/design_tokens.json，不改这里的兜底值。
struct WorkspaceTokens {
  // 顶带与三栏。rail_inset 同时是窗口外缘到内栏的距离，也是内容区右下留白。
  float top_band = 52.0f;
  float rail_width = 220.0f;
  float rail_inset = 8.0f;
  float rail_row = 32.0f;
  float note_row = 56.0f;
  float list_width = 280.0f;
  float list_min = 220.0f;
  float list_max = 360.0f;
  float content_gap = 10.0f;
  float inset_radius = 16.0f;

  // 分段控件（日/周/月/年、世界时钟/闹钟/秒表/计时器/专注）。
  float segment_height = 36.0f;
  float segment_radius = 18.0f;
  float segment_inset = 4.0f;
  float segment_selected = 28.0f;
  float segment_divider = 18.0f;
  float segment_text = 12.5f;
  float segment_item_min = 56.0f;

  // 工具组与圆形图标键。
  float icon_button = 36.0f;
  float icon_size = 18.0f;
  float tool_gap = 8.0f;
  float tool_min_step = 32.0f;

  // 滚动槽与可拖动分隔条。命中宽大于可见宽，用于容纳指针抖动。
  float scroll_width = 11.0f;
  float separator_hit = 8.0f;

  // 日历主网格。单元格顶部到事件条的距离、条高与条间距按原图量尺。
  float weekday_row = 24.0f;
  float title_band = 60.0f;
  float grid_row_min = 58.0f;
  float grid_cell_event_top = 32.0f;
  float event_bar_height = 17.0f;
  float event_bar_gap = 2.0f;
  float today_diameter = 26.0f;

  // 世界时钟。地图最小高度用于矮窗降级，卡片尺寸按原图首卡 191×238。
  float map_min_height = 200.0f;
  float card_width = 191.0f;
  float card_height = 238.0f;
  float dial_diameter = 120.0f;

  // 功能：每个主题一组语义色。取样点见 03-界面设计 §2.2 表；浅色为试排建议值。
  struct Palette {
    Color rail_top;
    Color rail_bottom;
    Color rail_selected;
    Color row_hover;
    Color segment_track;
    Color segment_thumb;
    Color today;
    Color event_accent;
    Color note_selected;
    Color map_ocean;
    Color map_land_dark;
    Color map_land_light;
    Color city_marker;
    Color card_surface;
    Color dial_face;
  };
  Palette dark;
  Palette light;

  // 功能：编译期兜底值，与随包 design_tokens.json 的 workspace 块一致。
  static WorkspaceTokens Defaults();
};

// 功能：按主题返回语义色组。
const WorkspaceTokens::Palette& WorkspacePalette(const WorkspaceTokens& tokens, bool dark);

// 功能：解析 design_tokens.json 文本中的可选 workspace 块。
// 参数：json 为完整文件内容；缺少 workspace 块时写入默认值并返回 true。
// 返回：结构性错误、越界数值或非法颜色返回 false，且不修改 *tokens。
bool ParseWorkspaceTokens(const std::string& json, WorkspaceTokens* tokens, std::string* error);

// 功能：读取并解析 tokens 文件；文件不存在时保留默认值并返回 true。
// 失败：IO 或解析失败返回 false，并在 *error 写入可读原因。
bool LoadWorkspaceTokens(const std::filesystem::path& tokens_path, WorkspaceTokens* tokens,
                         std::string* error);

}  // namespace dw::ui
