// 系统指标采样和快照发布。主要接口为 MakeValue、Snapshot::Get、ParseKey。
#include "data/data.h"

#include <windows.h>
#include <winsock2.h>
#include <ws2ipdef.h>
#include <iphlpapi.h>
#include <tcpestats.h>
#include <wbemidl.h>
#include <tuple>
#include <setupapi.h>
#include <devguid.h>
#include <intrin.h>
#include <winternl.h>
#include <PawnIOLib.h>
#include "common/path.h"
#include <pdh.h>
#include <pdhmsg.h>
#include <psapi.h>
#include <dxgi.h>
#include <wrl/client.h>
#include <sstream>
#include <tlhelp32.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

#include "common/log.h"
#include "common/strings.h"
#include "i18n/localization.h"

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
  PDH_HCOUNTER cpu = nullptr, cores=nullptr, frequency=nullptr, shared=nullptr;
  PDH_HCOUNTER idle=nullptr,latency=nullptr,compression=nullptr;
  PDH_HCOUNTER read=nullptr,write=nullptr,gpu=nullptr,vram=nullptr;
  std::string adapters;
  std::map<uint64_t,std::pair<RateTracker,RateTracker>> rates;
  int64_t last_sample=0;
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
      {"gpu.usage",Key::kGpu},{"gpu.dedicated",Key::kVram},{"disk.read",Key::kDiskRead},{"disk.write",Key::kDiskWrite},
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
    case Key::kDiskRead: return "disk.read";
    case Key::kDiskWrite: return "disk.write";
    case Key::kGpu: return "gpu.usage";
    case Key::kVram: return "gpu.dedicated";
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
    case Key::kProcessPrivateBytes: return "bytes";
    case Key::kDiskRead: case Key::kDiskWrite: return "B/s";
    case Key::kGpu: return "%";
    case Key::kVram: return "bytes";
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
  impl_->last_sample=0;
  impl_->cpu_have_previous = false;
  impl_->io_read.Reset();
  impl_->io_write.Reset();
  impl_->rates.clear();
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
  PdhAddEnglishCounterW(impl_->query,LR"(\Processor Information(*)\% Processor Time)",0,&impl_->cores);
  PdhAddEnglishCounterW(impl_->query,LR"(\Processor Information(_Total)\Processor Frequency)",0,&impl_->frequency);
  PdhAddEnglishCounterW(impl_->query,LR"(\GPU Adapter Memory(*)\Shared Usage)",0,&impl_->shared);
  PdhAddEnglishCounterW(impl_->query,LR"(\PhysicalDisk(_Total)\% Idle Time)",0,&impl_->idle);
  PdhAddEnglishCounterW(impl_->query,LR"(\PhysicalDisk(_Total)\Avg. Disk sec/Transfer)",0,&impl_->latency);
  PdhAddEnglishCounterW(impl_->query,LR"(\Memory\Compressed Page Size)",0,&impl_->compression);
  PdhAddEnglishCounterW(impl_->query,LR"(\PhysicalDisk(*)\Disk Read Bytes/sec)",0,&impl_->read);
  PdhAddEnglishCounterW(impl_->query,LR"(\PhysicalDisk(*)\Disk Write Bytes/sec)",0,&impl_->write);
  PdhAddEnglishCounterW(impl_->query,LR"(\GPU Engine(*)\Utilization Percentage)",0,&impl_->gpu);
  PdhAddEnglishCounterW(impl_->query,LR"(\GPU Adapter Memory(*)\Dedicated Usage)",0,&impl_->vram);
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
  impl_->last_sample=0;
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
    impl_->net_rx.Reset(); impl_->net_tx.Reset();
    snapshot->values[Key::kNetRx] = MakeValue(false, 0, "B/s", now_ms, "unavailable");
    snapshot->values[Key::kNetTx] = MakeValue(false, 0, "B/s", now_ms, "unavailable");
    return;
  }
  std::string devices;
  uint64_t rx = 0;
  uint64_t tx = 0;
  for (ULONG i = 0; i < table->NumEntries; ++i) {
    const MIB_IF_ROW2& row = table->Table[i];
    if (row.Type == IF_TYPE_SOFTWARE_LOOPBACK) continue;
    if (!row.InterfaceAndOperStatusFlags.HardwareInterface) continue;
    if(row.OperStatus!=IfOperStatusUp) continue;
    auto& rates=impl_->rates[row.InterfaceLuid.Value];
    double down=0,up=0;
    std::string counterStatus;
    bool rxValid=rates.first.Update(row.InOctets,now_ms,&down,&counterStatus);
    bool txValid=rates.second.Update(row.OutOctets,now_ms,&up,&counterStatus);
    devices+=Utf16ToUtf8(row.Alias)+"  ";
    if(rxValid && txValid)
      snapshot->network_info+=Utf16ToUtf8(row.Alias)+"   ↓ "+std::to_string(uint64_t(down/1024))+
                              "   ↑ "+std::to_string(uint64_t(up/1024))+" KiB/s    ";
    rx += row.InOctets;
    tx += row.OutOctets;
  }
  FreeMibTable(table);
  snapshot->devices[Key::kNetRx]=snapshot->devices[Key::kNetTx]=devices;
  if(devices.empty() || devices!=impl_->adapters) {
    impl_->net_rx.Reset(); impl_->net_tx.Reset(); impl_->adapters=devices;
  }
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

