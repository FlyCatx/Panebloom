#include "support/test_harness.h"

#include <chrono>
#include <thread>

#include "common/strings.h"
#include "data/data.h"
using namespace dw;
using namespace test;



TEST_CASE(RateTrackerRejectsFirstSampleAndReset) {
  dw::data::RateTracker tracker;
  double rate = 0;
  std::string status;
  CHECK(!tracker.Update(1000, 1000, &rate, &status));
  CHECK_EQ(status, std::string("first-sample"));
  CHECK(tracker.Update(2000, 2000, &rate, &status));
  CHECK_NEAR(rate, 1000.0, 0.001);
  CHECK_EQ(status, std::string("ok"));
  CHECK(!tracker.Update(10, 3000, &rate, &status));
  CHECK_EQ(status, std::string("counter-reset"));
  CHECK(tracker.Update(20, 4000, &rate, &status));
  CHECK_NEAR(rate, 10.0, 0.001);
}

TEST_CASE(DataKeysAndUnits) {
  dw::data::Key key = dw::data::Key::kCpuUsage;
  CHECK(dw::data::ParseKey("cpu.usage", &key));
  CHECK(key == dw::data::Key::kCpuUsage);
  CHECK(!dw::data::ParseKey("gpu.usage", &key));
  CHECK_EQ(std::string(dw::data::KeyUnit(dw::data::Key::kCpuUsage)), std::string("%"));
  CHECK_EQ(std::string(dw::data::KeyUnit(dw::data::Key::kNetRx)), std::string("B/s"));
}

TEST_CASE(SamplerProducesMemoryProcessAndCpuState) {
  dw::data::Sampler sampler;
  std::string error;
  CHECK(sampler.Initialize(&error));
  const dw::data::Snapshot first = sampler.Sample(dw::NowUnixMs());
  const dw::data::Value* cpu = first.Get(dw::data::Key::kCpuUsage);
  CHECK(cpu != nullptr);
  CHECK(!cpu->valid);  // first CPU sample must be unavailable
  const dw::data::Value* memory = first.Get(dw::data::Key::kMemoryUsage);
  CHECK(memory != nullptr);
  CHECK(memory->valid);
  CHECK(memory->value >= 0.0 && memory->value <= 100.0);
  const dw::data::Value* processes = first.Get(dw::data::Key::kProcessCount);
  CHECK(processes != nullptr);
  CHECK(processes->valid);
  std::this_thread::sleep_for(std::chrono::milliseconds(150));
  const dw::data::Snapshot second = sampler.Sample(dw::NowUnixMs());
  const dw::data::Value* cpu2 = second.Get(dw::data::Key::kCpuUsage);
  CHECK(cpu2 != nullptr);
  CHECK(cpu2->valid);
  sampler.Close();
}
