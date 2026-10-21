#pragma once

#include <string>
#include <vector>

#include "config/config.h"
#include "config/settings.h"
#include "content/content_store.h"

namespace dw::app {

struct PluginSummary {
  std::string id;
  std::string version;
  std::string status;
  std::string capability;
};

// Interface between the native management window and the host. The host is the
// single writer for configuration and content; the management window never
// edits files or plugin DLLs directly.
class ManagementHost {
 public:
  virtual ~ManagementHost() = default;

  virtual const config::AppConfig& Config() const = 0;
  virtual const config::Theme& Theme() const = 0;
  virtual content::Store& Content() = 0;
  virtual config::UserSettings& Settings() = 0;

  virtual bool ApplyWidget(const config::Widget& widget, std::string* error) = 0;
  virtual bool AddWidget(config::WidgetType type, std::string* error) = 0;
  virtual bool RemoveWidget(const std::string& id, std::string* error) = 0;
  virtual bool DuplicateWidget(const std::string& id, std::string* error) = 0;
  virtual bool SetWidgetVisible(const std::string& id, bool visible, std::string* error) = 0;
  virtual bool SetAllWidgetsVisible(bool visible) = 0;
  virtual bool IsWidgetVisible(const std::string& id) const = 0;
  virtual void LocateWidget(const std::string& id) = 0;
  virtual bool FindOffscreen(std::string* error) = 0;
  virtual bool IsEditMode() const = 0;
  virtual void SetEditMode(bool enabled) = 0;
  virtual void NotifyContentChanged() = 0;
  virtual void NotifySettingsChanged() = 0;
  virtual bool SetLanguage(i18n::Locale locale, std::string* error) = 0;
  virtual bool SaveSettings(std::string* error) = 0;
  virtual bool ApplyHotkey(const std::string& text, std::string* error) = 0;
  virtual bool SetAutostart(bool enabled, std::string* error) = 0;
  virtual void SuspendClickThrough() = 0;
  virtual void OpenNote(const std::string& note_id, bool read_only) = 0;
  virtual void OpenDataFolder() = 0;
  virtual void OpenConfigFolder() = 0;
  virtual void OpenPluginFolder() = 0;
  virtual bool ExportDiagnostics(std::string* path, std::string* error) = 0;
  virtual void CopyDiagnostics() = 0;
  virtual std::vector<PluginSummary> Plugins() const = 0;
  virtual void ResetPluginCircuits() = 0;
  virtual std::string Version() const = 0;
  virtual std::string Commit() const = 0;
  virtual std::string BuildType() const = 0;
  virtual std::string OsText() const = 0;
  virtual std::string DataDir() const = 0;
  virtual std::string ConfigDir() const = 0;
};

}  // namespace dw::app
