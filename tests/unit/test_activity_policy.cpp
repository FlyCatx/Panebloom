// 功能：活动策略的行为测试：渲染/轮询/期限分离，以及休眠恢复后的绝对时间对账。
#include "support/test_harness.h"

#include "runtime/activity_policy.h"

using namespace dw;
using namespace test;

TEST_CASE(ActivityPolicySeparatesRenderPollAndDeadline) {
  runtime::ActivityInputs inputs;
  inputs.now_unix_ms = 1'000'000;
  inputs.has_deadline = true;
  inputs.deadline_unix_ms = 999'000;  // 已到期
  const runtime::ActivityDecision active = runtime::Evaluate(inputs);
  CHECK(active.render);
  CHECK(active.poll);
  CHECK(active.deadline_due);

  // 隐藏时停止持续渲染与轮询，但期限事件仍必须按绝对时间触发。
  inputs.window_visible = false;
  auto decision = runtime::Evaluate(inputs);
  CHECK(!decision.render);
  CHECK(!decision.poll);
  CHECK(decision.deadline_due);

  inputs = runtime::ActivityInputs{};
  inputs.window_minimized = true;
  inputs.has_deadline = true;
  inputs.now_unix_ms = 10;
  inputs.deadline_unix_ms = 5;
  decision = runtime::Evaluate(inputs);
  CHECK(!decision.render);
  CHECK(decision.deadline_due);

  inputs = runtime::ActivityInputs{};
  inputs.session_locked = true;
  inputs.has_deadline = true;
  inputs.now_unix_ms = 10;
  inputs.deadline_unix_ms = 5;
  decision = runtime::Evaluate(inputs);
  CHECK(!decision.render);
  CHECK(!decision.poll);
  CHECK(decision.deadline_due);

  inputs = runtime::ActivityInputs{};
  inputs.monitor_online = false;
  decision = runtime::Evaluate(inputs);
  CHECK(!decision.render);

  inputs = runtime::ActivityInputs{};
  inputs.stack_page_current = false;
  decision = runtime::Evaluate(inputs);
  CHECK(!decision.render);
  CHECK(!decision.poll);
}

TEST_CASE(ActivityPolicyFiresDeadlineOnceAfterLongSleep) {
  // 休眠数小时后恢复：截止时间仍是原始绝对时刻，不能暂停或顺延。
  const int64_t target = 1'000'000;
  const int64_t resumed = target + 4 * 3600 * 1000;
  CHECK(runtime::EvaluateDeadline(resumed, target, 0, 5 * 60 * 1000) ==
        runtime::DeadlineOutcome::kMarkOnly);
  // 已处理过的同一截止时间不会被重复唤醒，也不会补放多轮。
  CHECK(runtime::EvaluateDeadline(resumed, target, target, 5 * 60 * 1000) ==
        runtime::DeadlineOutcome::kNone);
  // 刚到期的提醒正常通知；确认时间尚未到则什么都不做。
  CHECK(runtime::EvaluateDeadline(target + 1000, target, 0, 5 * 60 * 1000) ==
        runtime::DeadlineOutcome::kNotify);
  CHECK(runtime::EvaluateDeadline(target - 1, target, 0, 5 * 60 * 1000) ==
        runtime::DeadlineOutcome::kNone);
  // 无截止时间的组件没有期限事件。
  CHECK(runtime::EvaluateDeadline(100, 0, 0, 1000) == runtime::DeadlineOutcome::kNone);
}

TEST_CASE(ActivityPolicyBoundsNextDeadlineDelay) {
  CHECK_EQ(runtime::NextDeadlineDelayMs(1000, 0, 60000), static_cast<int64_t>(0));
  CHECK_EQ(runtime::NextDeadlineDelayMs(1000, 900, 60000), static_cast<int64_t>(0));
  CHECK_EQ(runtime::NextDeadlineDelayMs(1000, 1500, 60000),
           static_cast<int64_t>(500));
  CHECK_EQ(runtime::NextDeadlineDelayMs(1000, 10'000'000, 60000),
           static_cast<int64_t>(60000));
  CHECK_EQ(runtime::NextDeadlineDelayMs(1000, 1500, 0), static_cast<int64_t>(1));
}
