// 正式发布任务的结果，仅在后台工作完成后读取。
#pragma once
#include <array>
#include <atomic>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
namespace dw::app::release {
using Version=std::array<unsigned,4>;
std::optional<Version> Parse(std::string tag);
struct Info {
  std::string tag,summary,name,digest;
  unsigned size=0;
};
std::optional<Info> Inspect(const std::string& json,bool installed);
enum class Phase {Idle,Checking,Latest,Available,Downloading,Verifying,Ready,Failed,Invalid,Notes,NoTag};
struct Job {
  std::atomic<Phase> phase{Phase::Idle};
  std::atomic<unsigned> percent{};
  std::atomic<bool> cancel{};
  Info info;
  std::filesystem::path package;
  bool Busy() const;
};
std::shared_ptr<Job> Start(std::string version,bool notes,const Info* download=nullptr);
void OpenNotes(const std::string& tag);
bool Launch(const Job& job);
}
