// 应用启动、配置协调和窗口生命周期。主要接口为 Run、Shutdown、DiagnosticsJson。
#pragma once

#include <windows.h>

#include <chrono>
#include <future>
#include <thread>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "workspace/schedule/calendar_window.h"
#include "workspace/schedule/todo_window.h"
#include "workspace/notes/notes_window.h"
#include "workspace/clock/clock_window.h"
#include "workspace/tools/monitor_window.h"
#include "workspace/tools/calculator_window.h"
#include "widget/atlas/atlas.h"
#include "editor/editor_document.h"
#include "app/editor/editor_shell.h"
#include "app/desktop/layout_service.h"
#include "app/manager/management_host.h"
#include "ai/ai_service.h"
#include "app/manager/management_window.h"
#include "app/editor/note_editor.h"
#include "widget/scene_builder.h"
#include "common/log.h"
#include "config/config.h"
#include "config/settings.h"
#include "content/content_store.h"
#include "data/data.h"
#include "data/weather.h"
#include "desktop/desktop_layer.h"
#include "gfx/render_device.h"
#include "gfx/wallpaper.h"
#include "gfx/host_image_cache.h"
#include "i18n/localization.h"
#include "plugin/supervisor.h"
#include "runtime/panel_service.h"
#include "system/system_services.h"
#include "window/monitor.h"
#include "window/widget_window.h"

