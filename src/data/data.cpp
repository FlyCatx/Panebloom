#include "data/data.h"

#include <windows.h>
#include <winsock2.h>
#include <ws2ipdef.h>
#include <iphlpapi.h>
#include <pdh.h>
#include <pdhmsg.h>
#include <psapi.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

#include "common/log.h"
#include "common/strings.h"

namespace dw::data {
namespace {

Value MakeValue(bool valid, double value, const char* unit, int64_t now_ms,
                const std::string& status) {
  Value result;
  result.valid = valid;
  result.value = valid ? value : 0;
  result.unit = unit;
  result.sample_time_unix_ms = now_ms;
  result.status = status;
  return result;
}

}  // namespace

struct Sampler::Impl {
  PDH_HQUERY query = nullptr;
  PDH_HCOUNTER cpu = nullptr;
  bool pdh_ready = false;
  bool cpu_have_previous = false;
  ULONGLONG previous_idle = 0;
  ULONGLONG previous_kernel = 0;
  ULONGLONG previous_user = 0;

  RateTracker io_read;
  RateTracker io_write;
  RateTracker net_rx;
  RateTracker net_tx;
  bool net_initialized = false;
  uint64_t previous_net_rx = 0;
  uint64_t previous_net_tx = 0;
};

const Value* Snapshot::Get(Key key) const {
  const auto it = values.find(key);
  return it == values.end() ? nullptr : &it->second;
}

bool ParseKey(const std::string& text, Key* key) {
  static const std::pair<const char*, Key> kKeys[] = {
      {"cpu.usage", Key::kCpuUsage},
      {"memory.usage", Key::kMemoryUsage},
      {"memory.used", Key::kMemoryUsed},
      {"memory.total", Key::kMemoryTotal},
      {"process.count", Key::kProcessCount},
      {"process.working_set", Key::kProcessWorkingSet},
      {"process.private_bytes", Key::kProcessPrivateBytes},
      {"process.io_read", Key::kProcessIoRead},
      {"process.io_write", Key::kProcessIoWrite},
      {"net.rx", Key::kNetRx},
      {"net.tx", Key::kNetTx},
      {"battery.percent", Key::kBatteryPercent},
      {"battery.charging", Key::kBatteryCharging},
      {"uptime", Key::kUptime},
      {"system.commit", Key::kSystemCommit},
  };
  for (const auto& entry : kKeys) {
    if (text == entry.first) {
      *key = entry.second;
      return true;
    }
  }
  return false;
}

const char* KeyName(Key key) {
  switch (key) {
    case Key::kCpuUsage: return "cpu.usage";
    case Key::kMemoryUsage: return "memory.usage";
    case Key::kMemoryUsed: return "memory.used";
    case Key::kMemoryTotal: return "memory.total";
    case Key::kProcessCount: return "process.count";
    case Key::kProcessWorkingSet: return "process.working_set";
    case Key::kProcessPrivateBytes: return "process.private_bytes";
    case Key::kProcessIoRead: return "process.io_read";
    case Key::kProcessIoWrite: return "process.io_write";
    case Key::kNetRx: return "net.rx";
    case Key::kNetTx: return "net.tx";
    case Key::kBatteryPercent: return "battery.percent";
    case Key::kBatteryCharging: return "battery.charging";
    case Key::kUptime: return "uptime";
    case Key::kSystemCommit: return "system.commit";
  }
  return "unknown";
}

const char* KeyUnit(Key key) {
  switch (key) {
    case Key::kCpuUsage:
    case Key::kMemoryUsage:
    case Key::kBatteryPercent: return "%";
    case Key::kMemoryUsed:
    case Key::kMemoryTotal:
    case Key::kProcessWorkingSet:
    case Key::kProcessPrivateBytes:
    case Key::kSystemCommit: return "bytes";
    case Key::kProcessIoRead:
    case Key::kProcessIoWrite:
    case Key::kNetRx:
    case Key::kNetTx: return "B/s";
    case Key::kProcessCount: return "count";
    case Key::kUptime: return "s";
    case Key::kBatteryCharging: return "state";
  }
  return "";
}

void RateTracker::Reset() {
  has_previous_ = false;
  previous_counter_ = 0;
  previous_time_ms_ = 0;
}

bool RateTracker::Update(uint64_t counter, int64_t now_ms, double* rate,
                         std::string* status) {
  if (!has_previous_) {
    has_previous_ = true;
    previous_counter_ = counter;
    previous_time_ms_ = now_ms;
    if (status) *status = "first-sample";
    return false;
  }
  const int64_t delta_ms = now_ms - previous_time_ms_;
  const uint64_t delta = counter < previous_counter_ ? 0 : counter - previous_counter_;
  const bool reset = counter < previous_counter_ || delta_ms <= 0;
  previous_counter_ = counter;
  previous_time_ms_ = now_ms;
  if (reset) {
    if (status) *status = "counter-reset";
    return false;
  }
  if (rate) *rate = static_cast<double>(delta) * 1000.0 / static_cast<double>(delta_ms);
  if (status) *status = "ok";
  return true;
}

Sampler::Sampler() : impl_(std::make_unique<Impl>()) {}

Sampler::~Sampler() { Close(); }

bool Sampler::Initialize(std::string* error) {
  Close();
  impl_->cpu = nullptr;
  impl_->pdh_ready = false;
  impl_->cpu_have_previous = false;
  impl_->io_read.Reset();
  impl_->io_write.Reset();
  impl_->net_rx.Reset();
  impl_->net_tx.Reset();
  if (!InitializePdh(error)) {
    LogWarn("data.pdh.unavailable", {{"error", error ? *error : std::string()}});
    if (error) error->clear();
  }
  return true;
}

bool Sampler::InitializePdh(std::string* error) {
  PDH_STATUS status = PdhOpenQueryW(nullptr, 0, &impl_->query);
  if (status != ERROR_SUCCESS) {
    if (error) *error = "PdhOpenQueryW failed: " + HresultText(static_cast<long>(status));
    return false;
  }
  // English counter path avoids localized counter-name breakage.
  status = PdhAddEnglishCounterW(impl_->query,
                                 L"\\Processor Information(_Total)\\% Processor Time", 0,
                                 &impl_->cpu);
  if (status != ERROR_SUCCESS) {
    if (error) *error = "PdhAddEnglishCounterW failed: " + HresultText(static_cast<long>(status));
    PdhCloseQuery(impl_->query);
    impl_->query = nullptr;
    return false;
  }
  PDH_FMT_COUNTERVALUE value{};
  status = PdhCollectQueryData(impl_->query);
  if (status != ERROR_SUCCESS) {
    if (error) *error = "initial PdhCollectQueryData failed: " + HresultText(static_cast<long>(status));
    PdhCloseQuery(impl_->query);
    impl_->query = nullptr;
    return false;
  }
  impl_->pdh_ready = true;
  return true;
}

void Sampler::Close() {
  if (impl_ && impl_->query) {
    PdhCloseQuery(impl_->query);
    impl_->query = nullptr;
  }
}

void Sampler::ResetDeltas() {
  if (!impl_) return;
  impl_->cpu_have_previous = false;
  impl_->io_read.Reset();
  impl_->io_write.Reset();
  impl_->net_rx.Reset();
  impl_->net_tx.Reset();
  impl_->net_initialized = false;
  impl_->previous_net_rx = 0;
  impl_->previous_net_tx = 0;
}

void Sampler::SampleCpu(Snapshot* snapshot, int64_t now_ms) {
  Value value = MakeValue(false, 0, "%", now_ms, "unavailable");
  if (impl_->pdh_ready && impl_->query && impl_->cpu) {
    const PDH_STATUS status = PdhCollectQueryData(impl_->query);
    if (status == ERROR_SUCCESS) {
      PDH_FMT_COUNTERVALUE counter{};
      const PDH_STATUS read =
          PdhGetFormattedCounterValue(impl_->cpu, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100, nullptr,
                                      &counter);
      if (read == ERROR_SUCCESS && counter.CStatus == PDH_CSTATUS_VALID_DATA &&
          impl_->cpu_have_previous) {
        double usage = counter.doubleValue;
        if (std::isfinite(usage)) {
          usage = std::clamp(usage, 0.0, 100.0);
          value = MakeValue(true, usage, "%", now_ms, "ok");
        }
      }
      impl_->cpu_have_previous = true;
    }
  }
  snapshot->values[Key::kCpuUsage] = value;
}

void Sampler::SampleMemory(Snapshot* snapshot, int64_t now_ms) {
  MEMORYSTATUSEX memory{};
  memory.dwLength = sizeof(memory);
  if (GlobalMemoryStatusEx(&memory)) {
    const double total = static_cast<double>(memory.ullTotalPhys);
    const double available = static_cast<double>(memory.ullAvailPhys);
    snapshot->values[Key::kMemoryUsage] =
        MakeValue(true, static_cast<double>(memory.dwMemoryLoad), "%", now_ms, "ok");
    snapshot->values[Key::kMemoryUsed] = MakeValue(true, total - available, "bytes", now_ms, "ok");
    snapshot->values[Key::kMemoryTotal] = MakeValue(true, total, "bytes", now_ms, "ok");
    const double commit = static_cast<double>(memory.ullTotalPageFile) -
                          static_cast<double>(memory.ullAvailPageFile);
    snapshot->values[Key::kSystemCommit] =
        MakeValue(true, std::max(0.0, commit), "bytes", now_ms, "ok");
  } else {
    snapshot->values[Key::kMemoryUsage] = MakeValue(false, 0, "%", now_ms, "unavailable");
    snapshot->values[Key::kMemoryUsed] = MakeValue(false, 0, "bytes", now_ms, "unavailable");
    snapshot->values[Key::kMemoryTotal] = MakeValue(false, 0, "bytes", now_ms, "unavailable");
    snapshot->values[Key::kSystemCommit] = MakeValue(false, 0, "bytes", now_ms, "unavailable");
  }
}

void Sampler::SampleProcess(Snapshot* snapshot, int64_t now_ms) {
  PROCESS_MEMORY_COUNTERS_EX memory{};
  memory.cb = sizeof(memory);
  if (GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory),
                           sizeof(memory))) {
    snapshot->values[Key::kProcessWorkingSet] =
        MakeValue(true, static_cast<double>(memory.WorkingSetSize), "bytes", now_ms, "ok");
    snapshot->values[Key::kProcessPrivateBytes] =
        MakeValue(true, static_cast<double>(memory.PrivateUsage), "bytes", now_ms, "ok");
  } else {
    snapshot->values[Key::kProcessWorkingSet] = MakeValue(false, 0, "bytes", now_ms, "unavailable");
    snapshot->values[Key::kProcessPrivateBytes] =
        MakeValue(false, 0, "bytes", now_ms, "unavailable");
  }

  IO_COUNTERS io{};
  if (GetProcessIoCounters(GetCurrentProcess(), &io)) {
    double rate = 0;
    std::string status;
    if (impl_->io_read.Update(io.ReadTransferCount, now_ms, &rate, &status)) {
      snapshot->values[Key::kProcessIoRead] = MakeValue(true, rate, "B/s", now_ms, "ok");
    } else {
      snapshot->values[Key::kProcessIoRead] = MakeValue(false, 0, "B/s", now_ms, status);
    }
    if (impl_->io_write.Update(io.WriteTransferCount, now_ms, &rate, &status)) {
      snapshot->values[Key::kProcessIoWrite] = MakeValue(true, rate, "B/s", now_ms, "ok");
    } else {
      snapshot->values[Key::kProcessIoWrite] = MakeValue(false, 0, "B/s", now_ms, status);
    }
  } else {
    snapshot->values[Key::kProcessIoRead] = MakeValue(false, 0, "B/s", now_ms, "unavailable");
    snapshot->values[Key::kProcessIoWrite] = MakeValue(false, 0, "B/s", now_ms, "unavailable");
  }

  DWORD processes[1024];
  DWORD bytes = 0;
  if (EnumProcesses(processes, sizeof(processes), &bytes)) {
    snapshot->values[Key::kProcessCount] =
        MakeValue(true, static_cast<double>(bytes / sizeof(DWORD)), "count", now_ms, "ok");
  } else {
    snapshot->values[Key::kProcessCount] = MakeValue(false, 0, "count", now_ms, "denied");
  }
}

