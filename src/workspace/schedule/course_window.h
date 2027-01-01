// 课程工作区：UI 线程维护课表视图，日历库拥有课程与提醒。
#pragma once
#include "workspace/schedule/course_sheet.h"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <functional>
#include <set>
#include <map>
#include <shlobj.h>

#include "common/strings.h"
#include "content/agenda_query.h"
#include "ui/ui_standard.h"
#include "workspace/shared/input_dialog.h"
#include "workspace/shared/workspace_rail.h"
#include "workspace/shared/workspace_window.h"

namespace dw::app {
// A timetable is a calendar category. Only presentation preferences live
// outside Store.
class CourseWindow final : public WorkspaceWindow {
  using Date = calendar::Date;
  using R = ui::RectF;
  using Fn = std::function<void()>;
  content::Store &store;
  std::filesystem::path ini;
  Fn changed;
  std::function<void(std::string)> edit;
  std::vector<std::pair<R, Fn>> hits;
  ui_standard::SidebarMotion slide;
  bool expanded = true, weekend = true;
  int scroll = 0;
  Date monday{}, first{};
  int weeks = 18;
  std::string active;
  std::map<std::string,std::wstring> termLabels;
  int hovered=-1;
  content::AgendaResult agenda;
  static Date Monday(Date d) {
    return calendar::AddDays(d, -calendar::DayOfWeekMonday(d));
  }
  std::wstring Read(const wchar_t *k, const wchar_t *def) const {
    wchar_t s[128]{};
    GetPrivateProfileStringW(Utf8ToUtf16(active).c_str(), k, def, s, 128,
                             ini.c_str());
    return s;
  }
  void Warn(const std::wstring &s) {
    ShowAlert(hwnd(), s.c_str(), i18n::TW(i18n::S::kTypeTimetable), MB_OK | MB_ICONWARNING);
  }
  bool Accept(const content::Result &r) {
    if (!r.ok()) {
      Warn(Utf8ToUtf16(r.message));
      return false;
    }
    changed();
    return true;
  }
  void Select(const std::string &id) {
    active = id;
    vertical = 0;
    LoadPeriods();
    if (!calendar::ParseDate(Utf16ToUtf8(Read(L"first", L"")), &first)) {
      first = Monday(calendar::TodayLocal());
      Write(L"first", Utf8ToUtf16(calendar::FormatDate(first)));
    }
    weeks = std::clamp(_wtoi(Read(L"weeks", L"18").c_str()), 1, 60);
    weekend = Read(L"weekend", L"1") == L"1";
    Refresh();
  }
  void Settings(bool create) {
    const auto *cat = store.calendar().FindCategory(active);
    if (!cat)
      create = true;
    std::vector<InputField> f{
        {i18n::TW(i18n::S::kCourseTimetableName), create ? i18n::TW(i18n::S::kCourseNewTimetable) : Utf8ToUtf16(cat->name)},
        {i18n::TW(i18n::S::kCourseStartDate), Utf8ToUtf16(calendar::FormatDate(first))},
        {i18n::TW(i18n::S::kCourseTermLength), std::to_wstring(weeks)},
        {i18n::TW(i18n::S::kCourseShowWeekends), weekend ? i18n::TW(i18n::S::kInputDialogYes) : i18n::TW(i18n::S::kInputDialogNo), false, {i18n::TW(i18n::S::kInputDialogYes), i18n::TW(i18n::S::kInputDialogNo)}}};
    Date selected = create ? Monday(calendar::TodayLocal()) : first;
    for (;;) {
      CourseSheet sheet;
      if (!sheet.Run(*this, create ? i18n::TW(i18n::S::kCourseCreateTimetable) : i18n::TW(i18n::S::kCourseSettings), 320,
                     [&](CourseSheet &s) {
                       s.Text(i18n::TW(i18n::S::kCourseTimetableName), f[0].value, i18n::TW(i18n::S::kCourseRequired));
                       s.Row(i18n::TW(i18n::S::kCourseTermStart),
                             Utf8ToUtf16(calendar::FormatDate(selected)) +
                                 L"  ›",
                             [&] { sheet.Date(selected); });
                       s.Row(i18n::TW(i18n::S::kCourseTermLength), f[2].value + i18n::TW(i18n::S::kCourseWeeks) + L"  ›", [&] {
                         std::vector<std::wstring> list;
                         for (int i = 1; i <= 60; ++i)
                           list.push_back(std::to_wstring(i) + i18n::TW(i18n::S::kCourseWeeks));
                         int i = PickItem(sheet.hwnd(), i18n::TW(i18n::S::kCourseTermLength), list);
                         if (i >= 0)
                           f[2].value = std::to_wstring(i + 1);
                       });
                       s.Row(i18n::TW(i18n::S::kCourseShowWeekends), f[3].value, [&] {
                         f[3].value = f[3].value == i18n::TW(i18n::S::kInputDialogYes) ? i18n::TW(i18n::S::kInputDialogNo) : i18n::TW(i18n::S::kInputDialogYes);
                       });
                     }))
        return;
      f[1].value = Utf8ToUtf16(calendar::FormatDate(selected));
      Date date{};
      int n = _wtoi(f[2].value.c_str());
      if (!calendar::ParseDate(Utf16ToUtf8(f[1].value), &date) || n < 1 ||
          n > 60 || f[0].value.empty()) {
        Warn(i18n::TW(i18n::S::kCourseEnterANameAYyyyMm));
        continue;
      }
      auto name = Utf16ToUtf8(f[0].value);
      if (create) {
        std::string id;
        if (!Accept(store.CreateCategory(
                {"course-" + std::to_string(GetTickCount64()), name, "#428AE4",
                 "local"},
                &id)))
          return;
        active = id;
      } else {
        auto value = *store.calendar().FindCategory(active);
        value.name = name;
        if (!Accept(store.UpdateCategory(active, value)))
          return;
      }
      const auto key = Utf8ToUtf16(active);
      auto put = [&](const wchar_t *k, const wchar_t *v) {
        return WritePrivateProfileStringW(key.c_str(), k, v, ini.c_str());
      };
      if (!put(L"first", f[1].value.c_str()) ||
          !put(L"weeks", f[2].value.c_str()) ||
          !put(L"weekend", f[3].value == i18n::TW(i18n::S::kInputDialogYes) ? L"1" : L"0"))
        Warn(i18n::TW(i18n::S::kCourseCouldNotSaveTimetableSettings));
      if (create)
        scroll = 0;
      Select(active);
      monday = Monday(date);
      Refresh();
      return;
    }
  }
  // 周一为首列，按当前语言读取简称，供绘制和编辑共用。
  static const wchar_t* WeekdayLabel(int i) {
    constexpr i18n::S labels[] = {
        i18n::S::kCourseMon, i18n::S::kWeatherPanelTue, i18n::S::kWeatherPanelWed,
        i18n::S::kWeatherPanelThu, i18n::S::kWeatherPanelFri,
        i18n::S::kWeatherPanelSat, i18n::S::kCourseSun};
    return i18n::TW(labels[i]);
  }
  static std::wstring Slot(int i) {
    return Utf8ToUtf16(i18n::F(i18n::S::kCoursePeriodNumber, std::to_string(i + 1)));
  }
  struct PeriodRow {
    int begin, end;
    int group;
  };
  std::vector<PeriodRow> periods;
  int duration = 45, rest = 10;
  bool overview = false;
  static std::wstring Clock(int m) {
    wchar_t s[16]{};
    swprintf_s(s, L"%02d:%02d", m / 60, m % 60);
    return s;
  }
  static int Minutes(const std::wstring &s) {
    if (s.size() != 5 || s[2] != L':' || !iswdigit(s[0]) || !iswdigit(s[1]) ||
        !iswdigit(s[3]) || !iswdigit(s[4]) || s.substr(0, 2) > L"23" ||
        s[3] >= L'6')
      return -1;
    return _wtoi(s.c_str()) * 60 + _wtoi(s.c_str() + 3);
  }
  static std::wstring Range(const PeriodRow &row) {
    return Clock(row.begin) + L"–" + Clock(row.end);
  }
  bool Write(std::wstring key, std::wstring v) {
    return WritePrivateProfileStringW(Utf8ToUtf16(active).c_str(), key.c_str(),
                                      v.c_str(), ini.c_str()) != 0;
  }
  void LoadPeriods() {
    duration = std::clamp(_wtoi(Read(L"duration", L"45").c_str()), 1, 180);
    rest = std::clamp(_wtoi(Read(L"rest", L"10").c_str()), 0, 90);
    periods.clear();
    int counts[] = {4, 4, 3};
    if (!Read(L"period0", L"").empty() && Read(L"count0", L"").empty())
      counts[2] = 0;
    for (int g = 0; g < 3; g++) {
      int n = std::clamp(_wtoi(Read((L"count" + std::to_wstring(g)).c_str(),
                                    std::to_wstring(counts[g]).c_str())
                                   .c_str()),
                         0, 12);
      for (int i = 0; i < n; i++) {
        int t = (g == 0 ? 510 : g == 1 ? 840 : 1140) + i * (duration + rest);
        auto s =
            Read((L"period" + std::to_wstring(periods.size())).c_str(), L"");
        int a = s.size() == 11 ? Minutes(s.substr(0, 5)) : t,
            b = s.size() == 11 ? Minutes(s.substr(6)) : t + duration;
        if (a >= 0 && b > a && b < 1440 &&
            (periods.empty() || a >= periods.back().end))
          periods.push_back({a, b, g});
      }
    }
    if (periods.empty())
      periods.push_back({510, 555, 0});
  }
  void Periods() {
    if (active.empty())
      return Settings(true);
    auto rows = periods;
    int length = duration, gap = rest;
    auto regenerate = [&] {
      for (size_t i = 0; i < rows.size(); ++i) {
        if (i && rows[i].group == rows[i - 1].group)
          rows[i].begin = rows[i - 1].end + gap;
        rows[i].end = rows[i].begin + length;
      }
    };
    auto choose = [&](int &v, int low, int high) {
      std::vector<std::wstring> options;
      for (int i = low; i <= high; i++)
        options.push_back(std::to_wstring(i) + i18n::TW(i18n::S::kCourseMin));
      int index = PickItem(GetActiveWindow(), i18n::TW(i18n::S::kCourseSelectDuration), options);
      if (index >= 0) {
        v = index + low;
        regenerate();
      }
    };
    for (;;) {
      CourseSheet sheet;
      if (!sheet.Run(*this, i18n::TW(i18n::S::kCourseClassTimes), 730, [&](CourseSheet &s) {
            s.Row(i18n::TW(i18n::S::kCoursePeriodLength), std::to_wstring(length) + i18n::TW(i18n::S::kCourseMin) + L"  ›",
                  [&] { choose(length, 1, 180); });
            s.Row(i18n::TW(i18n::S::kCourseBreakLength), std::to_wstring(gap) + i18n::TW(i18n::S::kCourseMin) + L"  ›",
                  [&] { choose(gap, 0, 90); });
            for (int g = 0; g < 3; g++) {
              int count =
                  int(std::count_if(rows.begin(), rows.end(),
                                    [g](auto &r) { return r.group == g; }));
              s.Step(
                  g == 0   ? i18n::TW(i18n::S::kCourseMorning)
                  : g == 1 ? i18n::TW(i18n::S::kCourseAfternoon)
                           : i18n::TW(i18n::S::kCourseEvening),
                  count,
                  [&, g] {
                    auto it =
                        std::find_if(rows.rbegin(), rows.rend(),
                                     [g](auto &r) { return r.group == g; });
                    if (it != rows.rend())
                      rows.erase(std::prev(it.base()));
                  },
                  [&, g, count] {
                    if (count >= 12)
                      return;
                    auto pos =
                        std::find_if(rows.begin(), rows.end(),
                                     [g](auto &r) { return r.group > g; });
                    int t = count ? std::prev(pos)->end + gap
                                  : (g == 0   ? 510
                                     : g == 1 ? 840
                                              : 1140);
                    rows.insert(pos, {t, t + length, g});
                  });
              for (size_t k = 0; k < rows.size(); k++)
                if (rows[k].group == g)
                  s.Row(Slot(int(k)), Range(rows[k]) + L"   ›", [&, k] {
                    auto &r = rows[k];
                    std::vector<InputField> f{{i18n::TW(i18n::S::kCourseStartTime), Clock(r.begin)},
                                              {i18n::TW(i18n::S::kCourseEndTime), Clock(r.end)}};
                    if (ShowInputDialog(sheet.hwnd(),Slot(int(k)),&f,
                        [](const std::vector<InputField>& fields)->std::wstring {
                          const int a=Minutes(fields[0].value), b=Minutes(fields[1].value);
                          if (a<0 || b<0) return i18n::TW(i18n::S::kCourseEnterATimeInHhMm);
                          return b<=a?i18n::TW(i18n::S::kCourseEndTimeMustBeAfterStart):L"";
                        })) {
                      r.begin=Minutes(f[0].value);
                      r.end=Minutes(f[1].value);
                    }
                  });
            }
          }))
        return;
      int prev = 0;
      bool ok = !rows.empty();
      for (auto &row : rows) {
        if (row.begin < prev || row.end > 1439 || row.begin >= row.end)
          ok = false;
        prev = row.end;
      }
      if (!ok) {
        Warn(i18n::TW(i18n::S::kCourseKeepAtLeastOnePeriodPeriods));
        continue;
      }
      ok = Write(L"duration", std::to_wstring(length)) &&
           Write(L"rest", std::to_wstring(gap));
      for (int g = 0; g < 3; g++)
        ok = ok && Write(L"count" + std::to_wstring(g),
                         std::to_wstring(std::count_if(
                             rows.begin(), rows.end(),
                             [g](auto &r) { return r.group == g; })));
      for (size_t i = 0; i < rows.size(); ++i)
        ok = ok && Write(L"period" + std::to_wstring(i), Range(rows[i]));
      if (!ok)
        Warn(i18n::TW(i18n::S::kCourseCouldNotSavePeriods));
      LoadPeriods();
      Refresh();
      return;
    }
  }
  void Add(int day, int index) {
    if (active.empty()) {
      Settings(true);
      if (active.empty())
        return;
    }
    struct SlotChoice {
      int day, from, to;
    };
    index = std::clamp(index, 0, int(periods.size()) - 1);
    std::vector<SlotChoice> slots{{day, index, index}};
    std::wstring name, room, note, file;
    std::vector<bool> chosen(weeks, true);
    int color = 0, remind = 1;
    const std::vector<std::wstring> colors{i18n::TW(i18n::S::kCourseBlue), i18n::TW(i18n::S::kCourseMint), i18n::TW(i18n::S::kCoursePurple),
                                           i18n::TW(i18n::S::kCourseOrange), i18n::TW(i18n::S::kCourseRose),   i18n::TW(i18n::S::kCourseCyan)},
        alarms{i18n::TW(i18n::S::kAiThinkingOff), i18n::TW(i18n::S::kClockWindow5Min), i18n::TW(i18n::S::kClockWindow10Min), i18n::TW(i18n::S::kClockWindow15Min), i18n::TW(i18n::S::kCourse30Min)};
    const char *palette[] = {"#3389EF", "#22AC75", "#9860DF",
                             "#F79738", "#EC5084", "#17ABCE"};
    std::vector<std::wstring> weekdays;
    for (int i = 0; i < 7; ++i) weekdays.emplace_back(WeekdayLabel(i));
    std::vector<std::wstring> list;
    for (size_t i = 0; i < periods.size(); ++i)
      list.push_back(Slot(int(i)) + L"   " + Range(periods[i]));
    for (;;) {
      CourseSheet sheet;
      if (!sheet.Run(*this, i18n::TW(i18n::S::kCourseNewClass), 660, [&](CourseSheet &s) {
            s.Text(i18n::TW(i18n::S::kCourseClassName), name, i18n::TW(i18n::S::kCourseRequired));
            s.Text(i18n::TW(i18n::S::kCourseRoom), room);
            s.Text(i18n::TW(i18n::S::kCourseNotesEGTeacher), note);
            s.Step(
                i18n::TW(i18n::S::kCourseTimeSlots), int(slots.size()),
                [&] {
                  if (slots.size() > 1)
                    slots.pop_back();
                },
                [&] {
                  if (slots.size() < 16) {
                    auto v = slots.back();
                    v.day = (v.day + 1) % (weekend ? 7 : 5);
                    slots.push_back(v);
                  }
                });
            for (size_t i = 0; i < slots.size(); ++i) {
              auto v = slots[i];
              s.Row(i18n::TW(i18n::S::kCourseClassTime) + std::to_wstring(i + 1),
                    weekdays[v.day] + L"  " + Slot(v.from) +
                        (v.to == v.from ? L"" : i18n::TW(i18n::S::kCourseTo) + Slot(v.to)) + L"   ›",
                    [&, i] {
                      auto d =
                          PickItem(sheet.hwnd(), i18n::TW(i18n::S::kListDay),
                                   std::vector<std::wstring>(
                                       weekdays.begin(),
                                       weekdays.begin() + (weekend ? 7 : 5)));
                      if (d < 0)
                        return;
                      int a = PickItem(sheet.hwnd(), i18n::TW(i18n::S::kCourseFirstPeriod), list);
                      if (a < 0)
                        return;
                      int b = PickItem(sheet.hwnd(), i18n::TW(i18n::S::kCourseLastPeriod),
                                       std::vector<std::wstring>(
                                           list.begin() + a, list.end()));
                      if (b >= 0)
                        slots[i] = {d, a, a + b};
                    });
            }
            s.Row(i18n::TW(i18n::S::kCourseClassWeeks),
                  i18n::TW(i18n::S::kCourseSelected) +
                      std::to_wstring(
                          std::count(chosen.begin(), chosen.end(), true)) +
                      L" / " + std::to_wstring(weeks) + i18n::TW(i18n::S::kCourseWeeks) + L"   ›",
                  [&] { sheet.Weeks(chosen); });
            s.Row(i18n::TW(i18n::S::kCourseClassColor), colors[color] + L"   ›", [&] {
              int i = PickItem(sheet.hwnd(), i18n::TW(i18n::S::kCourseClassColor), colors);
              if (i >= 0)
                color = i;
            });
            s.Row(i18n::TW(i18n::S::kCourseReminder), alarms[remind] + L"   ›", [&] {
              int i = PickItem(sheet.hwnd(), i18n::TW(i18n::S::kCourseReminder), alarms);
              if (i >= 0)
                remind = i;
            });
            s.Row(i18n::TW(i18n::S::kNotesAttachment),
                  file.empty()
                      ? i18n::TW(i18n::S::kCourseLinkLocalFile)
                      : std::filesystem::path(file).filename().wstring(),
                  [&] {
                    if (!file.empty()) {
                      file.clear();
                      return;
                    }
                    PickNoteAttachment(sheet.hwnd(), false, &file);
                  });
          }))
        return;
      if (name.empty() || std::none_of(chosen.begin(), chosen.end(),
                                       [](bool v) { return v; })) {
        Warn(i18n::TW(i18n::S::kCourseEnterAClassNameAndSelect));
        continue;
      }
      std::vector<content::Event> batch;
      std::vector<std::string> skipped;
      auto base = Monday(first);
      for (int i = 0; i < weeks; i++)
        if (!chosen[i])
          skipped.push_back(
              calendar::FormatDate(calendar::AddDays(base, 7 * i)));
      bool conflict = false;
      auto term = Semester();
      for (auto v : slots) {
        std::string start, last;
        auto a = " " + Utf16ToUtf8(Clock(periods[v.from].begin)),
             b = " " + Utf16ToUtf8(Clock(periods[v.to].end));
        for (int i = 0; i < weeks; ++i)
          if (chosen[i]) {
            auto d = calendar::AddDays(base, i * 7 + v.day);
            if (calendar::CompareDate(d, first) < 0)
              continue;
            last = calendar::FormatDate(d);
            if (start.empty())
              start = last;
            for (auto &item : term.items)
              if (item.day == last && item.category_id == active &&
                  item.start_local < last + b && item.end_local > last + a)
                conflict = true;
          }
        if (start.empty())
          break;
        content::Event e;
        e.calendar_id = active;
        e.title = Utf16ToUtf8(name);
        e.notes = Utf16ToUtf8(room + L"\n" + note);
        e.start_local = start + a;
        e.end_local = start + b;
        e.course_color = palette[color];
        e.course_file = Utf16ToUtf8(file);
        if (last != start) {
          e.repeat.freq = calendar::RepeatFreq::kWeekly;
          e.repeat.interval = 1;
          e.repeat.until = last;
        }
        if (remind)
          e.reminder = {content::ReminderKind::kMinutesBefore,
                        _wtoi(alarms[remind].c_str()), ""};
        for (auto &x : batch)
          if (x.start_local < e.end_local && x.end_local > e.start_local)
            conflict = true;
        batch.push_back(e);
      }
      if (batch.size() != slots.size()) {
        Warn(i18n::TW(i18n::S::kCourseSomeClassesStartBeforeTheTerm));
        continue;
      }
      if (conflict &&
          ShowAlert(hwnd(), i18n::TW(i18n::S::kCourseThisClassOverlapsAnotherAddIt),
                    i18n::TW(i18n::S::kCourseClassConflict), MB_YESNO | MB_ICONWARNING) != IDYES)
        continue;
      if (Accept(store.CreateCourseSlots(batch, skipped)))
        Refresh();
      return;
    }
  }