namespace dw::app {

inline constexpr wchar_t kMessageClass[] = L"DesktopWidget.AppHost";
inline constexpr UINT kPrepareUninstall = WM_APP + 14;

class ChatWindow;
class ColorPickerWindow;
class AiChatInput;

struct AppOptions {
  std::filesystem::path config_dir;
  std::filesystem::path schema_dir;
  std::filesystem::path plugin_root;
  std::filesystem::path worker_path;
  std::filesystem::path import_from;
  bool explicit_data_dir=false;
  std::filesystem::path data_dir;
  std::filesystem::path log_path;
  std::filesystem::path diagnostics_path;
  LogLevel log_level = LogLevel::kInfo;
  bool config_explicit = false;
  bool no_tray = false;
  int workspace = 0;
  std::filesystem::path capture_workspaces;
  // 动态壁纸采样默认启用；--no-live-wallpaper 用于对照静态壁纸路径。
  bool live_wallpaper = true;
  bool ignore_runtime_state = false;
  bool simulate_device_rebuild = false;
  bool try_sandbox = false;
  bool open_manager = false;
  bool ui_self_test = false;
  bool ai_self_test = false;
  bool ai_probe_self_test = false;
  bool fail_content_writes = false;
  std::filesystem::path capture_ui_dir;
  std::filesystem::path capture_widgets_dir;
  // 只回读组件场景（不含桌面合成），用于在窗口被遮挡时核对紧凑排版。
  std::filesystem::path capture_widget_scenes_dir;
  std::filesystem::path capture_live_wallpaper_dir;
  std::filesystem::path test_editor_dir;
  std::filesystem::path capture_menu_dir;
  std::filesystem::path test_win_d_dir;
  std::filesystem::path test_editor_interaction_dir;
  std::filesystem::path test_todo_panel_dir;
  std::filesystem::path test_weather_dir;
  int exit_after_ms = -1;
  bool validate_only = false;
  bool list_capabilities = false;
};

class App : public ManagementHost {
  static constexpr UINT_PTR kTimerTranslation=0x5131;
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
  scene::Scene BuildWidgetPreview(const config::Widget& draft) override;
  gfx::GlassPreviewFrame BuildGlassPreview(int width, int height, float dpi,
                                           gfx::GlassPreviewPattern pattern) override;
  void UpdateWidgetPreviewSize(config::Widget* draft) const override;
  bool AddWidget(config::WidgetType type, std::string* error) override;
  // 0.2.0 网格布局入口：所有添加/移动/换尺寸都经过占位校验与配置事务。
  bool AddWidgetOnScreen(config::WidgetType type, const std::string& screen_id,
                         const layout::Span& span, std::string* error, const std::string& style = {}) override;
  LibraryPreview BuildLibraryPreview(config::WidgetType type, const std::string& screen_id,
                                     const layout::Span& span, const std::string& style = {}) const override;
  bool SetWidgetPlacement(const std::string& id, const std::string& screen_id,
                          const std::string& region_id,
                          const layout::Placement& placement, std::string* error) override;
  bool SetWidgetSpan(const std::string& id, const layout::Span& span,
                     std::string* error) override;
  bool PlaceWidget(const std::string& id, std::string* error) override;
  bool SaveScreenRegion(const std::string& screen_id, const layout::Region& region,
                        std::string* error) override;
  layout::Region DefaultScreenRegion(const std::string& screen_id) const override;
  std::vector<ScreenView> Screens() const override;
  bool ExpandAiWidget(const std::string& id, std::string* error) override;
  bool CollapseAiWidget(const std::string& id, std::string* error) override;
  bool SaveLayoutScheme(const std::string& name, std::string* error) override;
  std::vector<SchemeSummary> LayoutSchemes() const override;
  bool ApplyLayoutScheme(const std::string& name, std::string* error) override;
  bool DeleteLayoutScheme(const std::string& name, std::string* error) override;
  bool ExportLayoutScheme(const std::string& name, const std::filesystem::path& path,
                          std::string* error) override;
  bool ImportLayoutScheme(const std::filesystem::path& path,
                          std::string* error) override;
  void OnAiChanged() override { RefreshAiViews(); }
  ai::Service* Ai() override { return ai_service_.get(); }
  // 功能：按会话复用独立聊天窗口；同一 conversationId 不创建第二个发送者。
  void OpenAiChat(const std::string& conversation_id);
  void RefreshAiViews();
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
  void OpenNote(const std::string& note_id, bool read_only) override;
  bool CreateNoteForWidget(const std::string& widget_id, std::string* error) override;
  bool RestoreNoteForWidget(const std::string& widget_id, std::string* error) override;
  bool RelinkNoteForWidget(const std::string& widget_id, const std::string& note_id,
                           std::string* error) override;
  void OpenCourseWindow() override {OpenWorkspace(9);}
  bool CreateListForWidget(const std::string& widget_id, std::string* error) override;
  bool RelinkListForWidget(const std::string& widget_id, const std::string& list_id,
                           std::string* error) override;
  void OpenEditorShell() override;
  // 功能：把编辑器模板部署为桌面实例；模板文档与用户内容分离。
  bool DeployTemplate(const editor::Document& document, std::string* error);
  // 功能：编辑器首期闭环的真实验收：保存、重开、编译、部署、渲染和截图。
  bool RunEditorAcceptance(const std::filesystem::path& directory, std::string* error);
  // 功能：验证 Win+D 后默认 overlay 工具窗口仍可见、未最小化。
  bool RunWinDAcceptance(const std::filesystem::path& directory, std::string* error);
  // 功能：在真实编辑器窗口里执行拖拽/撤销/重做/重开验收。
  bool RunEditorInteractionAcceptance(const std::filesystem::path& directory,
                                      std::string* error);
  // 功能：待办卡片→详情面板→勾选→原子保存→关闭重开/Esc/失去激活的验收。
  bool RunTodoPanelAcceptance(const std::filesystem::path& directory,
                              std::string* error);
  // 功能：真实天气服务验收（有网络才可执行）；失败记录 BLOCKED 证据。
  bool RunWeatherAcceptance(const std::filesystem::path& directory, std::string* error);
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
  std::string WallpaperStatus() const override;
  void NotifyContentChanged() override;
  void NotifySettingsChanged() override;
  void RefreshUsageCards() override;

 private:
  static LRESULT CALLBACK MessageWindowProc(HWND hwnd, UINT message, WPARAM wparam,
                                            LPARAM lparam);
  LRESULT HandleMessage(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam);

