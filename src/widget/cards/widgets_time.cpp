// 功能：时间类内置组件（日期、模拟时钟、日程、秒表）的绘制、命中与状态转换。
// 依赖：只读 UiContext；状态写入 widget->settings_json，由宿主提交配置事务。
// 线程：构建在 UI 线程；不使用文件、网络或设备资源。

#include "widget/widget_ui.h"
#include "widget/lunar.h"
#include "ui/tokens.h"

#include "widget/widget_metrics.h"

#include <algorithm>
#include "content/agenda_query.h"
#include <chrono>
#include <cmath>
#include <cstdio>
#include <ctime>

#include "common/json.h"
#include "cJSON.h"
#include "common/strings.h"
#include "calendar/calendar_model.h"
#include "i18n/localization.h"

namespace dw::widget {
namespace {

constexpr double kPi = 3.14159265358979323846;

int64_t NowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}

std::tm LocalNow(int64_t now_ms) {
  const std::time_t seconds = static_cast<std::time_t>(now_ms / 1000);
  std::tm local{};
  localtime_s(&local, &seconds);
  return local;
}

std::string TwoDigits(int value) {
  char buffer[8] = {};
  std::snprintf(buffer, sizeof(buffer), "%02d", value);
  return buffer;
}

std::string DateIso(const std::tm& local) {
  char buffer[16] = {};
  std::snprintf(buffer, sizeof(buffer), "%04d-%02d-%02d", local.tm_year + 1900,
                local.tm_mon + 1, local.tm_mday);
  return buffer;
}

std::string ClockShort(const std::tm& local, bool seconds) {
  return TwoDigits(local.tm_hour) + ":" + TwoDigits(local.tm_min) +
         (seconds ? ":" + TwoDigits(local.tm_sec) : std::string());
}

std::string DurationText(int64_t milliseconds) {
  if (milliseconds < 0) milliseconds = 0;
  const int64_t total_seconds = milliseconds / 1000;
  const int64_t hours = total_seconds / 3600;
  const int64_t minutes = (total_seconds / 60) % 60;
  const int64_t seconds = total_seconds % 60;
  const int64_t centis = (milliseconds % 1000) / 10;
  char buffer[32] = {};
  if (hours > 0) {
    std::snprintf(buffer, sizeof(buffer), "%lld:%02lld:%02lld", static_cast<long long>(hours),
                  static_cast<long long>(minutes), static_cast<long long>(seconds));
  } else {
    std::snprintf(buffer, sizeof(buffer), "%02lld:%02lld.%02lld",
                  static_cast<long long>(minutes), static_cast<long long>(seconds),
                  static_cast<long long>(centis));
  }
  return buffer;
}

double AngleFor(double value, double units) { return value / units * 2.0 * kPi - kPi / 2.0; }

// ---- 日期 ----
// 功能：用同一时间快照显示日期。横卡把星期、月份放在日期旁，方卡按垂直顺序阅读。
BuildResult BuildDate(const UiContext& context) {
  BuildResult result;
  AddPanel(context, &result);
  const std::tm local = LocalNow(context.now_ms);
  const auto& style = CardTokens(context);
  const double inset = CardInset(context);
  const double width = context.width - 2 * inset;
  const double height = context.height - 2 * inset;
  if (width <= 0 || height < 20) return result;
  const int weekday = (local.tm_wday + 6) % 7;
  const std::string day = std::to_string(local.tm_mday);
  const std::string month = i18n::MonthTitle(local.tm_year + 1900, local.tm_mon + 1);
  const std::string week = i18n::WeekdayLong(weekday);
  AddHit(&result, 0, 0, context.width, context.height, "date.open", month);
  const auto shape = app::widget_layout::CompactShapeFor(context.width, context.height);
  if (shape == app::widget_layout::CompactShape::kWide && width >= 80) {
    const double day_width = std::min(width * 0.40, height * 1.1);
    const double info_x = inset + day_width + style.gap;
    const double row = std::min(height / 2, static_cast<double>(style.title_text + 4));
    const double top = inset + (height - 2 * row) / 2;
    const double info_width = context.width - inset - info_x;
    AddCardText(&result, context, inset, inset, day_width, height, day,
                style.primary_text, 650, ThemeText(context), "center");
    AddCardText(&result, context, info_x, top, info_width, row, week,
                style.title_text, 600, ThemeText(context));
    AddCardText(&result, context, info_x, top + row, info_width, row, month,
                style.detail_text, 500, ThemeMuted(context));
  } else {
    [[maybe_unused]] const bool zh = i18n::CurrentLocale() == i18n::Locale::kZhCN;
    const double top = std::min(34.0, std::round(height * 0.28));
    const double half = std::floor(width / 2);
    if (height >= 80) {
      const auto short_week = std::string(zh ? i18n::T(i18n::S::kCalViewWeek) : "") + i18n::WeekdayShort(weekday);
      AddCardText(&result, context, inset, inset, half - 2, top, short_week, style.title_text,
                  600, ThemeAccent(context), "right");
      AddCardText(&result, context, inset + half + 2, inset, half - 2, top,
                  zh ? std::to_string(local.tm_mon + 1) + i18n::T(i18n::S::kCalViewMonth) : month,
                  style.title_text, 600, ThemeMuted(context));
    } else {
      AddCardText(&result, context, inset, inset, width, top, i18n::WeekdayShort(weekday),
                  style.detail_text, 600, ThemeAccent(context), "center");
    }
    const auto lunar = zh && width >= 108 && height >= 104 ?
        LunarLabel({local.tm_year+1900,local.tm_mon+1,local.tm_mday}) : std::string();
    const double column = lunar.empty() ? 0 : 21;
    AddCardText(&result, context, inset, inset + top, width-column, height - top, day,
                style.date_size, 700, ThemeText(context), "center");
    if (!lunar.empty()) {
      // 农历标签只含三字节汉字，闰月多留一格。
      const double line = std::min(18.,(height-top)/5);
      const double y = inset+top+(height-top-line*(lunar.size()/3))/2;
      for (size_t i=0;i<lunar.size();i+=3)
        AddCardText(&result,context,inset+width-column,y+line*(i/3),column,line,
                    lunar.substr(i,3),14,600,ThemeText(context),"center");
    }
  }
  result.next_update_ms = std::max<int64_t>(
      1000, calendar::MillisecondsUntilNextLocalMidnight(context.now_ms));
  return result;
}

// 世界时钟按同一个 UTC 时刻换算。时区信息只枚举一次，由系统应用夏令时规则。
struct CityZone {
  const wchar_t* key;
  i18n::S label;
  DYNAMIC_TIME_ZONE_INFORMATION zone{};
};
static const std::vector<CityZone>& CityZones() {
  static const auto zones=[] {
    std::vector<CityZone> result{{L"Pacific Standard Time",i18n::S::kWorkspacesCupertino},
      {L"Tokyo Standard Time",i18n::S::kWorkspacesTokyo},{L"AUS Eastern Standard Time",i18n::S::kWorkspacesSydney},
      {L"Romance Standard Time",i18n::S::kWorkspacesParis}};
    for (DWORD i=0;i<512;++i) {
      DYNAMIC_TIME_ZONE_INFORMATION zone{};
      if (EnumDynamicTimeZoneInformation(i,&zone)!=ERROR_SUCCESS) break;
      for (auto& city:result) if (wcscmp(city.key,zone.TimeZoneKeyName)==0) city.zone=zone;
    }
    return result;
  }();
  return zones;
}

// 2×2 使用四格，横卡等宽排列。无法换算的城市保留独立缺测位。
static void WorldClocks(const UiContext& context, BuildResult& result) {
  const auto ms=context.now_ms;
  ULARGE_INTEGER ticks{};
  ticks.QuadPart=static_cast<ULONGLONG>(ms+11644473600000LL)*10000;
  FILETIME ft{ticks.LowPart,ticks.HighPart};
  SYSTEMTIME utc{},home{};
  if (!FileTimeToSystemTime(&ft,&utc) || !SystemTimeToTzSpecificLocalTime(nullptr,&utc,&home)) return;
  const auto wall=[](SYSTEMTIME time) {
    FILETIME file{};
    SystemTimeToFileTime(&time,&file);
    ULARGE_INTEGER n{};
    n.LowPart=file.dwLowDateTime;
    n.HighPart=file.dwHighDateTime;
    return static_cast<int64_t>(n.QuadPart/600000000);
  };
  const int columns=context.width>context.height*1.55 ? 4 : context.height>context.width*1.55 ? 1 : 2;
  const double w=(context.width-14)/columns,h=(context.height-14)/(4/columns);
  const bool detail=h>=110 && w>=62;
  const double r=std::min(w,h-(detail ? 45 : 14))*.435;
  for (int i=0;i<4;++i) {
    const auto& city=CityZones()[i];
    const double x=7+(i%columns+.5)*w,y=7+(i/columns+.5)*h-(detail ? 22 : 7);
    const auto label=i18n::T(city.label);
    SYSTEMTIME now{};
    if (!city.zone.TimeZoneKeyName[0] ||
        !SystemTimeToTzSpecificLocalTimeEx(&city.zone,&utc,&now)) {
      AddCardText(&result,context,x-w/2,y-9,w,18,std::string(label)+" —",10,500,ThemeMuted(context),"center");
      continue;
    }
    const bool night=now.wHour<6 || now.wHour>=18;
    const auto ink=night ? RGBA(0xFFFFFFFF) : RGBA(0x161618FF);
    AddCircle(&result.scene,x,y,r,night ? RGBA(0x38383AFF) : RGBA(0xFFFFFFFF));
    for (int j=1;j<=12;++j) {
      const double a=AngleFor(j,12.);
      if (r>=31) AddText(&result.scene,x+r*.78*std::cos(a)-6,y+r*.78*std::sin(a)-5,
        12,10,std::to_string(j),8,600,ink,"center",false);
      else AddCircle(&result.scene,x+r*.84*std::cos(a),y+r*.84*std::sin(a),.85,ink);
    }
    auto hand=[&](double angle,double length,double stroke,scene::Color color) {
      AddLine(&result.scene,x,y,x+std::cos(angle)*length*r,y+std::sin(angle)*length*r,stroke,color);
    };
    hand(AngleFor(now.wHour%12+now.wMinute/60.,12.),.51,2.2,ink);
    hand(AngleFor(now.wMinute,60.),.81,1.6,ink);
    hand(AngleFor(now.wSecond,60.),.9,1,RGBA(0xFF982DFF));
    AddCircle(&result.scene,x,y,1.6,ink);
    AddCardText(&result,context,x-w/2,y+r,w,14,label,10,600,ThemeText(context),"center");
    if (detail) {
      const auto delta=wall(now)-wall(home);
      const auto day=wall(now)/1440-wall(home)/1440;
      const auto offset=std::string(delta<0 ? "−" : "+")+std::to_string(std::abs(delta)/60)+
          (delta%60 ? ":"+TwoDigits(static_cast<int>(std::abs(delta)%60)) : "")+(i18n::T(i18n::S::kUiH2));
      AddCardText(&result,context,x-w/2,y+r+14,w,13,day<0 ? (i18n::T(i18n::S::kUiYesterday)) :
        day>0 ? (i18n::T(i18n::S::kUiTomorrow2)) : (i18n::T(i18n::S::kUiToday)),10,500,ThemeMuted(context),"center");
      AddCardText(&result,context,x-w/2,y+r+27,w,13,offset,10,500,ThemeMuted(context),"center");
    }
  }
  result.next_update_ms=1000-ms%1000;
}

// ---- 模拟时钟 ----
BuildResult BuildAnalogClock(const UiContext& context) {
  BuildResult result;
  AddPanel(context, &result);
  const Settings settings(*context.widget);
  if (settings.GetBool("world",false) && context.width>=110 && context.height>=110) {
    WorldClocks(context,result);
    return result;
  }
  const bool show_numbers = !settings.GetBool("hide_numbers", false);
  const bool show_second = !settings.GetBool("hide_second_hand", false);
  const std::tm local = LocalNow(context.now_ms);
  const bool wide = context.width > context.height * 1.45;
  const bool tall = context.height > context.width * 1.45;
  const double cx = context.width * (wide ? 0.26 : 0.5);
  const double cy = context.height * (tall ? 0.31 : 0.5);
  const double radius = std::min(context.width, context.height) * 0.432;
  const double scale = std::min(1.0, radius / 90.0);
  const auto orange = CardTokens(context).surfaces.orange;
  const scene::Color second_ink{orange.r, orange.g, orange.b, orange.a};
  const auto& colors = CardTokens(context).surfaces;
  const scene::Color white{colors.white.r, colors.white.g, colors.white.b, 1};
  const scene::Color black{colors.ink.r, colors.ink.g, colors.ink.b, 1};
  const bool dark = context.widget->alternate_style;
  const auto face = dark ? RGBA(0x343435FF) : white;
  const auto ink = dark ? white : black;
  const auto tick = Mix(face, ink, show_numbers ? 0.32 : 0.5);
  AddCircle(&result.scene, cx, cy, radius, face);
  if (context.columns >= 2 && context.rows >= 2) {
    for (int i = 0; i < 60; ++i) {

      const double angle = AngleFor(i, 60.0);
      const double outer = radius * 0.94;
      const double inner = radius * (!show_numbers ? (i % 5 ? .91 : .74) : i % 5 == 0 ? 0.84 : 0.89);
      AddLine(&result.scene, cx + std::cos(angle) * inner, cy + std::sin(angle) * inner,
              cx + std::cos(angle) * outer, cy + std::sin(angle) * outer,
              (!show_numbers ? (i % 5 ? 1.0 : 5.0)
               : i % 5 == 0  ? 2.2
                             : 1.2) *
                  scale,
              show_numbers && i % 5 == 0 ? ink : tick);
      if (show_numbers && i % 5 == 0) {
        const double box = radius * 0.32;
        const double dx = std::cos(angle) * radius * 0.67;
        const double dy = std::sin(angle) * radius * 0.67;
        AddText(&result.scene, cx + dx - box / 2, cy + dy - box / 2, box, box,
                std::to_string(i == 0 ? 12 : i / 5), std::max(7.0, radius * 0.205), 600, ink,
                "center", false);
      }
    }
  }
  const double hour = local.tm_hour % 12 + local.tm_min / 60.0;
  const double minute = local.tm_min + (show_second ? local.tm_sec / 60.0 : 0);
  const double second = local.tm_sec;
  const auto hand = [&](double angle, double length, double width, const scene::Color& color) {
    AddLine(&result.scene, cx, cy, cx + std::cos(angle) * length, cy + std::sin(angle) * length,
            width, color);
    if (radius>=36) AddCircle(&result.scene,cx + std::cos(angle)*length,cy + std::sin(angle)*length,width/2,color);
  };
  hand(AngleFor(hour, 12.0), radius * 0.52, 6.1 * scale, ink);
  hand(AngleFor(minute, 60.0), radius * 0.85, 5.2 * scale, ink);
  if (show_second) {
    hand(AngleFor(second, 60.0), radius * 0.92, 1.5 * scale, second_ink);
  }
  AddCircle(&result.scene, cx, cy, std::max(2.0, 5.0 * scale), ink);
  AddCircle(&result.scene, cx, cy, std::max(1.0, 2.8 * scale), show_second ? second_ink : face);
  if (wide || tall) {
    const double left = wide ? context.width * 0.50 : 0;
    const double top = tall ? context.height * 0.60 : 0;
    const double width = context.width - left;
    AddText(&result.scene, left, top, width, context.height-top, ClockShort(local,false),
            width*0.255, 600, ThemeText(context), "center", false);
  } else if (context.columns >= 4 && context.rows >= 4) {
    AddText(&result.scene, cx - 40, cy + radius * 0.35, 80, 20,
            ClockShort(local, false), 12 * std::max(1.0, scale * 1.2), 400,
            ThemeMuted(context), "center");
  }
  const int64_t period = show_second ? 1000 : 60000;
  result.next_update_ms = period - context.now_ms % period;
  return result;
}

// ---- 日程 ----
struct Event {
  std::string date;
  std::string start;
  std::string end;
  std::string title;
};

BuildResult BuildSchedule(const UiContext& context) {
  BuildResult result;
  AddPanel(context, &result);
  const std::tm local = LocalNow(context.now_ms);
  const std::string today = DateIso(local);
  const auto tomorrow = calendar::FormatDate(calendar::AddDays(
      calendar::LocalDateFromUnixMs(context.now_ms), 1));
  std::vector<Event> events;
  if (context.content) {
    content::AgendaQuery query;
    query.start_date = today;
    query.end_exclusive = calendar::FormatDate(calendar::AddDays(
        calendar::LocalDateFromUnixMs(context.now_ms), 2));
    const auto& store = *context.content;
    const auto agenda = content::QueryAgenda(query, store.calendar(), store.tasks(), store.lists());
    for (const auto& item : agenda.items) {
      Event event;
      event.date = item.day;
      event.title = item.title;
      if (item.start_local.size() >= 16) event.start = item.start_local.substr(11, 5);
      if (item.end_local.size() >= 16 && item.end_local != item.start_local)
        event.end = item.end_local.substr(11, 5);
      events.push_back(std::move(event));
    }
  }
  const cJSON* root = nullptr;
  json::Document document;
  std::string error;
  if (json::Document::Parse(context.widget->settings_json, json::Limits{}, &document, &error)) {
    root = document.root();
  }
  const bool migrated = context.content && context.content->calendar().FindCategory("schedule-" + context.widget->id);
  const cJSON* array = root && !migrated ? cJSON_GetObjectItemCaseSensitive(root, "events") : nullptr;
  if (array && cJSON_IsArray(array)) {
    const int count = std::min(cJSON_GetArraySize(array), 64);
    for (int i = 0; i < count; ++i) {
      const cJSON* item = cJSON_GetArrayItem(array, i);
      const cJSON* date = item ? cJSON_GetObjectItemCaseSensitive(item, "date") : nullptr;
      const cJSON* start = item ? cJSON_GetObjectItemCaseSensitive(item, "start") : nullptr;
      const cJSON* end = item ? cJSON_GetObjectItemCaseSensitive(item, "end") : nullptr;
      const cJSON* title = item ? cJSON_GetObjectItemCaseSensitive(item, "title") : nullptr;
      if (!cJSON_IsString(date) || !cJSON_IsString(title)) continue;
      if (!date->valuestring || (date->valuestring != today && date->valuestring != tomorrow)) continue;
      Event event;
      event.date = date->valuestring;
      event.start = cJSON_IsString(start) && start->valuestring ? start->valuestring : "";
      event.end = cJSON_IsString(end) && end->valuestring ? end->valuestring : "";
      event.title = title->valuestring ? title->valuestring : "";
      events.push_back(std::move(event));
    }
  }
  std::sort(events.begin(), events.end(),
            [](const Event& a, const Event& b) { return a.start < b.start; });
  // 共用同一份本地事件，按日历日期跨月、跨年，避免按 24 小时推算夏令时。
  const auto& style = CardTokens(context);
  const auto& type = style.typography;
  const auto fg = ThemeText(context), muted = ThemeMuted(context), accent = ThemeAccent(context);
  auto grid = muted;
  grid.a *= 0.32f;
  const double p = std::round(CardInset(context));
  const double w = context.width - 2 * p, h = context.height - 2 * p;
  AddHit(&result, 0, 0, context.width, context.height, "schedule.manage",
         i18n::T(i18n::S::kTypeSchedule));
  result.next_update_ms = 60000 - context.now_ms % 60000;
  if (w < 12 || h < 12) return result;
  auto text = [&](double x, double y, double width, double height, const std::string& value,
                  ui::TypeStyle font, scene::Color color) {
    AddCardText(&result, context, x, y, width, height, value, font.size, font.weight, color);
  };
  const bool split = context.columns >= 4 && context.rows >= 4 && w >= 180 && h >= 168;
  const bool wide = !split && w >= 150 && w > h * 1.5;
  const double column = split ? std::floor((w - p) / 2) : w;
  const double date_width = wide ? std::min(80.0, std::floor(w / 3)) : column;
  const double header = std::min(36.0, std::floor(h * 0.45));
  const std::string day = std::to_string(local.tm_mday);
  const bool tiny = date_width < 60;
  const double digits = tiny ? date_width : std::min(46.0, date_width - 28);
  text(p, p, digits, header, day, {style.primary_text, 400}, fg);
  if (!tiny) text(p + digits, p, date_width - digits, header,
                  std::string(i18n::CurrentLocale() == i18n::Locale::kZhCN ? i18n::T(i18n::S::kCalViewWeek) : "") +
                      i18n::WeekdayShort((local.tm_wday + 6) % 7),
                  type.caption, accent);
  const std::string now = ClockShort(local, false);
  for (int index = 0; index < (split ? 2 : 1); ++index) {
    const bool next = index == 1;
    const double x = p + (next ? column + p : wide ? date_width : 0);
    const double width = wide ? w - date_width : column;
    const double top = p + (wide ? 0 : next ? 24 : header);
    const double available = h + p - top;
    if (next) text(x, p, width, 20, i18n::T(i18n::S::kCommonTomorrow), type.body, muted);
    std::vector<const Event*> list;
    for (const auto& event : events) {
      if (event.date != (next ? tomorrow : today)) continue;
      if (!next && !event.end.empty() && event.end <= now && event.end > event.start) continue;
      list.push_back(&event);
    }
    if (split && !list.empty()) {
      // 用相邻事件之间的空位补整点。相同时刻的多条事件独立成行，避免标题重叠。
      struct Mark {
        std::string time;
        const Event* event;
        bool current;
      };
      std::vector<Mark> marks;
      const int limit = std::min(next ? 8 : 6, static_cast<int>(available / 24));
      if (!next) marks.push_back({now, nullptr, true});
      for (const auto* event : list) {
        if (static_cast<int>(marks.size()) == limit) break;
        marks.push_back({event->start, event, false});
      }
      for (int hour = next ? 9 : local.tm_hour+1;
           hour < 24 && static_cast<int>(marks.size()) < limit; ++hour) {
        const auto tick = TwoDigits(hour) + ":00";
        if (std::none_of(marks.begin(), marks.end(), [&](const Mark& m) { return m.time == tick; }))
          marks.push_back({tick, nullptr, false});
      }
      std::stable_sort(marks.begin(), marks.end(),
                       [](const Mark& a, const Mark& b) { return a.time < b.time; });
      const double step = std::min(46.0, available / static_cast<double>(marks.size()));
      auto event_fill = accent;
      event_fill.a *= 0.18f;
      for (size_t i = 0; i < marks.size(); ++i) {
        const auto& mark = marks[i];
        const double y = std::round(top + (static_cast<double>(i) + 0.5) * step);
        text(x, y - 10, 36, 20, mark.time.empty() ? "—" : mark.time,
             type.caption, mark.current ? accent : muted);
        if (mark.event) {
          AddRoundRect(&result.scene, x + 40, y - 10, width - 40, 20, 8,
                       event_fill);
          text(x + 44, y - 10, width - 48, 20, mark.event->title, type.caption, fg);
        } else {
          AddLine(&result.scene, x + 40, y, x + width, y, mark.current ? 2 : 1,
                  mark.current ? accent : grid);
          if (mark.current) AddCircle(&result.scene, x + 40, y, 3, accent);
        }
      }
      continue;
    }
    if (split && list.empty()) {
      // 空日程也保留时间参照。分钟点只在时刻标签右侧移动。
      const int first = next ? 9 : std::min(19,std::max(0,local.tm_hour-1));
      const int count = std::min(next ? 8 : 5, 24 - first);
      const double step = (available - 20) / (next ? 7 : 5);
      for (int i = 0; i < count; ++i) {
        const double y = top + 10 + std::round(step * i);
        text(x, y - 9, 36, 18, TwoDigits(first + i) + ":00", type.caption, muted);
        AddLine(&result.scene, x + 40, y, x + width, y, 1, grid);
      }
      if (!next) {
        const double y = top + 10 + std::round(step * (local.tm_hour-first + local.tm_min / 60.0));
        AddLine(&result.scene, x + 2, y, x + width, y, 1, accent);
        AddCircle(&result.scene, x + 2, y, 2.5, accent);
      }
      continue;
    }
    if (list.empty()) {
      text(x, top, width, available, tiny && !wide ? i18n::T(i18n::S::kCommonToday) : i18n::T(i18n::S::kScheduleEmpty),
           type.caption, muted);
      continue;
    }
    const bool stacked = width < 130 && available >= 36;
    const int capacity = std::max(1, static_cast<int>(available / (stacked ? 40 : 26)));
    const int count = std::min(capacity, static_cast<int>(list.size()));
    const double row = std::min(stacked ? 48.0 : 36.0, std::floor(available / count));
    for (int i = 0; i < count; ++i) {
      const auto& event = *list[static_cast<size_t>(i)];
      const double y = top + row * i;
      if (stacked || width >= 90) {
        text(x, y, stacked ? width : 40, stacked ? 16 : row,
             event.start.empty() ? "—" : event.start, type.caption, accent);
      }
      const double offset = !stacked && width >= 90 ? 44 : 0;
      text(x + offset, y + (stacked ? 16 : 0), width - offset, row - (stacked ? 16 : 0),
           event.title, type.body, fg);
    }
  }
  return result;
}

// ---- 秒表 ----
struct StopwatchState {
  bool running = false;
  int64_t elapsed = 0;
  int64_t started = 0;
};

StopwatchState ReadStopwatch(const Settings& settings, int64_t now) {
  StopwatchState state;
  state.running = settings.GetBool("running", false);
  state.elapsed = static_cast<int64_t>(settings.GetNumber("elapsed_ms", 0, 0, 864000000.0));
  state.started = static_cast<int64_t>(settings.GetNumber("started_ms", 0, 0, 4102444800000.0));
  if (state.running && state.started > 0 && now > state.started) {
    state.elapsed += now - state.started;
  }
  return state;
}

BuildResult BuildStopwatch(const UiContext& context) {
  BuildResult result;
  AddPanel(context, &result);
  const Settings settings(*context.widget);
  StopwatchState state = ReadStopwatch(settings, context.now_ms);
  if (context.stopwatch_elapsed >= 0) {
    state.elapsed = context.stopwatch_elapsed;
    state.running = context.stopwatch_running;
  }
  const double padding = context.rows == 1 ? 3.0 : 10.0;
  const double text_height = context.rows == 1 ? context.height * 0.38 : context.height * 0.42;
  AddText(&result.scene, padding, padding, context.width - 2 * padding, text_height,
          DurationText(state.elapsed), std::min(context.width * 0.16, text_height * 0.62),
          600, ThemeText(context), "center");
  const double button_y = context.height - padding - 30;
  const double button_width = (context.width - padding * 2 - 8) / 2.0;
  const std::string toggle = state.running ? i18n::T(i18n::S::kAiStop)
                                           : i18n::T(i18n::S::kStopwatchStart);
  AddRoundRect(&result.scene, padding, button_y, button_width, 28, 14,
               state.running ? RGBA(0xF9943455) : RGBA(0x32C78355));
  AddText(&result.scene, padding, button_y + 5, button_width, 20, toggle, 11, 600,
          ThemeText(context), "center");
  AddHit(&result, padding, button_y, button_width, 28,
         state.running ? "stopwatch.pause" : "stopwatch.start", toggle);
  AddRoundRect(&result.scene, padding + button_width + 8, button_y, button_width, 28, 14,
               RGBA(0xFFFFFF14));
  AddText(&result.scene, padding + button_width + 8, button_y + 5, button_width, 20,
          i18n::T(i18n::S::kStopwatchReset), 11, 400, ThemeText(context), "center");
  AddHit(&result, padding + button_width + 8, button_y, button_width, 28, "stopwatch.reset",
         i18n::T(i18n::S::kStopwatchReset));
  if (context.rows >= 2 && state.elapsed > 0) {
    AddText(&result.scene, padding, text_height + 8, context.width - 2 * padding, 16,
            i18n::T(i18n::S::kStopwatchHint), 10, 400, ThemeMuted(context), "center");
  }
  result.next_update_ms = state.running ? 100 : 0;
  return result;
}

}  // namespace

