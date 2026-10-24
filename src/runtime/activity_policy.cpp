/*
 * 功能：组件活动策略与绝对期限对账。
 * 结构：纯函数；调用方提供可见性、锁屏、监视器和堆叠页状态。
 * 主要函数：Evaluate、NextDeadlineDelayMs、EvaluateDeadline。
 * 线程：只读纯函数，可在 UI 线程或测试中调用。
 */
#include "runtime/activity_policy.h"

#include <algorithm>

namespace dw::runtime {

ActivityDecision Evaluate(const ActivityInputs& inputs) {
  const bool active = inputs.window_visible && !inputs.window_minimized &&
                      !inputs.session_locked && inputs.monitor_online &&
                      inputs.stack_page_current;
  ActivityDecision decision;
  decision.render = active;
  decision.poll = active;
  decision.deadline_due =
      inputs.has_deadline && inputs.deadline_unix_ms > 0 &&
      inputs.now_unix_ms >= inputs.deadline_unix_ms &&
      inputs.last_fired_deadline_unix_ms != inputs.deadline_unix_ms;
  return decision;
}

int64_t NextDeadlineDelayMs(int64_t now_unix_ms, int64_t deadline_unix_ms,
                            int64_t cap_ms) {
  if (deadline_unix_ms <= 0) return 0;
  if (deadline_unix_ms <= now_unix_ms) return 0;
  const int64_t remaining = deadline_unix_ms - now_unix_ms;
  const int64_t cap = std::max<int64_t>(1, cap_ms);
  return std::min(remaining, cap);
}

DeadlineOutcome EvaluateDeadline(int64_t now_unix_ms, int64_t deadline_unix_ms,
                                 int64_t last_fired_deadline_unix_ms,
                                 int64_t grace_ms) {
  if (deadline_unix_ms <= 0 || now_unix_ms < deadline_unix_ms) {
    return DeadlineOutcome::kNone;
  }
  if (last_fired_deadline_unix_ms == deadline_unix_ms) {
    return DeadlineOutcome::kNone;
  }
  if (now_unix_ms - deadline_unix_ms > std::max<int64_t>(0, grace_ms)) {
    return DeadlineOutcome::kMarkOnly;
  }
  return DeadlineOutcome::kNotify;
}

}  // namespace dw::runtime