  bool Initialize();
  bool InitializeUserState();
  void SeedUserContent();
  bool LoadConfiguration(bool initial);
  void LoadTemplates();
  struct SceneCoordinator;
  bool CreateWindows();
  bool CreateWindowForWidget(const config::Widget& widget);
  bool CreateWindowForWidget(const config::Widget& widget,
                             const std::vector<window::MonitorInfo>& monitors);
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
  DWORD last_card_click_ = 0;
  POINT last_card_position_{};
  std::string last_card_target_;
  void OpenCalculator(const config::Widget& card);
  std::map<std::string,std::unique_ptr<CalculatorWindow>> calculators_;
  void OpenMonitor();
  bool OnWidgetHit(window::WidgetWindow* window, double x, double y);
  void HandleWidgetAction(window::WidgetWindow* window, const std::string& action);
  // 功能：0.2.0 组件的宿主侧动作（打开路径/复制/媒体/取色/玻璃参数等）。
  // 返回 false 表示动作失败或未实现；error 为空表示静默忽略。
  bool HandleWidgetHostAction(window::WidgetWindow* window, const std::string& action,
                              std::string* error,
                              const config::Widget* child_context = nullptr,
                              const std::string& parent_id = std::string());
  bool OpenTarget(const std::string& target, std::string* error);
  bool SetClipboardText(const std::string& text);
  bool HandleAiAction(window::WidgetWindow* window, const std::string& action,
                      std::string* error);
  // 功能：同步桌面 AI 大卡片的原位输入宿主。仅 4x2/4x4 且组件可见时显示；
  // 其他尺寸/编辑模式/未配置状态隐藏。窗口销毁前调用 Detach。
  void SyncAiChatInput(window::WidgetWindow* window, const config::Widget& widget, bool activate=false);
  void DetachAiChatInput(const std::string& widget_id);
  bool SendAiChatFromWidget(const std::string& widget_id, const std::string& text,
                            std::string* error);
  bool HandleSystemAction(window::WidgetWindow* window, const std::string& action,
                          std::string* error, const config::Widget* child = nullptr);
  // 功能：把音频/媒体/文件夹/剪贴板快照填入组件上下文；只在需要时查询服务。
  void RefreshSystemServices();
  bool PickFolder(HWND owner, std::string* selected);
  bool AddTaskForDate(HWND owner, const std::string& date,
                      const std::string& preferred_list_id, std::string* chosen_list_id);
  bool AddTaskForList(HWND owner, const std::string& list_id,
                      const std::string& widget_id = std::string());
  bool PromptCreateList(HWND owner, std::string* list_id);
  void ShowTrayMenu(POINT point);
  void ShowWidgetContextMenu(HWND owner, std::string widget_id, POINT point);
  void OpenManagerForWidget(const std::string& widget_id);
  // 功能：打开/关闭待办详情面板；面板由 PanelService 按 owner+key 单例管理。
  void ToggleTodoPanel(const std::string& widget_id, const config::Widget* child = nullptr,
                       const std::string& date = {});
  // 功能：打开/关闭天气详情面板，面板读取同一 WeatherProvider 快照。
  void ToggleWeatherPanel(const std::string& widget_id, const std::string& child_route = {});
  void RequestWeatherFor(const config::Widget& widget, bool force);
  void RepositionPanelsForWidget(const std::string& widget_id, const RECT& rect);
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
  // 功能：推进静态与动态壁纸来源并安排下一次抓取；返回是否有新的可绘制内容。
  bool RefreshWallpaperState();
  // 功能：从最终包内以诊断模式抓取一帧动态壁纸，写出 PNG 与说明后退出。
  bool CaptureLiveWallpaperEvidence(const std::filesystem::path& directory);
  // 功能：按窗口可见性/锁屏状态获取或释放系统数据订阅。
  void SyncDataSubscription(const std::string& id);
  void SyncAllDataSubscriptions();
  // 功能：推进倒计时提醒与番茄阶段；只在状态变化时提交配置。
  void TickTimedWidgets(int64_t now_ms);
  // 功能：应用组件内按钮动作（番茄钟开始/暂停、跳过、重置）。失败回滚保持旧配置。
  bool ApplyPomodoroAction(const std::string& widget_id, const std::string& action,
                           std::string* error);
  bool ApplyCountdownReset(const std::string& widget_id, std::string* error);
  bool LaunchShortcut(const std::string& widget_id, const std::string& item_id,
                      std::string* error);
  void ShowNotification(const std::wstring& title, const std::wstring& body);
  void RefreshCalendarViewsForNewDay();
  void OpenManagerWindow(int page);
  // 功能：在指定便签组件内部开始编辑；缺失内容走回收站/重新关联流程。
  // 功能：统一的退出入口，先处理原位便签、管理中心和编辑器草稿。
  void ImportProfile() override;
  std::filesystem::path pending_profile_;
  bool ExitForUpdate() override;
  void RequestExit();
  bool ConfirmDiscardOrSaveDrafts();
  bool RegisterEditHotkey(const std::string& text, std::string* error);
  void LocalizeClock();
  void ApplyLocaleToUi();
  bool WidgetUsesLightTheme() const;
  config::Theme WidgetSceneTheme() const;
  bool widget_high_contrast_ = false;
  std::string system_accent_;
  scene::Scene BuildSceneForWidget(const std::string& id,
                                   std::vector<widget::HitRegion>* hits = nullptr,
                                   int64_t* next_update_ms = nullptr);
  scene::Scene BuildSceneForConfig(const config::Widget& widget,
                                   std::vector<widget::HitRegion>* hits = nullptr,
                                   int64_t* next_update_ms = nullptr);
  CalendarView& CalendarViewFor(const std::string& id);
  std::string NewWidgetId(config::WidgetType type) const;
  config::Widget MakeNewWidget(config::WidgetType type) const;
  // 功能：拖动预览只计算候选格与吸附矩形，不写配置；valid=false 时 UI 提示冲突。
  void OnWidgetNudge(window::WidgetWindow* window, int dx, int dy);
  bool CommitPlacementFromRect(window::WidgetWindow* window, const RECT& rect,
                               std::string* error);
  bool ApplyCandidatePlacement(config::AppConfig* candidate, const std::string& id,
                               const std::string& screen_id, const std::string& region_id,
                               const layout::Placement& placement, std::string* error) const;
  bool RefreshGridSizes();
  void ShowContentSaveError(const content::Result& result);
  window::WidgetWindow* FindWindowById(const std::string& id) const;
  bool WriteValidateResult(const std::filesystem::path& path, bool ok,
                           const std::vector<std::string>& errors) const;

