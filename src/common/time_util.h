#pragma once

#include <cstdint>
#include <string>

namespace dw {

// 功能：把本地日期时间文本解释为绝对 UTC 毫秒。
// 参数：text 接受 "YYYY-MM-DD HH:MM[:SS]" 或 "YYYY-MM-DDTHH:MM[:SS]"。
// 返回：成功返回 true；非法日期、越界字段或 DST 不存在的时间返回 false。
bool ParseLocalDateTimeMs(const std::string& text, int64_t* utc_ms);

// 功能：把绝对 UTC 毫秒格式化为本地日期时间，供界面编辑与展示。
// 参数：seconds=true 时包含秒；失败返回空字符串。
std::string FormatLocalDateTimeMs(int64_t utc_ms, bool seconds);

// 功能：把时长格式化为 HH:MM:SS 或 D:HH:MM:SS；负数按 0 处理。
std::string FormatDurationHms(int64_t milliseconds);

// 功能：本地日历日期起始时刻（UTC 毫秒）；用于跨日刷新。
int64_t LocalDayStartMs(int64_t utc_ms);

}  // namespace dw
