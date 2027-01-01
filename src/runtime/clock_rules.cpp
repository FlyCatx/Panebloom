// 闹钟触发与时间规则。主要接口为 Rad、Deg、FloorDiv。
#include "runtime/clock_rules.h"

#include <algorithm>
#include <windows.h>
#include <map>
#include <cmath>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

#include "runtime/time_session.h"

namespace dw::runtime {
namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kDegToRad = kPi / 180.0;
constexpr double kRadToDeg = 180.0 / kPi;
constexpr double kSunriseZenithDegrees = 90.833;
constexpr double kTerminatorLatitudeLimit = 89.5;
constexpr int kMinYear = 1900;
constexpr int kMaxYear = 2200;

enum class DstScheme { kNone, kUs, kEu, kAu };

double Rad(double degrees) { return degrees * kDegToRad; }
double Deg(double radians) { return radians * kRadToDeg; }

int64_t FloorDiv(int64_t value, int64_t divisor) {
  const int64_t quotient = value / divisor;
  const int64_t remainder = value % divisor;
  return (remainder != 0 && ((remainder < 0) != (divisor < 0))) ? quotient - 1 : quotient;
}

int64_t FloorMod(int64_t value, int64_t divisor) {
  const int64_t remainder = value % divisor;
  return remainder < 0 ? remainder + divisor : remainder;
}

// Howard Hinnant 的 days_from_civil / civil_from_days，避免依赖 C 运行时的
// 本地时区状态，保证换算是纯函数。
int64_t DaysFromCivil(int year, int month, int day) {
  year -= month <= 2 ? 1 : 0;
  const int era = (year >= 0 ? year : year - 399) / 400;
  const unsigned yoe = static_cast<unsigned>(year - era * 400);
  const unsigned doy =
      static_cast<unsigned>((153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1);
  const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return static_cast<int64_t>(era) * 146097 + static_cast<int64_t>(doe) - 719468;
}

void CivilFromDays(int64_t days, int* year, int* month, int* day) {
  days += 719468;
  const int64_t era = (days >= 0 ? days : days - 146096) / 146097;
  const unsigned doe = static_cast<unsigned>(days - era * 146097);
  const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  const int y = static_cast<int>(yoe) + static_cast<int>(era) * 400;
  const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  const unsigned mp = (5 * doy + 2) / 153;
  const unsigned d = doy - (153 * mp + 2) / 5 + 1;
  const unsigned m = mp + (mp < 10 ? 3 : -9);
  *year = y + (m <= 2 ? 1 : 0);
  *month = static_cast<int>(m);
  *day = static_cast<int>(d);
}

int WeekdayFromDays(int64_t days) {
  // 1970-01-01 是星期四，0=周日。
  return static_cast<int>(FloorMod(days + 4, 7));
}

int DaysInMonth(int year, int month) {
  static const int kDays[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  if (month < 1 || month > 12) return 0;
  if (month == 2) {
    const bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
    return leap ? 29 : 28;
  }
  return kDays[month - 1];
}

bool ValidStamp(const LocalStamp& local) {
  if (local.year < kMinYear || local.year > kMaxYear) return false;
  if (local.month < 1 || local.month > 12) return false;
  if (local.day < 1 || local.day > DaysInMonth(local.year, local.month)) return false;
  if (local.hour < 0 || local.hour > 23) return false;
  if (local.minute < 0 || local.minute > 59) return false;
  if (local.second < 0 || local.second > 59) return false;
  return true;
}

const ZoneRule* FindRule(const std::vector<ZoneRule>& rules, const std::string& zone_id) {
  for (const ZoneRule& rule : rules) {
    if (rule.zone_id == zone_id) return &rule;
  }
  return nullptr;
}

DstScheme SchemeFor(const std::string& zone_id) {
  if (zone_id == "Pacific Standard Time" || zone_id == "Mountain Standard Time" ||
      zone_id == "Central Standard Time" || zone_id == "Eastern Standard Time") {
    return DstScheme::kUs;
  }
  if (zone_id == "GMT Standard Time" || zone_id == "Romance Standard Time" ||
      zone_id == "W. Europe Standard Time" || zone_id == "Central Europe Standard Time") {
    return DstScheme::kEu;
  }
  if (zone_id == "Cen. Australia Standard Time" ||
      zone_id == "AUS Eastern Standard Time") {
    return DstScheme::kAu;
  }
  return DstScheme::kNone;
}

// 功能：返回 year 年 month 月第 ordinal 个 weekday（0=周日）的日数；ordinal=-1
// 表示最后一个。仅用于 DST 边界，调用方保证月份合法。
int NthWeekdayOfMonth(int year, int month, int weekday, int ordinal) {
  const int dim = DaysInMonth(year, month);
  if (dim <= 0) return 1;
  if (ordinal >= 0) {
    const int64_t first = DaysFromCivil(year, month, 1);
    const int first_weekday = WeekdayFromDays(first);
    const int offset = (weekday - first_weekday + 7) % 7;
    return std::min(dim, 1 + offset + ordinal * 7);
  }
  const int64_t last = DaysFromCivil(year, month, dim);
  const int last_weekday = WeekdayFromDays(last);
  const int back = (last_weekday - weekday + 7) % 7;
  return std::max(1, dim - back);
}

struct Transition {
  int64_t at = 0;
  bool dst = false;
};

// 功能：把某年 DST 的开始/结束点加入列表。时间以 UTC 秒表示：
// 美国：3 月第二个周日 02:00 标准时开始，11 月第一个周日 02:00 夏令时结束；
// 欧盟：3 月最后一个周日 01:00 UTC 开始，10 月最后一个周日 01:00 UTC 结束；
// 澳洲：10 月第一个周日 02:00 标准时开始，4 月第一个周日 03:00 夏令时结束。
void AppendTransitions(DstScheme scheme, int year, int standard_offset_seconds,
                       std::vector<Transition>* out) {
  if (scheme == DstScheme::kNone || !out) return;
  const int64_t std_offset = standard_offset_seconds;
  if (scheme == DstScheme::kUs) {
    const int start_day = NthWeekdayOfMonth(year, 3, 0, 1);
    const int end_day = NthWeekdayOfMonth(year, 11, 0, 0);
    out->push_back({DaysFromCivil(year, 3, start_day) * 86400 + 2 * 3600 - std_offset, true});
    out->push_back({DaysFromCivil(year, 11, end_day) * 86400 + 2 * 3600 -
                        (std_offset + 3600),
                    false});
  } else if (scheme == DstScheme::kEu) {
    const int start_day = NthWeekdayOfMonth(year, 3, 0, -1);
    const int end_day = NthWeekdayOfMonth(year, 10, 0, -1);
    out->push_back({DaysFromCivil(year, 3, start_day) * 86400 + 3600, true});
    out->push_back({DaysFromCivil(year, 10, end_day) * 86400 + 3600, false});
  } else if (scheme == DstScheme::kAu) {
    const int start_day = NthWeekdayOfMonth(year, 10, 0, 0);
    const int end_day = NthWeekdayOfMonth(year, 4, 0, 0);
    out->push_back({DaysFromCivil(year, 10, start_day) * 86400 + 2 * 3600 - std_offset,
                    true});
    out->push_back({DaysFromCivil(year, 4, end_day) * 86400 + 3 * 3600 -
                        (std_offset + 3600),
                    false});
  }
}

bool DstActive(const ZoneRule& rule, int64_t utc_seconds) {
  const DstScheme scheme = SchemeFor(rule.zone_id);
  if (!rule.has_dst || scheme == DstScheme::kNone) return false;
  int year = 1970;
  int month = 1;
  int day = 1;
  CivilFromDays(FloorDiv(utc_seconds, 86400), &year, &month, &day);
  std::vector<Transition> transitions;
  transitions.reserve(6);
  for (int offset = -1; offset <= 1; ++offset) {
    AppendTransitions(scheme, year + offset, rule.utc_offset_seconds, &transitions);
  }
  std::sort(transitions.begin(), transitions.end(),
            [](const Transition& a, const Transition& b) { return a.at < b.at; });
  bool active = false;
  for (const Transition& transition : transitions) {
    if (transition.at > utc_seconds) break;
    active = transition.dst;
  }
  return active;
}

bool ResolveWith(const std::vector<ZoneRule>& rules, int64_t utc_ms,
                 const std::string& zone_id, int* offset_seconds) {
  const ZoneRule* rule = FindRule(rules, zone_id);
  if (!rule) return false;
  int offset = rule->utc_offset_seconds;
  if (rule->has_dst && DstActive(*rule, FloorDiv(utc_ms, 1000))) offset += 3600;
  if (offset_seconds) *offset_seconds = offset;
  return true;
}

bool SplitWith(const std::vector<ZoneRule>& rules, int64_t utc_ms,
               const std::string& zone_id, LocalStamp* local, int* offset_seconds) {
  int offset = 0;
  if (!ResolveWith(rules, utc_ms, zone_id, &offset)) return false;
  const int64_t local_seconds = FloorDiv(utc_ms, 1000) + offset;
  const int64_t days = FloorDiv(local_seconds, 86400);
  const int64_t remainder = FloorMod(local_seconds, 86400);
  int year = 1970;
  int month = 1;
  int day = 1;
  CivilFromDays(days, &year, &month, &day);
  if (local) {
    local->year = year;
    local->month = month;
    local->day = day;
    local->hour = static_cast<int>(remainder / 3600);
    local->minute = static_cast<int>((remainder / 60) % 60);
    local->second = static_cast<int>(remainder % 60);
  }
  if (offset_seconds) *offset_seconds = offset;
  return true;
}

// 功能：对给定的当地秒值枚举标准/夏令时两个候选偏移，返回当天有效解释。
// 返回：有效候选数；*first/*second 为按 UTC 升序的两个候选。
int LocalCandidates(const std::vector<ZoneRule>& rules, const ZoneRule& rule,
                    int64_t local_seconds, int64_t* first, int64_t* second) {
  const int standard = rule.utc_offset_seconds;
  int64_t candidates[2] = {local_seconds - standard, -1};
  int count = 1;
  if (rule.has_dst) {
    candidates[1] = local_seconds - (standard + 3600);
    count = 2;
  }
  int64_t valid[2] = {0, 0};
  int valid_count = 0;
  for (int index = 0; index < count; ++index) {
    int resolved = 0;
    if (!ResolveWith(rules, candidates[index] * 1000, rule.zone_id, &resolved)) continue;
    if (resolved == (index == 0 ? standard : standard + 3600)) {
      valid[valid_count++] = candidates[index];
    }
  }
  std::sort(valid, valid + valid_count);
  if (valid_count > 0 && first) *first = valid[0];
  if (valid_count > 1 && second) *second = valid[1];
  return valid_count;
}

bool ToUtcWith(const std::vector<ZoneRule>& rules, const std::string& zone_id,
               const LocalStamp& local, int64_t* utc_ms, DstIssue* issue,
               bool second_occurrence) {
  if (issue) *issue = DstIssue::kNone;
  if (!ValidStamp(local)) return false;
  const ZoneRule* rule = FindRule(rules, zone_id);
  if (!rule) return false;
  const int64_t days = DaysFromCivil(local.year, local.month, local.day);
  const int64_t local_seconds =
      days * 86400 + local.hour * 3600 + local.minute * 60 + local.second;
  int64_t first = 0;
  int64_t second = 0;
  const int count = LocalCandidates(rules, *rule, local_seconds, &first, &second);
  if (utc_ms) {
    if (count >= 2) {
      *utc_ms = (second_occurrence ? second : first) * 1000;
    } else {
      *utc_ms = first * 1000;
    }
  }
  if (count == 1) return true;
  if (count >= 2) {
    if (issue) *issue = DstIssue::kOverlap;
    return true;
  }
  // 缺口：向后逐分钟寻找首个有效解释，最多 180 分钟（现实中的缺口不会超过 2 小时）。
  for (int shift = 1; shift <= 180; ++shift) {
    const int64_t shifted = local_seconds + shift * 60;
    const int shifted_count = LocalCandidates(rules, *rule, shifted, &first, &second);
    if (shifted_count == 0) continue;
    if (utc_ms) *utc_ms = first * 1000;
    if (issue) *issue = DstIssue::kGap;
    return true;
  }
  return false;
}

// 功能：太阳赤纬与均时差，供日出日落和晨昏线共用。输入为儒略日。
void SolarPosition(double julian_day, double* declination_deg, double* equation_of_time_min,
                   double* subsolar_longitude_deg) {
  const double t = (julian_day - 2451545.0) / 36525.0;
  const double mean_longitude =
      std::fmod(280.46646 + t * (36000.76983 + t * 0.0003032), 360.0);
  const double mean_anomaly = 357.52911 + t * (35999.05029 - 0.0001537 * t);
  const double eccentricity = 0.016708634 - t * (0.000042037 + 0.0000001267 * t);
  const double center =
      std::sin(Rad(mean_anomaly)) *
          (1.914602 - t * (0.004817 + 0.000014 * t)) +
      std::sin(Rad(2.0 * mean_anomaly)) * (0.019993 - 0.000101 * t) +
      std::sin(Rad(3.0 * mean_anomaly)) * 0.000289;
  const double true_longitude = mean_longitude + center;
  const double omega = 125.04 - 1934.136 * t;
  const double apparent_longitude =
      true_longitude - 0.00569 - 0.00478 * std::sin(Rad(omega));
  const double mean_obliquity =
      23.0 + (26.0 + (21.448 - t * (46.815 + t * (0.00059 - t * 0.001813))) / 60.0) / 60.0;
  const double obliquity = mean_obliquity + 0.00256 * std::cos(Rad(omega));
  const double declination =
      Deg(std::asin(std::sin(Rad(obliquity)) * std::sin(Rad(apparent_longitude))));
  double y = std::tan(Rad(obliquity / 2.0));
  y *= y;
  const double equation_of_time = 4.0 * Deg(
      y * std::sin(2.0 * Rad(mean_longitude)) -
      2.0 * eccentricity * std::sin(Rad(mean_anomaly)) +
      4.0 * eccentricity * y * std::sin(Rad(mean_anomaly)) *
          std::cos(2.0 * Rad(mean_longitude)) -
      0.5 * y * y * std::sin(4.0 * Rad(mean_longitude)) -
      1.25 * eccentricity * eccentricity * std::sin(2.0 * Rad(mean_anomaly)));
  if (declination_deg) *declination_deg = declination;
  if (equation_of_time_min) *equation_of_time_min = equation_of_time;
  if (subsolar_longitude_deg) {
    const double utc_hours =
        std::fmod(julian_day + 0.5, 1.0) * 24.0;  // 儒略日 0.5 为 0h UT
    double longitude = -15.0 * (utc_hours - 12.0 + equation_of_time / 60.0);
    while (longitude > 180.0) longitude -= 360.0;
    while (longitude < -180.0) longitude += 360.0;
    *subsolar_longitude_deg = longitude;
  }
}

int NormalizeMinutes(double minutes) {
  double value = std::fmod(minutes, 1440.0);
  if (value < 0.0) value += 1440.0;
  int rounded = static_cast<int>(std::llround(value));
  if (rounded >= 1440) rounded -= 1440;
  return rounded;
}

}  // namespace

const std::vector<ZoneRule>& DefaultZoneRules() {
  static const std::vector<ZoneRule> rules = {
      {"UTC", 0, false},
      {"China Standard Time", 8 * 3600, false},
      {"Tokyo Standard Time", 9 * 3600, false},
      {"Korea Standard Time", 9 * 3600, false},
      {"Singapore Standard Time", 8 * 3600, false},
      {"India Standard Time", 5 * 3600 + 30 * 60, false},
      {"Nepal Standard Time", 5 * 3600 + 45 * 60, false},
      {"Arabian Standard Time", 4 * 3600, false},
      {"South Africa Standard Time", 2 * 3600, false},
      {"Pacific Standard Time", -8 * 3600, true},
      {"Mountain Standard Time", -7 * 3600, true},
      {"Central Standard Time", -6 * 3600, true},
      {"Eastern Standard Time", -5 * 3600, true},
      {"GMT Standard Time", 0, true},
      {"Romance Standard Time", 3600, true},
      {"W. Europe Standard Time", 3600, true},
      {"Central Europe Standard Time", 3600, true},
      {"Cen. Australia Standard Time", 9 * 3600 + 30 * 60, true},
      {"AUS Eastern Standard Time", 10 * 3600, true},
  };
  return rules;
}

bool ResolveLocalOffset(int64_t utc_ms, const std::string& zone_id, int* offset_seconds) {
  return ResolveWith(DefaultZoneRules(), utc_ms, zone_id, offset_seconds);
}

bool ToUtcMs(const std::string& zone_id, const LocalStamp& local, int64_t* utc_ms,
             DstIssue* issue, bool second_occurrence) {
  return ToUtcWith(DefaultZoneRules(), zone_id, local, utc_ms, issue, second_occurrence);
}

bool SplitLocal(int64_t utc_ms, const std::string& zone_id, LocalStamp* local,
                int* offset_seconds) {
  return SplitWith(DefaultZoneRules(), utc_ms, zone_id, local, offset_seconds);
}

// 缓存 Windows 动态时区目录，按目标日期换算夏令时。
static bool WindowsCityTime(const std::string& key,int64_t ms,LocalStamp& stamp,int& offset){
  static const auto zones=[]{
    std::map<std::wstring,DYNAMIC_TIME_ZONE_INFORMATION> result;
    DYNAMIC_TIME_ZONE_INFORMATION entry{};
    for(DWORD i=0;EnumDynamicTimeZoneInformation(i,&entry)==ERROR_SUCCESS;++i)
      result.emplace(entry.TimeZoneKeyName,entry);
    return result;
  }();
  auto it=zones.find(std::wstring(key.begin(),key.end()));
  if(it==zones.end() || ms< -11644473600000LL || ms>253402300799999LL) return false;
  ULARGE_INTEGER ticks{};
  ticks.QuadPart=(ms+11644473600000LL)*10000;
  FILETIME utc{ticks.LowPart,ticks.HighPart},local{};
  SYSTEMTIME in{},out{};
  auto zone=it->second;
  if(!FileTimeToSystemTime(&utc,&in) || !SystemTimeToTzSpecificLocalTimeEx(&zone,&in,&out)
     || !SystemTimeToFileTime(&out,&local)) return false;
  ULARGE_INTEGER converted{};
  converted.LowPart=local.dwLowDateTime;converted.HighPart=local.dwHighDateTime;
  offset=int((int64_t(converted.QuadPart)-int64_t(ticks.QuadPart))/10000000);
  stamp.year=out.wYear;stamp.month=out.wMonth;stamp.day=out.wDay;
  stamp.hour=out.wHour;stamp.minute=out.wMinute;stamp.second=out.wSecond;
  return true;
}

CityTime LocalTimeFor(const CityEntry& city, int64_t utc_ms) {
  CityTime time;
  time.city_id = city.city_id;
  LocalStamp stamp{};
  int offset_seconds = 0;
  if (!WindowsCityTime(city.windows_zone_key,utc_ms,stamp,offset_seconds) &&
      !SplitWith(DefaultZoneRules(), utc_ms, city.windows_zone_key, &stamp,
                 &offset_seconds)) {
    int year = 1970;
    int month = 1;
    int day = 1;
    CivilFromDays(FloorDiv(utc_ms, 86400000), &year, &month, &day);
    time.local_date = calendar::Date{year, month, day};
    time.local_minutes = -1;
    time.day_offset = 0;
    time.offset_minutes = 0;
    return time;
  }
  time.local_date = calendar::Date{stamp.year, stamp.month, stamp.day};
  time.local_minutes = stamp.hour * 60 + stamp.minute;
  time.offset_minutes = offset_seconds / 60;
  const calendar::Date host_today = calendar::LocalDateFromUnixMs(utc_ms);
  const int64_t city_days = DaysFromCivil(stamp.year, stamp.month, stamp.day);
  const int64_t host_days =
      DaysFromCivil(host_today.year, host_today.month, host_today.day);
  const int64_t delta = city_days - host_days;
  time.day_offset = static_cast<int>(std::clamp<int64_t>(delta, -1, 1));
  return time;
}

SunTimes ComputeSunTimes(const calendar::Date& date, double latitude, double longitude,
                         double utc_offset_hours) {
  SunTimes result;
  if (!date.valid()) return result;
  if (!std::isfinite(latitude) || latitude < -90.0 || latitude > 90.0) return result;
  if (!std::isfinite(longitude) || longitude < -180.0 || longitude > 180.0) return result;
  if (!std::isfinite(utc_offset_hours) || utc_offset_hours < -14.0 ||
      utc_offset_hours > 14.0) {
    return result;
  }
  const double julian_day =
      static_cast<double>(DaysFromCivil(date.year, date.month, date.day)) + 2440587.5;
  double declination = 0.0;
  double equation_of_time = 0.0;
  SolarPosition(julian_day, &declination, &equation_of_time, nullptr);
  const double lat = std::clamp(latitude, -89.5, 89.5) * kDegToRad;
  const double decl = declination * kDegToRad;
  const double cos_hour_angle =
      std::cos(kSunriseZenithDegrees * kDegToRad) / (std::cos(lat) * std::cos(decl)) -
      std::tan(lat) * std::tan(decl);
  result.valid = true;
  if (cos_hour_angle > 1.0) {
    result.polar_night = true;
    return result;
  }
  if (cos_hour_angle < -1.0) {
    result.polar_day = true;
    return result;
  }
  const double hour_angle = Deg(std::acos(cos_hour_angle));
  const double solar_noon_utc_minutes = 720.0 - 4.0 * longitude - equation_of_time;
  const double offset_minutes = utc_offset_hours * 60.0;
  result.sunrise_minutes =
      NormalizeMinutes(solar_noon_utc_minutes - 4.0 * hour_angle + offset_minutes);
  result.sunset_minutes =
      NormalizeMinutes(solar_noon_utc_minutes + 4.0 * hour_angle + offset_minutes);
  return result;
}

std::vector<std::pair<double, double>> TerminatorPoints(int64_t utc_ms) {
  std::vector<std::pair<double, double>> points;
  const int64_t days = FloorDiv(utc_ms, 86400000);
  const int64_t remainder_ms = FloorMod(utc_ms, 86400000);
  const double julian_day = static_cast<double>(days) + 2440587.5;
  double declination = 0.0;
  double equation_of_time = 0.0;
  double subsolar_longitude = 0.0;
  SolarPosition(julian_day + static_cast<double>(remainder_ms) / 86400000.0, &declination,
                &equation_of_time, &subsolar_longitude);
  (void)equation_of_time;
  if (std::fabs(declination) < 0.05) {
    // 春分/秋分：晨昏线退化为两条子午线，避免 tan(declination) 除零。
    points.reserve(70);
    for (int side = -1; side <= 1; side += 2) {
      double longitude = subsolar_longitude + side * 90.0;
      while (longitude > 180.0) longitude -= 360.0;
      while (longitude < -180.0) longitude += 360.0;
      for (int latitude = -85; latitude <= 85; latitude += 5) {
        points.emplace_back(longitude, static_cast<double>(latitude));
      }
    }
    return points;
  }
  points.reserve(361);
  const double decl_rad = declination * kDegToRad;
  for (int longitude = -180; longitude <= 180; ++longitude) {
    const double hour_angle = Rad(static_cast<double>(longitude) - subsolar_longitude);
    double latitude = Deg(std::atan(-std::cos(hour_angle) / std::tan(decl_rad)));
    latitude = std::clamp(latitude, -kTerminatorLatitudeLimit, kTerminatorLatitudeLimit);
    points.emplace_back(static_cast<double>(longitude), latitude);
  }
  return points;
}

ClockRules::ClockRules() : rules_(DefaultZoneRules()) {}

ClockRules::ClockRules(std::vector<ZoneRule> rules) : rules_(std::move(rules)) {}

bool ClockRules::ResolveLocalOffset(int64_t utc_ms, const std::string& zone_id,
                                    int* offset_seconds) const {
  return ResolveWith(rules_, utc_ms, zone_id, offset_seconds);
}

bool ClockRules::ToUtcMs(const std::string& zone_id, const LocalStamp& local, int64_t* utc_ms,
                         DstIssue* issue, bool second_occurrence) const {
  return ToUtcWith(rules_, zone_id, local, utc_ms, issue, second_occurrence);
}

bool ClockRules::SplitLocal(int64_t utc_ms, const std::string& zone_id, LocalStamp* local,
                            int* offset_seconds) const {
  return SplitWith(rules_, utc_ms, zone_id, local, offset_seconds);
}

const ClockRules& DefaultClockRules() {
  static const ClockRules rules;
  return rules;
}

}  // namespace dw::runtime
