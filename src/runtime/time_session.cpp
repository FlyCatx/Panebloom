// 秒表、计时与专注会话状态。主要接口为 SystemNowMs、SteadyNowMs、FiniteNumber。
#include "i18n/localization.h"
#include "runtime/time_session.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <limits>
#include <set>
#include <string>
#include <utility>

#include "cJSON.h"
#include "calendar/calendar_model.h"
#include "common/json.h"
#include "common/path.h"
#include "common/strings.h"
#include "common/time_util.h"
#include "runtime/clock_rules.h"

namespace dw::runtime {
namespace {

using dw::calendar::Date;

constexpr int64_t kWallClockBackstepToleranceMs = 2000;
constexpr size_t kMaxSessionFileBytes = 2ull * 1024ull * 1024ull;
constexpr int kMaxRepeatLookaheadDays = 15;

int64_t SystemNowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}

int64_t SteadyNowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

bool FiniteNumber(double value) { return std::isfinite(value); }

bool ValidText(const std::string& text, size_t max_bytes, bool allow_empty,
               std::string* error, const char* field) {
  if (text.size() > max_bytes) {
    if (error) *error = std::string(field) + " is too long";
    return false;
  }
  if (!allow_empty && text.empty()) {
    if (error) *error = std::string(field) + " is empty";
    return false;
  }
  if (!dw::IsValidUtf8(text) || text.find('\0') != std::string::npos) {
    if (error) *error = std::string(field) + " is not valid UTF-8";
    return false;
  }
  return true;
}

const char* KindName(SessionKind kind) {
  switch (kind) {
    case SessionKind::kWorldClock: return "world_clock";
    case SessionKind::kAlarm: return "alarm";
    case SessionKind::kStopwatch: return "stopwatch";
    case SessionKind::kCountdown: return "countdown";
    case SessionKind::kFocus: return "focus";
  }
  return "countdown";
}

bool ParseKind(const std::string& text, SessionKind* kind) {
  if (text == "world_clock") *kind = SessionKind::kWorldClock;
  else if (text == "alarm") *kind = SessionKind::kAlarm;
  else if (text == "stopwatch") *kind = SessionKind::kStopwatch;
  else if (text == "countdown") *kind = SessionKind::kCountdown;
  else if (text == "focus") *kind = SessionKind::kFocus;
  else return false;
  return true;
}

const char* StateName(SessionState state) {
  switch (state) {
    case SessionState::kIdle: return "idle";
    case SessionState::kRunning: return "running";
    case SessionState::kPaused: return "paused";
    case SessionState::kExpired: return "expired";
    case SessionState::kCancelled: return "cancelled";
  }
  return "idle";
}

bool ParseState(const std::string& text, SessionState* state) {
  if (text == "idle") *state = SessionState::kIdle;
  else if (text == "running") *state = SessionState::kRunning;
  else if (text == "paused") *state = SessionState::kPaused;
  else if (text == "expired") *state = SessionState::kExpired;
  else if (text == "cancelled") *state = SessionState::kCancelled;
  else return false;
  return true;
}

const char* PolicyName(AlarmZonePolicy policy) {
  return policy == AlarmZonePolicy::kFixed ? "fixed" : "follow_local";
}

bool ParsePolicy(const std::string& text, AlarmZonePolicy* policy) {
  if (text == "fixed") *policy = AlarmZonePolicy::kFixed;
  else if (text == "follow_local") *policy = AlarmZonePolicy::kFollowLocal;
  else return false;
  return true;
}

bool IsTimerKind(SessionKind kind) {
  return kind == SessionKind::kStopwatch || kind == SessionKind::kCountdown ||
         kind == SessionKind::kFocus;
}

bool IsKnownPhase(const std::string& phase) {
  return phase == "focus" || phase == "short" || phase == "long";
}

std::string TwoDigits(int value) {
  char buffer[8] = {};
  std::snprintf(buffer, sizeof(buffer), "%02d", value);
  return buffer;
}

// 功能：把当地日期和当日分钟拼成 time_util 接受的形式；仅供 follow_local 使用。
std::string LocalDateTimeText(const Date& date, int minutes) {
  return dw::calendar::FormatDate(date) + " " + TwoDigits(minutes / 60) + ":" +
         TwoDigits(minutes % 60);
}

// 功能：读取对象成员；缺失返回 nullptr。只用于本文件的结构解析。
const cJSON* Member(const cJSON* object, const char* key) {
  return object && cJSON_IsObject(object)
             ? cJSON_GetObjectItemCaseSensitive(object, key)
             : nullptr;
}

bool ReadString(const cJSON* object, const char* key, std::string* output, bool required,
                std::string* error, const std::string& path) {
  const cJSON* item = Member(object, key);
  if (!item || cJSON_IsNull(item)) {
    if (required) {
      if (error) *error = path + "." + key + " is missing";
      return false;
    }
    output->clear();
    return true;
  }
  if (!cJSON_IsString(item) || !item->valuestring) {
    if (error) *error = path + "." + key + " is not a string";
    return false;
  }
  *output = item->valuestring;
  return true;
}

bool ReadInt64(const cJSON* object, const char* key, int64_t* output, bool required,
               std::string* error, const std::string& path) {
  const cJSON* item = Member(object, key);
  if (!item || cJSON_IsNull(item)) {
    if (required) {
      if (error) *error = path + "." + key + " is missing";
      return false;
    }
    *output = 0;
    return true;
  }
  if (!cJSON_IsNumber(item) || !FiniteNumber(item->valuedouble)) {
    if (error) *error = path + "." + key + " is not a number";
    return false;
  }
  const double value = item->valuedouble;
  if (value < static_cast<double>(std::numeric_limits<int64_t>::min()) ||
      value > static_cast<double>(std::numeric_limits<int64_t>::max()) ||
      std::floor(value) != value) {
    if (error) *error = path + "." + key + " is not an integer";
    return false;
  }
  *output = static_cast<int64_t>(value);
  return true;
}

bool ReadInt(const cJSON* object, const char* key, int* output, bool required,
             std::string* error, const std::string& path) {
  int64_t value = 0;
  if (!ReadInt64(object, key, &value, required, error, path)) return false;
  if (value < std::numeric_limits<int>::min() || value > std::numeric_limits<int>::max()) {
    if (error) *error = path + "." + key + " is out of range";
    return false;
  }
  *output = static_cast<int>(value);
  return true;
}

bool ReadBool(const cJSON* object, const char* key, bool* output, bool required,
              std::string* error, const std::string& path) {
  const cJSON* item = Member(object, key);
  if (!item || cJSON_IsNull(item)) {
    if (required) {
      if (error) *error = path + "." + key + " is missing";
      return false;
    }
    *output = false;
    return true;
  }
  if (!cJSON_IsBool(item)) {
    if (error) *error = path + "." + key + " is not a boolean";
    return false;
  }
  *output = cJSON_IsTrue(item) != 0;
  return true;
}

}  // namespace

TimeSession::TimeSession() = default;

// ---------------------------------------------------------------------------
// 时间基准

int64_t TimeSession::NowUnixMs() const { return clock_ ? clock_() : SystemNowMs(); }

int64_t TimeSession::MonotonicMs() const {
  return monotonic_ ? monotonic_() : SteadyNowMs();
}

void TimeSession::SetClockForTesting(std::function<int64_t()> clock) {
  clock_ = std::move(clock);
}

void TimeSession::SetMonotonicForTesting(std::function<int64_t()> clock) {
  monotonic_ = std::move(clock);
}

