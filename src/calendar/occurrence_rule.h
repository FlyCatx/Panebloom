// 重复日程的日期推算。主要接口为 ParseRecurrenceText、FormatRecurrenceText、OccursOn。
#pragma once

#include <cstddef>
#include <string>
#include <vector>

#include "calendar/calendar_model.h"

namespace dw::calendar {

inline constexpr int kMaxRecurrenceInterval = 999;
inline constexpr int kMaxRepeatCount = 9999;

enum class RepeatFreq { kNone, kDaily, kWeekly, kMonthly, kYearly };

// 功能：重复规则。周重复的 weekdays 为 0=周日..6=周六；为空时取起点当日星期。
// until 为空表示不设结束日；count=0 表示不设次数上限，两者都空即无限重复。
struct Recurrence {
  RepeatFreq freq = RepeatFreq::kNone;
  int interval = 1;
  std::vector<int> weekdays;
  std::string until;  // YYYY-MM-DD，含当日
  int count = 0;

  bool none() const { return freq == RepeatFreq::kNone || interval <= 0; }
};

// 功能：解析紧凑文本规则，供组件 settings_json 的旧 events 数组使用。
// 语法：daily:1 ｜ weekly:2:1,3,5[;until=YYYY-MM-DD][;count=N] ｜ monthly:1 ｜ yearly:1
// 返回：空文本视为不重复并返回 true；格式错误返回 false 且不修改 *rule。
bool ParseRecurrenceText(const std::string& text, Recurrence* rule);
std::string FormatRecurrenceText(const Recurrence& rule);

// 功能：判断 day 是否为该系列的实例日。
// 说明：只看日历日，不判断是否有例外或任务完成状态；例外由内容层叠加。
// 参数：series_start 为系列第一次的当地日期。
bool OccursOn(const Recurrence& rule, const Date& series_start, const Date& day);

// 功能：在 [range_start, range_end_exclusive) 内展开实例日。
// 参数：limit 为最多返回的实例数，达到上限时 *truncated=true。
// 返回：按日期升序；不重复、不含系列起点之前的日期。
std::vector<Date> ExpandRecurrence(const Recurrence& rule, const Date& series_start,
                                   const Date& range_start, const Date& range_end_exclusive,
                                   size_t limit, bool* truncated);

// 功能：返回严格晚于 after 的第一个实例日。
// 返回：无更多实例时 *found=false，date 保持不变。
bool NextOccurrence(const Recurrence& rule, const Date& series_start, const Date& after,
                    Date* date);

// 功能：把一次实例从 from 移到 to，返回天数偏移。
// 说明：调用方用它换算新的当地起点，实例键仍保留原始值。
int ShiftOccurrenceDate(const Date& from, const Date& to);

}  // namespace dw::calendar