  content::AgendaResult Semester() const {
    content::AgendaQuery q;
    q.start_date = calendar::FormatDate(first);
    q.end_exclusive =
        calendar::FormatDate(calendar::AddDays(Monday(first), 7 * weeks));
    q.include_hidden_categories = true;
    q.category_ids = {active};
    q.limit = 50000;
    return content::QueryAgenda(q, store.calendar(), {}, {});
  }
  void Remove() {
    if (active.empty())
      return;
    if (ShowAlert(hwnd(), i18n::TW(i18n::S::kCourseDeleteThisTimetableAndMoveIts), i18n::TW(i18n::S::kCourseDeleteTimetable),
                  MB_YESNO | MB_DEFBUTTON2 | MB_ICONWARNING) != IDYES)
      return;
    auto id = active;
    if (!Write(L"deleted", L"1")) {
      Warn(i18n::TW(i18n::S::kCourseCouldNotRecordTimetableDeletion));
      return;
    }
    if (!Accept(store.DeleteTimetable(id)))
      return;
    scroll = 0;
    overview = false;
    active.clear();
    for (auto &cat : store.calendar().categories)
      if (cat.id.starts_with("course-")) {
        Select(cat.id);
        return;
      }
    Refresh();
  }
  void Export() {
    if (active.empty())
      return;
    auto items = Semester();
    if (items.truncated) {
      Warn(i18n::TW(i18n::S::kCourseTooManyClassesToExport));
      return;
    }
    wchar_t path[4096]{};
    wcsncpy_s(path, (std::wstring(i18n::TW(i18n::S::kTypeTimetable)) + L".ics").c_str(), _TRUNCATE);
    OPENFILENAMEW f{sizeof(f)};
    f.hwndOwner = hwnd();
    f.lpstrFile = path;
    f.nMaxFile = 4096;
    f.lpstrDefExt = L"ics";
    if (!PickFile(&f, true))
      return;
    auto esc = [](std::string_view str) {
      std::string out;
      for (char c : str) {
        if (c == '\r')
          continue;
        if (c == '\n') {
          out += "\\n";
          continue;
        }
        if (c == ',' || c == ';' || c == '\\')
          out += '\\';
        out += c;
      }
      return out;
    };
    auto time = [](std::string s) {
      std::erase(s, '-');
      std::erase(s, ':');
      std::replace(s.begin(), s.end(), ' ', 'T');
      return s + "00";
    };
    std::string data = "BEGIN:VCALENDAR\r\nVERSION:2.0\r\nPRODID:-//PaneBloom//"
                       "Courses//ZH\r\n";
    SYSTEMTIME t{};
    GetSystemTime(&t);
    char stamp[40]{};
    sprintf_s(stamp, "%04d%02d%02dT%02d%02d%02dZ", t.wYear, t.wMonth, t.wDay,
              t.wHour, t.wMinute, t.wSecond);
    auto line = [&](std::string v) {
      size_t n = 0;
      for (unsigned char ch : v) {
        if (n >= 71 && (ch & 192) != 128) {
          data += "\r\n ";
          n = 1;
        }
        data += char(ch);
        ++n;
      }
      data += "\r\n";
    };
    for (auto &e : items.items)
      if (e.category_id == active) {
        line("BEGIN:VEVENT");
        line("UID:" + esc(e.source_id) + "-" + time(e.start_local) +
             "@panebloom");
        line(std::string("DTSTAMP:") + stamp);
        line("DTSTART:" + time(e.start_local));
        line("DTEND:" + time(e.end_local));
        line("SUMMARY:" + esc(e.title));
        if (auto *event = store.calendar().FindEvent(e.source_id)) {
          auto pos = event->notes.find('\n');
          line("LOCATION:" + esc(event->notes.substr(0, pos)));
          if (pos != std::string::npos)
            line("DESCRIPTION:" + esc(event->notes.substr(pos + 1)));
        }
        line("END:VEVENT");
      }
    line("END:VCALENDAR");
    std::ofstream stream(std::filesystem::path(path), std::ios::binary);
    stream << data;
    stream.close();
    if (!stream)
      Warn(i18n::TW(i18n::S::kCourseCouldNotExportTimetable));
  }
  struct Card {
    content::AgendaItem item;
    int day = 0, begin = 0, end = 0, lane = 0, count = 1;
    bool ghost = false;
    std::wstring title, room;
    ui::Color shade{};
    bool colored = false;
  };
  std::vector<Card> cards;
  // 仅数据、周次或节次改变时做排版，侧栏过渡期间复用分栏和文字。
  void Layout() {
    cards.clear();
    if (active.empty() || periods.empty())
      return;
    std::set<std::string> seen;
    auto append = [&](const content::AgendaItem &e, bool ghost) {
      if (e.category_id != active)
        return;
      Date d{};
      if (!calendar::ParseDate(e.day, &d))
        return;
      Card v;
      v.item = e;
      v.day = calendar::DayOfWeekMonday(d);
      v.ghost = ghost;
      auto id = e.source_id + "|" + std::to_string(v.day) +
                e.start_local.substr(10) + e.end_local.substr(10);
      if (ghost && seen.contains(id))
        return;
      seen.insert(id);
      int until = e.end_local.size() >= 16
                      ? Minutes(Utf8ToUtf16(e.end_local.substr(11, 5)))
                      : 1440;
      if (until <= e.start_minute)
        until = 1440;
      while (v.begin + 1 < int(periods.size()) &&
             periods[v.begin].end <= e.start_minute)
        ++v.begin;
      v.end = v.begin + 1;
      while (v.end < int(periods.size()) && periods[v.end].begin < until)
        ++v.end;
      v.title = Utf8ToUtf16(e.title);
      if (auto *event = store.calendar().FindEvent(e.source_id)) {
        v.room = Utf8ToUtf16(event->notes.substr(0, event->notes.find('\n')));
        if (!event->course_file.empty())
          v.room += i18n::TW(i18n::S::kCourseAttachment);
        v.colored = ui::ParseColor(event->course_color, &v.shade);
      }
      if (ghost)
        v.room = i18n::TW(i18n::S::kCourseOtherWeek) + v.room;
      cards.push_back(std::move(v));
    };
    for (auto &e : agenda.items)
      append(e, false);
    if (overview) {
      auto all = Semester();
      for (auto &e : all.items)
        append(e, true);
    }
    std::stable_sort(cards.begin(), cards.end(), [](auto &a, auto &b) {
      return std::tie(a.day, a.begin) < std::tie(b.day, b.begin);
    });
    for (size_t i = 0; i < cards.size();) {
      size_t j = i;
      int stop = cards[i].end;
      std::vector<int> lanes;
      while (j < cards.size() && cards[j].day == cards[i].day &&
             cards[j].begin < stop) {
        auto &v = cards[j++];
        stop = std::max(stop, v.end);
        auto free = std::find_if(lanes.begin(), lanes.end(),
                                 [&](int end) { return end <= v.begin; });
        v.lane = int(free - lanes.begin());
        if (free == lanes.end())
          lanes.push_back(v.end);
        else
          *free = v.end;
      }
      while (i < j)
        cards[i++].count = int(lanes.size());
    }
  }
  void OpenCard(std::string key, std::string source) {
    auto *event = store.calendar().FindEvent(source);
    if (event && !event->course_file.empty()) {
      auto file = std::filesystem::path(Utf8ToUtf16(event->course_file));
      int i = PickItem(
          hwnd(), i18n::TW(i18n::S::kCourseClassDetails),
          {i18n::TW(i18n::S::kCourseEditEvent), i18n::TW(i18n::S::kCourseShowInFolder) + file.filename().wstring()});
      if (i < 0)
        return;
      if (i == 1) {
        std::error_code ec;
        if (!file.is_absolute() || file.wstring().starts_with(L"\\\\") ||
            !std::filesystem::is_regular_file(file, ec)) {
          Warn(i18n::TW(i18n::S::kCourseLocalAttachmentNotFound));
          return;
        }
        auto pidl = ILCreateFromPathW(file.c_str());
        if (pidl) {
          SHOpenFolderAndSelectItems(pidl, 0, nullptr, 0);
          ILFree(pidl);
        }
        return;
      }
    }
    edit(key);
  }

