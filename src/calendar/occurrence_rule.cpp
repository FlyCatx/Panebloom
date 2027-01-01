#include "calendar/occurrence_rule.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>

namespace dw::calendar {
namespace {

// 功能：公历日序号差。与 calendar_model.cpp 的 DaysFromCivil 使用同一算法，
// 这里单独实现是为了不扩大该文件的公开接口。
int64_t SerialDay(const Date& date) {
  int64_t y = date.year;
  const int64_t m = date.month;
  const int64_t d = date.day;
  y -= m <= 2 ? 1 : 0;
  const int64_t era = (y >= 0 ? y : y - 399) / 400;
  const int64_t yoe = y - era * 400;
  const int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  const int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + doe - 719468;
}

int DaysBetween(const Date& from, const Date& to) {
  return static_cast<int>(SerialDay(to) - SerialDay(from));
}

bool WeekdayMatches(const Recurrence& rule, const Date& start, const Date& day) {
  const int weekday = DayOfWeekSunday(day);
  if (rule.weekdays.empty()) return weekday == DayOfWeekSunday(start);
  return std::find(rule.weekdays.begin(), rule.weekdays.end(), weekday) != rule.weekdays.end();
}

// 功能：判断 day 与系列起点是否落在同一“间隔周”上。以周日为周界，与 42 格月历
// 的周日首列一致；周首日只影响显示，不改变重复语义。
bool IntervalWeekMatches(const Recurrence& rule, const Date& start, const Date& day) {
  const Date start_week = AddDays(start, -DayOfWeekSunday(start));
  const Date day_week = AddDays(day, -DayOfWeekSunday(day));
  const int weeks = DaysBetween(start_week, day_week) / 7;
  const int interval = std::max(rule.interval, 1);
  return weeks >= 0 && weeks % interval == 0;
}

// 功能：推进到下一个实例日。返回 false 表示规则无法再产生日期（如 2 月 30 日）。
bool AdvanceInstance(const Recurrence& rule, const Date& start, Date* current) {
  if (!current) return false;
  const int interval = std::clamp(rule.interval, 1, kMaxRecurrenceInterval);
  switch (rule.freq) {
    case RepeatFreq::kNone:
      return false;
    case RepeatFreq::kDaily:
      *current = AddDays(*current, interval);
      return true;
    case RepeatFreq::kWeekly: {
      Date cursor = *current;
      // 最多找 8 周，足以跨过间隔周里的任意星期组合。
      for (int guard = 0; guard < 7 * interval * 2; ++guard) {
        cursor = AddDays(cursor, 1);
        if (WeekdayMatches(rule, start, cursor) && IntervalWeekMatches(rule, start, cursor)) {
          *current = cursor;
          return true;
        }
      }
      return false;
    }
    case RepeatFreq::kMonthly: {
      // 以“当月 1 日”为锚做月份运算：AddMonths 会把 31 日夹成 2 月 28 日，
      // 若继续拿夹过的日期当锚点，31 日的系列会永久偏离原有日号。
      Date month_cursor = FirstOfMonth(current->year, current->month);
      for (int guard = 0; guard < 48; ++guard) {
        month_cursor = AddMonths(month_cursor, interval);
        if (DaysInMonth(month_cursor.year, month_cursor.month) < start.day) continue;
        Date candidate = month_cursor;
        candidate.day = start.day;
        *current = candidate;
        return true;
      }
      return false;
    }
    case RepeatFreq::kYearly: {
      // 2 月 29 日的年度系列只在闰年出现；平年整年跳过，不夹成 2 月 28 日。
      Date cursor = *current;
      for (int guard = 0; guard < 8; ++guard) {
        cursor.year += interval;
        cursor.month = start.month;
        cursor.day = start.day;
        if (cursor.valid()) {
          *current = cursor;
          return true;
        }
      }
      return false;
    }
  }
  return false;
}

bool ParseInt(const std::string& text, int min_value, int max_value, int* output) {
  if (text.empty()) return false;
  for (char c : text) {
    if (c < '0' || c > '9') return false;
  }
  const long value = std::strtol(text.c_str(), nullptr, 10);
  if (value < min_value || value > max_value) return false;
  if (output) *output = static_cast<int>(value);
  return true;
}

}  // namespace

bool ParseRecurrenceText(const std::string& text, Recurrence* rule) {
  if (!rule) return false;
  Recurrence parsed;
  std::string body = text;
  // 尾部修饰：;until=YYYY-MM-DD、;count=N，可同时出现。
  size_t semicolon = body.rfind(';');
  while (semicolon != std::string::npos) {
    const std::string tail = body.substr(semicolon + 1);
    body = body.substr(0, semicolon);
    if (tail.rfind("until=", 0) == 0) {
      Date until;
      if (!ParseDate(tail.substr(6), &until)) return false;
      parsed.until = tail.substr(6);
    } else if (tail.rfind("count=", 0) == 0) {
      int count = 0;
      if (!ParseInt(tail.substr(6), 1, kMaxRepeatCount, &count)) return false;
      parsed.count = count;
    } else {
      return false;
    }
    semicolon = body.rfind(';');
  }

  if (body.empty() || body == "none") {
    *rule = Recurrence{};
    return true;
  }

  const size_t first = body.find(':');
  if (first == std::string::npos) return false;
  const std::string freq = body.substr(0, first);
  std::string rest = body.substr(first + 1);
  std::string interval_text = rest;
  std::string weekdays_text;
  const size_t second = rest.find(':');
  if (second != std::string::npos) {
    interval_text = rest.substr(0, second);
    weekdays_text = rest.substr(second + 1);
  }
  if (!ParseInt(interval_text, 1, kMaxRecurrenceInterval, &parsed.interval)) return false;

  if (freq == "daily") {
    parsed.freq = RepeatFreq::kDaily;
  } else if (freq == "weekly") {
    parsed.freq = RepeatFreq::kWeekly;
  } else if (freq == "monthly") {
    parsed.freq = RepeatFreq::kMonthly;
  } else if (freq == "yearly") {
    parsed.freq = RepeatFreq::kYearly;
  } else {
    return false;
  }

  if (!weekdays_text.empty()) {
    if (parsed.freq != RepeatFreq::kWeekly) return false;
    size_t begin = 0;
    while (begin <= weekdays_text.size()) {
      const size_t comma = weekdays_text.find(',', begin);
      const std::string piece = weekdays_text.substr(
          begin, comma == std::string::npos ? std::string::npos : comma - begin);
      int weekday = 0;
      if (!ParseInt(piece, 0, 6, &weekday)) return false;
      if (std::find(parsed.weekdays.begin(), parsed.weekdays.end(), weekday) ==
          parsed.weekdays.end()) {
        parsed.weekdays.push_back(weekday);
      }
      if (comma == std::string::npos) break;
      begin = comma + 1;
    }
    std::sort(parsed.weekdays.begin(), parsed.weekdays.end());
  }

  *rule = parsed;
  return true;
}

std::string FormatRecurrenceText(const Recurrence& rule) {
  if (rule.none()) return std::string();
  std::string text;
  switch (rule.freq) {
    case RepeatFreq::kDaily:
      text = "daily";
      break;
    case RepeatFreq::kWeekly:
      text = "weekly";
      break;
    case RepeatFreq::kMonthly:
      text = "monthly";
      break;
    case RepeatFreq::kYearly:
      text = "yearly";
      break;
    case RepeatFreq::kNone:
      return std::string();
  }
  char buffer[64] = {};
  _snprintf_s(buffer, sizeof(buffer), _TRUNCATE, ":%d", std::max(rule.interval, 1));
  text += buffer;
  if (rule.freq == RepeatFreq::kWeekly && !rule.weekdays.empty()) {
    text += ':';
    for (size_t i = 0; i < rule.weekdays.size(); ++i) {
      if (i) text += ',';
      text += std::to_string(rule.weekdays[i]);
    }
  }
  if (!rule.until.empty()) text += ";until=" + rule.until;
  if (rule.count > 0) text += ";count=" + std::to_string(rule.count);
  return text;
}

bool OccursOn(const Recurrence& rule, const Date& series_start, const Date& day) {
  if (!series_start.valid() || !day.valid()) return false;
  if (CompareDate(day, series_start) < 0) return false;
  if (!rule.until.empty()) {
    Date until;
    if (ParseDate(rule.until, &until) && CompareDate(day, until) > 0) return false;
  }
  if (rule.none()) return SameDate(day, series_start);

  const int interval = std::max(rule.interval, 1);
  switch (rule.freq) {
    case RepeatFreq::kNone:
      return false;
    case RepeatFreq::kDaily:
      if (DaysBetween(series_start, day) % interval != 0) return false;
      break;
    case RepeatFreq::kWeekly:
      if (!WeekdayMatches(rule, series_start, day)) return false;
      if (!IntervalWeekMatches(rule, series_start, day)) return false;
      break;
    case RepeatFreq::kMonthly: {
      const int months =
          (day.year - series_start.year) * 12 + (day.month - series_start.month);
      if (months < 0 || months % interval != 0) return false;
      if (day.day != series_start.day) return false;
      break;
    }
    case RepeatFreq::kYearly: {
      const int years = day.year - series_start.year;
      if (years < 0 || years % interval != 0) return false;
      if (day.month != series_start.month || day.day != series_start.day) return false;
      break;
    }
  }

  if (rule.count > 0) {
    // 次数上限按实例序号判断。超过上限即视为不再出现，最多数到上限为止。
    Date cursor = series_start;
    int ordinal = 1;
    while (!SameDate(cursor, day) && ordinal <= std::min(rule.count, kMaxRepeatCount)) {
      if (!AdvanceInstance(rule, series_start, &cursor)) return false;
      ++ordinal;
      if (CompareDate(cursor, day) > 0) return false;
    }
    if (ordinal > rule.count) return false;
  }
  return true;
}

std::vector<Date> ExpandRecurrence(const Recurrence& rule, const Date& series_start,
                                   const Date& range_start, const Date& range_end_exclusive,
                                   size_t limit, bool* truncated) {
  if (truncated) *truncated = false;
  std::vector<Date> dates;
  if (!series_start.valid() || !range_start.valid() || !range_end_exclusive.valid()) return dates;
  if (CompareDate(range_start, range_end_exclusive) >= 0) return dates;
  if (limit == 0) limit = 1;

  Date until;
  const bool has_until = !rule.until.empty() && ParseDate(rule.until, &until);

  if (rule.none()) {
    if (CompareDate(series_start, range_start) >= 0 &&
        CompareDate(series_start, range_end_exclusive) < 0) {
      dates.push_back(series_start);
    }
    return dates;
  }

  // 从系列起点顺序推进：次数上限需要正确的实例序号，跳算是不可靠的。
  Date cursor = series_start;
  int ordinal = 1;
  constexpr int kMaxIterations = 200000;
  for (int iteration = 0; iteration < kMaxIterations; ++iteration) {
    if (CompareDate(cursor, range_end_exclusive) >= 0) break;
    if (rule.count > 0 && ordinal > rule.count) break;
    if (has_until && CompareDate(cursor, until) > 0) break;
    if (CompareDate(cursor, range_start) >= 0) {
      if (dates.size() >= limit) {
        if (truncated) *truncated = true;
        break;
      }
      dates.push_back(cursor);
    }
    if (rule.count > 0 && ordinal >= rule.count) break;
    if (!AdvanceInstance(rule, series_start, &cursor)) break;
    ++ordinal;
  }
  return dates;
}

bool NextOccurrence(const Recurrence& rule, const Date& series_start, const Date& after,
                    Date* date) {
  if (!date || !series_start.valid() || !after.valid()) return false;
  if (rule.none()) {
    if (CompareDate(series_start, after) > 0) {
      *date = series_start;
      return true;
    }
    return false;
  }
  Date cursor = series_start;
  constexpr int kMaxIterations = 200000;
  for (int iteration = 0; iteration < kMaxIterations; ++iteration) {
    if (CompareDate(cursor, after) > 0) {
      if (!rule.until.empty()) {
        Date until;
        if (ParseDate(rule.until, &until) && CompareDate(cursor, until) > 0) return false;
      }
      if (rule.count > 0 && iteration + 1 > rule.count) return false;
      *date = cursor;
      return true;
    }
    if (!AdvanceInstance(rule, series_start, &cursor)) return false;
  }
  return false;
}

int ShiftOccurrenceDate(const Date& from, const Date& to) { return DaysBetween(from, to); }

}  // namespace dw::calendar
