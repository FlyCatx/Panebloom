#pragma once

#include <cstdint>

namespace dw::runtime {

// 功能：组件实例的活动输入。渲染、轮询和期限事件分别计算，不能用一个
// “暂停”标志把倒计时的绝对截止时间也冻结。
struct ActivityInputs {
  bool window_visible = true;
  bool window_minimized = false;
  bool session_locked = false;
  bool monitor_online = true;
  // 堆叠容器中非当前子页为 false；普通桌面实例为 true。
  bool stack_page_current = true;
  bool has_deadline = false;
  int64_t now_unix_ms = 0;
  int64_t deadline_unix_ms = 0;
  int64_t last_fired_deadline_unix_ms = 0;
};

struct ActivityDecision {
  // 可见且位于在线监视器上时才持续绘制。
  bool render = false;
  // 同一活动条件决定周期轮询；期限事件不受此限制。
  bool poll = false;
  // 截止时间已到且尚未处理。隐藏、锁屏或休眠恢复后仍按绝对时间对账。
  bool deadline_due = false;
};

ActivityDecision Evaluate(const ActivityInputs& inputs);

// 功能：距离绝对截止时间的定时器延迟；0 表示应立即处理。
// 参数：cap_ms 为单次定时器上限，避免一次睡醒后等待过久。
int64_t NextDeadlineDelayMs(int64_t now_unix_ms, int64_t deadline_unix_ms,
                            int64_t cap_ms);

// 功能：到期事件的处理方式。错过超过 grace_ms 的事件只更新标记，不补发通知；
// 同一截止时间只处理一次。
enum class DeadlineOutcome { kNone, kNotify, kMarkOnly };

DeadlineOutcome EvaluateDeadline(int64_t now_unix_ms, int64_t deadline_unix_ms,
                                 int64_t last_fired_deadline_unix_ms,
                                 int64_t grace_ms);

}  // namespace dw::runtime
