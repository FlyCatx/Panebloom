#pragma once

#include <map>
#include <string>
#include <vector>

#include "content/calendar_content.h"
#include "content/content_store.h"

namespace dw::content {

// 功能：条目来源。kException 表示该实例被移动或改过标题，但仍指向原系列。
enum class AgendaSourceKind { kEvent, kTask };

// 功能：一次查询的范围与过滤条件。日期为当地日历日，左闭右开。
struct AgendaQuery {
  std::string start_date;     // YYYY-MM-DD，含
  std::string end_exclusive;  // YYYY-MM-DD，不含
  std::string display_zone;   // 空表示跟随本地时区
  std::vector<std::string> category_ids;  // 空表示全部可见分类
  std::vector<std::string> list_ids;      // 空表示全部清单
  bool include_done = false;
  bool include_hidden_categories = false;
  size_t limit = 512;
};

// 功能：一条可见议程条目。
// 说明：start_local / end_local 是“该日片段”的当地文本；更新时必须作用在原事件或
//       实例例外上，并保留抓取偏移，不能把片段当成新对象写回。
struct AgendaItem {
  AgendaSourceKind source_kind = AgendaSourceKind::kEvent;
  std::string source_id;
  std::string instance_key;
  std::string title;
  std::string day;  // 该片段所在日期 YYYY-MM-DD
  std::string start_local;
  std::string end_local;
  bool all_day = false;
  bool done = false;
  bool cancelled = false;
  bool writable = true;
  bool continues_before = false;  // 片段之前已有续段
  bool continues_after = false;   // 片段之后还有续段
  std::string category_id;
  std::string color;
  int start_minute = 0;  // 当日分钟数；全天项为 0
  int order = 0;         // 稳定排序键，写入后不再变化
};

struct AgendaResult {
  std::vector<AgendaItem> items;
  bool truncated = false;
  // 降级说明：时区无法换算、条目超上限等。界面必须能读到，不能静默。
  std::string warning;
};

// 功能：执行统一查询。
// 参数：calendar 为内容 v2 的日历部分；tasks/lists 为既有任务数据。
// 返回：按日期、全天优先、开始时刻、来源和稳定 ID 排序的条目。
AgendaResult QueryAgenda(const AgendaQuery& query, const CalendarContent& calendar,
                         const std::vector<Task>& tasks, const std::vector<TaskList>& lists);

// 功能：按日期统计未完成条目数；同一实例在同一天只计一次。
std::map<std::string, int> AgendaCountsByDate(const AgendaResult& result);

// 功能：取某一天的条目，保持 result 的原有顺序。
std::vector<const AgendaItem*> AgendaItemsForDate(const AgendaResult& result,
                                                  const std::string& day);

// 功能：按实例键查找条目；用于“打开原实例”和桌面组件的定位。
const AgendaItem* FindAgendaItem(const AgendaResult& result, const std::string& instance_key);

}  // namespace dw::content
