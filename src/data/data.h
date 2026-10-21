#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

namespace dw::data {

enum class Key {
  kCpuUsage,
  kMemoryUsage,
  kMemoryUsed,
  kMemoryTotal,
  kProcessCount,
  kProcessWorkingSet,
  kProcessPrivateBytes,
  kProcessIoRead,
  kProcessIoWrite,
  kNetRx,
  kNetTx,
  kBatteryPercent,
  kBatteryCharging,
  kUptime,
  kSystemCommit,
};

bool ParseKey(const std::string& text, Key* key);
const char* KeyName(Key key);
const char* KeyUnit(Key key);

struct Value {
  bool valid = false;
  double value = 0;
  std::string unit;
  int64_t sample_time_unix_ms = 0;
  std::string status = "unavailable";
};

struct Snapshot {
  uint64_t generation = 0;
  int64_t timestamp_unix_ms = 0;
  std::map<Key, Value> values;

  const Value* Get(Key key) const;
};

// Differential counter helper. A missing previous sample, a reset/wrap, and a
// non-positive time delta all produce an unavailable result rather than a
// fabricated zero.
class RateTracker {
 public:
  bool has_previous() const { return has_previous_; }
  void Reset();
  bool Update(uint64_t counter, int64_t now_ms, double* rate, std::string* status);

 private:
  bool has_previous_ = false;
  uint64_t previous_counter_ = 0;
  int64_t previous_time_ms_ = 0;
};

class Sampler {
 public:
  Sampler();
  ~Sampler();
  Sampler(const Sampler&) = delete;
  Sampler& operator=(const Sampler&) = delete;

  bool Initialize(std::string* error);
  void Close();
  Snapshot Sample(int64_t now_ms);

 private:
  bool InitializePdh(std::string* error);
  void SampleCpu(Snapshot* snapshot, int64_t now_ms);
  void SampleMemory(Snapshot* snapshot, int64_t now_ms);
  void SampleProcess(Snapshot* snapshot, int64_t now_ms);
  void SampleNetwork(Snapshot* snapshot, int64_t now_ms);
  void SampleBattery(Snapshot* snapshot, int64_t now_ms);
  void SampleUptime(Snapshot* snapshot, int64_t now_ms);

  struct Impl;
  std::unique_ptr<Impl> impl_;
  uint64_t generation_ = 0;
};

using SnapshotCallback = std::function<void(std::shared_ptr<const Snapshot>)>;

class Service {
 public:
  Service() = default;
  ~Service();
  Service(const Service&) = delete;
  Service& operator=(const Service&) = delete;

  bool Start(SnapshotCallback callback, int interval_ms, std::string* error);
  void Stop();
  bool running() const { return running_.load(); }

 private:
  void Run();
  SnapshotCallback callback_;
  int interval_ms_ = 1000;
  std::thread thread_;
  std::mutex mutex_;
  std::condition_variable wake_;
  std::atomic<bool> stop_{false};
  std::atomic<bool> running_{false};
};

}  // namespace dw::data