  void Trash() {
    std::vector<std::wstring> titles;
    std::vector<std::string> ids;
    for (auto &t : store.trash())
      if (t.kind == "event" && t.payload.find("course-") != std::string::npos) {
        titles.push_back(Utf8ToUtf16(t.title));
        ids.push_back(t.id);
      }
    if (ids.empty()) {
      ShowAlert(hwnd(), i18n::TW(i18n::S::kCourseNoDeletedClasses), i18n::TW(i18n::S::kNotesTrash), MB_OK);
      return;
    }
    int i = PickItem(hwnd(), i18n::TW(i18n::S::kCourseRestoreClass), titles);
    if (i >= 0 && size_t(i) < ids.size())
      Accept(store.RestoreTrash(ids[i]));
  }

public:
  CourseWindow(content::Store &s, std::filesystem::path root, Fn notify,
               std::function<void(std::string)> editor)
      : store(s), ini(root / L"timetable.ini"), changed(notify), edit(editor) {
    first = monday = Monday(calendar::TodayLocal());
    LoadPeriods();
  }
  bool Show(const RECT &rect, std::string *err) {
    auto opt = WorkspaceOptions(L"PaneBloomCourseWindow");
    opt.title = i18n::TW(i18n::S::kTypeTimetable);
    opt.min_width_dip = 760;
    opt.min_height_dip = 480;
    if (!Create(nullptr, opt, err))
      return false;
    SetWindowPos(hwnd(), nullptr, rect.left, rect.top, rect.right - rect.left,
                 rect.bottom - rect.top, SWP_NOZORDER);
    for (auto &c : store.calendar().categories)
      if (c.id.starts_with("course-")) {
        Select(c.id);
        break;
      }
    Refresh();
    return true;
  }
  void Refresh() {
    // 同名课表按学期和序号区分，避免绘制循环读取配置文件。
    termLabels.clear();
    std::map<std::string,int> counts;
    for (const auto& cat:store.calendar().categories)
      if (cat.id.starts_with("course-")) ++counts[cat.name];
    int ordinal=0;
    for (const auto& cat:store.calendar().categories) {
      if (!cat.id.starts_with("course-")) continue;
      ++ordinal;
      if (counts[cat.name]<2) continue;
      wchar_t date[32]{};
      GetPrivateProfileStringW(Utf8ToUtf16(cat.id).c_str(),L"first",L"",date,32,ini.c_str());
      termLabels[cat.id]=L"#"+std::to_wstring(ordinal)+L"   "+date;
    }
    if (!store.calendar().FindCategory(active)) {
      active.clear();
      cards.clear();
      agenda = {};
      Invalidate();
      return;
    }
    content::AgendaQuery q;
    q.start_date = calendar::FormatDate(monday);
    q.end_exclusive = calendar::FormatDate(calendar::AddDays(monday, 7));
    q.category_ids = {active};
    q.include_hidden_categories = true;
    agenda = content::QueryAgenda(q, store.calendar(), {}, {});
    Layout();
    Invalidate();
  }

private:
  float vertical = 0;
  bool OnClose() override {
    overview = false;
    return false;
  }
  // 仅拦截工具栏中真实的按钮，空白区交由系统移动窗口。
  bool HeaderControl(float x, float y) const override {
    for (const auto& hit : hits)
      if (hit.first.Contains(x,y)) return true;
    return false;
  }
  void OnMouseWheel(float x, float, int delta) override {
    if (expanded && x < 200) {
      int count = 0;
      for (auto &cat : store.calendar().categories)
        if (cat.id.starts_with("course-"))
          ++count;
      const int shown =
          std::max(1, static_cast<int>((body_rect().bottom - 288) / 48));
      scroll = std::clamp(scroll + (delta < 0 ? 1 : -1), 0,
                          std::max(0, count - shown));
      Invalidate();
    } else if (float(periods.size()) * 40 > body_rect().bottom - 108 &&
               !(GetKeyState(VK_SHIFT) & 0x8000)) {
      vertical = std::max(0.f, vertical - float(delta) * .5f);
      Invalidate();
    } else {
      monday = calendar::AddDays(monday, delta < 0 ? 7 : -7);
      Refresh();
    }
  }
  LRESULT OnMessage(UINT msg, WPARAM w, LPARAM l) override {
    if (msg == WM_SHOWWINDOW && !w)
      overview = false;
    if (msg == WM_TIMER && w == slide.timer) {
      slide.Tick(hwnd());
      Invalidate();
      return 0;
    }
    return WorkspaceWindow::OnMessage(msg, w, l);
  }
  void OnMouseMove(float x,float y,bool) override {
    int current=-1;
    for (size_t i=0;i<hits.size();++i)
      if (hits[i].first.Contains(x,y)) current=static_cast<int>(i);
    if (current!=hovered) { hovered=current; Invalidate(); }
  }
  bool OnMouseDown(float x, float y, int) override {
    for (auto it = hits.rbegin(); it != hits.rend(); ++it)
      if (x >= it->first.left && x < it->first.right && y >= it->first.top &&
          y < it->first.bottom) {
        auto fn = it->second;
        fn();
        return true;
      }
    return false;
  }
  void OnPaint(ui::Canvas &c) override {
    auto p = theme().palette;
    auto b = body_rect();
    float w = b.right, h = b.bottom;
    c.FillRect(b, p.window);
    hits.clear();
    auto text = [&](R r, std::wstring s, int weight = 500) {
      auto style = ui::BodyStyle(tokens());
      style.weight = weight;
      style.align = ui::TextAlign::kCenter;
      c.DrawText(s, r, style, p.text);
    };
    auto button = [&](R r, std::wstring s, Fn fn, bool sel = false) {
      c.FillRoundRect(r, 9, sel ? ui::WithAlpha(p.accent, .32f) : p.card);
      if (hovered==int(hits.size())) c.FillRoundRect(r,9,ui::WithAlpha(p.text,.09f));
      text(r, s, 600);
      hits.emplace_back(r, fn);
    };
    float progress = slide.Value(), left = 12 + 188 * progress;
    if (progress > .05f)
      c.FillRoundRect({7, 6, left, h - 6}, std::min(23.f, (left - 7) * .48f),
                      ui::Mix(p.window,p.text,theme().dark?.095f:.065f));
    if (progress > .05f) {
      // 固定内容宽度，整组平移和裁剪，避免逐帧重排与临界点闪现。
      float shift = left - 200;
      c.PushClip({8, 48, left, h - 7});
      button({17 + shift, 52, left - 10, 86}, i18n::TW(i18n::S::kCourseAddTimetable),
             [this] { Settings(true); });
      float y = 94;
      int skipped = 0;
      for (auto &cat : store.calendar().categories)
        if (cat.id.starts_with("course-") && y + 40 <= h - 202) {
          if (skipped++ < scroll)
            continue;
          const bool selected = cat.id == active;
          R row{17+shift,y,left-10,y+40};
          if (selected) {
            c.FillRoundRect(row,10,ui::Mix(p.card,p.accent,theme().dark?.42f:.16f));
            c.DrawCheck({left-35,y+13,left-21,y+27},p.text,1.8f);
          }
          auto style=ui::BodyStyle(tokens());
          style.weight=selected?600:500;
          if (hovered==int(hits.size())) c.FillRoundRect(row,10,ui::WithAlpha(p.text,.08f));
          const auto term=termLabels.find(cat.id);
          c.DrawText(Utf8ToUtf16(cat.name),{row.left+12,y,row.right-30,y+(term==termLabels.end()?40:23)},style,p.text);
          if (term!=termLabels.end()) {
            style.size=11;
            c.DrawText(term->second,{row.left+12,y+21,row.right-26,y+38},style,ui::Mix(p.window,p.text,.83f));
          }
          hits.emplace_back(row,[this,id=cat.id]{ Select(id); });
          y += 48;
        }
      button({17 + shift, h - 191, 100 + shift, h - 154}, i18n::TW(i18n::S::kBtnExport),
             [this] { Export(); });
      button({100 + shift + 5, h - 191, left - 10, h - 154}, i18n::TW(i18n::S::kBtnDelete),
             [this] { Remove(); });
      button({17 + shift, h - 145, left - 10, h - 108}, i18n::TW(i18n::S::kCoursePeriods),
             [this] { Periods(); });
      button({17 + shift, h - 99, left - 10, h - 62}, i18n::TW(i18n::S::kCourseSettings),
             [this] { Settings(false); });
      button({17 + shift, h - 53, left - 10, h - 16}, i18n::TW(i18n::S::kNotesTrash),
             [this] { Trash(); });
      c.PopClip();
      if (slide.duration)
        hits.clear();
    }
    float x = std::max(left + 9, 104.f), mid = (x + w - 180) * .5f;
    button({x, 10, x + 38, 44}, L"", [this] {
      expanded = !expanded;
      slide.Begin(hwnd(), expanded, tokens().motion.toggle_ms);
      Invalidate();
    });
    SidebarIcon(c, {x, 10, x + 38, 44}, p.text);
    auto week = std::wstring(i18n::TW(i18n::S::kCourseOutsideTerm));
    for (int i = 0; i < weeks; i++)
      if (calendar::SameDate(monday, calendar::AddDays(Monday(first), i * 7)))
        week = Utf8ToUtf16(i18n::F(i18n::S::kCourseWeekNumber, std::to_string(i + 1)));
    button({mid - 93, 10, mid - 64, 44}, L"‹", [this] {
      monday = calendar::AddDays(monday, -7);
      Refresh();
    });
    button({mid - 58, 10, mid + 58, 44}, week, [this] {
      std::vector<std::wstring> list;
      for (int i = 1; i <= weeks; i++)
        list.push_back(Utf8ToUtf16(i18n::F(i18n::S::kCourseWeekNumber, std::to_string(i))));
      int i = PickItem(hwnd(), i18n::TW(i18n::S::kCourseSelectWeek), list);
      if (i >= 0) {
        monday = calendar::AddDays(Monday(first), i * 7);
        Refresh();
      }
    });
    button({mid + 64, 10, mid + 93, 44}, L"›", [this] {
      monday = calendar::AddDays(monday, 7);
      Refresh();
    });
    button({w - 218, 10, w - 165, 44}, i18n::TW(i18n::S::kCourseThisWeek), [this] {
      monday = Monday(calendar::TodayLocal());
      Refresh();
    });
    button(
        {w - 160, 10, w - 92, 44}, i18n::TW(i18n::S::kCourseAllWeeks),
        [this] {
          overview = !overview;
          Refresh();
        },
        overview);
    button({w - 87, 10, w - 9, 44}, i18n::TW(i18n::S::kCourseClass), [this] { Add(0, 0); }, true);
    int days = weekend ? 7 : 5;
    float dx = (w - left - 62) / days,
          dy = std::max(40.f, (h - 108) / float(periods.size()));
    float area = h - 108;
    float extent = dy * float(periods.size());
    vertical = std::clamp(vertical, 0.f, std::max(0.f, extent - area));
    for (int i = 0; i < days; i++) {
      float a = left + 53 + i * dx;
      auto d = calendar::AddDays(monday, i);
      if (calendar::SameDate(d, calendar::TodayLocal()))
        c.FillRoundRect({a, 51, a + dx, h - 12}, 10,
                        ui::WithAlpha(p.accent, .08f));
      text({a, 50, a + dx, 73}, WeekdayLabel(i), 600);
      text({a, 71, a + dx, 94}, Utf8ToUtf16(calendar::FormatDate(d).substr(5)));
    }
    c.PushClip({left, 96, w, h - 12});
    auto top = [&](int row) { return 96 + row * dy - vertical; };
    for (int j = 0; j < int(periods.size()); ++j) {
      float y = top(j);
      if (y + dy < 96 || y >= h - 12)
        continue;
      text({left, y, left + 53, y + dy * .5f}, Clock(periods[j].begin), 600);
      text({left, y + dy * .5f, left + 53, y + dy}, std::to_wstring(j + 1));
      bool split = j > 0 && periods[j].group != periods[j - 1].group;
      c.FillRect({left, y, w - 9, y + (split ? 2.f : 1.f)},
                 ui::WithAlpha(p.text, split ? .23f : .10f));
      for (int i = 0; i < days; i++) {
        float a = left + 53 + i * dx;
        hits.push_back(
            {{a, std::max(y, 96.f), a + dx, std::min(y + dy, h - 12)},
             [this, i, j] { Add(i, j); }});
      }
    }
    for (auto &v : cards) {
      if (v.day >= days || top(v.begin) >= h - 12 || top(v.end) <= 96)
        continue;
      float span = dx / v.count, a = left + 53 + v.day * dx + v.lane * span;
      R r{a + 1, top(v.begin) + 1, a + span - 1, top(v.end) - 1};
      auto fill = v.colored ? v.shade : p.accent;
      if (!v.colored && std::hash<std::string>{}(v.item.title) % 2)
        std::swap(fill.r, fill.g);
      if (span < 6)
        continue;
      c.FillRoundRect(r, 8,
                      v.ghost ? ui::Mix(p.window, p.text, .13f)
                              : ui::Mix(p.window, fill, .26f));
      auto style = ui::BodyStyle(tokens());
      style.align = ui::TextAlign::kCenter;
      style.weight = 600;
      style.size = span < 60 ? 11.f : 12.5f;
      style.wrap = r.Height() > 66;
      auto ink = v.ghost ? ui::Mix(p.window, p.text, .65f) : p.text;
      auto midY = (r.top + r.bottom) * .5f;
      c.DrawText(
          v.title,
          {r.left + 1, r.top, r.right - 1, v.room.empty() ? r.bottom : midY},
          style, ink);
      if (!v.room.empty()) {
        style.weight = 400;
        style.size = 11;
        c.DrawText(v.room, {r.left + 1, midY, r.right - 1, r.bottom}, style,
                   ink);
      }
      r.top = std::max(96.f, r.top);
      r.bottom = std::min(h - 12, r.bottom);
      hits.push_back({r, [this, k = v.item.instance_key,
                          id = v.item.source_id] { OpenCard(k, id); }});
    }
    c.PopClip();
    if (extent > area) {
      float bar = area * area / extent, y = 96 + vertical * area / extent;
      c.FillRoundRect({w - 6, y, w - 3, y + bar}, 1.5f,
                      ui::WithAlpha(p.text, .35f));
    }
  }
};
} // namespace dw::app
