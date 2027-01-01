// 指标历史由采样线程写入，UI
// 只复制请求的序列。文件按桶校验，截断尾部不影响完整桶。
#include <algorithm>
#include <cmath>
#include <cstring>

#include "common/path.h"
#include "data/data.h"

namespace dw::data {
namespace {
constexpr int64_t step[] = {1000, 60000, 3600000};
constexpr size_t limit[] = {900, 1440, 168};
uint32_t Check(const char* p, size_t n) {
  uint32_t h = 2166136261u;
  while (n--) h = (h ^ static_cast<unsigned char>(*p++)) * 16777619u;
  return h;
}
struct RecordV1 {
  int key, scale;
  Bucket data;
};
}  // namespace
void Bucket::Add(double v, int64_t ms) {
  if (ms <= 0 || !std::isfinite(v)) return;
  low = count ? std::min(low, v) : v;
  high = count ? std::max(high, v) : v;
  ++count;
  sum += v * static_cast<double>(ms);
  covered += ms;
}
void History::Record(const Snapshot& s, int interval) {
  std::lock_guard guard(mutex_);
  const auto now = s.timestamp_unix_ms;
  if (now <= 0 || now == previous_) return;
  if (now < previous_) series_.clear();
  const int64_t span =
      previous_ && now > previous_ && now - previous_ <= 2LL * interval
          ? now - previous_
          : 0;
  previous_ = now;
  for (const auto& [key, v] : s.values) {
    if (key == Key::kProcessIoRead || key == Key::kProcessIoWrite ||
        key == Key::kProcessWorkingSet || key == Key::kProcessPrivateBytes)
      continue;
    const auto dev = s.devices.find(key);
    const uint64_t device = dev == s.devices.end()
                                ? 0
                                : Check(dev->second.data(), dev->second.size());
    for (int i = 0; i < 3; ++i) {
      auto& q = series_[{key, i}];
      const auto size = step[i];
      for (auto t = now - std::max<int64_t>(1, span); t < now;) {
        const auto start = t / size * size;
        const auto end = std::min(now, start + size);
        if (q.empty() || q.back().time != start || q.back().device != device) {
          Bucket b{};
          b.time = start;
          b.device = device;
          q.push_back(b);
        }
        if (span && v.valid) q.back().Add(v.value, end - t);
        t = end;
      }
      while (
          !q.empty() &&
          (q.size() > limit[i] ||
           q.front().time + size * static_cast<int64_t>(limit[i]) < now - size))
        q.pop_front();
    }
  }
}
std::vector<Bucket> History::Read(Key key, int scale) const {
  std::lock_guard guard(mutex_);
  const auto it = series_.find({key, scale});
  if (it == series_.end()) return {};
  return {it->second.begin(), it->second.end()};
}
void History::Save(const std::filesystem::path& file) const {
  if (file.empty()) return;
  std::string bytes = "DWH1";
  {
    std::lock_guard guard(mutex_);
    for (const auto& [k, q] : series_)
      for (const auto& b : q) {
        RecordV1 row{static_cast<int>(k.first), k.second, b};
        auto p = reinterpret_cast<const char*>(&row);
        uint32_t check = Check(p, sizeof(row));
        bytes.append(p, sizeof(row))
            .append(reinterpret_cast<const char*>(&check), sizeof(check));
      }
  }
  path::WriteFileAtomic(file, bytes, nullptr);
}
void History::Load(const std::filesystem::path& file) {
  std::string bytes;
  if (file.empty() ||
      !path::ReadFileToString(file, 8 * 1024 * 1024, &bytes, nullptr) ||
      !bytes.starts_with("DWH1"))
    return;
  std::lock_guard guard(mutex_);
  series_.clear();
  previous_ = 0;
  for (size_t i = 4; i + sizeof(RecordV1) + 4 <= bytes.size();
       i += sizeof(RecordV1) + 4) {
    RecordV1 r{};
    uint32_t h = 0;
    std::memcpy(&r, bytes.data() + i, sizeof(r));
    std::memcpy(&h, bytes.data() + i + sizeof(r), 4);
    if (h != Check(bytes.data() + i, sizeof(r)) || r.scale < 0 || r.scale > 2 ||
        r.key < 0 || r.key > static_cast<int>(Key::kVram) || r.data.time < 0 ||
        r.data.covered < 0 || r.data.covered > step[r.scale] ||
        !std::isfinite(r.data.sum))
      continue;
    auto& q = series_[{static_cast<Key>(r.key), r.scale}];
    q.push_back(r.data);
    if (q.size() > limit[r.scale]) q.pop_front();
  }
}
}  // namespace dw::data
