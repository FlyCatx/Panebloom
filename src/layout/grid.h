#pragma once

// 功能：分区网格布局的纯计算层。所有位置以“列/行”为权威，派生像素/DIP
// 矩形只用于窗口、绘制与命中。此文件不依赖窗口、配置或渲染，便于单元测试。
// 所有权：值类型；不拥有窗口、文件或设备资源。线程：只读快照，可在任意线程
// 对同一份 Metrics 并发查询。

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace dw::layout {

// 功能：组件跨度（列×行）。本版本允许的十二档尺寸由此集合定义。
struct Span {
  int columns = 1;
  int rows = 1;
};

inline bool operator==(const Span& a, const Span& b) {
  return a.columns == b.columns && a.rows == b.rows;
}
inline bool operator!=(const Span& a, const Span& b) { return !(a == b); }

inline constexpr std::array<Span, 12> kSpans{{
    {1, 1}, {1, 2}, {2, 1}, {2, 2}, {2, 4}, {4, 2}, {4, 4}, {2, 3}, {3, 2}, {3, 3}, {3, 4}, {4, 3}}};

// 功能：是否为产品定义的合法跨度。非法值一律拒绝，不做就近修正。
bool LegalSpan(const Span& span);
// 收纳允许非预设跨度，普通组件仍由注册表限制。
inline bool GridSpan(Span s){return s.columns>=1&&s.rows>=1&&s.columns<=16&&s.rows<=16;}
int SpanArea(const Span& span);
std::string SpanName(const Span& span);

// 功能：网格区域参数。origin_x 相对工作区宽度，origin_y 相对工作区高度，
// pitch 是单元格节距（含间距）相对工作区宽度的比例；保持方格。
// 上下界由 ValidateRegion 校验，ComputeMetrics 再做一次防御性裁剪。
struct Region {
  double origin_x = 0.12;
  double origin_y = 0.08;
  double pitch = 0.12;
  int columns = 6;
  int rows = 4;
  double gap = 12.0;
};

// 功能：工作区（DIP）。x/y 可为负，用于左侧/上方副屏。
struct WorkArea {
  double x = 0.0;
  double y = 0.0;
  double width = 0.0;
  double height = 0.0;
};

struct RectD {
  double x = 0.0;
  double y = 0.0;
  double width = 0.0;
  double height = 0.0;
};

// 功能：由区域参数与工作区解析出的有效网格。columns/rows 是"能完整容纳"的
// 有效格数，不是配置的期望值；网格超出屏幕的部分不可放置组件。
struct Metrics {
  WorkArea work;
  double origin_x = 0.0;
  double origin_y = 0.0;
  double pitch = 0.0;
  double gap = 0.0;
  int columns = 0;
  int rows = 0;
  bool valid = false;
};

// 功能：校验区域参数。拒绝非有限值、越界比例、非法行列和负间距。
bool ValidateRegion(const Region& region, std::string* error);

// 功能：为整个工作区生成自动区域。以逻辑目标节距和最小安全边距计算整数
// 行列，余数平均留在两侧；结果保持方格并铺满可用工作区，不会回到固定 6x4
// 居中块。参数只来自工作区尺寸，不读写配置，可安全用于纯逻辑测试。
Region AutoWorkAreaRegion(const WorkArea& work,double scale=1.0);

// 功能：旧 0.2.0 的固定 6x4 居中算法，仅用于识别需要升级的已保存布局。
// 新默认路径不得调用它生成布局。
Region LegacyDefaultRegion(const WorkArea& work);

// 功能：解析有效网格。pitch 小于最小可读节距时使用可读下限并减少有效格数；
// work 尺寸非正时返回 valid=false。
Metrics ComputeMetrics(const Region& region, const WorkArea& work);

struct Placement {
  int column = 0;
  int row = 0;
  Span span{1, 1};
};

inline bool operator==(const Placement& a, const Placement& b) {
  return a.column == b.column && a.row == b.row && a.span == b.span;
}

// 功能：位置与跨度是否完整落在有效网格内。先校验再减法，避免外部输入溢出。
bool Inside(const Metrics& metrics, const Placement& placement);

// 功能：两个合法位置是否占用同一单元格（含相邻边不算重叠）。
bool Overlaps(const Placement& a, const Placement& b);

// 功能：组件外框 DIP 矩形；非法位置返回空矩形。
RectD CellRect(const Metrics& metrics, const Placement& placement);

// 功能：把任意 DIP 点所属的单元格换算为位置；越界点裁剪到有效网格。
Placement CellAtPoint(const Metrics& metrics, double x, double y, const Span& span);

// 功能：按窗口左上角像素/DIP 位置求最近吸附格（四舍五入到节距）。
Placement SnapOrigin(const Metrics& metrics, double x, double y, const Span& span);

struct Occupant {
  std::string id;
  Placement placement;
  // 已隐藏但已放置的组件仍保留占位；未放置组件不占位。
  bool placed = true;
};

// 功能：在给定占位集合中检查候选位置是否可用。self 用于移动时排除自身。
// 损坏的现存布局（越界）会阻止新放置，要求先修复或迁移。
bool CanPlace(const Metrics& metrics, const std::vector<Occupant>& items,
              const std::string& self, const Placement& candidate);

// 功能：行优先首个完整适配。无空间返回 nullopt，不压缩尺寸。
std::optional<Placement> FirstFit(const Metrics& metrics, const std::vector<Occupant>& items,
                                  const Span& span, const std::string& self = {});

// 功能：按曼哈顿距离最近的合法位置；同距保持行列扫描顺序，结果稳定。
// 功能：找出中心距离释放点最近的合法位置；同距按行、再按列。
std::optional<Placement> NearestFitToCenter(const Metrics& metrics,
                                            const std::vector<Occupant>& items,
                                            const Span& span, double x, double y,
                                            const std::string& self);

std::optional<Placement> NearestFit(const Metrics& metrics, const std::vector<Occupant>& items,
                                    const Span& span, int preferred_column,
                                    int preferred_row, const std::string& self = {});

// 功能：把期望像素尺寸映射到该类型支持的跨度，用于旧布局迁移。
// 选择面积误差最小、再按宽高形状差异最小的档位；不支持时返回 nullopt。
std::optional<Span> BestSpanForSize(const std::vector<Span>& supported, double width,
                                    double height, double pitch, double gap);

// 功能：从配置中的屏幕/区域列表解析出某个屏幕的网格；找不到返回 false。
struct ScreenBinding {
  std::string screen_id;
  RectD work;
  Region region;
  Metrics metrics;
};

}  // namespace dw::layout
