#pragma once

#include <windows.h>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "app/management_host.h"
#include "gfx/wallpaper.h"
#include "ui/canvas.h"
#include "ui/controls.h"
#include "ui/window.h"

namespace dw::app {

// 功能：管理中心窗口。自绘标题栏、导航、页面和属性面板，业务变更全部经
// ManagementHost 提交；窗口不直接写 JSON、不直接加载插件。
// 生命周期：窗口句柄由 ui::Window 拥有；原生文本输入子窗口在页面切换和销毁时释放。
class ManagementWindow : public ui::Window {
 public:
  ManagementWindow() = default;
  ~ManagementWindow() override;
  ManagementWindow(const ManagementWindow&) = delete;
  ManagementWindow& operator=(const ManagementWindow&) = delete;

  bool Show(HWND owner, ManagementHost* host, gfx::RenderDevice* render_device, int page,
            std::string* error);

  void Close();
  void OnContentChanged();
  void OnConfigChanged();
  void OnLanguageChanged();
  bool visible() const;
  // 功能：从组件右键菜单打开管理中心并选中指定组件。
  void FocusWidget(const std::string& id);
  // 功能：定位到选中组件的内容属性页；不改变组件的草稿状态。
  void FocusContentTab();
  bool HasUnsavedDrafts() const { return AnyDraftDirty(); }
  // 功能：退出程序时保存或放弃所有组件草稿；保存失败返回 false。
  bool SaveAllDrafts(std::string* error) { return CommitAllDrafts(error); }
  void DiscardAllDrafts();

  // 功能：按主题和语言离屏渲染所有管理页 PNG，用于视觉验收。
  // 参数：directory 必须可写；临时切换语言后恢复，不写入用户设置。
  bool CapturePages(const std::filesystem::path& directory, std::string* error);

 protected:
  void OnPaint(ui::Canvas& canvas) override;
  void OnResize() override;
  void OnMinimized() override;
  void OnRestored() override;
  void OnDpiChanged() override;
  void OnThemeChanged() override;
  bool OnMouseDown(float x, float y, int button) override;
  void OnMouseMove(float x, float y, bool down) override;
  void OnMouseUp(float x, float y, int button) override;
  void OnMouseDoubleClick(float x, float y) override;
  void OnMouseWheel(float x, float y, int delta) override;
  bool OnKeyDown(UINT virtual_key, UINT repeat_count, UINT flags) override;
  bool WantsHandCursor(float x, float y) override;
  bool OnClose() override;
  void OnDestroyed() override;
  LRESULT OnMessage(UINT message, WPARAM wparam, LPARAM lparam) override;
  int AccessibleChildCount() const override;
  bool AccessibleChild(int index, ui::AccessibleNode* node) const override;
  bool AccessibleHitTest(float x, float y, int* action_id) const override;
  void AccessibleInvoke(int action_id) override;
  void AccessibleFocus(int action_id) override;

 private:
  struct HitTarget {
    int id = 0;
    ui::RectF rect;
    ui::RectF clip;
    std::wstring name;
    std::wstring role;
    std::wstring tooltip;
    bool focusable = true;
    bool disabled = false;
  };
  struct EditSpec {
    int id = 0;
    std::string value;
    ui::RectF frame;
    bool multiline = false;
    bool read_only = false;
    int max_chars = 0;
  };
  struct PopupEntry {
    std::wstring label;
    std::string value;
    bool checked = false;
  };
  struct PopupState {
    int owner = 0;
    ui::RectF anchor;
    std::vector<PopupEntry> entries;
    int selected = 0;
    int hot = -1;
    float scroll = 0.0f;
    std::function<void(const std::string&)> on_select;
  };
  struct PageMetrics {
    float content_height = 0.0f;
    float viewport_height = 0.0f;
  };
  // 功能：按组件保存未提交草稿、已提交基线和文本字段原始输入。
  // 生命周期：切换到其他页面或组件不销毁；应用成功后值成为新基线，
  // 取消时从 host 配置重新加载基线。
  struct WidgetDraft {
    config::Widget baseline;
    config::Widget value;
    std::map<int, std::string> fields;
    bool dirty = false;
  };

  void RebuildFromHost();
  void ResetSelection();
  void SelectWidget(const std::string& id);
  config::Widget* SelectedWidget();
  const config::Widget* SelectedWidget() const;
  bool HasWidget() const;

