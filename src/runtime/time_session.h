#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace dw::runtime {

// 功能：会话文件版本。只识别本版本；更高版本按“未知较新格式”拒绝写回。
inline constexpr int kTimeSessionSchemaVersion = 1;

// 功能：文件与内存上限。读取、命令和保存都按同一组上限校验，超限整份拒绝。
inline constexpr size_t kMaxTimerSessions = 64;
inline constexpr size_t kMaxAlarms = 64;
inline constexpr size_t kMaxCities = 64;
inline constexpr size_t kMaxLaps = 200;
inline constexpr size_t kMaxSessionIdBytes = 96;
inline constexpr size_t kMaxAlarmLabelBytes = 128;
inline constexpr size_t kMaxZoneIdBytes = 96;
inline constexpr size_t kMaxCityNameBytes = 120;
inline constexpr int kMaxFocusCatchUpPhases = 64;
inline constexpr int kMaxDueNotices = 64;
inline constexpr int64_t kMaxTimerDurationMs = 30ll * 24 * 60 * 60 * 1000;
inline constexpr int64_t kMaxExtendMs = 24ll * 60 * 60 * 1000;
inline constexpr int64_t kTimeSessionMaxUnixMs = 4102444800000ll;  // 2100-01-01
inline constexpr int64_t kMaxAlarmSnoozeMinutes = 1440;

// 功能：会话种类。kWorldClock/kAlarm 不产生运行时长，只用于 App 与窗口按同一
// 枚举定位对象；计时命令对它们返回错误。
enum class SessionKind { kWorldClock, kAlarm, kStopwatch, kCountdown, kFocus };

// 功能：会话状态。空闲可开始；运行可暂停；暂停可继续；到期或取消后重新开始。
enum class SessionState { kIdle, kRunning, kPaused, kExpired, kCancelled };

// 功能：闹钟时区策略。固定时区按 zone_id 解释当地时间；跟随本地区在每次重排时
// 读取宿主当前时区，系统时区变化后下一次重排生效。
enum class AlarmZonePolicy { kFixed, kFollowLocal };

// 功能：一个城市条目。windows_zone_key 使用与现有 widgets_time.cpp 相同的
// Windows 时区键（UTF-8，如 "China Standard Time"），由 clock_rules 解析；
// latitude/longitude 为 WGS-84 十进制度；sort 是用户排序，小值在前。
struct CityEntry {
  std::string city_id;
  std::string windows_zone_key;
  std::string local_name;
  double latitude = 0.0;
  double longitude = 0.0;
  int sort = 0;
};

// 功能：一个计时会话。字段含义：
//   duration_ms         本阶段总时长；秒表为 0。
//   accumulated_ms      上一次暂停/校正前已累计的时长。
//   deadline_unix_ms    运行中的 UTC 到期点；暂停和空闲为 0。
//   checkpoint_unix_ms  本次运行段开始时的 UTC，用于覆盖睡眠的差额校正。
//   monotonic_base_ms   本次运行段开始时的 steady 毫秒，用于墙钟回拨时保持时长。
//   phase               focus | short | long；非专注会话为空。
//   round               已完成的专注轮数；跳过不计完成。
//   laps                秒表分圈累计值（毫秒），按发生顺序追加。
//   revision            每次成功的语义变更 +1；命令携带旧 revision 时整条拒绝。
struct TimerSession {
  std::string id;
  SessionKind kind = SessionKind::kCountdown;
  SessionState state = SessionState::kIdle;
  int64_t duration_ms = 0;
  int64_t accumulated_ms = 0;
  int64_t deadline_unix_ms = 0;
  int64_t checkpoint_unix_ms = 0;
  int64_t monotonic_base_ms = 0;
  std::string phase;
  int round = 0;
  std::vector<int64_t> laps;
  uint64_t revision = 0;
  int sound = 0;
};

// 功能：一条闹钟。local_time_minutes 是当地时间 0..1439；repeat_weekdays 为
// 0=周日..6=周六，空表示只响一次（触发后自动禁用）。next_trigger_unix_ms 是
// 下一次 UTC 触发点，也是“同一排期只响一次”的认领令牌。
struct Alarm {
  std::string id;
  int local_time_minutes = 0;
  std::vector<int> repeat_weekdays;
  AlarmZonePolicy zone_policy = AlarmZonePolicy::kFollowLocal;
  std::string zone_id;
  bool enabled = true;
  std::string label;
  int snooze_minutes = 10;
  int sound = 0;
  int64_t next_trigger_unix_ms = 0;
};

// 功能：一次到期认领。CollectDue 返回后该会话/闹钟在本次排期上不会再被认领。
// missed_phases > 1 表示唤醒时一次补算了多个专注阶段，界面应汇总成一条提示，
// 不再逐阶段补响。闹钟没有 revision，保留 0。
struct DueNotice {
  std::string session_id;
  SessionKind kind = SessionKind::kCountdown;
  std::string phase;
  uint64_t revision = 0;
  int missed_phases = 1;
};