  AppOptions options_;
  HINSTANCE instance_ = nullptr;
  HWND message_window_ = nullptr;
  bool restart_requested_ = false;
  HANDLE instance_mutex_ = nullptr;
  bool com_initialized_ = false;
  bool running_ = false;
  bool shutting_down_ = false;
  bool device_rebuild_pending_ = false;
  bool session_locked_ = false;
  bool session_notifications_ = false;
  bool edit_mode_ = false;
  bool config_valid_ = false;
  bool content_ready_ = false;
  bool hotkey_registered_ = false;
  UINT hotkey_modifiers_ = MOD_CONTROL | MOD_ALT | MOD_SHIFT;
  UINT hotkey_virtual_key_ = 'W';
  bool duplicate_instance_ = false;
  int exit_code_ = 0;
  std::string version_ = "0.1.0";
  int64_t last_tick_wall_ms_ = 0;
  bool fresh_data_ = false;

  std::filesystem::path packaged_config_dir_;
  config::AppConfig config_;
  const ui::WidgetCardTokens* widget_card_tokens_ = nullptr;
  config::UserSettings settings_;
  config::RuntimeState runtime_state_;
  content::Store content_;
  std::map<std::string, uint64_t> runtime_revisions_;
  std::map<std::string, editor::Document> templates_;
  std::map<std::string, CalendarView> calendar_views_;
  std::map<std::string, std::string> calendar_list_choice_;
  std::map<std::string, bool> window_visible_;
  std::chrono::steady_clock::time_point started_at_;
  std::shared_ptr<const data::Snapshot> data_snapshot_;
  std::string today_cache_;

