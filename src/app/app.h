#pragma once

#include <windows.h>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "app/management_host.h"
#include "app/management_window.h"
#include "app/note_editor.h"
#include "app/scene_builder.h"
#include "common/log.h"
#include "config/config.h"
#include "config/settings.h"
#include "content/content_store.h"
#include "data/data.h"
#include "desktop/desktop_layer.h"
#include "gfx/render_device.h"
#include "i18n/localization.h"
#include "plugin/supervisor.h"
#include "window/monitor.h"
#include "window/widget_window.h"

namespace dw::app {

struct AppOptions {
  std::filesystem::path config_dir;
  std::filesystem::path schema_dir;
  std::filesystem::path plugin_root;
  std::filesystem::path worker_path;
  std::filesystem::path data_dir;
  std::filesystem::path log_path;
  std::filesystem::path diagnostics_path;
  LogLevel log_level = LogLevel::kInfo;
  bool config_explicit = false;
  bool no_tray = false;
  bool ignore_runtime_state = false;
  bool simulate_device_rebuild = false;
  bool try_sandbox = false;
  bool open_manager = false;
  bool fail_content_writes = false;
  int exit_after_ms = -1;
  bool validate_only = false;
  bool list_capabilities = false;
};

class App : public ManagementHost {
 public:
  App();
  ~App() override;
  App(const App&) = delete;
  App& operator=(const App&) = delete;

  int Run(HINSTANCE instance, const AppOptions& options);
  void Shutdown();

  const std::string& version() const { return version_; }
  std::string DiagnosticsJson() const;
  bool WriteDiagnostics(const std::filesystem::path& path) const;

  // ManagementHost.
  const config::AppConfig& Config() const override { return config_; }
  const config::Theme& Theme() const override { return config_.theme; }
  content::Store& Content() override { return content_; }
  config::UserSettings& Settings() override { return settings_; }
  bool ApplyWidget(const config::Widget& widget, std::string* error) override;
  bool AddWidget(config::WidgetType type, std::string* error) override;
  bool RemoveWidget(const std::string& id, std::string* error) override;
  bool DuplicateWidget(const std::string& id, std::string* error) override;
  bool SetWidgetVisible(const std::string& id, bool visible, std::string* error) override;
  bool SetAllWidgetsVisible(bool visible) override;
  bool IsWidgetVisible(const std::string& id) const override;
  void LocateWidget(const std::string& id) override;
  bool FindOffscreen(std::string* error) override;
  bool IsEditMode() const override { return edit_mode_; }
  void SetEditMode(bool enabled) override;
  bool SetLanguage(i18n::Locale locale, std::string* error) override;
  bool SaveSettings(std::string* error) override;
  bool ApplyHotkey(const std::string& text, std::string* error) override;
  bool SetAutostart(bool enabled, std::string* error) override;
  void SuspendClickThrough() override;
  void OpenNote(const std::string& note_id, bool read_only) override;
  void OpenDataFolder() override;
  void OpenConfigFolder() override;
  void OpenPluginFolder() override;
  bool ExportDiagnostics(std::string* path, std::string* error) override;
  void CopyDiagnostics() override;
  std::vector<PluginSummary> Plugins() const override;
  void ResetPluginCircuits() override;
  std::string Version() const override { return version_; }
  std::string Commit() const override;
  std::string BuildType() const override;
  std::string OsText() const override;
  std::string DataDir() const override;
  std::string ConfigDir() const override;
  void NotifyContentChanged() override;
  void NotifySettingsChanged() override;

 private:
  static LRESULT CALLBACK MessageWindowProc(HWND hwnd, UINT message, WPARAM wparam,
                                            LPARAM lparam);
  LRESULT HandleMessage(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam);