int64_t TimeSession::elapsed_unchecked(const TimerSession& session, int64_t now) const {
  if (session.state != SessionState::kRunning) {
    return std::clamp<int64_t>(session.accumulated_ms, 0, kMaxTimerDurationMs);
  }
  const int64_t steady_delta =
      std::max<int64_t>(0, MonotonicMs() - session.monotonic_base_ms);
  const int64_t utc_delta =
      std::max<int64_t>(0, now - session.checkpoint_unix_ms);
  int64_t elapsed = session.accumulated_ms + std::max(steady_delta, utc_delta);
  if (session.duration_ms > 0) {
    elapsed = std::min(elapsed, session.duration_ms);
  }
  return std::clamp<int64_t>(elapsed, 0, kMaxTimerDurationMs);
}

int64_t TimeSession::ElapsedMs(const TimerSession& session, int64_t now_unix_ms) const {
  return elapsed_unchecked(session, now_unix_ms);
}

int64_t TimeSession::RemainingMs(const TimerSession& session, int64_t now_unix_ms) const {
  if (session.kind == SessionKind::kStopwatch || session.duration_ms <= 0) return 0;
  return std::max<int64_t>(0, session.duration_ms - elapsed_unchecked(session, now_unix_ms));
}

void TimeSession::Reconcile(int64_t now_unix_ms) {
  for (TimerSession& session : sessions_) {
    if (session.state != SessionState::kRunning) continue;
    if (now_unix_ms + kWallClockBackstepToleranceMs >= session.checkpoint_unix_ms) continue;
    // 墙钟回拨：保留单调量已经走过的时长，重建 UTC 锚点，避免出现负时长。
    int64_t elapsed = session.accumulated_ms +
                      std::max<int64_t>(0, MonotonicMs() - session.monotonic_base_ms);
    elapsed = std::clamp<int64_t>(elapsed, 0, kMaxTimerDurationMs);
    session.accumulated_ms = session.duration_ms > 0
                                 ? std::min(elapsed, session.duration_ms)
                                 : elapsed;
    session.checkpoint_unix_ms = now_unix_ms;
    session.monotonic_base_ms = MonotonicMs();
    if (session.kind != SessionKind::kStopwatch && session.duration_ms > 0) {
      session.deadline_unix_ms =
          now_unix_ms + std::max<int64_t>(0, session.duration_ms - session.accumulated_ms);
    }
  }
}

void TimeSession::RebaseCheckpoints(int64_t now_unix_ms) {
  for (TimerSession& session : sessions_) {
    if (session.state != SessionState::kRunning) continue;
    const int64_t steady_delta =
        std::max<int64_t>(0, MonotonicMs() - session.monotonic_base_ms);
    int64_t elapsed = session.accumulated_ms + steady_delta;
    if (session.duration_ms > 0) elapsed = std::min(elapsed, session.duration_ms);
    session.accumulated_ms = std::clamp<int64_t>(elapsed, 0, kMaxTimerDurationMs);
    session.checkpoint_unix_ms = now_unix_ms;
    session.monotonic_base_ms = MonotonicMs();
    if (session.kind != SessionKind::kStopwatch && session.duration_ms > 0) {
      session.deadline_unix_ms =
          now_unix_ms + std::max<int64_t>(0, session.duration_ms - session.accumulated_ms);
    }
  }
}

// ---------------------------------------------------------------------------
// 集合与查询

TimerSession* TimeSession::FindMutable(const std::string& id) {
  for (TimerSession& session : sessions_) {
    if (session.id == id) return &session;
  }
  return nullptr;
}

TimerSession* TimeSession::FindSession(const std::string& id) {
  return FindMutable(id);
}

const TimerSession* TimeSession::FindSession(const std::string& id) const {
  for (const TimerSession& session : sessions_) {
    if (session.id == id) return &session;
  }
  return nullptr;
}

std::string TimeSession::NewSessionId(const std::string& prefix) const {
  const std::string base = prefix.empty() ? "session" : prefix;
  for (int index = 1; index < 100000; ++index) {
    const std::string candidate = base + "-" + std::to_string(index);
    bool used = false;
    for (const TimerSession& session : sessions_) {
      if (session.id == candidate) {
        used = true;
        break;
      }
    }
    if (used) continue;
    for (const Alarm& alarm : alarms_) {
      if (alarm.id == candidate) {
        used = true;
        break;
      }
    }
    if (!used) return candidate;
  }
  return base + "-overflow";
}

TimerSession* TimeSession::EnsureSession(const std::string& id, SessionKind kind,
                                         int64_t duration_ms, std::string* error) {
  if (!IsTimerKind(kind)) {
    if (error) *error = "session kind does not hold a timer";
    return nullptr;
  }
  if (!ValidText(id, kMaxSessionIdBytes, false, error, "session.id")) return nullptr;
  if (TimerSession* existing = FindMutable(id)) {
    if (existing->kind != kind) {
      if (error) *error = "session id already used by another kind";
      return nullptr;
    }
    return existing;
  }
  if (sessions_.size() >= kMaxTimerSessions) {
    if (error) *error = "too many timer sessions";
    return nullptr;
  }
  if (duration_ms < 0 || duration_ms > kMaxTimerDurationMs) {
    if (error) *error = "session duration is out of range";
    return nullptr;
  }
  if (kind != SessionKind::kStopwatch && duration_ms <= 0) {
    if (error) *error = "countdown and focus require a positive duration";
    return nullptr;
  }
  TimerSession session;
  session.id = id;
  session.kind = kind;
  session.state = SessionState::kIdle;
  session.duration_ms = kind == SessionKind::kStopwatch ? 0 : duration_ms;
  session.phase = kind == SessionKind::kFocus ? "focus" : std::string();
  session.revision = 1;
  sessions_.push_back(std::move(session));
  return &sessions_.back();
}

bool TimeSession::RemoveSession(const std::string& id, std::string* error) {
  for (auto it = sessions_.begin(); it != sessions_.end(); ++it) {
    if (it->id != id) continue;
    if (it->state == SessionState::kRunning || it->state == SessionState::kPaused) {
      if (error) *error = "stop the session before removing it";
      return false;
    }
    sessions_.erase(it);
    return true;
  }
  if (error) *error = "session not found";
  return false;
}

// ---------------------------------------------------------------------------
// 专注设置

bool TimeSession::ValidateFocus(const FocusSettings& focus, std::string* error) const {
  if (focus.focus_minutes < 1 || focus.focus_minutes > 180) {
    if (error) *error = "focus minutes must be 1..180";
    return false;
  }
  if (focus.short_minutes < 1 || focus.short_minutes > 60) {
    if (error) *error = "short break minutes must be 1..60";
    return false;
  }
  if (focus.long_minutes < 1 || focus.long_minutes > 120) {
    if (error) *error = "long break minutes must be 1..120";
    return false;
  }
  if (focus.rounds_before_long < 2 || focus.rounds_before_long > 12) {
    if (error) *error = "rounds before long break must be 2..12";
    return false;
  }
  return true;
}

bool TimeSession::SetFocusSettings(const FocusSettings& settings, std::string* error) {
  if (!ValidateFocus(settings, error)) return false;
  focus_ = settings;
  // 空闲会话按新设置更新待开始时长的显示；运行中的当前阶段保持不变。
  for (TimerSession& session : sessions_) {
    if (session.kind != SessionKind::kFocus) continue;
    if (session.state == SessionState::kRunning || session.state == SessionState::kPaused) {
      continue;
    }
    session.duration_ms = FocusPhaseDurationMs(session.phase);
    session.accumulated_ms = 0;
    session.deadline_unix_ms = 0;
    Touch(&session);
  }
  return true;
}