  gfx::RenderDevice render_device_;
  gfx::WallpaperBackdrop wallpaper_;
  uint64_t minimized_ticks_=0, minimized_presents_=0, previous_minimized_total_=0;
  desktop::DesktopLayer desktop_layer_;
  std::optional<bool> desktop_icons_visible_;
  std::optional<bool> last_icons_;
  std::unique_ptr<plugin::Supervisor> supervisor_;
  std::unique_ptr<data::Service> data_service_;
  std::unique_ptr<data::WeatherProvider> weather_provider_;
  class WeatherPanel* weather_panel_ = nullptr;
  std::unique_ptr<config::Watcher> config_watcher_;
  std::unique_ptr<class TrayIcon> tray_;
  std::unique_ptr<ManagementWindow> management_;
  std::unique_ptr<EditorShell> editor_shell_;
  std::unique_ptr<runtime::PanelService> panel_service_;
  std::unique_ptr<ai::Service> ai_service_;
  ai::ChatView ai_view_;
  std::unique_ptr<ChatWindow> chat_window_;
  // 桌面 AI 大卡片的原生输入宿主；按 widget id 唯一，窗口销毁时先解除。
  struct LocalJob {
    std::string input,owner,target,engine;
    std::future<std::string> answer;
    std::jthread worker;
  };
  std::map<std::string,LocalJob> local_jobs_;
  std::map<std::string, std::unique_ptr<AiChatInput>> ai_chat_inputs_;
  std::unique_ptr<system::AudioService> audio_service_;
  std::unique_ptr<system::BrightnessService> brightness_service_;
  std::unique_ptr<system::FolderService> folder_service_;
  std::unique_ptr<system::ClipboardService> clipboard_service_;
  std::unique_ptr<system::MediaService> media_service_;
  // 仅在大号媒体卡启用时保留当前会话的最近曲目，不写入配置。
  std::vector<std::string> recent_tracks_;
  std::unique_ptr<gfx::HostImageCache> image_cache_;
  std::string folder_request_key_;
  std::unique_ptr<ColorPickerWindow> color_picker_;
  std::string color_picker_widget_;
  uint64_t ai_self_test_started_ms_ = 0;
  std::string ai_self_test_conversation_;
  uint64_t ai_probe_started_ms_ = 0;
  class TodoPanel* todo_panel_ = nullptr;
  void OpenWorkspace(int page, const std::string& id = {});
  void EditAgenda(const std::string& key, const std::string& date, bool task, std::wstring seed = {});
  void TickWorkspace(int64_t now);
  void ImportSchedules();
  void AddNoteCard(const std::string& id);
  void SaveClock();
  bool SharedTimerAction(const std::string& widget_id, const std::string& action);
  std::string shared_stopwatch_, shared_focus_;
  runtime::TimeSession time_session_;
  bool clock_loaded_ = false;
  int64_t last_check_ = 0;
  std::set<std::string> delivered_;
  std::unique_ptr<CalendarWindow> calendar_window_;
  std::unique_ptr<class CourseWindow> courses_;
  std::unique_ptr<TodoWindow> todo_window_;
  std::unique_ptr<NotesWindow> notes_window_;
  std::unique_ptr<ClockWindow> clock_window_;
  std::unique_ptr<MonitorWindow> monitor_window_;
  atlas::Panel maps_{true}, stocks_{false};
  void OpenAtlas(bool map, std::string id, std::string code = {});
  // 仅用于没有桌面实例的游离便签；桌面便签默认在原组件内编辑。
  std::unique_ptr<NoteEditor> note_editor_;
  std::map<HMONITOR, HWND> active_by_monitor_;
  HWND last_focus_ = nullptr;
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
