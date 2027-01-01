// 系统指标采样和快照发布。主要接口为 ParseKey、KeyName、KeyUnit。
#pragma once

#include <filesystem>
#include <deque>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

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
  kDiskRead, kDiskWrite, kGpu, kVram,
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

// 每段保留实际覆盖时长；无效值仅占时间桶，不作为零参与均值。
struct Bucket {
  int64_t time=0, covered=0;
  double sum=0, low=0, high=0;
  uint32_t count=0;
  uint64_t device=0;
  void Add(double value, int64_t ms);
  double Mean() const { return covered ? sum/static_cast<double>(covered) : 0; }
};
struct ProcessRow {
  uint32_t pid; uint64_t created; std::string name;
  uint32_t threads=0;
  uint64_t ticks=0;
  double cpu=-1,working=-1,private_bytes=-1,read=-1,written=-1;
  bool mine=false;
  double disk_rate=-1,network_rate=-1;
};

struct Snapshot {
  std::map<uint32_t,double> gpu_by_pid;
  double cpu_celsius=-1,gpu_celsius=-1;
  double disk_percent=-1;
  std::vector<double> logical_cpu;
  std::map<std::string,double> engines;
  std::string cpu_info,memory_info,gpu_info,disk_info,network_info;
  bool enumerated=false;
  std::vector<ProcessRow> processes;
  std::map<Key,std::string> devices;
  uint64_t generation = 0;
  int64_t timestamp_unix_ms = 0;
  std::map<Key, Value> values;
  std::map<Key, std::vector<double>> history;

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
  // 功能：清除差分基线；恢复订阅后首个采样标记 unavailable，不计算跨空档速率。
  void ResetDeltas();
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

class History {
 public:
  void Record(const Snapshot& snapshot,int interval);
  std::vector<Bucket> Read(Key key,int scale) const;
  void Save(const std::filesystem::path& file) const;
  void Load(const std::filesystem::path& file);
 private:
  mutable std::mutex mutex_;
  std::map<std::pair<Key,int>,std::deque<Bucket>> series_;
  int64_t previous_=0;
};

class Service {

 public:
  Service() = default;
  History history;
  std::filesystem::path history_file;
  std::atomic<bool> history_enabled{true};
  ~Service();
  Service(const Service&) = delete;
  Service& operator=(const Service&) = delete;

  bool Start(SnapshotCallback callback, int interval_ms, std::string* error);
  void Stop();
  bool running() const { return running_.load(); }

  // 功能：按 owner 订阅系统数据。隐藏/锁屏/删除时释放；零订阅时线程等待事件，
  // 不按 interval 空转采样。多个 owner 互不影响。
  void Acquire(const std::string& owner_id);
  void RequestSample(){requested_=true;wake_.notify_one();}
  std::atomic<bool> requested_{false};
  std::atomic<bool> card_processes{false};
  void Release(const std::string& owner_id);
  size_t subscriber_count() const;
  uint64_t sample_count() const { return sample_count_.load(); }
  // 验收注入：用纯计数快照替代 PDH，验证订阅/等待/恢复；生产不调用。
  void SetSampleForTesting(std::function<Snapshot()> provider);

 private:
  void Run();
  SnapshotCallback callback_;
  int interval_ms_ = 1000;
  std::thread thread_;
  mutable std::mutex mutex_;
  std::condition_variable wake_;
  std::atomic<bool> stop_{false};
  std::atomic<bool> running_{false};
  std::atomic<uint64_t> sample_count_{0};
  std::set<std::string> owners_;
  std::function<Snapshot()> sample_for_testing_;
};

}  // namespace dw::data