int64_t TimeSession::phase_duration_for(const FocusSettings& focus,
                                        const std::string& phase) const {
  const int minutes = phase == "short" ? focus.short_minutes
                      : phase == "long" ? focus.long_minutes
                                        : focus.focus_minutes;
  return static_cast<int64_t>(std::max(1, minutes)) * 60000;
}

int64_t TimeSession::FocusPhaseDurationMs(const std::string& phase) const {
  return phase_duration_for(focus_, phase);
}

std::string TimeSession::next_phase(const FocusSettings& focus, const std::string& phase,
                                    int round) const {
  if (phase == "focus") {
    const int interval = std::max(2, focus.rounds_before_long);
    return round > 0 && round % interval == 0 ? "long" : "short";
  }
  return "focus";
}

// ---------------------------------------------------------------------------
// 命令

bool TimeSession::CheckRevision(const TimerSession& session, uint64_t expected_revision,
                                std::string* error) const {
  if (expected_revision != 0 && session.revision != expected_revision) {
    if (error) *error = "session revision changed";
    return false;
  }
  return true;
}

void TimeSession::Touch(TimerSession* session) {
  if (!session) return;
  ++session->revision;
}

bool TimeSession::Start(const std::string& id, uint64_t expected_revision,
                        std::string* error) {
  const int64_t now = NowUnixMs();
  Reconcile(now);
  TimerSession* session = FindMutable(id);
  if (!session) {
    if (error) *error = "session not found";
    return false;
  }
  if (!CheckRevision(*session, expected_revision, error)) return false;
  if (session->state == SessionState::kRunning) {
    if (error) *error = "session is already running";
    return false;
  }
  if (session->state == SessionState::kPaused) {
    if (error) *error = "session is paused; resume it instead";
    return false;
  }
  if (session->kind == SessionKind::kFocus) {
    if (!IsKnownPhase(session->phase)) session->phase = "focus";
    session->duration_ms = FocusPhaseDurationMs(session->phase);
  }
  if (session->kind != SessionKind::kStopwatch && session->duration_ms <= 0) {
    if (error) *error = "session duration is zero";
    return false;
  }
  session->state = SessionState::kRunning;
  session->accumulated_ms = 0;
  session->deadline_unix_ms =
      session->kind == SessionKind::kStopwatch ? 0 : now + session->duration_ms;
  session->checkpoint_unix_ms = now;
  session->monotonic_base_ms = MonotonicMs();
  session->laps.clear();
  Touch(session);
  return true;
}

bool TimeSession::Pause(const std::string& id, uint64_t expected_revision,
                        std::string* error) {
  const int64_t now = NowUnixMs();
  Reconcile(now);
  TimerSession* session = FindMutable(id);
  if (!session) {
    if (error) *error = "session not found";
    return false;
  }
  if (!CheckRevision(*session, expected_revision, error)) return false;
  if (session->state != SessionState::kRunning) {
    if (error) *error = "session is not running";
    return false;
  }
  session->accumulated_ms = elapsed_unchecked(*session, now);
  session->state = SessionState::kPaused;
  session->deadline_unix_ms = 0;
  session->checkpoint_unix_ms = now;
  session->monotonic_base_ms = 0;
  Touch(session);
  return true;
}

bool TimeSession::Resume(const std::string& id, uint64_t expected_revision,
                         std::string* error) {
  const int64_t now = NowUnixMs();
  Reconcile(now);
  TimerSession* session = FindMutable(id);
  if (!session) {
    if (error) *error = "session not found";
    return false;
  }
  if (!CheckRevision(*session, expected_revision, error)) return false;
  if (session->state != SessionState::kPaused) {
    if (error) *error = "session is not paused";
    return false;
  }
  session->state = SessionState::kRunning;
  session->checkpoint_unix_ms = now;
  session->monotonic_base_ms = MonotonicMs();
  session->deadline_unix_ms =
      session->kind == SessionKind::kStopwatch
          ? 0
          : now + std::max<int64_t>(0, session->duration_ms - session->accumulated_ms);
  Touch(session);
  return true;
}

bool TimeSession::Reset(const std::string& id, uint64_t expected_revision,
                        std::string* error) {
  const int64_t now = NowUnixMs();
  Reconcile(now);
  TimerSession* session = FindMutable(id);
  if (!session) {
    if (error) *error = "session not found";
    return false;
  }
  if (!CheckRevision(*session, expected_revision, error)) return false;
  session->state = SessionState::kIdle;
  session->accumulated_ms = 0;
  session->deadline_unix_ms = 0;
  session->checkpoint_unix_ms = 0;
  session->monotonic_base_ms = 0;
  session->laps.clear();
  if (session->kind == SessionKind::kFocus) {
    session->phase = "focus";
    session->round = 0;
    session->duration_ms = FocusPhaseDurationMs("focus");
  } else if (session->kind == SessionKind::kStopwatch) {
    session->duration_ms = 0;
  }
  Touch(session);
  return true;
}

bool TimeSession::Stop(const std::string& id, uint64_t expected_revision,
                       std::string* error) {
  const int64_t now = NowUnixMs();
  Reconcile(now);
  TimerSession* session = FindMutable(id);
  if (!session) {
    if (error) *error = "session not found";
    return false;
  }
  if (!CheckRevision(*session, expected_revision, error)) return false;
  if (session->state != SessionState::kRunning && session->state != SessionState::kPaused) {
    if (error) *error = "session is not active";
    return false;
  }
  if (session->state == SessionState::kRunning) {
    session->accumulated_ms = elapsed_unchecked(*session, now);
  }
  session->state = SessionState::kCancelled;
  session->deadline_unix_ms = 0;
  session->monotonic_base_ms = 0;
  Touch(session);
  return true;
}

bool TimeSession::Skip(const std::string& id, uint64_t expected_revision,
                       std::string* error) {
  const int64_t now = NowUnixMs();
  Reconcile(now);
  TimerSession* session = FindMutable(id);
  if (!session) {
    if (error) *error = "session not found";
    return false;
  }
  if (session->kind != SessionKind::kFocus) {
    if (error) *error = "only focus sessions can skip a phase";
    return false;
  }
  if (!CheckRevision(*session, expected_revision, error)) return false;
  if (session->state == SessionState::kCancelled) {
    if (error) *error = "session is cancelled";
    return false;
  }
  if (!IsKnownPhase(session->phase)) session->phase = "focus";
  // 跳过不计完成：round 保持不变，长休只由已完成轮数决定。
  session->phase = next_phase(focus_, session->phase, session->round);
  session->duration_ms = FocusPhaseDurationMs(session->phase);
  session->accumulated_ms = 0;
  session->checkpoint_unix_ms = now;
  session->monotonic_base_ms = MonotonicMs();
  if (focus_.auto_start) {
    session->state = SessionState::kRunning;
    session->deadline_unix_ms = now + session->duration_ms;
  } else {
    session->state = SessionState::kIdle;
    session->deadline_unix_ms = 0;
  }
  Touch(session);
  return true;
}

