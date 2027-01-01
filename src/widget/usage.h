#pragma once
#include <array>
#include <map>
#include <memory>
#include "scene/scene.h"
#include <string>
#include <vector>
#include <cstdint>
#include "i18n/localization.h"
namespace dw::app {
// 只读汇总。旧版按天记录仅计入总量，不虚构小时分布。
struct UsageSummary {
  std::string date;
  std::map<std::string,std::shared_ptr<const scene::HostImage>> icons;
  bool enabled=false;
  int64_t total=0;
  std::array<int64_t,7> week{};
  std::array<std::array<int64_t,3>,24> hours{};
  std::array<int64_t,3> categories{};
  std::vector<std::pair<std::string,int64_t>> apps;
};
inline std::string UsageTime(int64_t ms) {
  if (ms<60000) return std::to_string(ms/1000)+(i18n::T(i18n::S::kUiS));
  return (ms>=3600000?std::to_string(ms/3600000)+(i18n::T(i18n::S::kUiH)):"")+
         std::to_string(ms/60000%60)+(i18n::T(i18n::S::kUiM));
}
}
