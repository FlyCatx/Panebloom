// 管理中心访问宿主的接口。主要接口为 Config、Theme、Content。
#pragma once

#include "scene/scene.h"
#include "gfx/glass_preview.h"

#include <string>
#include <vector>

#include "config/config.h"
#include "config/settings.h"
#include "content/content_store.h"
#include "layout/grid.h"
#include "window/monitor.h"

namespace dw::ai {
class Service;
}

namespace dw::app {

struct LibraryPreview {
  scene::Scene scene;
  double width = 0;
  double height = 0;
};

struct PluginSummary {
  std::string id;
  std::string version;
  std::string status;
  std::string capability;
};

// 功能：设置页需要的屏幕摘要。有效格数是裁剪到工作区后的结果，可能小于配置值。
struct ScreenView {
  std::string id;
  std::string label;
  bool connected = false;
  bool primary = false;
  int columns = 0;
  int rows = 0;
  int effective_columns = 0;
  int effective_rows = 0;
  double pitch_dip = 0.0;
  int dpi = 96;
};

struct SchemeSummary {
  std::string name;
  uint64_t saved_ms = 0;
  int widget_count = 0;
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
  virtual scene::Scene BuildWidgetPreview(const config::Widget& draft) = 0;
  // 预览底图和折射层共享渲染设备，按目标屏幕 DPI 生成。
  virtual gfx::GlassPreviewFrame BuildGlassPreview(int width, int height, float dpi,
                                                   gfx::GlassPreviewPattern pattern) = 0;
  virtual void UpdateWidgetPreviewSize(config::Widget* draft) const = 0;
  virtual bool AddWidget(config::WidgetType type, std::string* error) = 0;
  virtual bool AddWidgetOnScreen(config::WidgetType type, const std::string& screen_id,
                         const layout::Span& span, std::string* error, const std::string& style = {}) = 0;
  virtual LibraryPreview BuildLibraryPreview(config::WidgetType type, const std::string& screen_id,
                                     const layout::Span& span, const std::string& style = {}) const = 0;
  virtual bool SetWidgetPlacement(const std::string& id, const std::string& screen_id,
                                  const std::string& region_id,
                                  const layout::Placement& placement,
                                  std::string* error) = 0;
  virtual bool SetWidgetSpan(const std::string& id, const layout::Span& span,
                             std::string* error) = 0;
  virtual bool PlaceWidget(const std::string& id, std::string* error) = 0;
  virtual bool SaveScreenRegion(const std::string& screen_id,
                                const layout::Region& region, std::string* error) = 0;
  virtual layout::Region DefaultScreenRegion(const std::string& screen_id) const = 0;
  virtual std::vector<ScreenView> Screens() const = 0;
  virtual bool ExpandAiWidget(const std::string& id, std::string* error) = 0;
  virtual bool CollapseAiWidget(const std::string& id, std::string* error) = 0;
  // 配置方案：只保存布局与非敏感设置；应用前完整校验，不静默清空缺失内容。
  virtual bool SaveLayoutScheme(const std::string& name, std::string* error) = 0;
  virtual std::vector<SchemeSummary> LayoutSchemes() const = 0;
  virtual bool ApplyLayoutScheme(const std::string& name, std::string* error) = 0;
  virtual bool DeleteLayoutScheme(const std::string& name, std::string* error) = 0;
  virtual bool ExportLayoutScheme(const std::string& name,
                                  const std::filesystem::path& path,
                                  std::string* error) = 0;
  virtual bool ImportLayoutScheme(const std::filesystem::path& path,
                                  std::string* error) = 0;
  // 功能：AI 配置/会话服务；页面在 UI 线程直接调用，网络仍由服务内部 worker 执行。
  virtual void OnAiChanged() {}
  virtual ai::Service* Ai() = 0;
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
  virtual void RefreshUsageCards() {}
  virtual bool SetLanguage(i18n::Locale locale, std::string* error) = 0;
  virtual bool SaveSettings(std::string* error) = 0;
  virtual bool ApplyHotkey(const std::string& text, std::string* error) = 0;
  virtual bool SetAutostart(bool enabled, std::string* error) = 0;
  virtual void OpenNote(const std::string& note_id, bool read_only) = 0;
  // 内容引用修复：只处理明确选择后的恢复、新建或重新关联，不静默替换引用。
  virtual bool CreateNoteForWidget(const std::string& widget_id, std::string* error) = 0;
  virtual bool RestoreNoteForWidget(const std::string& widget_id, std::string* error) = 0;
  virtual bool RelinkNoteForWidget(const std::string& widget_id, const std::string& note_id,
                                   std::string* error) = 0;
  virtual void OpenCourseWindow() {}
  virtual bool CreateListForWidget(const std::string& widget_id, std::string* error) = 0;
  virtual bool RelinkListForWidget(const std::string& widget_id, const std::string& list_id,
                                   std::string* error) = 0;
  virtual bool ApplyPomodoroAction(const std::string& widget_id, const std::string& action,
                                   std::string* error) = 0;
  virtual bool ApplyCountdownReset(const std::string& widget_id, std::string* error) = 0;
  // 打开组件/布局编辑器外壳；与既有便签内容编辑窗口不同，外壳不保存布局。
  virtual void OpenEditorShell() = 0;
  virtual void OpenDataFolder() = 0;
  virtual void OpenConfigFolder() = 0;
  virtual void OpenPluginFolder() = 0;
  virtual bool ExportDiagnostics(std::string* path, std::string* error) = 0;
  virtual void ImportProfile() {}
  virtual bool ExitForUpdate() { return false; }
  virtual void CopyDiagnostics() = 0;
  virtual std::vector<PluginSummary> Plugins() const = 0;
  virtual void ResetPluginCircuits() = 0;
  virtual std::string Version() const = 0;
  virtual std::string Commit() const = 0;
  virtual std::string BuildType() const = 0;
  virtual std::string OsText() const = 0;
  virtual std::string DataDir() const = 0;
  virtual std::string ConfigDir() const = 0;
  // 壁纸模糊诊断状态；不是可编辑设置。
  virtual std::string WallpaperStatus() const = 0;
};

}  // namespace dw::app