bool TimeSession::AddLap(const std::string& id, uint64_t expected_revision,
                         std::string* error) {
  const int64_t now = NowUnixMs();
  Reconcile(now);
  TimerSession* session = FindMutable(id);
  if (!session) {
    if (error) *error = "session not found";
    return false;
  }
  if (session->kind != SessionKind::kStopwatch) {
    if (error) *error = "laps are only available for a stopwatch";
    return false;
  }
  if (!CheckRevision(*session, expected_revision, error)) return false;
  if (session->state != SessionState::kRunning) {
    if (error) *error = "stopwatch is not running";
    return false;
  }
  if (session->laps.size() >= kMaxLaps) {
    if (error) *error = "lap limit reached";
    return false;
  }
  session->laps.push_back(elapsed_unchecked(*session, now));
  Touch(session);
  return true;
}

bool TimeSession::Extend(const std::string& id, int64_t extra_ms,
                         uint64_t expected_revision, std::string* error) {
  const int64_t now = NowUnixMs();
  Reconcile(now);
  TimerSession* session = FindMutable(id);
  if (!session) {
    if (error) *error = "session not found";
    return false;
  }
  if (session->kind != SessionKind::kCountdown) {
    if (error) *error = "extend is only available for a countdown";
    return false;
  }
  if (!CheckRevision(*session, expected_revision, error)) return false;
  if (session->state != SessionState::kRunning && session->state != SessionState::kPaused) {
    if (error) *error = "countdown is not active";
    return false;
  }
  if (extra_ms <= 0 || extra_ms > kMaxExtendMs) {
    if (error) *error = "extend amount is out of range";
    return false;
  }
  if (session->duration_ms > kMaxTimerDurationMs - extra_ms) {
    if (error) *error = "extended duration exceeds the limit";
    return false;
  }
  session->duration_ms += extra_ms;
  if (session->state == SessionState::kRunning) {
    session->deadline_unix_ms += extra_ms;
  }
  Touch(session);
  return true;
}

// ---------------------------------------------------------------------------
// 闹钟

int64_t TimeSession::ComputeNextTrigger(const Alarm& alarm, int64_t after_unix_ms) const {
  if (alarm.local_time_minutes < 0 || alarm.local_time_minutes >= 1440) return 0;
  const int lookahead =
      alarm.repeat_weekdays.empty() ? 2 : kMaxRepeatLookaheadDays;
  Date base;
  std::string zone = alarm.zone_id;
  if (alarm.zone_policy == AlarmZonePolicy::kFollowLocal) {
    if (after_unix_ms <= 0) return 0;
    base = dw::calendar::LocalDateFromUnixMs(after_unix_ms);
  } else {
    LocalStamp stamp{};
    int offset_seconds = 0;
    if (!SplitLocal(after_unix_ms, zone, &stamp, &offset_seconds)) return 0;
    base = Date{stamp.year, stamp.month, stamp.day};
    if (!base.valid()) return 0;
  }
  for (int day = 0; day < lookahead; ++day) {
    const Date date = dw::calendar::AddDays(base, day);
    if (!alarm.repeat_weekdays.empty()) {
      const int weekday = dw::calendar::DayOfWeekSunday(date);
      bool match = false;
      for (int value : alarm.repeat_weekdays) {
        if (value == weekday) {
          match = true;
          break;
        }
      }
      if (!match) continue;
    }
    // 固定时区由 ToUtcMs 处理春季缺口；跟随本地区用 ParseLocalDateTimeMs 试到首个
    // 有效分钟。当天时刻已过则直接进入下一天，不能把分钟一路加到“现在之后”。
    int64_t candidate = 0;
    if (alarm.zone_policy == AlarmZonePolicy::kFollowLocal) {
      for (int shift = 0; shift <= 120; ++shift) {
        const int minutes = alarm.local_time_minutes + shift;
        if (minutes >= 1440) break;
        if (!dw::ParseLocalDateTimeMs(LocalDateTimeText(date, minutes), &candidate)) {
          continue;
        }
        if (candidate > after_unix_ms) return candidate;
        break;
      }
      continue;
    }
    LocalStamp stamp{date.year, date.month, date.day, alarm.local_time_minutes / 60,
                     alarm.local_time_minutes % 60, 0};
    DstIssue issue = DstIssue::kNone;
    if (!ToUtcMs(zone, stamp, &candidate, &issue)) continue;
    if (candidate > after_unix_ms) return candidate;
  }
  return 0;
}

bool TimeSession::AddAlarm(const Alarm& alarm, std::string* error) {
  if (!ValidateAlarm(alarm, error)) return false;
  for (const Alarm& existing : alarms_) {
    if (existing.id == alarm.id) {
      if (error) *error = "alarm id already exists";
      return false;
    }
  }
  if (alarms_.size() >= kMaxAlarms) {
    if (error) *error = "too many alarms";
    return false;
  }
  Alarm stored = alarm;
  stored.next_trigger_unix_ms =
      stored.enabled ? ComputeNextTrigger(stored, NowUnixMs()) : 0;
  if (stored.enabled && stored.next_trigger_unix_ms <= 0) {
    if (error) *error = "alarm has no valid next trigger in its zone";
    return false;
  }
  alarms_.push_back(std::move(stored));
  return true;
}

// 更新前先核验下一次触发，取消或校验失败不改变原排期。
bool TimeSession::UpdateAlarm(const Alarm& alarm, std::string* error) {
  auto* target=FindAlarm(alarm.id);
  if(!target || !ValidateAlarm(alarm,error)) return false;
  auto next=alarm.enabled?ComputeNextTrigger(alarm,NowUnixMs()):0;
  if(alarm.enabled && next<=0) {if(error) *error=i18n::T(i18n::S::kTimeSessionCannotCalculateNextAlarm);return false;}
  *target=alarm;
  target->next_trigger_unix_ms=next;
  return true;
}

bool TimeSession::RemoveAlarm(const std::string& id, std::string* error) {
  for (auto it = alarms_.begin(); it != alarms_.end(); ++it) {
    if (it->id == id) {
      alarms_.erase(it);
      return true;
    }
  }
  if (error) *error = "alarm not found";
  return false;
}

Alarm* TimeSession::FindAlarm(const std::string& id) {
  for (Alarm& alarm : alarms_) {
    if (alarm.id == id) return &alarm;
  }
  return nullptr;
}

const Alarm* TimeSession::FindAlarm(const std::string& id) const {
  for (const Alarm& alarm : alarms_) {
    if (alarm.id == id) return &alarm;
  }
  return nullptr;
}

bool TimeSession::SetAlarmEnabled(const std::string& id, bool enabled, std::string* error) {
  Alarm* alarm = FindAlarm(id);
  if (!alarm) {
    if (error) *error = "alarm not found";
    return false;
  }
  alarm->enabled = enabled;
  alarm->next_trigger_unix_ms =
      enabled ? ComputeNextTrigger(*alarm, NowUnixMs()) : 0;
  if (enabled && alarm->next_trigger_unix_ms <= 0) {
    alarm->enabled = false;
    if (error) *error = "alarm time cannot be resolved in its zone";
    return false;
  }
  return true;
}

bool TimeSession::Snooze(const std::string& alarm_id, int minutes, std::string* error) {
  if (minutes <= 0 || minutes > kMaxAlarmSnoozeMinutes) {
    if (error) *error = "snooze minutes are out of range";
    return false;
  }
  Alarm* alarm = FindAlarm(alarm_id);
  if (!alarm) {
    if (error) *error = "alarm not found";
    return false;
  }
  alarm->snooze_minutes = minutes;
  alarm->enabled = true;
  alarm->next_trigger_unix_ms = NowUnixMs() + static_cast<int64_t>(minutes) * 60000;
  return true;
}

