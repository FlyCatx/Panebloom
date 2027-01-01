// 按日期查询日程与任务。主要接口为 FormatHourMinute、JoinDateTime、ParseStartText。
#include "i18n/localization.h"
#include "content/agenda_query.h"

#include <algorithm>
#include <cstdio>

namespace dw::content {
namespace {

std::string FormatHourMinute(int minute) {
  char buffer[8] = {};
  _snprintf_s(buffer, sizeof(buffer), _TRUNCATE, "%02d:%02d", minute / 60, minute % 60);
  return std::string(buffer);
}

std::string JoinDateTime(const calendar::Date& date, int minute) {
  return calendar::FormatDate(date) + " " + FormatHourMinute(minute);
}

// 功能：解析 "YYYY-MM-DD HH:MM" 或 "YYYY-MM-DD"。失败时不修改输出。
bool ParseStartText(const std::string& text, calendar::Date* date, int* minute) {
  if (!date || !minute) return false;
  if (text.size() < 10) return false;
  if (!calendar::ParseDate(text.substr(0, 10), date)) return false;
  *minute = 0;
  if (text.size() >= 16 && (text[10] == ' ' || text[10] == 'T') && text[13] == ':') {
    const int hour = (text[11] - '0') * 10 + (text[12] - '0');
    const int minutes = (text[14] - '0') * 10 + (text[15] - '0');
    if (text[11] < '0' || text[11] > '9' || text[12] < '0' || text[12] > '9' ||
        text[14] < '0' || text[14] > '9' || text[15] < '0' || text[15] > '9') {
      return false;
    }
    if (hour > 23 || minutes > 59) return false;
    *minute = hour * 60 + minutes;
  }
  return true;
}

bool CategoryVisible(const AgendaQuery& query, const CalendarContent& calendar,
                     const std::string& category_id) {
  if (!query.category_ids.empty()) {
    return std::find(query.category_ids.begin(), query.category_ids.end(), category_id) !=
           query.category_ids.end();
  }
  if (query.include_hidden_categories) return true;
  const CalendarCategory* category = calendar.FindCategory(category_id);
  return !category || category->visible;
}

bool CategoryWritable(const CalendarContent& calendar, const std::string& category_id) {
  const CalendarCategory* category = calendar.FindCategory(category_id);
  return !category || category->writable;
}

std::string CategoryColor(const CalendarContent& calendar, const std::string& category_id) {
  const CalendarCategory* category = calendar.FindCategory(category_id);
  return category ? category->color : std::string();
}

// 功能：计算一次实例的有效起止。例外只覆盖起点文本，时长沿用原事件。
struct OccurrenceSpan {
  calendar::Date start_date;
  int start_minute = 0;
  calendar::Date end_date;
  int end_minute = 0;
};

// 参数：occurrence_date 为该实例在系列中的当地日期；例外按此实例单独查询，
//       不能把整条系列的例外套到每个实例上。
OccurrenceSpan ResolveOccurrence(const LocalSpan& span, const calendar::Date& occurrence_date,
                                 const EventException* exception) {
  OccurrenceSpan result;
  result.start_date = occurrence_date;
  result.start_minute = span.start_minute;
  // 时长按原事件推算，移动某次不改变时长。
  const int duration = calendar::ShiftOccurrenceDate(span.start_date, span.end_date) * 1440 +
                       (span.end_minute - span.start_minute);
  if (exception && !exception->override_start_local.empty()) {
    calendar::Date overridden_date;
    int overridden_minute = 0;
    if (ParseStartText(exception->override_start_local, &overridden_date, &overridden_minute)) {
      result.start_date = overridden_date;
      result.start_minute = overridden_minute;
    }
  }
  const int total = result.start_minute + duration;
  result.end_date = calendar::AddDays(result.start_date, total / 1440);
  result.end_minute = total % 1440;
  return result;
}

void AppendEventSlices(const AgendaQuery& query, const CalendarContent& calendar,
                       const Event& event, const calendar::Date& range_start,
                       const calendar::Date& range_end, size_t limit, AgendaResult* result) {
  const LocalSpan span = EventLocalSpan(event);
  if (!span.valid) {
    result->warning = i18n::T(i18n::S::kAgendaQuerySkippedEventsWithInvalidTimes);
    return;
  }
  if (!event.zone_id.empty() && event.zone_id != "local" && query.display_zone.empty()) {
    // 0.9.6 只做本地区换算；带显式时区的事件在 0.9.8 接入 ClockRules 后精确换算。
    result->warning = i18n::T(i18n::S::kAgendaQueryShowingZonedEventsInLocal);
  }

  std::vector<calendar::Date> occurrences;
  if (event.repeat.none()) {
    occurrences.push_back(span.start_date);
  } else {
    bool truncated = false;
    const int span_days = calendar::ShiftOccurrenceDate(span.start_date, span.end_date);
    occurrences = calendar::ExpandRecurrence(event.repeat, span.start_date,
                                             calendar::AddDays(range_start, -span_days),
                                             range_end, limit, &truncated);
    if (truncated) result->truncated = true;
    for (const auto& ex : calendar.exceptions) {
      if (ex.series_id != event.id || ex.override_start_local.empty()) continue;
      calendar::Date original;
      if (calendar::ParseDate(ex.original_local_start.substr(0,10), &original) &&
          std::none_of(occurrences.begin(), occurrences.end(), [&](const auto& date) {
            return calendar::SameDate(original,date);
          })) occurrences.push_back(original);
    }
  }

  for (const calendar::Date& occurrence : occurrences) {
    // 实例键的原始起点按“该实例在原系列中的当地时刻”生成；移动过的实例也保留原键。
    const std::string original_start = JoinDateTime(occurrence, span.start_minute);
    const EventException* exception = calendar.FindException(event.id, original_start);
    if (exception && exception->cancelled) continue;

    const OccurrenceSpan resolved = ResolveOccurrence(span, occurrence, exception);
    const std::string title = exception && !exception->override_title.empty()
                                  ? exception->override_title
                                  : event.title;
    const bool done = exception ? exception->done : false;
    if (done && !query.include_done) continue;
    const bool writable = CategoryWritable(calendar, event.calendar_id);
    const std::string instance_key = event.id + "@" + original_start;

    if (event.all_day) {
      // 全天事件按日期区间保存：end 为不含端，逐日切片共用原实例键前缀。
      calendar::Date cursor = resolved.start_date;
      while (calendar::CompareDate(cursor, resolved.end_date) < 0) {
        if (calendar::CompareDate(cursor, range_start) >= 0 &&
            calendar::CompareDate(cursor, range_end) < 0) {
          if (result->items.size() >= limit) {
            result->truncated = true;
            return;
          }
          AgendaItem item;
          item.source_kind = AgendaSourceKind::kEvent;
          item.source_id = event.id;
          item.instance_key = instance_key + "#" + calendar::FormatDate(cursor);
          item.title = title;
          item.day = calendar::FormatDate(cursor);
          item.start_local = item.day;
          item.end_local = calendar::FormatDate(calendar::AddDays(cursor, 1));
          item.all_day = true;
          item.done = done;
          item.writable = writable;
          item.continues_before = calendar::CompareDate(cursor, resolved.start_date) > 0;
          item.continues_after =
              calendar::CompareDate(calendar::AddDays(cursor, 1), resolved.end_date) < 0;
          item.category_id = event.calendar_id;
          item.color = CategoryColor(calendar, event.calendar_id);
          result->items.push_back(std::move(item));
        }
        cursor = calendar::AddDays(cursor, 1);
      }
      continue;
    }

    // 定时事件跨日时按日切片；结束恰为零点不占次日。
    calendar::Date day = resolved.start_date;
    while (calendar::CompareDate(day, resolved.end_date) <= 0) {
      const bool is_first = calendar::SameDate(day, resolved.start_date);
      const bool is_last = calendar::SameDate(day, resolved.end_date);
      const int from = is_first ? resolved.start_minute : 0;
      const int to = is_last ? resolved.end_minute : 1440;
      if (to > from && calendar::CompareDate(day, range_start) >= 0 &&
          calendar::CompareDate(day, range_end) < 0) {
        if (result->items.size() >= limit) {
          result->truncated = true;
          return;
        }
        AgendaItem item;
        item.source_kind = AgendaSourceKind::kEvent;
        item.source_id = event.id;
        item.instance_key = instance_key + "#" + calendar::FormatDate(day);
        item.title = title;
        item.day = calendar::FormatDate(day);
        item.start_local = JoinDateTime(day, from);
        item.end_local = to == 1440 ? JoinDateTime(calendar::AddDays(day, 1), 0) : JoinDateTime(day, to);
        item.all_day = false;
        item.done = done;
        item.writable = writable;
        item.continues_before = !is_first;
        item.continues_after = !is_last;
        item.category_id = event.calendar_id;
        item.color = CategoryColor(calendar, event.calendar_id);
        item.start_minute = from;
        result->items.push_back(std::move(item));
      }
      if (is_last) break;
      day = calendar::AddDays(day, 1);
    }
  }
}

}  // namespace

AgendaResult QueryAgenda(const AgendaQuery& query, const CalendarContent& calendar,
                         const std::vector<Task>& tasks, const std::vector<TaskList>& lists) {
  AgendaResult result;
  calendar::Date range_start;
  calendar::Date range_end;
  if (!calendar::ParseDate(query.start_date, &range_start) ||
      !calendar::ParseDate(query.end_exclusive, &range_end) ||
      calendar::CompareDate(range_start, range_end) >= 0) {
    result.warning = i18n::T(i18n::S::kAgendaQueryInvalidDateRange);
    return result;
  }
  const size_t limit = query.limit > 0 ? query.limit : 512;
  (void)lists;  // 清单名不参与投影；过滤只看 list_ids。

  for (const Event& event : calendar.events) {
    if (!CategoryVisible(query, calendar, event.calendar_id)) continue;
    AppendEventSlices(query, calendar, event, range_start, range_end, limit, &result);
  }

  // 任务只做投影：due_date 是当日截止点，没有时刻的任务进入全天区。
  const auto list_allowed = [&](const std::string& list_id) {
    return query.list_ids.empty() ||
           std::find(query.list_ids.begin(), query.list_ids.end(), list_id) !=
               query.list_ids.end();
  };
  for (const Task& task : tasks) {
    if (task.due_date.empty()) continue;
    if (!list_allowed(task.list_id)) continue;
    if (task.done && !query.include_done) continue;
    calendar::Date due;
    if (!calendar::ParseDate(task.due_date, &due)) continue;
    if (calendar::CompareDate(due, range_start) < 0) continue;
    if (calendar::CompareDate(due, range_end) >= 0) continue;
    if (result.items.size() >= limit) {
      result.truncated = true;
      break;
    }
    AgendaItem item;
    item.source_kind = AgendaSourceKind::kTask;
    item.source_id = task.id;
    item.instance_key = "task:" + task.id + "@" + task.due_date;
    item.title = task.title;
    item.day = task.due_date;
    item.start_local = task.due_date;
    item.end_local = calendar::FormatDate(calendar::AddDays(due, 1));
    item.all_day = true;
    item.done = task.done;
    item.writable = true;
    item.start_minute = 1440;  // 全天任务排在同日定时事件之后
    if (!task.due_time.empty()) {
      item.all_day = false;
      item.start_local += " " + task.due_time;
      item.end_local = item.start_local;
      item.start_minute = std::stoi(task.due_time.substr(0, 2)) * 60 + std::stoi(task.due_time.substr(3));
    }
    item.category_id = task.list_id;
    result.items.push_back(std::move(item));
  }

  std::stable_sort(result.items.begin(), result.items.end(),
                   [](const AgendaItem& a, const AgendaItem& b) {
                     if (a.day != b.day) return a.day < b.day;
                     if (a.all_day != b.all_day) return a.all_day;
                     if (a.start_minute != b.start_minute) return a.start_minute < b.start_minute;
                     if (a.source_kind != b.source_kind) return a.source_kind < b.source_kind;
                     return a.instance_key < b.instance_key;
                   });
  for (size_t i = 0; i < result.items.size(); ++i) {
    result.items[i].order = static_cast<int>(i);
  }
  return result;
}

std::map<std::string, int> AgendaCountsByDate(const AgendaResult& result) {
  // 同日同实例只计一次：跨日事件的两个片段不会把计数翻倍。
  std::map<std::string, std::map<std::string, bool>> per_day;
  for (const AgendaItem& item : result.items) {
    if (item.cancelled) continue;
    per_day[item.day][item.instance_key] = item.done;
  }
  std::map<std::string, int> counts;
  for (const auto& day : per_day) {
    int open = 0;
    for (const auto& instance : day.second) {
      if (!instance.second) ++open;
    }
    counts[day.first] = open;
  }
  return counts;
}

std::vector<const AgendaItem*> AgendaItemsForDate(const AgendaResult& result,
                                                  const std::string& day) {
  std::vector<const AgendaItem*> items;
  for (const AgendaItem& item : result.items) {
    if (item.day == day) items.push_back(&item);
  }
  return items;
}

const AgendaItem* FindAgendaItem(const AgendaResult& result, const std::string& instance_key) {
  for (const AgendaItem& item : result.items) {
    if (item.instance_key == instance_key) return &item;
  }
  return nullptr;
}

}  // namespace dw::content
