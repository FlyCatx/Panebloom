// 内容对象到目标工作区的导航。主要接口为 OpenTargetEqual、ResolveMissing、Visit。
#pragma once

#include <cstddef>
#include <string>
#include <vector>

#include "content/content_store.h"

namespace dw::app {

enum class OpenApp { kCalendar, kTodo, kNotes, kClock };

enum class OpenView {
  kMonth,
  kWeek,
  kDay,
  kYear,
  kAgenda,
  kTodoToday,
  kTodoPlanned,
  kTodoAll,
  kTodoDone,
  kTodoList,
  kNoteList,
  kNoteBody,
  kClockWorld,
  kClockAlarm,
  kClockStopwatch,
  kClockTimer,
  kClockFocus,
};

enum class OpenMode {
  kExpand,  // 组件旁的快速展开，复用 runtime::PanelService
  kFull,    // 独立完整窗口，由 App 持有
};

enum class OpenEntityKind { kNone, kEvent, kTask, kNote, kList, kCategory, kCity, kSession };

// 功能：一次定位请求。实体消失时进入缺失或回收站视图，禁止按标题找替身。
struct OpenTarget {
  OpenApp app = OpenApp::kCalendar;
  OpenView view = OpenView::kMonth;
  OpenEntityKind entity_kind = OpenEntityKind::kNone;
  std::string entity_id;
  std::string occurrence_key;  // 重复系列的实例键；空表示整条系列
  std::string local_date;      // 目标本地日期 YYYY-MM-DD
  std::string owner_id;        // 来源组件实例 ID
  std::string child_id;        // 堆叠子项路由
  OpenMode mode = OpenMode::kFull;
};

// 功能：返回时需要恢复的视图状态。滚动锚点用首个可见项的稳定 ID，而不是偏移量。
struct OpenFilters {
  std::string selected_date;
  std::vector<std::string> category_ids;
  std::string list_id;
  std::string folder_id;
  bool include_done = false;
  std::string search;
};

struct OpenLocation {
  OpenTarget target;
  OpenFilters filters;
  std::string scroll_anchor;
  int focus_action = 0;
};

// 功能：实体当前是否仍可打开。
enum class MissingState {
  kPresent,
  kInTrash,   // 可恢复：打开回收站视图并选中该条
  kGone,      // 永久缺失：显示说明，不打开空白详情
  kReadOnly,  // 来源只读（节假日、插件场景）
};

// 功能：判断两个目标是否指向同一对象。用于“两张卡打开同一任务只激活一个详情”。
// 说明：occurrence_key 参与比较；来源组件 owner_id 不参与，否则同一实体会被当成两个。
bool OpenTargetEqual(const OpenTarget& a, const OpenTarget& b);

// 功能：把实体 ID 解析为可用状态。payload 损坏的回收站条目按永久缺失处理。
MissingState ResolveMissing(OpenEntityKind kind, const std::string& entity_id,
                            const content::Store& store, std::string* reason);

// 功能：每扇窗口一份的访问历史。
// 规则：滚动、打字、切开关、开菜单不写历史；前进后再次导航清空前进区；
//       历史长度有上限，超出时丢弃最旧条目，焦点与滚动状态随条目一起保存。
class ObjectRouter {
 public:
  static constexpr size_t kMaxHistory = 64;

  // 功能：记录一次真实导航。若与当前目标是同一对象，只更新状态不新增条目。
  void Visit(const OpenTarget& target, const OpenFilters& filters,
             const std::string& scroll_anchor, int focus_action);
  bool Back(OpenLocation* location);
  bool Forward(OpenLocation* location);
  bool CanBack() const { return index_ > 0; }
  bool CanForward() const { return index_ + 1 < entries_.size(); }
  bool empty() const { return entries_.empty(); }
  size_t size() const { return entries_.size(); }
  const OpenLocation& current() const;
  void Clear();

  // 功能：更新当前条目的滚动锚点与焦点；不新增历史。
  void UpdateCurrentState(const std::string& scroll_anchor, int focus_action);

 private:
  std::vector<OpenLocation> entries_;
  size_t index_ = 0;
};

const char* OpenAppName(OpenApp app);
const char* OpenViewName(OpenView view);
const char* OpenEntityKindName(OpenEntityKind kind);

}  // namespace dw::app