// 功能：专注时长与自动开始选项。与 config::Widget 的 pomodoro_* 字段一一对应，
// 迁移时按原值写入；默认值与 0.9.5 的组件默认值一致。
struct FocusSettings {
  int focus_minutes = 25;
  int short_minutes = 5;
  int long_minutes = 15;
  int rounds_before_long = 4;
  bool auto_start = false;
};

// 功能：唯一会话服务。
// 生命周期：App 启动时构造，退出前 Save；析构不写文件，避免关闭路径隐式失败。
// 所有返回的 TimerSession* / Alarm* 在下一次增删元素后失效，调用方只在当前命令
// 内使用，跨帧显示按值复制。
class TimeSession {
 public:
  TimeSession();
  ~TimeSession() = default;
  TimeSession(const TimeSession&) = delete;
  TimeSession& operator=(const TimeSession&) = delete;

  // ---- 城市与专注设置 ----
  // 功能：整体替换城市目录。校验数量、ID 唯一、坐标范围和 UTF-8。
  // 失败：不修改已有城市；*error 写入可读原因。
  struct RecentTimer { int64_t duration_ms; int sound; };
  const std::vector<RecentTimer>& recent() const { return recent_; }
  void RememberTimer(int64_t duration_ms,int sound);
  void ForgetTimer(size_t index);
  bool SetCities(std::vector<CityEntry> cities, std::string* error);
  const std::vector<CityEntry>& cities() const { return cities_; }

  // 功能：替换专注设置。运行中的会话保留当前阶段时长，下一阶段使用新值。
  bool SetFocusSettings(const FocusSettings& settings, std::string* error);
  const FocusSettings& focus_settings() const { return focus_; }
  // 功能：按阶段名返回时长；未知阶段返回专注时长。
  int64_t FocusPhaseDurationMs(const std::string& phase) const;

  // ---- 会话查询与创建 ----
  const std::vector<TimerSession>& sessions() const { return sessions_; }
  TimerSession* FindSession(const std::string& id);
  const TimerSession* FindSession(const std::string& id) const;

  // 功能：取得指定 ID 的会话，不存在时创建一个空闲会话。
  // 失败：数量超限、ID 非法、种类冲突或时长越界返回 nullptr 并写 *error。
  TimerSession* EnsureSession(const std::string& id, SessionKind kind, int64_t duration_ms,
                              std::string* error);
  // 功能：删除会话。运行中的会话不允许删除，避免窗口关闭被当作停止计时。
  bool RemoveSession(const std::string& id, std::string* error);
  // 功能：生成一个当前集合内不重复的 ID，形如 prefix-<序号>。
  std::string NewSessionId(const std::string& prefix) const;

  // 功能：当前 UTC 毫秒。测试可注入，生产读 system_clock。
  int64_t NowUnixMs() const;
  // 功能：会话已运行时长；now 由调用方一次读取，便于同帧多个会话共用。
  int64_t ElapsedMs(const TimerSession& session, int64_t now_unix_ms) const;
  // 功能：会话剩余时长；秒表返回 0，已到期返回 0。
  int64_t RemainingMs(const TimerSession& session, int64_t now_unix_ms) const;

  // ---- 串行命令 ----
  // 参数：expected_revision 为调用方最后看到的 revision，0 表示不校验（新建的
  //       界面动作）；非 0 且不匹配时返回 false，不产生任何副作用。
  // 返回：命令被接受返回 true；状态不允许或 revision 过期返回 false 并写 *error。
  bool Start(const std::string& id, uint64_t expected_revision, std::string* error);
  bool Pause(const std::string& id, uint64_t expected_revision, std::string* error);
  bool Resume(const std::string& id, uint64_t expected_revision, std::string* error);
  bool Reset(const std::string& id, uint64_t expected_revision, std::string* error);
  bool Stop(const std::string& id, uint64_t expected_revision, std::string* error);
  // 功能：跳过当前专注阶段。完成才累加轮数，跳过不计；是否自动开始下一阶段由
  //       FocusSettings::auto_start 决定。
  bool Skip(const std::string& id, uint64_t expected_revision, std::string* error);
  // 功能：秒表分圈；仅运行中的秒表接受。
  bool AddLap(const std::string& id, uint64_t expected_revision, std::string* error);
  // 功能：把倒计时延长 extra_ms（1 毫秒..24 小时）；仅 kCountdown 接受。
  bool Extend(const std::string& id, int64_t extra_ms, uint64_t expected_revision,
              std::string* error);

