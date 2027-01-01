#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "calendar/occurrence_rule.h"

struct cJSON;

namespace dw::content {

// 功能：内容 v1 只识别 schema_version = 1；0.9.6 起写入 v2，读到 v1 时迁移。
inline constexpr int kContentVersionWithEvents = 2;

// 功能：单条上限。全部按 UTF-8 字节判断，与既有 Note/Task 上限风格一致。
inline constexpr size_t kMaxCategoryNameBytes = 120;
inline constexpr size_t kMaxEventTitleBytes = 512;
inline constexpr size_t kMaxEventNotesBytes = 8192;
inline constexpr size_t kMaxZoneIdBytes = 96;
inline constexpr size_t kMaxEventCount = 20000;
inline constexpr size_t kMaxCategoryCount = 128;
inline constexpr size_t kMaxExceptionCount = 40000;

// 功能：日历分类。节假日等只读来源 writable=false，界面禁止写入但仍参与查询。
struct CalendarCategory {
  std::string id;
  std::string name;
  std::string color;    // #RRGGBB，按语义色存，不存主题明暗
  std::string source;   // local | holiday | birthday | imported
  bool writable = true;
  bool visible = true;  // 显隐按视图保存；隐藏不删除数据也不取消提醒
  int sort = 0;
};

// 功能：提醒规则。定时点按 zone_id 的时区规则转换；纯日期项必须显式给时刻。
enum class ReminderKind { kNone, kAtStart, kMinutesBefore };

struct Reminder {
  ReminderKind kind = ReminderKind::kNone;
  int minutes_before = 0;
  std::string zone_id;  // 空表示跟随当前本地时区
};

// 功能：重复规则复用 dw_calendar 的纯日期实现，避免内容层再写一套日期数学。
using Recurrence = calendar::Recurrence;

// 功能：一条日历事件。时间段左闭右开，结束必须晚于开始；全天事件用日期区间。
// 说明：start_local / end_local 是“当地墙钟文本”，不是 UTC；
//       all_day=true 时格式为 YYYY-MM-DD，否则为 YYYY-MM-DD HH:MM。
struct Event {
  std::string id;
  std::string calendar_id;
  std::string title;
  std::string start_local;
  std::string end_local;
  bool all_day = false;
  std::string zone_id;  // 空表示跟随本地区
  std::string notes;
  Recurrence repeat;
  Reminder reminder;
  uint64_t revision = 0;
  int64_t created_at = 0;
  int64_t updated_at = 0;
  std::string course_color, course_file;
  std::string location,invitees,url,attachment,travel;  // 本地日程详情，不触发外部发送。
};

// 功能：重复系列中某一次的例外。“仅此次”的移动、改标题、取消与完成状态都落在这里，
// 原实例键保持不变，因此月格、日程与组件仍指向同一个对象。
struct EventException {
  std::string series_id;
  std::string original_local_start;  // 原始当地起点，实例键的一部分
  bool cancelled = false;
  bool done = false;
  std::string override_start_local;
  std::string override_end_local;
  std::string override_title;
  uint64_t revision = 0;
};

// 功能：内容 v2 的日历部分。与 Note/TaskList/Task 一样由唯一 Store 持有。
struct CalendarContent {
  std::vector<CalendarCategory> categories;
  std::vector<Event> events;
  std::vector<EventException> exceptions;

  const CalendarCategory* FindCategory(const std::string& id) const;
  const Event* FindEvent(const std::string& id) const;
  Event* FindEvent(const std::string& id);
  const EventException* FindException(const std::string& series_id,
                                      const std::string& original_local_start) const;
};

// 功能：事件解析后的当地时段。
struct LocalSpan {
  calendar::Date start_date;
  int start_minute = 0;  // 当日分钟数 0..1439
  calendar::Date end_date;
  int end_minute = 0;
  bool valid = false;
};

// 功能：把 start_local/end_local 解析为当地日期与分钟。
// 返回：格式非法、日期非法或结束不晚于开始时 valid=false。
LocalSpan EventLocalSpan(const Event& event);

// 功能：把事件时段格式化为 UTC 毫秒区间，供提醒与排序使用。
// 参数：zone_id 为空时按当前本地区解释；带时区的事件在 0.9.8 由 clock_rules 换算。
bool EventUtcRange(const Event& event, int64_t* start_ms, int64_t* end_ms);

// 功能：实例键 = 事件 ID + '@' + 原始当地起点。移动某次不清空该键。
std::string EventInstanceKey(const Event& event);

// 功能：排序键。先按开始时刻，再按全天与否，最后按稳定 ID，保证同刻数据不乱序。
bool EventSortLess(const Event& a, const Event& b);

bool ValidateCategory(const CalendarCategory& category, std::string* error);
// 功能：校验事件字段、长度、时间顺序、重复规则与提醒组合。
bool ValidateEvent(const Event& event, std::string* error);

// 功能：从内容文档根节点读取 calendar 块。
// 参数：root 为 content.json 根；缺失该块时写入空集合并返回 true（v1 文档）。
// 失败：任何条目非法时返回 false，并给出带索引的路径，不静默丢弃。
bool ParseCalendarContent(const cJSON* root, CalendarContent* content, std::string* error);

// 功能：把日历部分写回内容文档。调用方负责在根节点写入 schema_version。
void WriteCalendarContent(cJSON* root, const CalendarContent& content);

// 功能：把日历部分序列化为 JSON 对象文本（不含外层键名），供 content.json 的
// 追加写入使用。返回空字符串表示分配失败，调用方必须按写失败处理。
std::string SerializeCalendarContent(const CalendarContent& content);

}  // namespace dw::content