BuildResult BuildTimeWidgets(const UiContext& context) {
  if (!context.widget) return BuildResult{};
  switch (context.widget->type) {
    case config::WidgetType::kDate: return BuildDate(context);
    case config::WidgetType::kAnalogClock: return BuildAnalogClock(context);
    case config::WidgetType::kSchedule: return BuildSchedule(context);
    case config::WidgetType::kStopwatch: return BuildStopwatch(context);
    default: return BuildResult{};
  }
}

int64_t PomodoroDurationMs(const config::Widget& widget, const std::string& phase) {
  const int minutes = phase == "short" ? widget.pomodoro_short_minutes
                                       : (phase == "long" ? widget.pomodoro_long_minutes
                                                          : widget.pomodoro_focus_minutes);
  return std::max(1, minutes) * static_cast<int64_t>(60000);
}

// 功能：截止时间到达时只结束当前阶段，睡眠或隐藏后的调用也不会补算多轮。
bool AdvancePomodoro(config::Widget& widget, int64_t now) {
  if (widget.type != config::WidgetType::kPomodoro || !widget.pomodoro_running ||
      widget.pomodoro_deadline_unix_ms <= 0 || now < widget.pomodoro_deadline_unix_ms) return false;
  const std::string finished_phase = widget.pomodoro_phase;
  if (finished_phase == "focus") {
    widget.pomodoro_completed_rounds = std::min(1000000, widget.pomodoro_completed_rounds + 1);
    const int interval = std::max(2, widget.pomodoro_rounds_before_long);
    widget.pomodoro_phase =
        (widget.pomodoro_completed_rounds % interval == 0) ? "long" : "short";
  } else {
    widget.pomodoro_phase = "focus";
  }
  const int64_t duration = PomodoroDurationMs(widget, widget.pomodoro_phase);
  widget.pomodoro_remaining_ms = duration;
  widget.pomodoro_running = widget.pomodoro_auto_start;
  widget.pomodoro_deadline_unix_ms =
      widget.pomodoro_running ? now + duration : 0;
  widget.pomodoro_notified_phase = finished_phase + ":" +
                                   std::to_string(widget.pomodoro_completed_rounds);
  return true;
}

