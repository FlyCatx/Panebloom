#include "support/test_harness.h"

#include <string>

#include "calendar/calendar_model.h"

using namespace dw::calendar;
using namespace test;

namespace {

Date D(int year, int month, int day) {
  Date date;
  date.year = year;
  date.month = month;
  date.day = day;
  return date;
}

}  // namespace

TEST_CASE(CalendarLeapYearRules) {
  CHECK(IsLeapYear(2024));
  CHECK(!IsLeapYear(2025));
  CHECK(IsLeapYear(2000));
  CHECK(!IsLeapYear(2100));
  CHECK(!IsLeapYear(1900));
  CHECK_EQ(DaysInMonth(2024, 2), 29);
  CHECK_EQ(DaysInMonth(2025, 2), 28);
  CHECK_EQ(DaysInMonth(2000, 2), 29);
  CHECK_EQ(DaysInMonth(2100, 2), 28);
  CHECK_EQ(DaysInMonth(2024, 12), 31);
  CHECK_EQ(DaysInMonth(2024, 13), 0);
}

TEST_CASE(CalendarGridFebruary2024MondayStart) {
  const MonthGrid grid =
      BuildMonthGrid(2024, 2, WeekStart::kMonday, D(2024, 2, 14), D(2024, 2, 14), {});
  CHECK_EQ(grid.cells.size(), static_cast<size_t>(42));
  CHECK_EQ(FormatDate(grid.cells[0].date), std::string("2024-01-29"));
  CHECK_EQ(FormatDate(grid.cells[3].date), std::string("2024-02-01"));
  CHECK(!grid.cells[0].in_month);
  CHECK(grid.cells[3].in_month);
  CHECK(grid.cells[16].is_today);
  CHECK(grid.cells[16].is_selected);
  CHECK(!grid.cells[3].is_today);
  CHECK_EQ(FormatDate(grid.cells[32].date), std::string("2024-03-01"));
  CHECK_EQ(DayOfWeekMonday(D(2024, 2, 1)), 3);
}

TEST_CASE(CalendarGridFebruary2025AndCrossYear) {
  const MonthGrid grid =
      BuildMonthGrid(2025, 2, WeekStart::kMonday, D(2025, 2, 1), D(2025, 2, 1), {});
  CHECK_EQ(FormatDate(grid.cells[0].date), std::string("2025-01-27"));
  CHECK_EQ(FormatDate(grid.cells[5].date), std::string("2025-02-01"));
  CHECK_EQ(FormatDate(grid.cells[5].date), std::string("2025-02-01"));
  CHECK_EQ(DaysInMonth(2025, 2), 28);
  const MonthGrid december =
      BuildMonthGrid(2023, 12, WeekStart::kMonday, D(2023, 12, 31), D(2023, 12, 31), {});
  CHECK_EQ(FormatDate(december.cells[41].date), std::string("2024-01-07"));
  const MonthGrid january =
      BuildMonthGrid(2024, 1, WeekStart::kMonday, D(2024, 1, 1), D(2024, 1, 1), {});
  CHECK_EQ(FormatDate(january.cells[0].date), std::string("2024-01-01"));
}

TEST_CASE(CalendarWeekStartSundayVersusMonday) {
  const Date first = D(2024, 9, 1);  // Sunday
  const MonthGrid monday = BuildMonthGrid(2024, 9, WeekStart::kMonday, first, first, {});
  const MonthGrid sunday = BuildMonthGrid(2024, 9, WeekStart::kSunday, first, first, {});
  CHECK_EQ(FormatDate(monday.cells[0].date), std::string("2024-08-26"));
  CHECK_EQ(FormatDate(sunday.cells[0].date), std::string("2024-09-01"));
  CHECK_EQ(FormatDate(sunday.cells[1].date), std::string("2024-09-02"));
  CHECK_EQ(monday.cells[0].open_tasks, 0);
}

TEST_CASE(CalendarTaskCountsAreOnlyAnnotations) {
  std::map<std::string, int> counts;
  counts["2024-02-29"] = 3;
  const MonthGrid grid = BuildMonthGrid(2024, 2, WeekStart::kMonday, D(2024, 2, 1),
                                        D(2024, 2, 1), counts);
  bool found = false;
  for (const auto& cell : grid.cells) {
    if (FormatDate(cell.date) == "2024-02-29") {
      found = true;
      CHECK_EQ(cell.open_tasks, 3);
    }
  }
  CHECK(found);
  CHECK_EQ(counts.size(), static_cast<size_t>(1));
}

TEST_CASE(CalendarStrictDateParsing) {
  Date date;
  CHECK(ParseDate("2024-02-29", &date));
  CHECK_EQ(FormatDate(date), std::string("2024-02-29"));
  CHECK(!ParseDate("2023-02-29", &date));
  CHECK(!ParseDate("2024-13-01", &date));
  CHECK(!ParseDate("2024-00-01", &date));
  CHECK(!ParseDate("2024-04-31", &date));
  CHECK(!ParseDate("2024-1-01", &date));
  CHECK(!ParseDate("2024-01-01T00:00:00Z", &date));
  CHECK(!ParseDate(" 2024-01-01", &date));
  CHECK(!ParseDate("", &date));
}

TEST_CASE(CalendarAddMonthsAndDaysClamp) {
  CHECK_EQ(FormatDate(AddMonths(D(2024, 1, 31), 1)), std::string("2024-02-29"));
  CHECK_EQ(FormatDate(AddMonths(D(2023, 1, 31), 1)), std::string("2023-02-28"));
  CHECK_EQ(FormatDate(AddMonths(D(2024, 12, 31), 1)), std::string("2025-01-31"));
  CHECK_EQ(FormatDate(AddMonths(D(2024, 1, 15), -1)), std::string("2023-12-15"));
  CHECK_EQ(FormatDate(AddDays(D(2024, 2, 28), 1)), std::string("2024-02-29"));
  CHECK_EQ(FormatDate(AddDays(D(2025, 2, 28), 1)), std::string("2025-03-01"));
  CHECK(CompareDate(D(2024, 1, 1), D(2024, 1, 2)) < 0);
  CHECK(SameDate(D(2024, 1, 1), D(2024, 1, 1)));
}

TEST_CASE(CalendarLocalDateAndMidnightDeadline) {
  const int64_t now = 1792588408000;  // 2026-10-21 local time on the test machine
  const Date date = LocalDateFromUnixMs(now);
  CHECK(date.valid());
  CHECK_EQ(date.year, 2026);
  const int64_t remaining = MillisecondsUntilNextLocalMidnight(now);
  CHECK(remaining > 0);
  CHECK(remaining <= 26 * 60 * 60 * 1000);
  const Date today = TodayLocal();
  CHECK(today.valid());
  CHECK(!MonthKey(2026, 10).empty());
}