  bool Initialize();
  bool InitializeUserState();
  void SeedUserContent();
  bool LoadConfiguration(bool initial);
  bool CreateWindows();
  bool CreateWindowForWidget(const config::Widget& widget);
  void DestroyWindows();
  void DestroyWindowById(const std::string& id);
  void ApplyRuntimePlacement(const config::Widget& widget, RECT* rect,
                             const window::MonitorInfo& monitor) const;
  void ReloadConfiguration();
  bool ApplyConfigDiff(const config::AppConfig& candidate);
  bool CommitConfig(const config::AppConfig& candidate, std::string* error);
  bool SaveConfigWithBackup(const config::AppConfig& candidate, std::string* error);
  bool EnsureWidgetContentIds(config::AppConfig* candidate, std::string* error);
  void RebuildGpu(const char* reason);
  void OnSurfaceError(window::WidgetWindow* window, long hresult);
  void OnData(std::shared_ptr<const data::Snapshot> snapshot);
  void OnPluginEvent(const plugin::PluginEvent& event);
  void OnTrayCommand(int command);
  void OnWidgetMoved(window::WidgetWindow* window, const RECT& rect);
  bool OnWidgetHit(window::WidgetWindow* window, double x, double y);
  void HandleWidgetAction(window::WidgetWindow* window, const std::string& action);
  bool AddTaskForDate(HWND owner, const std::string& date,
                      const std::string& preferred_list_id, std::string* chosen_list_id);
  bool AddTaskForList(HWND owner, const std::string& list_id);
  void ShowContextMenu(POINT point);
  void ToggleEditMode();
  void SetEditModeInternal(bool enabled);
  void RecheckDesktop();
  void ReflowForDisplayChange();
  void SavePosition(window::WidgetWindow* window, const RECT& rect, bool retry_on_conflict);
  void SaveAllPositions();
  void WriteEnvironmentFile();
  void CopyDiagnosticsToClipboard();
  void UpdateTrayTooltip();
  void RefreshScenes(bool include_clock = false);
  void RefreshCalendarViewsForNewDay();
  void OpenManagerWindow(int page);
  void ToggleClickThroughSuspension();
  void RestoreClickThroughIfSuspended();
  bool RegisterEditHotkey(const std::string& text, std::string* error);
  void ApplyLocaleToUi();
  scene::Scene BuildSceneForWidget(const std::string& id);
  CalendarView& CalendarViewFor(const std::string& id);
  std::string NewWidgetId(config::WidgetType type) const;
  config::Widget MakeNewWidget(config::WidgetType type) const;
  void CascadePlacement(config::Widget* widget) const;
  void ShowContentSaveError(const content::Result& result);
  window::WidgetWindow* FindWindowById(const std::string& id) const;
  bool WriteValidateResult(const std::filesystem::path& path, bool ok,
                           const std::vector<std::string>& errors) const;

  AppOptions options_;
  HINSTANCE instance_ = nullptr;
  HWND message_window_ = nullptr;
  HANDLE instance_mutex_ = nullptr;
  bool com_initialized_ = false;
  bool running_ = false;
  bool shutting_down_ = false;
  bool device_rebuild_pending_ = false;
  bool edit_mode_ = false;
  bool config_valid_ = false;
  bool content_ready_ = false;
  bool hotkey_registered_ = false;
  bool click_through_suspended_ = false;
  UINT hotkey_modifiers_ = MOD_CONTROL | MOD_ALT | MOD_SHIFT;
  UINT hotkey_virtual_key_ = 'W';
  int exit_code_ = 0;
  std::string version_ = "0.0.1";

  std::filesystem::path packaged_config_dir_;
  config::AppConfig config_;
  config::UserSettings settings_;
  config::RuntimeState runtime_state_;
  content::Store content_;
  std::map<std::string, uint64_t> runtime_revisions_;
  std::map<std::string, CalendarView> calendar_views_;
  std::map<std::string, std::string> calendar_list_choice_;
  std::map<std::string, bool> window_visible_;
  std::chrono::steady_clock::time_point started_at_;
  std::shared_ptr<const data::Snapshot> data_snapshot_;
  std::string today_cache_;

  gfx::RenderDevice render_device_;
  desktop::DesktopLayer desktop_layer_;
  std::unique_ptr<plugin::Supervisor> supervisor_;
  std::unique_ptr<data::Service> data_service_;
  std::unique_ptr<config::Watcher> config_watcher_;
  std::unique_ptr<class TrayIcon> tray_;
  std::unique_ptr<ManagementWindow> management_;
  std::unique_ptr<NoteEditor> note_editor_;
  std::vector<std::unique_ptr<window::WidgetWindow>> windows_;
  std::string desktop_mode_ = "overlay";
  std::string last_config_error_;
  std::string last_content_warning_;
  uint64_t start_present_count_ = 0;
};

int RunApp(HINSTANCE instance, const AppOptions& options);
bool ParseCommandLine(int argc, wchar_t** argv, AppOptions* options, std::string* error);
int RunValidate(const AppOptions& options);
int RunListCapabilities(const AppOptions& options);
void WriteStdout(const std::string& text);

}  // namespace dw::app
