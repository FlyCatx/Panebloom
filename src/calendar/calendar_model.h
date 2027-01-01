// 公历日期换算和日历布局。主要接口为 IsLeapYear、DaysInMonth、ParseDate。
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace dw::calendar {

struct Date {
  int year = 0;
  int month = 0;
  int day = 0;

  bool valid() const;
};

bool IsLeapYear(int year);
int DaysInMonth(int year, int month);

// Strict YYYY-MM-DD parser: ASCII digits only, valid Gregorian date, no time
// zone conversion and no time-of-day component.
bool ParseDate(const std::string& text, Date* date);
std::string FormatDate(const Date& date);

int CompareDate(const Date& a, const Date& b);
bool SameDate(const Date& a, const Date& b);

// 0 = Sunday .. 6 = Saturday.
int DayOfWeekSunday(const Date& date);
// 0 = Monday .. 6 = Sunday.
int DayOfWeekMonday(const Date& date);

Date AddDays(const Date& date, int days);
Date AddMonths(const Date& date, int months);
Date FirstOfMonth(int year, int month);

Date TodayLocal();
Date LocalDateFromUnixMs(int64_t unix_ms);
int64_t MillisecondsUntilNextLocalMidnight(int64_t now_unix_ms);

enum class WeekStart { kMonday, kSunday };

struct MonthCell {
  Date date;
  bool in_month = false;
  bool is_today = false;
  bool is_selected = false;
  int open_tasks = 0;
};

struct MonthGrid {
  int year = 0;
  int month = 0;
  WeekStart week_start = WeekStart::kMonday;
  std::vector<MonthCell> cells;  // 42 cells, six rows of seven

  int weekdays() const { return 7; }
  int rows() const { return 6; }
};

// Builds a stable 6x7 grid. Task counts are keyed by YYYY-MM-DD and only
// annotate dates; the grid never creates or duplicates task data.
MonthGrid BuildMonthGrid(int year, int month, WeekStart week_start, const Date& today,
                         const Date& selected,
                         const std::map<std::string, int>& open_counts);

// Localized month/week title helper inputs; formatting itself is done by the UI.
std::string MonthKey(int year, int month);

}  // namespace dw::calendar