bool ChangePomodoro(config::Widget& widget, const std::string& action,
                    int64_t now, std::string* error) {
  if (action == "toggle") {
    if (widget.pomodoro_running) {
      const int64_t remaining = std::max<int64_t>(
          0, widget.pomodoro_deadline_unix_ms - now);
      widget.pomodoro_remaining_ms = remaining > 0 ? remaining
                                                   : PomodoroDurationMs(widget, widget.pomodoro_phase);
      widget.pomodoro_running = false;
      widget.pomodoro_deadline_unix_ms = 0;
    } else {
      const int64_t remaining =
          widget.pomodoro_remaining_ms > 0 ? widget.pomodoro_remaining_ms
                                           : PomodoroDurationMs(widget, widget.pomodoro_phase);
      widget.pomodoro_remaining_ms = remaining;
      widget.pomodoro_deadline_unix_ms = now + remaining;
      widget.pomodoro_running = true;
    }
  } else if (action == "skip") {
    const int interval = std::max(2, widget.pomodoro_rounds_before_long);
    if (widget.pomodoro_phase == "focus") {
      widget.pomodoro_phase =
          ((widget.pomodoro_completed_rounds + 1) % interval == 0) ? "long" : "short";
    } else {
      widget.pomodoro_phase = "focus";
    }
    const int64_t duration = PomodoroDurationMs(widget, widget.pomodoro_phase);
    widget.pomodoro_remaining_ms = duration;
    widget.pomodoro_running = widget.pomodoro_auto_start;
    widget.pomodoro_deadline_unix_ms = widget.pomodoro_running ? now + duration : 0;
    widget.pomodoro_notified_phase.clear();
  } else if (action == "reset") {
    widget.pomodoro_phase = "focus";
    widget.pomodoro_completed_rounds = 0;
    widget.pomodoro_running = false;
    widget.pomodoro_deadline_unix_ms = 0;
    widget.pomodoro_remaining_ms = PomodoroDurationMs(widget, "focus");
    widget.pomodoro_notified_phase.clear();
  } else {
    if (error) *error = "unknown pomodoro action";
    return false;
  }
  return true;
}