  void RenderSidebar(ui::Canvas& canvas, const ui::RectF& body);
  void RenderHeader(ui::Canvas& canvas, const ui::RectF& body, int title_id, int subtitle_id,
                    bool desktop_actions);
  float RenderDesktopPage(ui::Canvas& canvas, const ui::RectF& viewport, float scroll);
  float RenderAddPage(ui::Canvas& canvas, const ui::RectF& viewport, float scroll);
  float RenderAppearancePage(ui::Canvas& canvas, const ui::RectF& viewport, float scroll);
  float RenderExtensionsPage(ui::Canvas& canvas, const ui::RectF& viewport, float scroll);
  float RenderSettingsPage(ui::Canvas& canvas, const ui::RectF& viewport, float scroll);
  float RenderAboutPage(ui::Canvas& canvas, const ui::RectF& viewport, float scroll);
  void RenderDesktopProperties(ui::Canvas& canvas, const ui::RectF& panel);
  float RenderPropertiesForTab(ui::Canvas& canvas, const ui::RectF& area, int tab,
                               const config::Widget& widget);
  void RenderPopup(ui::Canvas& canvas);

  void DrawSectionTitle(ui::Canvas& canvas, const ui::RectF& rect, const std::wstring& text,
                        const std::wstring& subtitle);
  void DrawLabel(ui::Canvas& canvas, const ui::RectF& rect, const std::wstring& text,
                 const ui::Color& color, bool section = false);
  bool DrawActionButton(ui::Canvas& canvas, int id, const ui::RectF& rect,
                        const std::wstring& label, ui::ButtonKind kind, bool disabled = false,
                        const std::wstring& tooltip = L"");
  void DrawToggleRow(ui::Canvas& canvas, int id, const ui::RectF& rect,
                     const std::wstring& label, const std::wstring& note, bool on,
                     bool disabled = false);
  void DrawChoiceRow(ui::Canvas& canvas, int id, const ui::RectF& rect,
                     const std::wstring& label, const std::vector<std::wstring>& choices,
                     int selected, bool disabled = false);
  void DrawTextInput(ui::Canvas& canvas, int id, const ui::RectF& frame, const std::string& value,
                     bool multiline = false, bool read_only = false, int max_chars = 0,
                     bool error = false);
  void DrawSelector(ui::Canvas& canvas, int id, const ui::RectF& frame,
                    const std::wstring& value, bool disabled = false);
  void DrawSlider(ui::Canvas& canvas, int id, const ui::RectF& track, float value);
  void DrawCard(ui::Canvas& canvas, const ui::RectF& rect);
  void AddHit(int id, const ui::RectF& rect, const std::wstring& name,
              const std::wstring& role = L"button", bool focusable = true,
              const std::wstring& tooltip = L"", bool disabled = false);
  const HitTarget* HitTest(float x, float y) const;
  void ClearHits();
  void OpenPopup(int owner, const ui::RectF& anchor, std::vector<PopupEntry> entries,
                 int selected, std::function<void(const std::string&)> on_select);
  void ClosePopup();
  void SelectPopupValue(const std::string& value);

  void SyncNativeEdits();
  void DestroyNativeEdits();
  void ApplyEditFont();
  void ApplyEditColors();
  void FocusId(int id);
  void FocusNext(bool reverse, int from_id = 0);
  void NotifyAccessibleFocus(int action_id);
  void HandleEditTab(int id, bool reverse);
  void HandleEditEscape(int id);
  void HandleEditEnter(int id);
  std::string ReadEdit(int id) const;
  void SetStatus(const std::wstring& text, bool error = false);
  void SetStatusError(const std::string& error);