bool TimeSession::RescheduleAlarms(int64_t now_unix_ms, std::string* error) {
  int failures = 0;
  for (Alarm& alarm : alarms_) {
    if (!alarm.enabled) continue;
    const int64_t next = ComputeNextTrigger(alarm, now_unix_ms);
    if (next <= 0) {
      ++failures;
      continue;
    }
    alarm.next_trigger_unix_ms = next;
  }
  if (failures > 0) {
    if (error) {
      *error = std::to_string(failures) + " alarm(s) could not be scheduled";
    }
    return false;
  }
  return true;
}

// ---------------------------------------------------------------------------
// 到期

bool TimeSession::AdvanceFocus(TimerSession* session, int64_t now_unix_ms,
                               std::vector<DueNotice>* due) {
  if (!session || session->kind != SessionKind::kFocus) return false;
  if (!IsKnownPhase(session->phase)) session->phase = "focus";
  int64_t cursor = session->deadline_unix_ms;
  if (cursor <= 0) return false;
  int completed = 0;
  std::string last_phase = session->phase;
  const bool auto_start = focus_.auto_start;
  while (cursor <= now_unix_ms && completed < kMaxFocusCatchUpPhases) {
    last_phase = session->phase;
    if (last_phase == "focus") {
      session->round = std::min(1000000, session->round + 1);
    }
    session->phase = next_phase(focus_, last_phase, session->round);
    session->duration_ms = FocusPhaseDurationMs(session->phase);
    session->accumulated_ms = 0;
    ++completed;
    Touch(session);
    if (!auto_start) {
      // 下一阶段等待用户开始：显示完整时长，而不是 00:00。
      session->state = SessionState::kIdle;
      session->deadline_unix_ms = 0;
      session->checkpoint_unix_ms = 0;
      session->monotonic_base_ms = 0;
      break;
    }
    // 自动切段从计划边界推进，不按“现在”漂移。阶段起点 = 计划到期点 - 时长。
    cursor += session->duration_ms;
    session->checkpoint_unix_ms = cursor - session->duration_ms;
    session->monotonic_base_ms = MonotonicMs();
    session->deadline_unix_ms = cursor;
    session->state = SessionState::kRunning;
  }
  if (completed > 0) {
    if (auto_start && cursor <= now_unix_ms) {
      // 有界推进达到上限：剩余阶段放弃补响，停在已到期状态等待用户处理。
      session->state = SessionState::kExpired;
      session->deadline_unix_ms = 0;
      session->accumulated_ms = session->duration_ms;
    }
    due->push_back(DueNotice{session->id, SessionKind::kFocus, last_phase, session->revision,
                             completed});
  }
  return completed > 0;
}

std::vector<DueNotice> TimeSession::CollectDue(int64_t now_unix_ms) {
  std::vector<DueNotice> due;
  Reconcile(now_unix_ms);
  // 先按会话快照遍历；AdvanceFocus 不增删元素，引用保持有效。
  for (TimerSession& session : sessions_) {
    if (due.size() >= static_cast<size_t>(kMaxDueNotices)) return due;
    if (session.state != SessionState::kRunning) continue;
    if (session.deadline_unix_ms <= 0 || session.deadline_unix_ms > now_unix_ms) continue;
    if (session.kind == SessionKind::kFocus) {
      AdvanceFocus(&session, now_unix_ms, &due);
      continue;
    }
    if (session.kind != SessionKind::kCountdown) continue;
    session.state = SessionState::kExpired;
    session.accumulated_ms = session.duration_ms;
    session.deadline_unix_ms = 0;
    session.checkpoint_unix_ms = now_unix_ms;
    session.monotonic_base_ms = 0;
    Touch(&session);
    due.push_back(
        DueNotice{session.id, session.kind, session.phase, session.revision, 1});
  }
  for (Alarm& alarm : alarms_) {
    if (due.size() >= static_cast<size_t>(kMaxDueNotices)) return due;
    if (!alarm.enabled || alarm.next_trigger_unix_ms <= 0 ||
        alarm.next_trigger_unix_ms > now_unix_ms) {
      continue;
    }
    // 先推进下一次排期再追加，保证崩溃或重复调用不会二次响铃。
    if (alarm.repeat_weekdays.empty()) {
      alarm.enabled = false;
      alarm.next_trigger_unix_ms = 0;
    } else {
      int64_t next = ComputeNextTrigger(alarm, now_unix_ms);
      if (next <= now_unix_ms) {
        next = ComputeNextTrigger(alarm, now_unix_ms + 60000);
      }
      alarm.next_trigger_unix_ms = next > now_unix_ms ? next : 0;
      if (alarm.next_trigger_unix_ms == 0) alarm.enabled = false;
    }
    due.push_back(DueNotice{alarm.id, SessionKind::kAlarm, std::string(), 0, 1});
  }
  return due;
}

int64_t TimeSession::NextWakeUnixMs(int64_t now_unix_ms) const {
  int64_t next = 0;
  for (const TimerSession& session : sessions_) {
    if (session.state != SessionState::kRunning) continue;
    // 秒表没有到期点：不参与唤醒计划，避免返回 now 让 App 自旋。
    if (session.deadline_unix_ms <= 0) continue;
    int64_t deadline = session.deadline_unix_ms;
    if (deadline <= now_unix_ms) deadline = now_unix_ms;
    if (next == 0 || deadline < next) next = deadline;
  }
  for (const Alarm& alarm : alarms_) {
    if (!alarm.enabled || alarm.next_trigger_unix_ms <= 0) continue;
    if (alarm.next_trigger_unix_ms > now_unix_ms &&
        (next == 0 || alarm.next_trigger_unix_ms < next)) {
      next = alarm.next_trigger_unix_ms;
    }
  }
  return next;
}

// ---------------------------------------------------------------------------
// 校验

bool TimeSession::ValidateCity(const CityEntry& city, std::string* error) const {
  if (!ValidText(city.city_id, kMaxSessionIdBytes, false, error, "city.id")) return false;
  if (!ValidText(city.windows_zone_key, kMaxZoneIdBytes, false, error, "city.zone")) {
    return false;
  }
  if (!ValidText(city.local_name, kMaxCityNameBytes, false, error, "city.name")) return false;
  if (!FiniteNumber(city.latitude) || city.latitude < -90.0 || city.latitude > 90.0) {
    if (error) *error = "city latitude is out of range";
    return false;
  }
  if (!FiniteNumber(city.longitude) || city.longitude < -180.0 || city.longitude > 180.0) {
    if (error) *error = "city longitude is out of range";
    return false;
  }
  return true;
}