bool ApplyTimeAction(config::Widget* widget, const std::string& action, std::string* error) {
  if (!widget) return false;
  if (widget->type != config::WidgetType::kStopwatch) return false;
  if (action != "stopwatch.start" && action != "stopwatch.pause" &&
      action != "stopwatch.reset" && action != "stopwatch.lap") {
    return false;
  }
  json::Document document;
  std::string parse_error;
  const std::string input = widget->settings_json.empty() ? "{}" : widget->settings_json;
  if (!json::Document::Parse(input, json::Limits{}, &document, &parse_error) ||
      !document.root() || !cJSON_IsObject(document.root())) {
    if (error) *error = parse_error;
    return false;
  }
  cJSON* root = document.root();
  const int64_t now = NowMs();
  const cJSON* running_item = cJSON_GetObjectItemCaseSensitive(root, "running");
  bool running = running_item && cJSON_IsTrue(running_item);
  double elapsed_number = 0;
  if (const cJSON* item = cJSON_GetObjectItemCaseSensitive(root, "elapsed_ms");
      item && cJSON_IsNumber(item)) {
    elapsed_number = item->valuedouble;
  }
  double started_number = 0;
  if (const cJSON* item = cJSON_GetObjectItemCaseSensitive(root, "started_ms");
      item && cJSON_IsNumber(item)) {
    started_number = item->valuedouble;
  }
  int64_t elapsed = static_cast<int64_t>(std::max(0.0, elapsed_number));
  const int64_t started = static_cast<int64_t>(std::max(0.0, started_number));
  if (running && started > 0 && now > started) elapsed += now - started;
  if (action == "stopwatch.start") {
    if (running) return false;
    running = true;
    started_number = static_cast<double>(now);
  } else if (action == "stopwatch.pause") {
    if (!running) return false;
    running = false;
    elapsed_number = static_cast<double>(elapsed);
    started_number = 0;
  } else if (action == "stopwatch.reset") {
    running = false;
    elapsed_number = 0;
    started_number = 0;
    cJSON_DeleteItemFromObjectCaseSensitive(root, "laps");
  } else if (action == "stopwatch.lap") {
    if (!running) return false;
    cJSON* laps = cJSON_GetObjectItemCaseSensitive(root, "laps");
    if (!laps || !cJSON_IsArray(laps)) {
      cJSON_DeleteItemFromObjectCaseSensitive(root, "laps");
      laps = cJSON_AddArrayToObject(root, "laps");
    }
    if (cJSON_GetArraySize(laps) >= 50) cJSON_DeleteItemFromArray(laps, 0);
    cJSON_AddItemToArray(laps, cJSON_CreateNumber(static_cast<double>(elapsed)));
  }
  cJSON_DeleteItemFromObjectCaseSensitive(root, "running");
  cJSON_AddBoolToObject(root, "running", running);
  cJSON_DeleteItemFromObjectCaseSensitive(root, "elapsed_ms");
  cJSON_AddNumberToObject(root, "elapsed_ms", elapsed_number);
  cJSON_DeleteItemFromObjectCaseSensitive(root, "started_ms");
  cJSON_AddNumberToObject(root, "started_ms", started_number);
  widget->settings_json = json::PrintUnformatted(root);
  return true;
}

}  // namespace dw::widget