void Sampler::SampleNetwork(Snapshot* snapshot, int64_t now_ms) {
  PMIB_IF_TABLE2 table = nullptr;
  const NETIO_STATUS status = GetIfTable2(&table);
  if (status != NO_ERROR || !table) {
    snapshot->values[Key::kNetRx] = MakeValue(false, 0, "B/s", now_ms, "unavailable");
    snapshot->values[Key::kNetTx] = MakeValue(false, 0, "B/s", now_ms, "unavailable");
    return;
  }
  uint64_t rx = 0;
  uint64_t tx = 0;
  for (ULONG i = 0; i < table->NumEntries; ++i) {
    const MIB_IF_ROW2& row = table->Table[i];
    if (row.Type == IF_TYPE_SOFTWARE_LOOPBACK) continue;
    if (!row.InterfaceAndOperStatusFlags.HardwareInterface) continue;
    rx += row.InOctets;
    tx += row.OutOctets;
  }
  FreeMibTable(table);
  double rate = 0;
  std::string rate_status;
  if (impl_->net_rx.Update(rx, now_ms, &rate, &rate_status)) {
    snapshot->values[Key::kNetRx] = MakeValue(true, rate, "B/s", now_ms, "ok");
  } else {
    snapshot->values[Key::kNetRx] = MakeValue(false, 0, "B/s", now_ms, rate_status);
  }
  if (impl_->net_tx.Update(tx, now_ms, &rate, &rate_status)) {
    snapshot->values[Key::kNetTx] = MakeValue(true, rate, "B/s", now_ms, "ok");
  } else {
    snapshot->values[Key::kNetTx] = MakeValue(false, 0, "B/s", now_ms, rate_status);
  }
}

