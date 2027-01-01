// 功能：系统数据服务的真实订阅/等待行为：零 owner 不采样，多个 owner 独立，
// 最后一个 owner 释放后停止，重新订阅后继续。
#include "support/test_harness.h"

#include <windows.h>

#include <atomic>
#include <cmath>
#include <functional>
#include <memory>

#include "common/strings.h"
#include "data/data.h"

using namespace dw;
using namespace test;

namespace {

bool WaitUntil(const std::function<bool()>& condition, int timeout_ms) {
  for (int elapsed = 0; elapsed < timeout_ms; elapsed += 10) {
    if (condition()) return true;
    Sleep(10);
  }
  return condition();
}

}  // namespace

TEST_CASE(DataServiceSamplesOnlyForActiveOwners) {
  data::Service service;
  service.SetSampleForTesting([] {
    data::Snapshot snapshot;
    snapshot.timestamp_unix_ms = NowUnixMs();
    snapshot.generation += 1;
    snapshot.values[data::Key::kCpuUsage] =
        data::Value{true, 42.0, "%", snapshot.timestamp_unix_ms, "ok"};
    return snapshot;
  });
  std::atomic<int> callbacks{0};
  std::atomic<size_t> points{0};
  std::string error;
  CHECK(service.Start(
      [&](std::shared_ptr<const data::Snapshot> sample) {
        const auto it = sample->history.find(data::Key::kCpuUsage);
        points.store(it == sample->history.end() ? 0 : it->second.size());
        callbacks.fetch_add(1);
      }, 40,
      &error));

  // 零订阅时线程等待事件，不按 interval 空转采样。
  Sleep(180);
  CHECK_EQ(service.sample_count(), static_cast<uint64_t>(0));
  CHECK_EQ(callbacks.load(), 0);

  service.Acquire("owner-a");
  CHECK(WaitUntil([&] { return service.sample_count() >= 1; }, 1000));
  CHECK_EQ(service.subscriber_count(), static_cast<size_t>(1));

  const uint64_t after_first = service.sample_count();
  service.Acquire("owner-b");
  CHECK_EQ(service.subscriber_count(), static_cast<size_t>(2));
  CHECK(WaitUntil([&] { return service.sample_count() > after_first; }, 1000));

  CHECK(WaitUntil([&] { return points.load() >= 2; }, 1000));
  // 取消一个 owner 不影响另一个；最后一个 owner 释放后停止采样。
  service.Release("owner-a");
  CHECK_EQ(service.subscriber_count(), static_cast<size_t>(1));
  const uint64_t after_release_one = service.sample_count();
  CHECK(WaitUntil([&] { return service.sample_count() > after_release_one; }, 1000));
  service.Release("owner-b");
  CHECK(WaitUntil([&] { return service.subscriber_count() == 0; }, 1000));
  const uint64_t stopped = service.sample_count();
  Sleep(180);
  CHECK_EQ(service.sample_count(), stopped);

  // 恢复订阅立即重新采样；deadline 通道不依赖这条循环，另行对账。
  service.Acquire("owner-a");
  CHECK(WaitUntil([&] { return service.sample_count() > stopped; }, 1000));
  service.Release("owner-a");
  service.Stop();
  CHECK(!service.running());
}

TEST_CASE(SamplerResetDeltasDoesNotFabricateRates) {
  data::Sampler sampler;
  std::string error;
  CHECK(sampler.Initialize(&error));
  const data::Snapshot first = sampler.Sample(NowUnixMs());
  sampler.ResetDeltas();
  const data::Snapshot after = sampler.Sample(NowUnixMs());
  const data::Value* cpu = after.Get(data::Key::kCpuUsage);
  const data::Value* net = after.Get(data::Key::kNetRx);
  // 重设基线后的首个样本不把累计计数误算成速率。
  CHECK(cpu != nullptr);
  CHECK(net != nullptr);
  if (cpu) CHECK(!cpu->valid);
  if (net) CHECK(!net->valid);
  (void)first;
  sampler.Close();
}
