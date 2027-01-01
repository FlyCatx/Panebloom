#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "ui/types.h"

namespace dw::ui {

// 功能：快照元素的动作类别。命令的具体参数放在 target/index，解析由页面负责。
enum class SnapshotActionKind {
  kNone,
  kWindowButton,  // target = close/minimize/maximize/menu
  kSegment,       // target = month/week/day/year/world/alarm/stopwatch/timer/focus
  kTool,          // target = add/search/format/share/more/folder
  kRailRow,       // target = 分类或文件夹 ID
  kListRow,       // target = 中栏行 ID（笔记、任务）
  kGridCell,      // index = 0..41
  kEventBar,      // target = 事件或任务实例键
  kCard,          // target = 城市卡 ID
  kSeparator,     // target = list/rail
  kScroll,        // target = rail/list/content/grid
};

struct SnapshotAction {
  SnapshotActionKind kind = SnapshotActionKind::kNone;
  std::string target;
  int index = -1;

  bool empty() const { return kind == SnapshotActionKind::kNone; }
};

// 功能：一个可绘制、可命中的界面元素。
// 说明：draw 与 hit 分开保存。图标键、勾选圈和文本行常需要比视觉更大的命中区，
//       两者必须由同一次布局产出，不能在下游各加偏移。
struct SnapshotElement {
  std::string id;  // 稳定键：跨滚动、跨数据刷新不变，用于焦点与锚点恢复
  RectF draw;
  RectF hit;
  RectF clip;       // 空矩形表示不裁切
  float baseline = 0.0f;
  std::wstring text;
  std::wstring accessible_name;
  SnapshotAction action;
  int focus_order = -1;  // <0 表示不参与 Tab 顺序
  bool selected = false;
  bool disabled = false;
  bool focused = false;
  bool hovered = false;
};

// 功能：一帧的完整布局结果。generation 与设备/数据代次一起用于废弃旧命中表。
struct LayoutSnapshot {
  uint64_t generation = 0;
  uint64_t layout_version = 0;
  float width = 0.0f;
  float height = 0.0f;
  float dpi = 96.0f;
  std::vector<SnapshotElement> elements;
  int focus_count = 0;

  bool empty() const { return elements.empty(); }
};

// 功能：快照构建器。页面按绘制顺序 Add，最后 Finish 一次。
class SnapshotBuilder {
 public:
  SnapshotBuilder(uint64_t generation, float width, float height, float dpi);

  // 功能：追加一个元素并返回引用，便于随后补充文字与状态。
  // 参数：除 id 外均可省略；clip 传空矩形表示不裁切。
  SnapshotElement& Add(std::string id, const RectF& draw, SnapshotAction action);

  void SetClip(const std::string& id, const RectF& clip);
  void SetFocusOrder(const std::string& id, int order);
  // 功能：分配下一个可用 Tab 序号；页面按视觉顺序调用。
  int NextFocusOrder();

  // 功能：收尾。丢弃完全落在裁切外的元素，按 focus_order 重排，记录 FocusCount。
  void Finish();
  const LayoutSnapshot& snapshot() const { return snapshot_; }
  LayoutSnapshot Take();

 private:
  SnapshotElement* Find(const std::string& id);

  LayoutSnapshot snapshot_;
  int next_focus_order_ = 1;
};

// 功能：把客户区 DIP 坐标命中到最上层元素。
// 说明：按 elements 的逆序（后绘制者优先）查找，跳过 disabled 与已移出裁切的元素。
bool HitSnapshot(const LayoutSnapshot& snapshot, float x, float y,
                 const SnapshotElement** element);

// 功能：按稳定键查找元素；不存在返回 nullptr。
const SnapshotElement* FindElement(const LayoutSnapshot& snapshot, const std::string& id);

// 功能：判断元素当前是否可交互（未禁用且未被裁切完全移出）。
bool IsInteractive(const SnapshotElement& element);

// 功能：判断点是否落在元素的裁切交集内。
bool ContainsHit(const SnapshotElement& element, float x, float y);

// 功能：元素稳定键 ↔ 可访问动作 ID 的长期映射。
// 说明：动作 ID 在滚动、刷新和分栏变化后保持不变，因此不能用元素数组下标；
//       读屏调用、键盘动作与鼠标点击由此走同一条命令。
class SnapshotActionIndex {
 public:
  // 功能：取得（必要时分配）稳定键对应的动作 ID；空键返回 0。
  int IdFor(const std::string& element_id);
  // 功能：反查动作 ID 对应的稳定键；未知 ID 返回 nullptr。
  const std::string* ElementIdFor(int action_id) const;
  void Clear();

 private:
  std::map<std::string, int> ids_;
  std::map<int, std::string> reverse_;
  int next_ = 1;
};

}  // namespace dw::ui