void Sampler::SampleBattery(Snapshot* snapshot, int64_t now_ms) {
  SYSTEM_POWER_STATUS power{};
  if (GetSystemPowerStatus(&power) && power.BatteryLifePercent != 255) {
    snapshot->values[Key::kBatteryPercent] =
        MakeValue(true, static_cast<double>(power.BatteryLifePercent), "%", now_ms, "ok");
    snapshot->values[Key::kBatteryCharging] = MakeValue(
        true, power.ACLineStatus == 1 ? 1.0 : 0.0, "state", now_ms, "ok");
  } else {
    snapshot->values[Key::kBatteryPercent] = MakeValue(false, 0, "%", now_ms, "unavailable");
    snapshot->values[Key::kBatteryCharging] = MakeValue(false, 0, "state", now_ms, "unavailable");
  }
}

void Sampler::SampleUptime(Snapshot* snapshot, int64_t now_ms) {
  snapshot->values[Key::kUptime] =
      MakeValue(true, static_cast<double>(GetTickCount64()) / 1000.0, "s", now_ms, "ok");
}

Snapshot Sampler::Sample(int64_t now_ms) {
  Snapshot snapshot;
  snapshot.generation = ++generation_;
  snapshot.timestamp_unix_ms = now_ms;
  SampleCpu(&snapshot, now_ms);
  SampleMemory(&snapshot, now_ms);
  SampleProcess(&snapshot, now_ms);
  SampleNetwork(&snapshot, now_ms);
  SampleBattery(&snapshot, now_ms);
  SampleUptime(&snapshot, now_ms);
  return snapshot;
}