bool TimeSession::ValidateSession(const TimerSession& session, std::string* error) const {
  if (!ValidText(session.id, kMaxSessionIdBytes, false, error, "session.id")) return false;
  if (!IsTimerKind(session.kind)) {
    if (error) *error = "session kind must be stopwatch, countdown or focus";
    return false;
  }
  if (session.duration_ms < 0 || session.duration_ms > kMaxTimerDurationMs) {
    if (error) *error = "session duration is out of range";
    return false;
  }
  if (session.kind == SessionKind::kStopwatch) {
    if (session.duration_ms != 0) {
      if (error) *error = "stopwatch duration must be zero";
      return false;
    }
  } else if (session.duration_ms <= 0) {
    if (error) *error = "timed session requires a positive duration";
    return false;
  }
  if (session.accumulated_ms < 0 ||
      session.accumulated_ms > (session.duration_ms > 0 ? session.duration_ms
                                                       : kMaxTimerDurationMs)) {
    if (error) *error = "session accumulated time is out of range";
    return false;
  }
  if (session.deadline_unix_ms < 0 || session.deadline_unix_ms > kTimeSessionMaxUnixMs ||
      session.checkpoint_unix_ms < 0 || session.checkpoint_unix_ms > kTimeSessionMaxUnixMs ||
      session.monotonic_base_ms < 0) {
    if (error) *error = "session timestamp is out of range";
    return false;
  }
  if (session.state == SessionState::kRunning) {
    if (session.kind != SessionKind::kStopwatch && session.deadline_unix_ms <= 0) {
      if (error) *error = "running session requires a deadline";
      return false;
    }
  } else if (session.deadline_unix_ms != 0) {
    if (error) *error = "only a running session may keep a deadline";
    return false;
  }
  if (session.kind == SessionKind::kFocus) {
    if (!IsKnownPhase(session.phase)) {
      if (error) *error = "focus session phase is invalid";
      return false;
    }
  } else if (!session.phase.empty()) {
    if (error) *error = "only focus sessions carry a phase";
    return false;
  }
  if (session.round < 0 || session.round > 1000000) {
    if (error) *error = "focus round is out of range";
    return false;
  }
  if (session.laps.size() > kMaxLaps) {
    if (error) *error = "too many laps";
    return false;
  }
  int64_t previous = 0;
  for (int64_t lap : session.laps) {
    if (lap < previous || lap > kMaxTimerDurationMs) {
      if (error) *error = "lap values must be non-decreasing and bounded";
      return false;
    }
    previous = lap;
  }
  return true;
}

bool TimeSession::ValidateAlarm(const Alarm& alarm, std::string* error) const {
  if (!ValidText(alarm.id, kMaxSessionIdBytes, false, error, "alarm.id")) return false;
  if (alarm.local_time_minutes < 0 || alarm.local_time_minutes >= 1440) {
    if (error) *error = "alarm local time is out of range";
    return false;
  }
  if (!ValidText(alarm.label, kMaxAlarmLabelBytes, true, error, "alarm.label")) return false;
  if (alarm.zone_policy == AlarmZonePolicy::kFixed &&
      !ValidText(alarm.zone_id, kMaxZoneIdBytes, false, error, "alarm.zone_id")) {
    return false;
  }
  if (alarm.sound < 0 || alarm.sound>2) return false;
  if (alarm.snooze_minutes < 0 || alarm.snooze_minutes > kMaxAlarmSnoozeMinutes) {
    if (error) *error = "alarm snooze minutes are out of range";
    return false;
  }
  if (alarm.repeat_weekdays.size() > 7) {
    if (error) *error = "alarm has too many repeat weekdays";
    return false;
  }
  std::set<int> unique;
  for (int weekday : alarm.repeat_weekdays) {
    if (weekday < 0 || weekday > 6 || !unique.insert(weekday).second) {
      if (error) *error = "alarm repeat weekdays must be unique values 0..6";
      return false;
    }
  }
  if (alarm.next_trigger_unix_ms < 0 ||
      alarm.next_trigger_unix_ms > kTimeSessionMaxUnixMs) {
    if (error) *error = "alarm next trigger is out of range";
    return false;
  }
  return true;
}

bool TimeSession::SetCities(std::vector<CityEntry> cities, std::string* error) {
  if (cities.size() > kMaxCities) {
    if (error) *error = "too many cities";
    return false;
  }
  std::set<std::string> ids;
  for (const CityEntry& city : cities) {
    if (!ValidateCity(city, error)) return false;
    if (!ids.insert(city.city_id).second) {
      if (error) *error = "duplicate city id: " + city.city_id;
      return false;
    }
  }
  cities_ = std::move(cities);
  return true;
}

// ---------------------------------------------------------------------------
// 持久化

void TimeSession::RememberTimer(int64_t duration,int sound) {
  if(duration<=0 || duration>kMaxTimerDurationMs || sound<0 || sound>3) return;
  std::erase_if(recent_,[=](auto item){return item.duration_ms==duration && item.sound==sound;});
  recent_.insert(recent_.begin(),RecentTimer{duration,sound});
  if(recent_.size()>5) recent_.pop_back();
}
void TimeSession::ForgetTimer(size_t index) {
  if(index<recent_.size()) recent_.erase(recent_.begin()+index);
}
std::string TimeSession::Serialize() const {
  cJSON* root = cJSON_CreateObject();
  if (!root) return std::string();
  cJSON_AddNumberToObject(root, "schema_version", kTimeSessionSchemaVersion);

  cJSON* focus = cJSON_CreateObject();
  if (focus) {
    cJSON_AddNumberToObject(focus, "focus_minutes", focus_.focus_minutes);
    cJSON_AddNumberToObject(focus, "short_minutes", focus_.short_minutes);
    cJSON_AddNumberToObject(focus, "long_minutes", focus_.long_minutes);
    cJSON_AddNumberToObject(focus, "rounds_before_long", focus_.rounds_before_long);
    cJSON_AddBoolToObject(focus, "auto_start", focus_.auto_start);
    cJSON_AddItemToObject(root, "focus", focus);
  }

  if(auto* recent=cJSON_AddArrayToObject(root,"recent_timers")){
    for(auto entry:recent_){
      auto* item=cJSON_CreateObject();
      cJSON_AddNumberToObject(item,"duration_ms",double(entry.duration_ms));
      cJSON_AddNumberToObject(item,"sound",entry.sound);
      cJSON_AddItemToArray(recent,item);
    }
  }
  cJSON* cities = cJSON_CreateArray();
  if (cities) {
    for (const CityEntry& city : cities_) {
      cJSON* item = cJSON_CreateObject();
      if (!item) continue;
      cJSON_AddStringToObject(item, "city_id", city.city_id.c_str());
      cJSON_AddStringToObject(item, "windows_zone_key", city.windows_zone_key.c_str());
      cJSON_AddStringToObject(item, "local_name", city.local_name.c_str());
      cJSON_AddNumberToObject(item, "latitude", city.latitude);
      cJSON_AddNumberToObject(item, "longitude", city.longitude);
      cJSON_AddNumberToObject(item, "sort", city.sort);
      cJSON_AddItemToArray(cities, item);
    }
    cJSON_AddItemToObject(root, "cities", cities);
  }

  cJSON* sessions = cJSON_CreateArray();
  if (sessions) {
    for (const TimerSession& session : sessions_) {
      cJSON* item = cJSON_CreateObject();
      if (!item) continue;
      cJSON_AddStringToObject(item, "id", session.id.c_str());
      cJSON_AddStringToObject(item, "kind", KindName(session.kind));
      cJSON_AddStringToObject(item, "state", StateName(session.state));
      cJSON_AddNumberToObject(item,"sound",session.sound);
      cJSON_AddNumberToObject(item, "duration_ms",
                              static_cast<double>(session.duration_ms));
      cJSON_AddNumberToObject(item, "accumulated_ms",
                              static_cast<double>(session.accumulated_ms));
      cJSON_AddNumberToObject(item, "deadline_unix_ms",
                              static_cast<double>(session.deadline_unix_ms));
      cJSON_AddNumberToObject(item, "checkpoint_unix_ms",
                              static_cast<double>(session.checkpoint_unix_ms));
      cJSON_AddNumberToObject(item, "monotonic_base_ms",
                              static_cast<double>(session.monotonic_base_ms));
      cJSON_AddStringToObject(item, "phase", session.phase.c_str());
      cJSON_AddNumberToObject(item, "round", session.round);
      cJSON_AddNumberToObject(item, "revision", static_cast<double>(session.revision));
      cJSON* laps = cJSON_CreateArray();
      if (laps) {
        for (int64_t lap : session.laps) {
          cJSON_AddItemToArray(laps, cJSON_CreateNumber(static_cast<double>(lap)));
        }
        cJSON_AddItemToObject(item, "laps", laps);
      }
      cJSON_AddItemToArray(sessions, item);
    }
    cJSON_AddItemToObject(root, "sessions", sessions);
  }

  cJSON* alarms = cJSON_CreateArray();
  if (alarms) {
    for (const Alarm& alarm : alarms_) {
      cJSON* item = cJSON_CreateObject();
      if (!item) continue;
      cJSON_AddStringToObject(item, "id", alarm.id.c_str());
      cJSON_AddNumberToObject(item, "local_time_minutes", alarm.local_time_minutes);
      cJSON* weekdays = cJSON_CreateArray();
      if (weekdays) {
        for (int weekday : alarm.repeat_weekdays) {
          cJSON_AddItemToArray(weekdays, cJSON_CreateNumber(weekday));
        }
        cJSON_AddItemToObject(item, "repeat_weekdays", weekdays);
      }
      cJSON_AddStringToObject(item, "zone_policy", PolicyName(alarm.zone_policy));
      cJSON_AddStringToObject(item, "zone_id", alarm.zone_id.c_str());
      cJSON_AddBoolToObject(item, "enabled", alarm.enabled);
      cJSON_AddStringToObject(item, "label", alarm.label.c_str());
      cJSON_AddNumberToObject(item, "sound", alarm.sound);
      cJSON_AddNumberToObject(item, "snooze_minutes", alarm.snooze_minutes);
      cJSON_AddNumberToObject(item, "next_trigger_unix_ms",
                              static_cast<double>(alarm.next_trigger_unix_ms));
      cJSON_AddItemToArray(alarms, item);
    }
    cJSON_AddItemToObject(root, "alarms", alarms);
  }

  std::string text = dw::json::PrintUnformatted(root);
  cJSON_Delete(root);
  return text;
}

