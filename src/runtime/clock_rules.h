#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "calendar/calendar_model.h"

namespace dw::runtime {

// 功能：当地时间解释结果。kGap 表示该墙钟分钟不存在（春季前跳），ToUtcMs 已
// 顺延到首个有效分钟；kOverlap 表示该分钟出现两次（秋季回拨），默认取第一次，
// second_occurrence=true 时取第二次。
enum class DstIssue { kNone, kGap, kOverlap };

// 功能：一个时区规则。zone_id 使用 Windows 时区键（UTF-8，如
// "Eastern Standard Time"），与 CityEntry::windows_zone_key 一致；
// utc_offset_seconds 为标准时偏移（东正西负）；has_dst 决定是否应用该键对应的
// 夏令时方案。
struct ZoneRule {
  std::string zone_id;
  int utc_offset_seconds = 0;
  bool has_dst = false;
};

// 功能：当地墙钟字段。秒可选，范围校验失败时 ToUtcMs 返回 false。
struct LocalStamp {
  int year = 1970;
  int month = 1;
  int day = 1;
  int hour = 0;
  int minute = 0;
  int second = 0;
};

// 功能：一个城市在某一 UTC 瞬间的当地时间。
// 说明：local_minutes 为 0..1439；时区键不可解析时置 -1，界面显示“—”而不是
//       伪造时间。day_offset 相对宿主当前本地日期，取 -1/0/+1；offset_minutes
//       是实际偏移（含夏令时），覆盖 +5:30、+5:45 等半小时/45 分钟时区。
struct CityTime {
  std::string city_id;
  calendar::Date local_date;
  int local_minutes = -1;
  int day_offset = 0;
  int offset_minutes = 0;
};

// 功能：某地某日的日出日落。valid=true 表示计算完成；polar_day/polar_night 为
// 真时 sunrise_minutes/sunset_minutes 为 -1。valid=false 表示输入非法或计算失败。
struct SunTimes {
  bool valid = false;
  bool polar_day = false;
  bool polar_night = false;
  int sunrise_minutes = -1;
  int sunset_minutes = -1;
};

// 功能：内置最小规则表，覆盖 0.9.5 四城与 C5 验收城市（北京、纽约、伦敦、
// 加德满都、阿德莱德等）。来源为公开的 Windows 时区键与 2007 年后的美国/欧盟/
// 澳洲夏令时规则；不含历史变更、战时夏令时和逐年立法调整。误差边界：2007 年
// 以后的整点边界与 Windows 一致，分钟级差异不超过 1 分钟；历史日期与未来立法
// 变化需整合方用随包 tzdata 替换本表。
const std::vector<ZoneRule>& DefaultZoneRules();

// 功能：按 UTC 毫秒返回该时区当时的实际偏移（含夏令时）。
// 返回：zone_id 不在规则表时返回 false 且不修改 *offset_seconds。
bool ResolveLocalOffset(int64_t utc_ms, const std::string& zone_id, int* offset_seconds);

// 功能：把当地墙钟解释为 UTC 毫秒。
// 参数：second_occurrence 只在 kOverlap 时有效，true 表示取第二次出现。
// 返回：日期/字段非法或时区不可解析返回 false；*issue 报告缺口或重叠。
bool ToUtcMs(const std::string& zone_id, const LocalStamp& local, int64_t* utc_ms,
             DstIssue* issue, bool second_occurrence = false);

// 功能：把 UTC 毫秒拆成该时区的当地墙钟字段，并返回实际偏移。
// 返回：时区不可解析返回 false。
bool SplitLocal(int64_t utc_ms, const std::string& zone_id, LocalStamp* local,
                int* offset_seconds);

// 功能：计算城市当地时间。时区不可解析时 local_minutes=-1、day_offset=0，
//       城市仍保留在列表中，供界面提示“时区不可用”。
// 参数：utc_ms 由调用方一次读取后逐城传入，禁止每城各自读系统时钟。
CityTime LocalTimeFor(const struct CityEntry& city, int64_t utc_ms);

// 功能：按 NOAA 简化太阳位置公式计算当地日出日落。
// 参数：latitude/longitude 为十进制度（东经、北纬为正）；utc_offset_hours 为该
//       地当日实际偏移（含夏令时）。
// 返回：日期非法或经纬度越界时 valid=false；极昼/极夜置位并返回 -1 分钟。
// 误差：中低纬度约 ±2 分钟，高纬 ±10 分钟；不含海拔与异常折射，极区临界日可能
//       相差一天。该结果只用于展示，不驱动提醒。
SunTimes ComputeSunTimes(const calendar::Date& date, double latitude, double longitude,
                         double utc_offset_hours);

// 功能：返回指定 UTC 时刻晨昏线的经纬度点列。
// 说明：经度 -180..180，纬度按 90° 太阳天顶角求交并夹取到 ±89.5°；采样粒度为
//       1° 经度（最多 361 点），春分/秋分 ±0.05° 内退化为两条子午线（最多 70 点）。
//       点列首尾在 ±180° 处不闭合；调用方投影后按屏幕 x 跳变切段。
std::vector<std::pair<double, double>> TerminatorPoints(int64_t utc_ms);

// 功能：可替换规则表的时区换算门面。窗口默认使用 DefaultClockRules()；需要
// 随包 tzdata 时由 App 构造自定义表并传入 TimeSession/窗口。
// 生命周期：值类型，规则表在构造时复制，之后只读。
class ClockRules {
 public:
  ClockRules();
  explicit ClockRules(std::vector<ZoneRule> rules);
  ClockRules(const ClockRules&) = default;
  ClockRules& operator=(const ClockRules&) = default;

  bool ResolveLocalOffset(int64_t utc_ms, const std::string& zone_id,
                          int* offset_seconds) const;
  bool ToUtcMs(const std::string& zone_id, const LocalStamp& local, int64_t* utc_ms,
               DstIssue* issue, bool second_occurrence = false) const;
  bool SplitLocal(int64_t utc_ms, const std::string& zone_id, LocalStamp* local,
                  int* offset_seconds) const;
  const std::vector<ZoneRule>& rules() const { return rules_; }

 private:
  std::vector<ZoneRule> rules_;
};

// 功能：进程内只读的默认规则表门面。
const ClockRules& DefaultClockRules();

}  // namespace dw::runtime
