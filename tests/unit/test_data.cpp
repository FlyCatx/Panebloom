#include "support/test_harness.h"

#include <chrono>
#include <windows.h>
#include <future>
#include <thread>

#include "common/strings.h"
#include "data/data.h"
using namespace dw;
using namespace test;



TEST_CASE(ProcessDetailsAreDemandDriven) {
  std::atomic<int> stage=0;
  data::Service service;
  service.history_file=WorkDir()/"process-metrics.bin";
  service.history_enabled=false;
  std::string error;
  CHECK(service.Start([&](auto sample) {
    if(!sample->enumerated) {
      if(stage==0)stage=1;
      else if(stage==3)stage=4;
      return;
    }
    for(const auto& row:sample->processes) {
      if(row.pid!=GetCurrentProcessId() || !row.mine || !row.created || !row.threads)continue;
      if(stage==1 && row.cpu<0)stage=2;
      else if(stage==2 && row.cpu>=0 && row.cpu<=100)stage=3;
    }
  },150,&error));
  auto reached=[&](int n) {
    for(int i=0;i<120 && stage<n;++i)std::this_thread::sleep_for(std::chrono::milliseconds(50));
    return stage>=n;
  };
  service.Acquire("monitor.ui");
  CHECK(reached(1));
  service.Acquire("monitor.processes");
  CHECK(reached(3));
  service.Release("monitor.processes");
  CHECK(reached(4));
  service.Stop();
}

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
  CHECK(dw::data::ParseKey("gpu.usage", &key));
  CHECK(key==data::Key::kGpu);
  CHECK_EQ(std::string(data::KeyUnit(key)),std::string("%"));
  CHECK(!data::ParseKey("gpu.unknown",&key));
  CHECK_EQ(std::string(data::KeyUnit(data::Key::kMemoryUsed)),std::string("bytes"));
  CHECK(data::ParseKey("disk.read",&key));
  CHECK_EQ(std::string(data::KeyUnit(key)),std::string("B/s"));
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

TEST_CASE(HistoryWeightsIntervalsAndLeavesMissingTimeUncovered) {
  data::Bucket b;
  b.Add(20,10000); b.Add(60,30000);
  CHECK_EQ(b.Mean(),50.);
  CHECK_EQ(b.low,20.);
  CHECK_EQ(b.high,60.);
  CHECK_EQ(b.covered,40000);
  data::History history;
  data::Snapshot s;
  auto& v=s.values[data::Key::kCpuUsage];
  v.valid=true;v.value=17;
  for(int i=0;i<920;++i) {
    s.timestamp_unix_ms=60000+i*1000;
    history.Record(s,1000);
  }
  const auto points=history.Read(data::Key::kCpuUsage,0);
  CHECK_EQ(points.size(),size_t(900));
  s.timestamp_unix_ms+=600000;
  history.Record(s,1000);
  CHECK_EQ(history.Read(data::Key::kCpuUsage,0).back().covered,0);
}

TEST_CASE(HistoryRetainsOneWeekAndRecoversTruncatedTail) {
  data::History history;
  data::Snapshot s;
  const auto key=data::Key::kNetRx;
  s.values[key].valid=true;
  s.values[key].value=77;
  for(int i=1;i<=8*24*60;++i) {
    s.timestamp_unix_ms=60000LL*i;
    history.Record(s,1000);
    s.timestamp_unix_ms+=1000;
    history.Record(s,1000);
  }
  CHECK(history.Read(key,2).size()<=168);
  CHECK(history.Read(key,1).size()<=1440);
  auto file=WorkDir()/L"history"/L"test.bin";
  history.Save(file);
  auto length=std::filesystem::file_size(file);
  CHECK(length>100 && length<64*1024*1024);
  std::filesystem::resize_file(file,length-9);
  data::History restored;
  restored.Load(file);
  CHECK_EQ(restored.Read(key,0).size(),history.Read(key,0).size());
  CHECK_EQ(restored.Read(key,2).size()+1,history.Read(key,2).size());
}