bool TimeSession::LoadFromJson(const std::string& json, std::string* error) {
  json::Limits limits;
  limits.max_bytes = kMaxSessionFileBytes;
  limits.max_string_bytes = 256 * 1024;
  limits.max_depth = 32;
  json::Document document;
  if (!json::Document::Parse(json, limits, &document, error)) return false;
  const cJSON* root = document.root();
  if (!root || !cJSON_IsObject(root)) {
    if (error) *error = "time session document is not an object";
    return false;
  }
  int64_t version = 0;
  if (!ReadInt64(root, "schema_version", &version, true, error, "time_session")) {
    return false;
  }
  if (version != kTimeSessionSchemaVersion) {
    if (error) {
      *error = "unsupported time session schema version " + std::to_string(version) +
               "; file is read-only";
    }
    return false;
  }

  SnapshotState next;
  next.focus = FocusSettings{};
  if (const cJSON* focus = Member(root, "focus")) {
    if (!cJSON_IsObject(focus)) {
      if (error) *error = "focus must be an object";
      return false;
    }
    // 缺省字段保留 FocusSettings 默认值；只有显式出现的键才覆盖。
    if ((Member(focus, "focus_minutes") &&
         !ReadInt(focus, "focus_minutes", &next.focus.focus_minutes, true, error, "focus")) ||
        (Member(focus, "short_minutes") &&
         !ReadInt(focus, "short_minutes", &next.focus.short_minutes, true, error, "focus")) ||
        (Member(focus, "long_minutes") &&
         !ReadInt(focus, "long_minutes", &next.focus.long_minutes, true, error, "focus")) ||
        (Member(focus, "rounds_before_long") &&
         !ReadInt(focus, "rounds_before_long", &next.focus.rounds_before_long, true, error,
                  "focus")) ||
        (Member(focus, "auto_start") &&
         !ReadBool(focus, "auto_start", &next.focus.auto_start, true, error, "focus"))) {
      return false;
    }
  }
  if (!ValidateFocus(next.focus, error)) return false;

  if (const cJSON* cities = Member(root, "cities")) {
    if (!cJSON_IsArray(cities)) {
      if (error) *error = "cities must be an array";
      return false;
    }
    const int count = cJSON_GetArraySize(cities);
    if (count < 0 || static_cast<size_t>(count) > kMaxCities) {
      if (error) *error = "too many cities in file";
      return false;
    }
    std::set<std::string> ids;
    for (int index = 0; index < count; ++index) {
      const cJSON* item = cJSON_GetArrayItem(cities, index);
      const std::string path = "cities[" + std::to_string(index) + "]";
      if (!item || !cJSON_IsObject(item)) {
        if (error) *error = path + " is not an object";
        return false;
      }
      CityEntry city;
      int64_t sort = 0;
      if (!ReadString(item, "city_id", &city.city_id, true, error, path) ||
          !ReadString(item, "windows_zone_key", &city.windows_zone_key, true, error, path) ||
          !ReadString(item, "local_name", &city.local_name, true, error, path)) {
        return false;
      }
      const cJSON* latitude = Member(item, "latitude");
      const cJSON* longitude = Member(item, "longitude");
      if (!latitude || !cJSON_IsNumber(latitude) || !longitude || !cJSON_IsNumber(longitude)) {
        if (error) *error = path + " coordinates are missing";
        return false;
      }
      city.latitude = latitude->valuedouble;
      city.longitude = longitude->valuedouble;
      if (!ReadInt64(item, "sort", &sort, false, error, path)) return false;
      city.sort = static_cast<int>(std::clamp<int64_t>(sort, -1000000, 1000000));
      if (!ValidateCity(city, error)) return false;
      if (!ids.insert(city.city_id).second) {
        if (error) *error = path + " duplicates a city id";
        return false;
      }
      next.cities.push_back(std::move(city));
    }
  }

  if (const cJSON* sessions = Member(root, "sessions")) {
    if (!cJSON_IsArray(sessions)) {
      if (error) *error = "sessions must be an array";
      return false;
    }
    const int count = cJSON_GetArraySize(sessions);
    if (count < 0 || static_cast<size_t>(count) > kMaxTimerSessions) {
      if (error) *error = "too many sessions in file";
      return false;
    }
    std::set<std::string> ids;
    for (int index = 0; index < count; ++index) {
      const cJSON* item = cJSON_GetArrayItem(sessions, index);
      const std::string path = "sessions[" + std::to_string(index) + "]";
      if (!item || !cJSON_IsObject(item)) {
        if (error) *error = path + " is not an object";
        return false;
      }
      TimerSession session;
      if (Member(item,"sound") && (!ReadInt(item,"sound",&session.sound,true,error,path) ||
          session.sound<0 || session.sound>3)) return false;
      std::string kind_text;
      std::string state_text;
      int64_t round = 0;
      int64_t revision = 0;
      if (!ReadString(item, "id", &session.id, true, error, path) ||
          !ReadString(item, "kind", &kind_text, true, error, path) ||
          !ReadString(item, "state", &state_text, true, error, path) ||
          !ReadInt64(item, "duration_ms", &session.duration_ms, true, error, path) ||
          !ReadInt64(item, "accumulated_ms", &session.accumulated_ms, false, error, path) ||
          !ReadInt64(item, "deadline_unix_ms", &session.deadline_unix_ms, false, error, path) ||
          !ReadInt64(item, "checkpoint_unix_ms", &session.checkpoint_unix_ms, false, error,
                     path) ||
          !ReadInt64(item, "monotonic_base_ms", &session.monotonic_base_ms, false, error,
                     path) ||
          !ReadString(item, "phase", &session.phase, false, error, path) ||
          !ReadInt64(item, "round", &round, false, error, path) ||
          !ReadInt64(item, "revision", &revision, false, error, path)) {
        return false;
      }
      if (!ParseKind(kind_text, &session.kind) ||
          !ParseState(state_text, &session.state)) {
        if (error) *error = path + " has an unknown kind or state";
        return false;
      }
      session.round = static_cast<int>(std::clamp<int64_t>(round, 0, 1000000));
      session.revision = revision < 0 ? 0 : static_cast<uint64_t>(revision);
      if (const cJSON* laps = Member(item, "laps")) {
        if (!cJSON_IsArray(laps)) {
          if (error) *error = path + ".laps is not an array";
          return false;
        }
        const int lap_count = cJSON_GetArraySize(laps);
        if (lap_count < 0 || static_cast<size_t>(lap_count) > kMaxLaps) {
          if (error) *error = path + ".laps is too large";
          return false;
        }
        for (int lap_index = 0; lap_index < lap_count; ++lap_index) {
          const cJSON* lap = cJSON_GetArrayItem(laps, lap_index);
          if (!lap || !cJSON_IsNumber(lap) || !FiniteNumber(lap->valuedouble) ||
              lap->valuedouble < 0 ||
              lap->valuedouble > static_cast<double>(kMaxTimerDurationMs)) {
            if (error) *error = path + ".laps has an invalid value";
            return false;
          }
          session.laps.push_back(static_cast<int64_t>(lap->valuedouble));
        }
      }
      if (!ValidateSession(session, error)) return false;
      if (!ids.insert(session.id).second) {
        if (error) *error = path + " duplicates a session id";
        return false;
      }
      // 进程重启后 steady 基准无意义：重新锚定，UTC 检查点保持不变，靠 UTC 差额
      // 恢复已运行时长；deadline 已过则由下一次 CollectDue 判定到期。
      if (session.state == SessionState::kRunning) {
        session.monotonic_base_ms = MonotonicMs();
      }
      next.sessions.push_back(std::move(session));
    }
  }

  if (const cJSON* alarms = Member(root, "alarms")) {
    if (!cJSON_IsArray(alarms)) {
      if (error) *error = "alarms must be an array";
      return false;
    }
    const int count = cJSON_GetArraySize(alarms);
    if (count < 0 || static_cast<size_t>(count) > kMaxAlarms) {
      if (error) *error = "too many alarms in file";
      return false;
    }
    std::set<std::string> ids;
    for (int index = 0; index < count; ++index) {
      const cJSON* item = cJSON_GetArrayItem(alarms, index);
      const std::string path = "alarms[" + std::to_string(index) + "]";
      if (!item || !cJSON_IsObject(item)) {
        if (error) *error = path + " is not an object";
        return false;
      }
      Alarm alarm;
      alarm.enabled = true;
      alarm.snooze_minutes = 10;
      std::string policy_text;
      int64_t trigger = 0;
      if (!ReadString(item, "id", &alarm.id, true, error, path) ||
          !ReadInt(item, "local_time_minutes", &alarm.local_time_minutes, true, error, path) ||
          !ReadString(item, "zone_policy", &policy_text, false, error, path) ||
          !ReadString(item, "zone_id", &alarm.zone_id, false, error, path) ||
          !ReadString(item, "label", &alarm.label, false, error, path) ||
          !ReadInt64(item, "next_trigger_unix_ms", &trigger, false, error, path)) {
        return false;
      }
      if ((Member(item, "enabled") &&
           !ReadBool(item, "enabled", &alarm.enabled, true, error, path)) ||
          (Member(item,"sound") && !ReadInt(item,"sound",&alarm.sound,true,error,path)) ||
          (Member(item, "snooze_minutes") &&
           !ReadInt(item, "snooze_minutes", &alarm.snooze_minutes, true, error, path))) {
        return false;
      }
      alarm.zone_policy = AlarmZonePolicy::kFollowLocal;
      if (!policy_text.empty() && !ParsePolicy(policy_text, &alarm.zone_policy)) {
        if (error) *error = path + ".zone_policy is invalid";
        return false;
      }
      alarm.next_trigger_unix_ms = std::max<int64_t>(0, trigger);
      if (const cJSON* weekdays = Member(item, "repeat_weekdays")) {
        if (!cJSON_IsArray(weekdays)) {
          if (error) *error = path + ".repeat_weekdays is not an array";
          return false;
        }
        const int weekday_count = cJSON_GetArraySize(weekdays);
        if (weekday_count < 0 || weekday_count > 7) {
          if (error) *error = path + ".repeat_weekdays is too large";
          return false;
        }
        for (int weekday_index = 0; weekday_index < weekday_count; ++weekday_index) {
          const cJSON* weekday = cJSON_GetArrayItem(weekdays, weekday_index);
          if (!weekday || !cJSON_IsNumber(weekday) || weekday->valuedouble < 0 ||
              weekday->valuedouble > 6 || std::floor(weekday->valuedouble) !=
                                              weekday->valuedouble) {
            if (error) *error = path + ".repeat_weekdays has an invalid value";
            return false;
          }
          alarm.repeat_weekdays.push_back(static_cast<int>(weekday->valuedouble));
        }
      }
      if (!ValidateAlarm(alarm, error)) return false;
      if (!ids.insert(alarm.id).second) {
        if (error) *error = path + " duplicates an alarm id";
        return false;
      }
      next.alarms.push_back(std::move(alarm));
    }
  }

  recent_.clear();
  if(auto* list=Member(root,"recent_timers");cJSON_IsArray(list)){
    for(int i=std::min(5,cJSON_GetArraySize(list))-1;i>=0;--i){
      auto* item=cJSON_GetArrayItem(list,i);
      auto* duration=Member(item,"duration_ms");
      auto* sound=Member(item,"sound");
      if(cJSON_IsNumber(duration) && duration->valuedouble>0 &&
         duration->valuedouble<=kMaxTimerDurationMs && cJSON_IsNumber(sound))
        RememberTimer(int64_t(duration->valuedouble),sound->valueint);
    }
  }
  cities_ = std::move(next.cities);
  sessions_ = std::move(next.sessions);
  alarms_ = std::move(next.alarms);
  focus_ = next.focus;
  return true;
}

bool TimeSession::LoadFromFile(const std::filesystem::path& path, std::string* error) {
  std::string content;
  if (!dw::path::ReadFileToString(path, kMaxSessionFileBytes, &content, error)) {
    return false;
  }
  return LoadFromJson(content, error);
}

bool TimeSession::Save(const std::filesystem::path& path, std::string* error) const {
  if (sessions_.size() > kMaxTimerSessions || alarms_.size() > kMaxAlarms ||
      cities_.size() > kMaxCities) {
    if (error) *error = "time session exceeds serialization limits";
    return false;
  }
  for (const TimerSession& session : sessions_) {
    if (!ValidateSession(session, error)) return false;
  }
  for (const Alarm& alarm : alarms_) {
    if (!ValidateAlarm(alarm, error)) return false;
  }
  const std::string text = Serialize();
  if (text.empty()) {
    if (error) *error = "time session serialization failed";
    return false;
  }
  return dw::path::WriteFileAtomic(path, text, error);
}

}  // namespace dw::runtime