  // ---- 闹钟 ----
  const std::vector<Alarm>& alarms() const { return alarms_; }
  Alarm* FindAlarm(const std::string& id);
  const Alarm* FindAlarm(const std::string& id) const;
  // 功能：新增闹钟。ID 必须唯一，时间与重复星期会被校验；next_trigger 由服务
  //       按 now 计算后写入。
  bool UpdateAlarm(const Alarm& alarm, std::string* error);
  bool AddAlarm(const Alarm& alarm, std::string* error);
  bool RemoveAlarm(const std::string& id, std::string* error);
  // 功能：启用/禁用闹钟；启用时重算下一次触发。禁用会清空 next_trigger。
  bool SetAlarmEnabled(const std::string& id, bool enabled, std::string* error);
  // 功能：稍后提醒。minutes 取 1..1440；写入 next_trigger = now + minutes。
  bool Snooze(const std::string& alarm_id, int minutes, std::string* error);
  // 功能：系统时区、日期或 DST 变化后重排所有启用闹钟。关闭宿主期间不承诺
  //       后台唤醒，因此重排以“当前时刻之后”为准，错过的排期由 CollectDue 报告。
  bool RescheduleAlarms(int64_t now_unix_ms, std::string* error);

  // ---- 到期 ----
  // 功能：校正时间后原子认领到期会话与闹钟。
  // 说明：同一会话同一阶段只返回一次；专注跨多阶段在有界循环内推进并合并为一条
  //       （missed_phases 记录阶段数）。返回数量上限 kMaxDueNotices，未处理的
  //       到期项留到下一次调用，不会被丢弃。
  std::vector<DueNotice> CollectDue(int64_t now_unix_ms);
  // 功能：下一次需要唤醒的 UTC 毫秒；没有运行中的到期点或启用的闹钟返回 0。
  int64_t NextWakeUnixMs(int64_t now_unix_ms) const;
  // 功能：唤醒/定时扫描前校正时间。运行中会话若 UTC 回拨，重建检查点且不产生
  //       负时长；向前跳按睡眠补算，由 CollectDue 判定到期。
  void Reconcile(int64_t now_unix_ms);
  // 功能：用户或系统明确调整墙钟后重建 UTC 锚点，保持已运行时长不变。
  // 说明：App 收到时区/时间变更时调用；普通秒级扫描不需要调用。
  void RebaseCheckpoints(int64_t now_unix_ms);

  // ---- 持久化 ----
  // 功能：从独立会话文件读取。失败时内存与磁盘都保持原状（磁盘文件不被改写）。
  bool LoadFromFile(const std::filesystem::path& path, std::string* error);
  // 功能：解析一份会话 JSON，供文件读取与测试共用；失败不修改内存。
  bool LoadFromJson(const std::string& json, std::string* error);
  // 功能：原子写入会话文件。失败保留旧文件；调用方负责备份与重试提示。
  bool Save(const std::filesystem::path& path, std::string* error) const;
  // 功能：序列化为 JSON 文本；Save 内部使用，测试可据此做往返校验。
  std::string Serialize() const;

  // 功能：测试注入 UTC 时钟；传空函数恢复系统时钟。
  // 线程：只在 UI 线程设置，设置后不要在运行中并发调用。
  void SetClockForTesting(std::function<int64_t()> clock);
  // 功能：测试注入单调时钟（毫秒）。单独提供是为了模拟“墙钟前跳但单调量未动”
  //       的墙钟调整场景；生产不设置。
  void SetMonotonicForTesting(std::function<int64_t()> clock);

 private:
  struct SnapshotState {
    std::vector<CityEntry> cities;
    std::vector<TimerSession> sessions;
    std::vector<Alarm> alarms;
    FocusSettings focus;
  };

  int64_t MonotonicMs() const;
  TimerSession* FindMutable(const std::string& id);
  bool CheckRevision(const TimerSession& session, uint64_t expected_revision,
                     std::string* error) const;
  void Touch(TimerSession* session);
  int64_t elapsed_unchecked(const TimerSession& session, int64_t now) const;
  int64_t phase_duration_for(const FocusSettings& focus, const std::string& phase) const;
  std::string next_phase(const FocusSettings& focus, const std::string& phase,
                         int round) const;
  bool AdvanceFocus(TimerSession* session, int64_t now_unix_ms, std::vector<DueNotice>* due);
  int64_t ComputeNextTrigger(const Alarm& alarm, int64_t after_unix_ms) const;
  bool ValidateSession(const TimerSession& session, std::string* error) const;
  bool ValidateAlarm(const Alarm& alarm, std::string* error) const;
  bool ValidateCity(const CityEntry& city, std::string* error) const;
  bool ValidateFocus(const FocusSettings& focus, std::string* error) const;

  std::vector<RecentTimer> recent_;
  std::vector<CityEntry> cities_;
  std::vector<TimerSession> sessions_;
  std::vector<Alarm> alarms_;
  FocusSettings focus_;
  std::function<int64_t()> clock_;
  std::function<int64_t()> monotonic_;
};

}  // namespace dw::runtime
