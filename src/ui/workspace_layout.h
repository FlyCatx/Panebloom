#pragma once

#include <vector>

#include "ui/types.h"
#include "ui/workspace_tokens.h"

namespace dw::ui {

// 功能：三扇应用的骨架形态。日程为内嵌侧栏，备忘录/待办为三栏，时钟为全宽。
enum class WorkspaceMode {
  kInsetRail,    // 侧栏 + 主区（日程月视图）
  kThreeColumn,  // 侧栏 + 列表 + 正文（备忘录、待办）
  kFullWidth,    // 无侧栏，顶带 + 内容（时钟）
};

// 功能：布局输入。所有尺寸为 DIP；宽度由调用方从客户区换算，不在这里读窗口。
struct WorkspaceSpec {
  WorkspaceMode mode = WorkspaceMode::kInsetRail;
  // 用户显式收栏优先于自动折叠；恢复宽窗时按原比例展开。
  bool rail_collapsed = false;
  bool list_collapsed = false;
  float rail_width = 220.0f;
  float list_width = 280.0f;
  float content_gap = 10.0f;
  float inset = 8.0f;
  int columns = 7;
  int rows = 6;
  float column_min = 88.0f;  // 主区低于 7×88 时先收侧栏
};

// 功能：一次测量得到的全部区域。矩形右下端不包含；列/行边界为累计舍入后的
// 物理对齐值，最后一列吃尽余量，避免两侧重复描线。
struct WorkspaceLayout {
  RectF client;      // 传入的客户区
  RectF frame;       // 扣掉外缘内缩后的可用面
  RectF top_band;    // 52 高操作带：三键、分段、工具键
  RectF rail;        // 左侧栏；折叠时为空矩形
  RectF list;        // 中栏；未启用时为空矩形
  RectF content;     // 主区（日历网格 / 正文 / 地图）
  RectF title_band;  // 年月标题与翻页控件所在带
  RectF weekday_row; // 星期标题行
  RectF grid;        // 日历 7×6 网格
  RectF card_area;   // 时钟城市卡区
  RectF scrollbar;   // 滚动槽，未启用时为空矩形
  std::vector<float> column_edges;  // columns + 1 个边界
  std::vector<float> row_edges;     // rows + 1 个边界
  WorkspaceMode mode = WorkspaceMode::kInsetRail;
  bool rail_collapsed = false;
  bool list_collapsed = false;
  // compact 表示主区已不足以按建议列宽排布，调用方需降级文字与列宽。
  bool compact = false;
  // row_scroll 表示六行放不下最小行高，只滚动周行并固定星期头。
  bool row_scroll = false;
  float row_height = 0.0f;
};

// 功能：按累计边界计算第 index 条边界；count 为列或行数。
// 参数：start 起点，available 可用长度，index 0..count。
// 返回：start + round(index × available / count)；count<=0 时返回 start。
float EdgeAt(float start, float available, int index, int count);

// 功能：一次性排出整个工作区。折叠顺序为先侧栏、后列表；两者都折叠后不再收窄。
WorkspaceLayout ComputeWorkspace(float width_dip, float height_dip, const WorkspaceSpec& spec,
                                 const WorkspaceTokens& tokens);

// 功能：取第 index 个网格单元格（0..columns*rows-1）的绘制矩形。
// 返回：索引越界时返回空矩形。
RectF GridCellRect(const WorkspaceLayout& layout, int index);

// 功能：把客户区坐标换算为网格索引；命中列标题或网格之外返回 -1。
int GridCellAt(const WorkspaceLayout& layout, float x, float y);

// 功能：按各段实测文字宽度计算分段控件轨道矩形。
// 参数：center_x 是轨道中心（日程以网格中心、时钟以整窗中心对齐）；
//       item_widths 由 DirectWrite 测量得到，不足 min 时补到 min。
RectF SegmentRect(float center_x, float top, const std::vector<float>& item_widths,
                  const WorkspaceTokens& tokens);

// 功能：把轨道切成等距线段；返回与 item_widths 等长的矩形。
// 说明：每段可点区域吃满自己的步长，视觉选片再按 segment_selected 内缩。
std::vector<RectF> SegmentItems(const RectF& track, const std::vector<float>& item_widths,
                                const WorkspaceTokens& tokens);

// 功能：排一行 36×36 图标键，键间 8 DIP。
std::vector<RectF> IconRow(float left, float top, int count, const WorkspaceTokens& tokens);

// 功能：返回包住一组工具键的胶囊矩形，用于共享一圈细边。
RectF ToolGroupRect(const std::vector<RectF>& buttons, const WorkspaceTokens& tokens);

// 功能：中栏分隔条的可拖动命中带（宽 separator_hit，居中在分隔线上）。
RectF ListSeparator(const WorkspaceLayout& layout, const WorkspaceTokens& tokens);

}  // namespace dw::ui
