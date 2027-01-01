// 公历日期换算和日历布局。主要接口为 IsAsciiDigits、ParseDigits、DaysFromCivil。
#include "calendar/calendar_model.h"

#include <cmath>
#include <cstdio>
#include <ctime>

namespace dw::calendar {
namespace {

bool IsAsciiDigits(const std::string& text, size_t begin, size_t length) {
  if (begin + length > text.size()) return false;
  for (size_t i = begin; i < begin + length; ++i) {
    if (text[i] < '0' || text[i] > '9') return false;
  }
  return true;
}

int ParseDigits(const std::string& text, size_t begin, size_t length) {
  int value = 0;
  for (size_t i = begin; i < begin + length; ++i) {
    value = value * 10 + (text[i] - '0');
  }
  return value;
}

// Days since 1970-01-01 in the proleptic Gregorian calendar (Howard Hinnant's
// civil calendar algorithm). Pure integer math, no time zone involved.
int64_t DaysFromCivil(int year, int month, int day) {
  const int64_t y = static_cast<int64_t>(year) - (month <= 2 ? 1 : 0);
  const int64_t era = (y >= 0 ? y : y - 399) / 400;
  const int64_t yoe = y - era * 400;
  const int64_t doy = (153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1;
  const int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + doe - 719468;
}

Date CivilFromDays(int64_t z) {
  z += 719468;
  const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
  const int64_t doe = z - era * 146097;
  const int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  const int64_t y = yoe + era * 400;
  const int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  const int64_t mp = (5 * doy + 2) / 153;
  const int64_t d = doy - (153 * mp + 2) / 5 + 1;
  const int64_t m = mp + (mp < 10 ? 3 : -9);
  Date date;
  date.year = static_cast<int>(y + (m <= 2 ? 1 : 0));
  date.month = static_cast<int>(m);
  date.day = static_cast<int>(d);
  return date;
}

int PositiveModulo(int value, int modulus) {
  const int result = value % modulus;
  return result < 0 ? result + modulus : result;
}

}  // namespace

bool Date::valid() const {
  return year >= 1 && year <= 9999 && month >= 1 && month <= 12 && day >= 1 &&
         day <= DaysInMonth(year, month);
}

bool IsLeapYear(int year) {
  return (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
}

int DaysInMonth(int year, int month) {
  static const int kDays[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  if (month < 1 || month > 12) return 0;
  if (month == 2 && IsLeapYear(year)) return 29;
  return kDays[month - 1];
}

bool ParseDate(const std::string& text, Date* date) {
  if (!date) return false;
  if (text.size() != 10 || text[4] != '-' || text[7] != '-') return false;
  if (!IsAsciiDigits(text, 0, 4) || !IsAsciiDigits(text, 5, 2) ||
      !IsAsciiDigits(text, 8, 2)) {
    return false;
  }
  Date parsed;
  parsed.year = ParseDigits(text, 0, 4);
  parsed.month = ParseDigits(text, 5, 2);
  parsed.day = ParseDigits(text, 8, 2);
  if (!parsed.valid()) return false;
  *date = parsed;
  return true;
}

std::string FormatDate(const Date& date) {
  char buffer[32] = {};
  _snprintf_s(buffer, sizeof(buffer), _TRUNCATE, "%04d-%02d-%02d", date.year, date.month,
              date.day);
  return std::string(buffer);
}

int CompareDate(const Date& a, const Date& b) {
  if (a.year != b.year) return a.year < b.year ? -1 : 1;
  if (a.month != b.month) return a.month < b.month ? -1 : 1;
  if (a.day != b.day) return a.day < b.day ? -1 : 1;
  return 0;
}

bool SameDate(const Date& a, const Date& b) { return CompareDate(a, b) == 0; }

int DayOfWeekSunday(const Date& date) {
  const int64_t days = DaysFromCivil(date.year, date.month, date.day);
  return PositiveModulo(static_cast<int>(days + 4), 7);
}

int DayOfWeekMonday(const Date& date) {
  return PositiveModulo(DayOfWeekSunday(date) - 1 + 7, 7);
}

Date AddDays(const Date& date, int days) {
  const int64_t value = DaysFromCivil(date.year, date.month, date.day) + days;
  return CivilFromDays(value);
}

Date AddMonths(const Date& date, int months) {
  int total = date.year * 12 + (date.month - 1) + months;
  Date result;
  result.year = total / 12;
  result.month = total % 12 + 1;
  if (result.month <= 0) {
    result.month += 12;
    --result.year;
  }
  const int days = DaysInMonth(result.year, result.month);
  result.day = date.day > days ? days : date.day;
  return result;
}

Date FirstOfMonth(int year, int month) {
  Date date;
  date.year = year;
  date.month = month;
  date.day = 1;
  return date;
}

Date LocalDateFromUnixMs(int64_t unix_ms) {
  const std::time_t seconds = static_cast<std::time_t>(unix_ms / 1000);
  std::tm local{};
  if (localtime_s(&local, &seconds) != 0) return Date{1970, 1, 1};
  Date date;
  date.year = local.tm_year + 1900;
  date.month = local.tm_mon + 1;
  date.day = local.tm_mday;
  return date;
}

Date TodayLocal() {
  const std::time_t now = std::time(nullptr);
  std::tm local{};
  if (localtime_s(&local, &now) != 0) return Date{1970, 1, 1};
  Date date;
  date.year = local.tm_year + 1900;
  date.month = local.tm_mon + 1;
  date.day = local.tm_mday;
  return date;
}

int64_t MillisecondsUntilNextLocalMidnight(int64_t now_unix_ms) {
  const std::time_t seconds = static_cast<std::time_t>(now_unix_ms / 1000);
  std::tm local{};
  if (localtime_s(&local, &seconds) != 0) return 1000;
  local.tm_mday += 1;
  local.tm_hour = 0;
  local.tm_min = 0;
  local.tm_sec = 0;
  local.tm_isdst = -1;
  const std::time_t midnight = std::mktime(&local);
  if (midnight == static_cast<std::time_t>(-1)) return 60000;
  const int64_t delta = static_cast<int64_t>(midnight) * 1000 - now_unix_ms;
  return delta > 1000 ? delta : 60000;
}

MonthGrid BuildMonthGrid(int year, int month, WeekStart week_start, const Date& today,
                         const Date& selected,
                         const std::map<std::string, int>& open_counts) {
  MonthGrid grid;
  grid.year = year;
  grid.month = month;
  grid.week_start = week_start;
  grid.cells.reserve(42);
  const Date first = FirstOfMonth(year, month);
  int offset = 0;
  if (week_start == WeekStart::kMonday) {
    offset = DayOfWeekMonday(first);
  } else {
    offset = DayOfWeekSunday(first);
  }
  Date cursor = AddDays(first, -offset);
  for (int index = 0; index < 42; ++index) {
    MonthCell cell;
    cell.date = cursor;
    cell.in_month = cursor.year == year && cursor.month == month;
    cell.is_today = SameDate(cursor, today);
    cell.is_selected = SameDate(cursor, selected);
    const auto found = open_counts.find(FormatDate(cursor));
    cell.open_tasks = found == open_counts.end() ? 0 : found->second;
    grid.cells.push_back(cell);
    cursor = AddDays(cursor, 1);
  }
  return grid;
}

std::string MonthKey(int year, int month) {
  char buffer[32] = {};
  _snprintf_s(buffer, sizeof(buffer), _TRUNCATE, "%04d-%02d", year, month);
  return std::string(buffer);
}

}  // namespace dw::calendar
