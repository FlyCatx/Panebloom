// 使用系统 ICU 计算中国农历。按公历日期缓存，系统不支持时省略副标题。
#pragma once
#include <windows.h>
// 仅引入 SDK 类型，应用仍保持原有最低版本并在运行时查询函数。
#pragma push_macro("NTDDI_VERSION")
#undef NTDDI_VERSION
#define NTDDI_VERSION NTDDI_WIN10_RS5
#include <icu.h>
#pragma pop_macro("NTDDI_VERSION")
#include <cstring>
#include <string>
#include "calendar/calendar_model.h"
#include "i18n/localization.h"

namespace dw::widget {
// 系统模块在进程内共享，每次转换使用独立日历对象。
template<typename Fn> inline Fn CalendarFunction(HMODULE module, const char* name) {
  const auto address = GetProcAddress(module,name);
  Fn result = nullptr;
  static_assert(sizeof(result) == sizeof(address));
  std::memcpy(&result,&address,sizeof(result));
  return result;
}

inline std::string LunarLabel(calendar::Date date) {
  static const auto module = LoadLibraryExW(L"icu.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
  if (!module || !date.valid()) return {};
  static const auto open = CalendarFunction<decltype(&ucal_open)>(module,"ucal_open");
  static const auto close = CalendarFunction<decltype(&ucal_close)>(module,"ucal_close");
  static const auto set = CalendarFunction<decltype(&ucal_setMillis)>(module,"ucal_setMillis");
  static const auto get = CalendarFunction<decltype(&ucal_get)>(module,"ucal_get");
  if (!open || !close || !set || !get) return {};
  static thread_local int last = 0;
  static thread_local std::string label;
  const int key = (i18n::CurrentLocale()==i18n::Locale::kEnUS?100000000:0) + date.year*10000 + date.month*100 + date.day;
  if (key == last) return label;
  SYSTEMTIME time{};
  time.wYear = static_cast<WORD>(date.year);
  time.wMonth = static_cast<WORD>(date.month);
  time.wDay = static_cast<WORD>(date.day);
  time.wHour = 4;
  FILETIME ft{};
  if (!SystemTimeToFileTime(&time,&ft)) return {};
  ULARGE_INTEGER ticks{};
  ticks.LowPart = ft.dwLowDateTime;
  ticks.HighPart = ft.dwHighDateTime;
  UErrorCode status = U_ZERO_ERROR;
  UChar zone[] = {'A','s','i','a','/','S','h','a','n','g','h','a','i',0};
  auto* cal = open(zone,-1,"zh_CN@calendar=chinese",UCAL_DEFAULT,&status);
  if (!cal) return {};
  set(cal,static_cast<double>(ticks.QuadPart/10000)-11644473600000.,&status);
  const int m = get(cal,UCAL_MONTH,&status), d = get(cal,UCAL_DATE,&status);
  const int leap = get(cal,UCAL_IS_LEAP_MONTH,&status);
  close(cal);
  if (U_FAILURE(status) || m<0 || m>11 || d<1 || d>30) return {};
  if(i18n::CurrentLocale()==i18n::Locale::kEnUS) {
    // 英文也区分闰月，避免日历把同月同日的闰月日期识别为节日。
    label=i18n::F(i18n::S::kLunarEnglish,std::to_string(m+1),std::to_string(d));
    if (leap) label += std::string(" (") + i18n::T(i18n::S::kLunarLeap) + ")";
    last=key;return label;
  }
  const char* months[] = {i18n::T(i18n::S::kLunar1),i18n::T(i18n::S::kDayShort1),i18n::T(i18n::S::kDayShort2),i18n::T(i18n::S::kDayShort3),i18n::T(i18n::S::kDayShort4),i18n::T(i18n::S::kDayShort5),i18n::T(i18n::S::kLunar7),i18n::T(i18n::S::kLunar8),i18n::T(i18n::S::kLunar9),i18n::T(i18n::S::kLunar10),i18n::T(i18n::S::kLunar11),i18n::T(i18n::S::kLunar12)};
  const char* numbers[] = {i18n::T(i18n::S::kLunar10),i18n::T(i18n::S::kDayShort0),i18n::T(i18n::S::kDayShort1),i18n::T(i18n::S::kDayShort2),i18n::T(i18n::S::kDayShort3),i18n::T(i18n::S::kDayShort4),i18n::T(i18n::S::kDayShort5),i18n::T(i18n::S::kLunar7),i18n::T(i18n::S::kLunar8),i18n::T(i18n::S::kLunar9)};
  label = std::string(leap ? i18n::T(i18n::S::kLunarLeap) : "")+months[m]+i18n::T(i18n::S::kCalViewMonth);
  label += d==20 ? i18n::T(i18n::S::kLunar20) : d==30 ? i18n::T(i18n::S::kLunar30) :
           std::string(d<=10 ? i18n::T(i18n::S::kLunarDay) : d<20 ? i18n::T(i18n::S::kLunar10) : i18n::T(i18n::S::kLunar202))+numbers[d%10];
  last = key;
  return label;
}
}