// 只翻译面板上的说明，保留设备名、单位和采样状态码。单次采样共用同一个语言快照。
using i18n::S;
using i18n::Raw;

// 读取 SMBIOS Type 17，跳过虚拟机中缺失或截断的结构。
static std::string MemoryModules(i18n::Locale locale){
  constexpr DWORD raw=0x52534D42;
  UINT size=GetSystemFirmwareTable(raw,0,nullptr,0);
  if(size<8 || size>4*1024*1024) return {};
  std::vector<BYTE> table(size);
  if(GetSystemFirmwareTable(raw,0,table.data(),size)!=size) return {};
  int slots=0,used=0,speed=0;
  std::string kind;
  for(size_t pos=8;pos+4<=size;){
    const BYTE* b=table.data()+pos;
    size_t len=b[1];
    if(b[0]==127 || len<4 || pos+len>size) break;
    if(b[0]==17 && len>=15){
      ++slots;
      if(b[12] || b[13]){
        ++used;
        if(b[14]==13) kind="SODIMM";
        if(b[14]==9) kind="DIMM";
        int rate=len>=34 ? b[32]+256*b[33] : 0;
        if(rate==0 && len>=23) rate=b[21]+256*b[22];
        if(rate>0 && rate<65535) speed=rate;
      }
    }
    pos+=len;
    while(pos+1<size && (table[pos] || table[pos+1])) ++pos;
    pos+=2;
  }
  std::string result;
  if(used) result=kind+"   "+Raw(S::kDataMemorySlots,locale)+" "+std::to_string(used)+"/"+std::to_string(slots);
  if(speed) result+="   "+std::to_string(speed)+" MT/s";
  ULONGLONG installed=0;
  MEMORYSTATUSEX memory{};memory.dwLength=sizeof(memory);
  if(GetPhysicallyInstalledSystemMemory(&installed) && GlobalMemoryStatusEx(&memory) &&
     installed*1024>=memory.ullTotalPhys)
    result+=std::string("   ")+Raw(S::kDataHardwareReserved,locale)+" "+std::to_string((installed*1024-memory.ullTotalPhys)>>20)+" MB";
  return result;
}
static std::string CpuDescription(i18n::Locale locale){
  wchar_t model[256]{};DWORD size=sizeof(model);
  RegGetValueW(HKEY_LOCAL_MACHINE,LR"(HARDWARE\DESCRIPTION\System\CentralProcessor\0)",
               L"ProcessorNameString",RRF_RT_REG_SZ,nullptr,model,&size);
  DWORD base=0;size=sizeof(base);
  RegGetValueW(HKEY_LOCAL_MACHINE,LR"(HARDWARE\DESCRIPTION\System\CentralProcessor\0)",
               L"~MHz",RRF_RT_REG_DWORD,nullptr,&base,&size);
  DWORD bytes=0;
  GetLogicalProcessorInformationEx(RelationAll,nullptr,&bytes);
  std::vector<BYTE> buffer(bytes);
  int packages=0,cores=0;
  uint64_t cache[4]{};
  if(bytes && GetLogicalProcessorInformationEx(RelationAll,
        reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(buffer.data()),&bytes)){
    for(DWORD off=0;off<bytes;){
      auto info=reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(buffer.data()+off);
      if(!info->Size || info->Size>bytes-off) break;
      if(info->Relationship==RelationProcessorPackage) ++packages;
      if(info->Relationship==RelationProcessorCore) ++cores;
      if(info->Relationship==RelationCache && info->Cache.Level<=3)
        cache[info->Cache.Level]+=info->Cache.CacheSize;
      off+=info->Size;
    }
  }
  std::ostringstream s;
  s<<Utf16ToUtf8(model)<<"   "<<Raw(S::kDataSockets,locale)<<" "<<packages
   <<"   "<<Raw(S::kDataCores,locale)<<" "<<cores
   <<"   "<<Raw(S::kDataLogicalProcessors,locale)<<" "<<GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
  if(base) s<<"   "<<Raw(S::kDataBaseSpeed,locale)<<" "<<base<<" MHz";
  if(IsProcessorFeaturePresent(PF_VIRT_FIRMWARE_ENABLED)) s<<"   "<<Raw(S::kDataVirtualizationEnabled,locale);
  for(int i=1;i<=3;++i) if(cache[i]) s<<"   L"<<i<<" "<<cache[i]/1024<<"K";
  return s.str();
}
static std::string GpuDescription(i18n::Locale locale){
  Microsoft::WRL::ComPtr<IDXGIFactory1> factory;
  if(FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return {};
  std::string names;
  for(UINT i=0;;++i){
    Microsoft::WRL::ComPtr<IDXGIAdapter1> adapter;
    if(FAILED(factory->EnumAdapters1(i,&adapter))) break;
    DXGI_ADAPTER_DESC1 desc{};
    if(SUCCEEDED(adapter->GetDesc1(&desc)) && !(desc.Flags&DXGI_ADAPTER_FLAG_SOFTWARE)){
      auto label=Utf16ToUtf8(desc.Description)+"  "+std::to_string(desc.DedicatedVideoMemory>>20)+" MB";
      if(names.find(label)!=std::string::npos) continue;
      names+=label;
      LARGE_INTEGER version{};
      if(SUCCEEDED(adapter->CheckInterfaceSupport(__uuidof(IDXGIDevice),&version))){
        names+=std::string("   ")+Raw(S::kDataDriver,locale)+" "+std::to_string(HIWORD(version.HighPart))+"."+std::to_string(LOWORD(version.HighPart))
              +"."+std::to_string(HIWORD(version.LowPart))+"."+std::to_string(LOWORD(version.LowPart));
      }
      names+="   ";
    }
  }
  return names;
}
static void ReadPerformanceDetails(Snapshot& snap,PDH_HCOUNTER cpu,PDH_HCOUNTER frequency,
                                   PDH_HCOUNTER shared,bool warm,i18n::Locale locale){
  // 每种语言首次使用时才查询设备，切换后不会沿用另一种语言的说明。
  struct Hardware { std::string processor, graphics, modules; };
  const auto& hardware = [locale]() -> const Hardware& {
    if (locale == i18n::Locale::kEnUS) {
      static const Hardware english{CpuDescription(locale),GpuDescription(locale),MemoryModules(locale)};
      return english;
    }
    static const Hardware chinese{CpuDescription(locale),GpuDescription(locale),MemoryModules(locale)};
    return chinese;
  }();
  snap.devices[Key::kMemoryUsage]=hardware.modules;
  snap.devices[Key::kCpuUsage]=hardware.processor;
  snap.gpu_info=hardware.graphics;
  const auto label = [locale](S id) { return Raw(id,locale); };
  auto rows=[](PDH_HCOUNTER counter,auto take){
    DWORD bytes=0,n=0;
    if(!counter || PdhGetFormattedCounterArrayW(counter,PDH_FMT_DOUBLE,&bytes,&n,nullptr)!=PDH_MORE_DATA ||
       bytes>4*1024*1024) return;
    std::vector<BYTE> buf(bytes);
    auto entries=reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W*>(buf.data());
    if(PdhGetFormattedCounterArrayW(counter,PDH_FMT_DOUBLE,&bytes,&n,entries)) return;
    for(DWORD i=0;i<n;++i) if(entries[i].szName && entries[i].FmtValue.CStatus<=1)
      take(entries[i].szName,entries[i].FmtValue.doubleValue);
  };
  std::map<std::pair<unsigned,unsigned>,double> perCore;
  if(warm) rows(cpu,[&](const wchar_t* name,double value){
    unsigned group=0,id=0;
    if(swscanf_s(name,L"%u,%u",&group,&id)==2) perCore[{group,id}]=std::clamp(value,0.,100.);
  });
  for(auto& entry:perCore) snap.logical_cpu.push_back(entry.second);
  double used=0;bool valid=false;
  rows(shared,[&](const wchar_t*,double n){valid=true;used+=n;});
  if(valid) snap.gpu_info+=label(S::kDataSharedInUse)+std::string(" ")+std::to_string(uint64_t(used)>>20)+" MB";
  PERFORMANCE_INFORMATION p{};
  if(GetPerformanceInfo(&p,sizeof(p))){
    std::ostringstream cpuText,mem;
    PDH_FMT_COUNTERVALUE f{};
    if(frequency && !PdhGetFormattedCounterValue(frequency,PDH_FMT_LONG,nullptr,&f) && f.CStatus<=1)
      cpuText<<f.longValue<<" MHz    ";
    cpuText<<label(S::kDataProcesses)<<" "<<p.ProcessCount<<"    "<<label(S::kProcessThreads)<<" "<<p.ThreadCount
           <<"    "<<label(S::kDataHandles)<<" "<<p.HandleCount
           <<"    "<<label(S::kDataUptime)<<" "<<GetTickCount64()/3600000<<" h "<<GetTickCount64()/60000%60<<" min";
    snap.cpu_info=cpuText.str();
    auto mb=[&](SIZE_T n){return n*p.PageSize/1048576;};
    mem<<label(S::kDataAvailable)<<" "<<mb(p.PhysicalAvailable)
       <<"    "<<label(S::kDataCommitted)<<" "<<mb(p.CommitTotal)<<"/"<<mb(p.CommitLimit)
       <<"    "<<label(S::kDataCached)<<" "<<mb(p.SystemCache)
       <<"    "<<label(S::kDataPagedPool)<<" "<<mb(p.KernelPaged)
       <<"    "<<label(S::kDataNonpagedPool)<<" "<<mb(p.KernelNonpaged)<<" MB";
    snap.memory_info=mem.str();
  }
}

Snapshot Sampler::Sample(int64_t now_ms) {
  Snapshot snapshot;
  snapshot.generation = ++generation_;
  snapshot.timestamp_unix_ms = now_ms;
  if(now_ms-impl_->last_sample>4000) ResetDeltas();
  const bool warm=impl_->last_sample>0;
  impl_->last_sample=now_ms;
  SampleCpu(&snapshot, now_ms);
  const auto locale = i18n::CurrentLocale();
  ReadPerformanceDetails(snapshot,impl_->cores,impl_->frequency,impl_->shared,warm,locale);
  // 读取同一轮 PDH 查询。GPU 取最忙的单个引擎，合并同引擎上的进程贡献。
  auto counters=[&](Key key,PDH_HCOUNTER counter) {
    DWORD bytes=0,n=0;
    auto& value=snapshot.values[key];
    value=MakeValue(false,0,KeyUnit(key),now_ms,"unsupported");
    if(!counter || PdhGetFormattedCounterArrayW(counter,PDH_FMT_DOUBLE,&bytes,&n,nullptr)!=PDH_MORE_DATA ||
       bytes>8*1024*1024) return;
    std::vector<unsigned char> mem(bytes);
    auto* rows=reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W*>(mem.data());
    if(PdhGetFormattedCounterArrayW(counter,PDH_FMT_DOUBLE,&bytes,&n,rows)!=ERROR_SUCCESS) return;
    std::map<std::string,double> sums;
    for(DWORD i=0;i<n;++i) {
      const auto& row=rows[i];
      if(row.FmtValue.CStatus>1 || !row.szName || !std::isfinite(row.FmtValue.doubleValue)) continue;
      auto name=Utf16ToUtf8(row.szName);
      if(name=="_Total") continue;
      unsigned pid=0;
      if(key==Key::kGpu && warm && sscanf_s(name.c_str(),"pid_%u_",&pid)==1 && pid){
        auto& peak=snapshot.gpu_by_pid[pid];
        peak=std::max(peak,std::clamp(row.FmtValue.doubleValue,0.,100.));
      }
      const auto luid=name.find("luid_");
      if(luid!=std::string::npos) name.erase(0,luid);
      sums[name]+=row.FmtValue.doubleValue;
    }
    if(sums.empty()) return;
    double result=0;
    std::string device;
    for(const auto& [name,v]:sums) {
      if(key==Key::kGpu) {
        auto pos=name.find("engtype_");
        if(warm && pos!=std::string::npos){
          auto& load=snapshot.engines[name.substr(pos+8)];
          load=std::max(load,std::clamp(v,0.,100.));
        }
        if(v>=result) {result=v;device=name;}
      } else {result+=v;device+=name+" ";}
    }
    snapshot.devices[key]=device;
    if(key==Key::kGpu) result=std::clamp(result,0.,100.);
    value=MakeValue(warm,result,KeyUnit(key),now_ms,warm?"ok":"warming");
  };
  counters(Key::kGpu,impl_->gpu);
  counters(Key::kVram,impl_->vram);
  counters(Key::kDiskRead,impl_->read);
  counters(Key::kDiskWrite,impl_->write);
  auto counterValue=[](PDH_HCOUNTER c){
    PDH_FMT_COUNTERVALUE value{};
    return c && !PdhGetFormattedCounterValue(c,PDH_FMT_DOUBLE,nullptr,&value) && value.CStatus<=1
        ? value.doubleValue : -1.;
  };
  double idle=counterValue(impl_->idle),latency=counterValue(impl_->latency);
  ULARGE_INTEGER capacity{},freeSpace{};
  wchar_t systemPath[MAX_PATH]{};
  const UINT pathLength=GetSystemWindowsDirectoryW(systemPath,MAX_PATH);
  if(pathLength && pathLength<MAX_PATH &&
     GetDiskFreeSpaceExW(systemPath,nullptr,&capacity,&freeSpace) && capacity.QuadPart)
    snapshot.disk_percent=100.*(1.-double(freeSpace.QuadPart)/double(capacity.QuadPart));
  if(warm && idle>=0) snapshot.disk_info=std::string(Raw(S::kDataActiveTime,locale))+" "+std::to_string(int(std::clamp(100-idle,0.,100.)))+"%";
  if(warm && latency>=0) snapshot.disk_info+=std::string("     ")+Raw(S::kDataAverageResponse,locale)+" "+std::to_string(int(latency*1000))+" ms";
  double compressed=counterValue(impl_->compression);
  if(compressed>=0) snapshot.devices[Key::kMemoryUsage]+=std::string("   ")+Raw(S::kDataCompressed,locale)+" "+std::to_string(uint64_t(compressed)>>20)+" MB";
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

namespace {
#include "data/pawn_temperature.inc"

// 仅加载系统目录中的显卡厂商库。采样线程持有句柄并在退出时配对释放。
class NvidiaSensor {
  HMODULE module_=nullptr;
  using Device=void*;
  using Init=int(*)();
  using Count=int(*)(unsigned*);
  using Find=int(*)(unsigned,Device*);
  using Temp=int(*)(Device,unsigned,unsigned*);
  Init shutdown_=nullptr;
  Temp temperature_=nullptr;
  Device gpu_=nullptr;
  template<class F> F Resolve(const char* name){
    auto address=GetProcAddress(module_,name);
    F fn=nullptr;
    static_assert(sizeof(fn)==sizeof(address));
    std::memcpy(&fn,&address,sizeof(fn));return fn;
  }
 public:
  NvidiaSensor(){
    module_=LoadLibraryExW(L"nvml.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
    if(!module_)return;
    auto init=Resolve<Init>("nvmlInit_v2"),stop=Resolve<Init>("nvmlShutdown");
    auto count=Resolve<Count>("nvmlDeviceGetCount_v2");
    auto find=Resolve<Find>("nvmlDeviceGetHandleByIndex_v2");
    temperature_=Resolve<Temp>("nvmlDeviceGetTemperature");
    if(!init || !stop || !count || !find || !temperature_ || init()!=0)return;
    shutdown_=stop;
    unsigned n=0;
    if(count(&n)==0 && n==1 && find(0,&gpu_)!=0)gpu_=nullptr;
  }
  ~NvidiaSensor(){if(shutdown_)shutdown_();if(module_)FreeLibrary(module_);}
  NvidiaSensor(const NvidiaSensor&)=delete;
  NvidiaSensor& operator=(const NvidiaSensor&)=delete;
  double Read() const {
    unsigned t=0;
    return gpu_ && temperature_(gpu_,0,&t)==0 && t>0 && t<150?double(t):-1.;
  }
};

// 仅查询本机已有的传感器提供程序，不安装驱动，不在绘制线程做 WMI 调用。
void ReadTemperatures(double& cpu,double& gpu){
  using Microsoft::WRL::ComPtr;
  ComPtr<IWbemLocator> locator;
  if(FAILED(CoCreateInstance(CLSID_WbemLocator,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&locator))))return;
  ComPtr<IWbemServices> services;
  BSTR ns=SysAllocString(L"ROOT\\LibreHardwareMonitor");
  HRESULT hr=locator->ConnectServer(ns,nullptr,nullptr,nullptr,WBEM_FLAG_CONNECT_USE_MAX_WAIT,nullptr,nullptr,&services);
  SysFreeString(ns);
  if(FAILED(hr))return;
  ComPtr<IEnumWbemClassObject> list;
  BSTR lang=SysAllocString(L"WQL"),query=SysAllocString(L"SELECT Identifier,Name,Value FROM Sensor WHERE SensorType='Temperature'");
  hr=services->ExecQuery(lang,query,WBEM_FLAG_FORWARD_ONLY|WBEM_FLAG_RETURN_IMMEDIATELY,nullptr,&list);
  SysFreeString(lang);SysFreeString(query);
  if(FAILED(hr))return;
  int cpuPriority=0,gpuPriority=0;
  const auto start=GetTickCount64();
  for(int i=0;i<256 && GetTickCount64()-start<150;++i){
    ComPtr<IWbemClassObject> obj;ULONG n=0;
    if(list->Next(40,1,&obj,&n)!=S_OK || !n)break;
    VARIANT id{},name{},v{};
    obj->Get(L"Identifier",0,&id,nullptr,nullptr);
    obj->Get(L"Name",0,&name,nullptr,nullptr);
    obj->Get(L"Value",0,&v,nullptr,nullptr);
    if(id.vt==VT_BSTR && id.bstrVal && name.vt==VT_BSTR && name.bstrVal && (v.vt==VT_R4 || v.vt==VT_R8)){
      double t=v.vt==VT_R4?v.fltVal:v.dblVal;
      std::wstring path=id.bstrVal,label=name.bstrVal;
      if(t>0 && t<150){
        if(path.starts_with(L"/intelcpu/") || path.starts_with(L"/amdcpu/")){
          int p=label.find(L"Package")!=std::wstring::npos || label.find(L"Tctl")!=std::wstring::npos?2:1;
          if(p>cpuPriority || (p==cpuPriority && t>cpu)){cpu=t;cpuPriority=p;}
        }else if(path.starts_with(L"/gpu-")){
          int p=label==L"GPU Core"?2:1;
          if(p>gpuPriority || (p==gpuPriority && t>gpu)){gpu=t;gpuPriority=p;}
        }
      }
    }
    VariantClear(&id);VariantClear(&name);VariantClear(&v);
  }
}

// 按连接四元组和进程标识计算速率。只读已开启的 TCP 扩展统计。
using TcpTotals=std::map<std::tuple<DWORD,DWORD,DWORD,DWORD,DWORD>,uint64_t>;
std::map<DWORD,double> ProcessTraffic(TcpTotals& old,ULONGLONG elapsed){
  std::map<DWORD,double> rates;
  TcpTotals current;
  DWORD size=0;
  if(GetExtendedTcpTable(nullptr,&size,FALSE,AF_INET,TCP_TABLE_OWNER_PID_CONNECTIONS,0)!=ERROR_INSUFFICIENT_BUFFER ||
     size>4*1024*1024)return rates;
  std::vector<BYTE> bytes(size);
  if(GetExtendedTcpTable(bytes.data(),&size,FALSE,AF_INET,TCP_TABLE_OWNER_PID_CONNECTIONS,0)!=NO_ERROR)return rates;
  auto table=reinterpret_cast<MIB_TCPTABLE_OWNER_PID*>(bytes.data());
  for(DWORD i=0;i<std::min<DWORD>(table->dwNumEntries,2048);++i){
    auto& r=table->table[i];
    if(r.dwState!=MIB_TCP_STATE_ESTAB)continue;
    MIB_TCPROW row{};
    row.dwState=r.dwState;row.dwLocalAddr=r.dwLocalAddr;row.dwLocalPort=r.dwLocalPort;
    row.dwRemoteAddr=r.dwRemoteAddr;row.dwRemotePort=r.dwRemotePort;
    TCP_ESTATS_DATA_RW_v0 rw{};TCP_ESTATS_DATA_ROD_v0 stats{};
    if(GetPerTcpConnectionEStats(&row,TcpConnectionEstatsData,reinterpret_cast<PUCHAR>(&rw),0,sizeof(rw),
       nullptr,0,0,reinterpret_cast<PUCHAR>(&stats),0,sizeof(stats))!=NO_ERROR || !rw.EnableCollection)continue;
    auto id=std::make_tuple(r.dwOwningPid,r.dwLocalAddr,r.dwLocalPort,r.dwRemoteAddr,r.dwRemotePort);
    auto total=stats.DataBytesIn+stats.DataBytesOut;
    current[id]=total;
    auto it=old.find(id);
    if(it!=old.end() && elapsed>0 && elapsed<10000 && total>=it->second)
      rates[r.dwOwningPid]+=1000.*double(total-it->second)/double(elapsed);
  }
  old.swap(current);return rates;
}
}

void Service::Run() {
  const auto com=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
  std::unique_ptr<PawnSensors> pawn;
  std::unique_ptr<NvidiaSensor> vendor;
  TcpTotals traffic;
  ULONGLONG nextTemp=0;
  double cpuTemp=-1,gpuTemp=-1;
  Sampler sampler;
  std::string error;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!sample_for_testing_) sampler.Initialize(&error);
  }
  // 工作线程持有最近 32 次有效采样，暂停或失效时断开曲线。
  std::map<Key, std::vector<double>> recent;
  std::map<std::pair<DWORD,uint64_t>,uint64_t> previous;
  std::map<std::pair<DWORD,uint64_t>,uint64_t> io_previous;
  ULONGLONG previous_ms=0;
  const auto processors=std::max<DWORD>(1,GetActiveProcessorCount(ALL_PROCESSOR_GROUPS));
  auto queryUser=[](HANDLE process, TOKEN_USER* buffer) {
    HANDLE token=nullptr;
    if(!OpenProcessToken(process,TOKEN_QUERY,&token)) return false;
    DWORD size=0;
    const bool ok=GetTokenInformation(token,TokenUser,buffer,sizeof(TOKEN_USER)+SECURITY_MAX_SID_SIZE,&size)!=FALSE;
    CloseHandle(token);
    return ok;
  };
  alignas(TOKEN_USER) BYTE me[sizeof(TOKEN_USER)+SECURITY_MAX_SID_SIZE]{};
  auto* self=reinterpret_cast<TOKEN_USER*>(me);
  const bool identified=queryUser(GetCurrentProcess(),self);
  this->history.Load(history_file);
  int64_t last_save=NowUnixMs();
  bool changed=false;
  bool need_reset = true;
  while (!stop_.load()) {
    std::function<Snapshot()> provider;
    {
      std::unique_lock<std::mutex> lock(mutex_);
      wake_.wait(lock, [this] { return stop_.load() || !owners_.empty(); });
      if (stop_.load()) break;
      provider = sample_for_testing_;
      if (need_reset) {
        recent.clear();
        need_reset = false;
        if (!provider) sampler.ResetDeltas();
      }
    }
    const auto snapshot = std::make_shared<Snapshot>(
        provider ? provider() : sampler.Sample(NowUnixMs()));
    if(!provider && SUCCEEDED(com)){
      if(GetTickCount64()>=nextTemp){
        cpuTemp=gpuTemp=-1;
        if(!pawn)pawn=std::make_unique<PawnSensors>();
        pawn->Read(cpuTemp,gpuTemp);
        if(cpuTemp<0 || gpuTemp<0){
          double cpu=-1,gpu=-1;
          ReadTemperatures(cpu,gpu);
          if(cpuTemp<0)cpuTemp=cpu;
          if(gpuTemp<0)gpuTemp=gpu;
        }
        nextTemp=GetTickCount64()+(cpuTemp<0 && gpuTemp<0?30000:3000);
      }
      snapshot->cpu_celsius=cpuTemp;snapshot->gpu_celsius=gpuTemp;
      if(gpuTemp<0 && snapshot->gpu_info.find("NVIDIA")!=std::string::npos){
        if(!vendor)vendor=std::make_unique<NvidiaSensor>();
        snapshot->gpu_celsius=vendor->Read();
      }
    }
    for (const auto& [key, value] : snapshot->values) {
      auto& series = recent[key];
      if (!value.valid || !std::isfinite(value.value)) { series.clear(); continue; }
      if (series.size() == 32) series.erase(series.begin());
      series.push_back(value.value);
    }
    snapshot->history = recent;
    bool detail=false;
    { std::lock_guard guard(mutex_); detail=card_processes.load() || owners_.contains("monitor.processes"); }
    if(detail && !provider) {
      const auto now=GetTickCount64();
      std::map<std::pair<DWORD,uint64_t>,uint64_t> current;
      auto network=ProcessTraffic(traffic,now-previous_ms);
      decltype(io_previous) io_current;
      HANDLE list=CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS,0);
      if(list!=INVALID_HANDLE_VALUE) {
        snapshot->enumerated=true;
        PROCESSENTRY32W entry{}; entry.dwSize=sizeof(entry);
        if(Process32FirstW(list,&entry)) do {
          HANDLE process=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,entry.th32ProcessID);
          if(!process) continue;
          FILETIME start{},exit{},kernel{},user{};
          if(GetProcessTimes(process,&start,&exit,&kernel,&user)) {
            auto stamp=[](FILETIME t){return (uint64_t(t.dwHighDateTime)<<32)|t.dwLowDateTime;};
            ProcessRow row{entry.th32ProcessID,stamp(start),Utf16ToUtf8(entry.szExeFile)};
            if(network.contains(row.pid))row.network_rate=network.at(row.pid);
            row.threads=entry.cntThreads;
            row.ticks=stamp(kernel)+stamp(user);
            const auto id=std::make_pair(DWORD(row.pid),row.created);
            auto prev=previous.find(id);
            if(prev!=previous.end() && now>previous_ms && now-previous_ms<10000 && row.ticks>=prev->second)
              row.cpu=std::min(100.,double(row.ticks-prev->second)/(100.*double(now-previous_ms)*processors));
            current[id]=row.ticks;
            PROCESS_MEMORY_COUNTERS_EX mem{};
            if(GetProcessMemoryInfo(process,reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&mem),sizeof(mem))) {
              row.working=double(mem.WorkingSetSize);row.private_bytes=double(mem.PrivateUsage);
            }
            IO_COUNTERS io{};
            if(GetProcessIoCounters(process,&io)) {
              const auto bytes=io.ReadTransferCount+io.WriteTransferCount;
              io_current[id]=bytes;
              auto last=io_previous.find(id);
              if(last!=io_previous.end() && now>previous_ms && now-previous_ms<10000 && bytes>=last->second)
                row.disk_rate=1000.*double(bytes-last->second)/double(now-previous_ms);
              row.read=double(io.ReadTransferCount);row.written=double(io.WriteTransferCount);
            }
            alignas(TOKEN_USER) BYTE bytes[sizeof(TOKEN_USER)+SECURITY_MAX_SID_SIZE]{};
            auto* owner=reinterpret_cast<TOKEN_USER*>(bytes);
            row.mine=identified && queryUser(process,owner) && EqualSid(self->User.Sid,owner->User.Sid);
            snapshot->processes.push_back(std::move(row));
          }
          CloseHandle(process);
        } while(Process32NextW(list,&entry));
        CloseHandle(list);
      }
      previous.swap(current);io_previous.swap(io_current);previous_ms=now;
    } else previous.clear();
    if(!provider && history_enabled.load()) {
      this->history.Record(*snapshot,interval_ms_);
      changed=true;
      if(snapshot->timestamp_unix_ms-last_save>=60000) {
        this->history.Save(history_file); last_save=snapshot->timestamp_unix_ms; changed=false;
      }
    }
    sample_count_.fetch_add(1, std::memory_order_relaxed);
    if (callback_) callback_(snapshot);
    std::unique_lock<std::mutex> lock(mutex_);
    wake_.wait_for(lock, std::chrono::milliseconds(interval_ms_), [this] {
      return stop_.load() || owners_.empty() || requested_.exchange(false);
    });
    // 最后一个订阅者离开后停止采样；下一次订阅重新建立差分基线。
    if (owners_.empty()) need_reset = true;
  }
  if(changed) this->history.Save(history_file);
  sampler.Close();
  if(SUCCEEDED(com))CoUninitialize();
  running_.store(false);
}

void Service::Stop() {
  stop_.store(true);
  wake_.notify_all();
  if (thread_.joinable()) thread_.join();
  running_.store(false);
}

}  // namespace dw::data
