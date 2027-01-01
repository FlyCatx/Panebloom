// 配置写入、回读校验与回滚共用一次读取的原件，提交结束后释放。
#include "app/app.h"
#include "common/log.h"
#include "common/strings.h"
#include "common/time_util.h"
#include "common/path.h"
#include <algorithm>
#include "i18n/localization.h"
namespace dw::app {
namespace {
struct ConfigWriter {
  std::filesystem::path widget_path;
  std::string previous;
  bool had_previous;

  explicit ConfigWriter(const config::AppConfig& candidate)
      : widget_path(candidate.config_dir / L"widget.json"),
        had_previous(path::ReadFileToString(widget_path, 4 * 1024 * 1024, &previous, nullptr)) {}

  bool Save(const config::AppConfig& candidate, const std::filesystem::path& data_dir,
            std::string* error) const;
};
bool ConfigWriter::Save(const config::AppConfig& candidate, const std::filesystem::path& data_dir,
                        std::string* error) const {
  std::filesystem::path backup_dir = data_dir / L"backups";
  auto failed = [&] {
    if (error) *error = i18n::T(i18n::S::kBackupFailed);
    return false;
  };
  std::error_code status;
  if (!had_previous && (std::filesystem::exists(widget_path, status) || status)) return failed();
  if (had_previous) {
    if (!path::EnsureDirectory(backup_dir, nullptr)) return failed();
    const std::filesystem::path backup =
        backup_dir /
        (L"widget-" + std::to_wstring(NowUnixMs()) + L"-" + std::to_wstring(RandomUint64()) +
         L".json");
    std::string backup_error;
    if (!path::WriteFileAtomic(backup, previous, &backup_error)) return failed();
    std::error_code ec;
    std::vector<std::filesystem::path> backups;
    for (const auto& entry : std::filesystem::directory_iterator(backup_dir, ec)) {
      if (entry.is_regular_file(ec) && entry.path().filename().wstring().rfind(L"widget-", 0) == 0 &&
          entry.path().extension() == L".json") {
        backups.push_back(entry.path());
      }
    }
    std::sort(backups.begin(), backups.end(),
              [](const std::filesystem::path& a, const std::filesystem::path& b) {
                return a.filename().wstring() < b.filename().wstring();
              });
    while (backups.size() > 10) {
      std::filesystem::remove(backups.front(), ec);
      backups.erase(backups.begin());
    }
  }
  if (!config::Save(candidate, error)) return false;
  return true;
}

}  // namespace

bool App::SaveConfigWithBackup(const config::AppConfig& candidate, std::string* error) {
  return ConfigWriter(candidate).Save(candidate, options_.data_dir, error);
}

bool App::CommitConfig(const config::AppConfig& candidate, std::string* error) {
  const auto commit_started = std::chrono::steady_clock::now();
  ConfigWriter writer(candidate);
  if (!writer.Save(candidate, options_.data_dir, error)) return false;
  config::AppConfig check;
  const config::LoadResult loaded =
      config::Load(candidate.config_dir, candidate.schema_dir, &check);
  if (!loaded.ok) {
    std::string joined;
    for (const auto& item : loaded.errors) {
      if (!joined.empty()) joined += "; ";
      joined += item.ToString();
    }
    bool restored = false;
    if (writer.had_previous) {
      std::string restore_error;
      restored = path::WriteFileAtomic(writer.widget_path, writer.previous, &restore_error);
      if (!restored)
        joined += "; rollback failed: " + restore_error;
    } else {
      std::error_code ec;
      std::filesystem::remove(writer.widget_path, ec);
      restored = !ec;
      if (ec) joined += "; rollback failed: " + ec.message();
    }
    LogError("config.verify.failed", {{"restored", restored ? "true" : "false"}});
    if (error) *error = i18n::T(restored ? i18n::S::kConfigRestored
                                         : i18n::S::kConfigRestoreFailed);
    last_config_error_ = joined;
    return false;
  }
  config_ = std::move(check);
  last_config_error_.clear();
  const auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(
                           std::chrono::steady_clock::now() - commit_started)
                           .count();
  LogInfo("config.commit", {{"duration_us", std::to_string(elapsed)},
                            {"widgets", std::to_string(config_.widgets.size())}});
  return true;
}

}
