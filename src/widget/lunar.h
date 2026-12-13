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
  const int key = date.year*10000 + date.month*100 + date.day;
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
  const char* months[] = {"正","二","三","四","五","六","七","八","九","十","冬","腊"};
  const char* numbers[] = {"十","一","二","三","四","五","六","七","八","九"};
  label = std::string(leap ? "闰" : "")+months[m]+"月";
  label += d==20 ? "二十" : d==30 ? "三十" :
           std::string(d<=10 ? "初" : d<20 ? "十" : "廿")+numbers[d%10];
  last = key;
  return label;
}
}