  void Activate(int id);
  void AddWidget(config::WidgetType type);
  WidgetDraft* CurrentDraft();
  const WidgetDraft* CurrentDraft() const;
  config::Widget* DraftWidget();
  const config::Widget* DraftWidget() const;
  std::string FieldValue(int id, const std::string& fallback) const;
  void MarkDraftDirty();
  void SyncDraftProjection();
  void ApplyDraft(bool close_after);
  void CancelDraft();
  bool CommitDraft(WidgetDraft& draft, std::string* error);
  bool CommitAllDrafts(std::string* error);
  bool AnyDraftDirty() const;
  bool DraftBarVisible() const;
  void ResetDraftAppearance();
  void ShowDraftBar(ui::Canvas& canvas, const ui::RectF& viewport);
  void UpdateScrollDrag(float y);
  void ApplyAppearanceToSelection();
  void SaveUiTheme(const std::string& theme, const std::string& accent);
  void ApplyUiThemeFromSettings();
  void SetPage(int page);
  int NavIdForPage(int page) const;
  bool IsPageNav(int id) const;
  void OpenEditorShell();
  void ResetSelectedAppearance();
  void DeleteSelectedWidget();
  void DuplicateSelectedWidget();
  void RenameSelectedWidget();
  void AddTodoList();
  void RenameTodoList();
  void DeleteTodoList();
  void ToggleEditMode();
  void SetAllVisibility(bool visible);
  void ApplyHotkey();
  void SetLanguage(i18n::Locale locale);
  void SetWeekStart(calendar::WeekStart start);
  void SaveOpenManager(bool enabled);
  void SetAutostart(bool enabled);
  void RestoreTrash(const std::string& id);
  void EmptyTrash();
  void ExportDiagnostics();
  void CopyDiagnostics();


  float Scale(float dip) const;
  ui::RectF ContentViewport() const;
  ui::RectF SidebarRect() const;
  float PageWidth() const;
  std::wstring TypeLabel(config::WidgetType type) const;
  std::wstring DisplayName(const config::Widget& widget) const;
  std::wstring MonitorLabel(const std::string& monitor) const;
  std::wstring ThemeLabel() const;
  std::wstring PopupValue(const PopupState& popup) const;
  int SelectedWidgetIndex() const;
  void RebuildTodoIds();
  void EnsurePropertyState(const config::Widget& widget);

  bool CapturePageToPng(const std::filesystem::path& path, int page,
                        ui::ThemePreference theme, i18n::Locale locale, float width_dip,
                        float height_dip, float dpi, std::string* error);

  ManagementHost* host_ = nullptr;
  gfx::RenderDevice* render_device_ = nullptr;
  HWND hwnd_ = nullptr;
  HWND edit_parent_ = nullptr;
  HFONT edit_font_ = nullptr;
  HBRUSH edit_brush_ = nullptr;
  COLORREF edit_text_color_ = RGB(0, 0, 0);
  int page_ = 0;
  int property_tab_ = 0;
  std::string selected_widget_id_;
  std::string monitor_value_;
  std::string anchor_value_;
  std::string todo_list_value_;
  std::string data_layout_value_;
  std::vector<std::string> todo_list_ids_;
  std::vector<std::string> widget_ids_;
  std::map<std::string, WidgetDraft> drafts_;
  std::vector<std::string> trash_ids_;
  std::string status_;
  bool status_error_ = false;
  int hover_id_ = 0;
  int pressed_id_ = 0;
  int focus_id_ = 0;
  int active_edit_id_ = 0;
  int slider_drag_id_ = 0;
  float opacity_value_ = 1.0f;
  int scale_percent_ = 100;
  int pending_anchor_ = -1;
  bool dirty_ = false;
  bool discard_all_on_close_ = false;
  bool opacity_from_slider_ = false;
  bool capture_mode_ = false;
  bool rebuilding_ = false;
  bool sync_pending_ = false;
  bool syncing_edits_ = false;

  int error_field_ = 0;
  PopupState popup_;
  ui::RectF popup_rect_;
  ui::RectF opacity_track_;
  float property_scroll_ = 0.0f;
  float list_scroll_ = 0.0f;
  float scroll_[6] = {};
  PageMetrics metrics_[6];
  std::vector<HitTarget> hits_;
  std::vector<int> focus_order_;
  std::vector<EditSpec> desired_edits_;
  std::map<int, HWND> edits_;
  std::set<int> dirty_edits_;
  ui::RectF current_clip_;
  ui::RectF last_mouse_;
  ui::RectF property_form_;
  ui::RectF page_track_;
  ui::RectF list_track_;
  ui::RectF property_track_;
  float property_extent_ = 0.0f;
  float list_extent_ = 0.0f;
  int scroll_drag_ = 0;
};

}  // namespace dw::app