Service::~Service() { Stop(); }

bool Service::Start(SnapshotCallback callback, int interval_ms, std::string* error) {
  if (running_.load()) {
    if (error) *error = "data service is already running";
    return false;
  }
  if (interval_ms < 100) interval_ms = 100;
  callback_ = std::move(callback);
  interval_ms_ = interval_ms;
  stop_.store(false);
  thread_ = std::thread([this] { Run(); });
  running_.store(true);
  return true;
}

void Service::Acquire(const std::string& owner_id) {
  if (owner_id.empty()) return;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!owners_.insert(owner_id).second) return;
  }
  wake_.notify_all();
}

void Service::Release(const std::string& owner_id) {
  if (owner_id.empty()) return;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (owners_.erase(owner_id) == 0) return;
  }
  wake_.notify_all();
}

size_t Service::subscriber_count() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return owners_.size();
}

void Service::SetSampleForTesting(std::function<Snapshot()> provider) {
  std::lock_guard<std::mutex> lock(mutex_);
  sample_for_testing_ = std::move(provider);
}

void Service::Run() {
  Sampler sampler;
  std::string error;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!sample_for_testing_) sampler.Initialize(&error);
  }
  // 工作线程持有最近 32 次有效采样，暂停或失效时断开曲线。
  std::map<Key, std::vector<double>> history;
  bool need_reset = true;
  while (!stop_.load()) {
    std::function<Snapshot()> provider;
    {
      std::unique_lock<std::mutex> lock(mutex_);
      wake_.wait(lock, [this] { return stop_.load() || !owners_.empty(); });
      if (stop_.load()) break;
      provider = sample_for_testing_;
      if (need_reset) {
        history.clear();
        need_reset = false;
        if (!provider) sampler.ResetDeltas();
      }
    }
    const auto snapshot = std::make_shared<Snapshot>(
        provider ? provider() : sampler.Sample(NowUnixMs()));
    for (const auto& [key, value] : snapshot->values) {
      auto& series = history[key];
      if (!value.valid || !std::isfinite(value.value)) { series.clear(); continue; }
      if (series.size() == 32) series.erase(series.begin());
      series.push_back(value.value);
    }
    snapshot->history = history;
    sample_count_.fetch_add(1, std::memory_order_relaxed);
    if (callback_) callback_(snapshot);
    std::unique_lock<std::mutex> lock(mutex_);
    wake_.wait_for(lock, std::chrono::milliseconds(interval_ms_), [this] {
      return stop_.load() || owners_.empty();
    });
    // 最后一个订阅者离开后停止采样；下一次订阅重新建立差分基线。
    if (owners_.empty()) need_reset = true;
  }
  sampler.Close();
  running_.store(false);
}

void Service::Stop() {
  stop_.store(true);
  wake_.notify_all();
  if (thread_.joinable()) thread_.join();
  running_.store(false);
}

}  // namespace dw::data
