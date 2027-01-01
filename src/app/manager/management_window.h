// 管理中心页面导航与组件设置。主要接口为 RefreshUsage、RefreshAtlas、Show。
// 窗口和控件由创建线程管理，宿主传入的服务在窗口存续期间保持有效。
#pragma once

#include <windows.h>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "app/manager/management_host.h"
#include "common/update/release_update.h"
#include "workspace/tools/color_picker.h"
#include "ai/ai_service.h"
#include "gfx/wallpaper.h"
#include "ui/canvas.h"
#include "ui/controls.h"
#include "ui/window.h"
#include "ui/ui_standard.h"

namespace dw::app {

// 功能：组件参数表单的稳定命中 ID 基址；每个字段占一个 ID。
constexpr int kComponentFieldBase = 12000;
// 功能：屏幕页的列数/应用按钮 ID；自测与页面渲染共用，避免字符串重复。
constexpr int kScreenColumnsMinus = 20410;
constexpr int kScreenColumnsPlus = 20411;
constexpr int kScreenGapMinus = 20416;
constexpr int kScreenGapPlus = 20417;
constexpr int kScreenApply = 20430;
// 功能：组件库类型卡与添加按钮 ID，自测与页面共用。
constexpr int kLibTypeBase = 20100;
constexpr int kLibAdd = 20220;
constexpr int kLibCategoryBase = 20020;
// 功能：AI 连接页动作 ID；自测与页面渲染共用。
constexpr int kGuideSkip = 21380;
constexpr int kLibSearchEdit = 20001;
constexpr int kSchemeNameEdit = 20002;
constexpr int kAiNameEdit = 21001;
constexpr int kAiBaseEdit = 21002;
constexpr int kAiChatEdit = 21003;
constexpr int kAiModelsEdit = 21004;
constexpr int kAiModelEdit = 21005;
constexpr int kAiKeyEdit = 21006;
constexpr int kAiAdd = 21020;
constexpr int kAiDelete = 21021;
constexpr int kAiSave = 21023;
constexpr int kAiTest = 21024;
// 真实最小回答测试；与 GET 模型列表分开，结果核对已保存 revision。
constexpr int kAiRespond = 21025;
// 功能：配置方案保存/删除动作 ID；自测与页面渲染共用。
constexpr int kSchemeSave = 20300;
constexpr int kSchemeDeleteBase = 20330;
// 功能：容器子项编辑的命中 ID；删除按索引偏移，添加使用固定 ID。
constexpr int kContainerAdd = 12100;
constexpr int kContainerRemoveBase = 12110;
// 功能：列表型设置（链接/日程/习惯/课程表）的添加、删除和单元格编辑 ID。
constexpr int kListAdd = 12200;
constexpr int kListRemoveBase = 12210;
constexpr int kListEditBase = 12300;

// 功能：管理中心窗口。自绘标题栏、导航、页面和属性面板，业务变更全部经
// ManagementHost 提交；窗口不直接写 JSON、不直接加载插件。
// 生命周期：窗口句柄由 ui::Window 拥有；原生文本输入子窗口在页面切换和销毁时释放。
class ManagementWindow : public ui::Window {
 public:
  void RefreshUsage() {if(page_==9 && visible()) Invalidate();}
  void RefreshAtlas() {
    library_previews_.erase(config::WidgetType::kMap);
    library_previews_.erase(config::WidgetType::kStocks);
    Invalidate();
  }
  ManagementWindow() = default;
  ~ManagementWindow() override;
  ManagementWindow(const ManagementWindow&) = delete;
  ManagementWindow& operator=(const ManagementWindow&) = delete;

  void ShowGuide() { show_guide_ = true; scroll_[1] = 0; Invalidate(); }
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
  // 仅借用界面线程上的指标草稿，取消后自然恢复已保存的配置。
  const config::Widget* MonitorDraft(const std::string& id) const {
    auto it=drafts_.find(id);
    return it!=drafts_.end() && it->second.dirty ? &it->second.value : nullptr;
  }
  bool HasUnsavedDrafts() const { return AnyDraftDirty(); }
  // 功能：退出程序时保存或放弃所有组件草稿；保存失败返回 false。
  bool SaveAllDrafts(std::string* error) { return CommitAllDrafts(error); }
  void DiscardAllDrafts();

  // 功能：按主题和语言离屏渲染所有管理页 PNG，用于视觉验收。
  // 参数：directory 必须可写；临时切换语言后恢复，不写入用户设置。
  bool CapturePages(const std::filesystem::path& directory, std::string* error);
  // 功能：自动化验收。选中/新建链接组件，切到参数页，用真实鼠标消息点击
  // “添加一项/移除”，并校验配置写入结果。仅测试/诊断调用，不进入产品交互。
  bool RunInteractionSelfTest(std::string* error);

 protected:
  void OnPaint(ui::Canvas& canvas) override;
  void UpdatePageTitle();
  void OnLocaleChanged() override;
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
  float RenderLibraryPage(ui::Canvas& canvas, const ui::RectF& viewport, float scroll);
  float RenderScreensPage(ui::Canvas& canvas, const ui::RectF& viewport, float scroll);
  float RenderGeneralPage(ui::Canvas& canvas, const ui::RectF& viewport, float scroll);
  float RenderServicesPage(ui::Canvas& canvas, const ui::RectF& viewport, float scroll);
  float RenderAppearancePage(ui::Canvas& canvas, const ui::RectF& viewport, float scroll);
  float RenderSchemesPage(ui::Canvas& canvas, const ui::RectF& viewport, float scroll);
  float RenderAdvancedPage(ui::Canvas& canvas, const ui::RectF& viewport, float scroll);
  float RenderAboutPage(ui::Canvas& canvas, const ui::RectF& viewport, float scroll);
  // 功能：新组件的类型化参数页；字段来自 widget::Fields，不在此硬编码键。
  float RenderComponentSettingsPage(ui::Canvas& canvas, const ui::RectF& area,
                                    const config::Widget& widget);
  float RenderListSettingsPage(ui::Canvas& canvas, const ui::RectF& area,
                               const config::Widget& widget);
  bool HandleComponentSettingAction(int id);
  // 旧页面实现保留为共享内容：常规页复用设置内容，高级页复用扩展/诊断内容。
  float RenderSettingsPage(ui::Canvas& canvas, const ui::RectF& viewport, float scroll);
  float RenderExtensionsPage(ui::Canvas& canvas, const ui::RectF& viewport, float scroll);
  // 功能：0.2.0 页面动作（库/屏幕/方案/高级/AI 表单）。返回 true 表示已处理。
  bool HandlePageAction(int id);
  static constexpr int kLibSizeBase = 20200;
  std::map<config::WidgetType,size_t> library_styles_;
  static constexpr int kLibStyleBase = 22900;
  static constexpr int kLibCardSizeBase = 22000;
  static constexpr auto kLibSpans = layout::kSpans;
  static constexpr int kLibSpanCount = static_cast<int>(kLibSpans.size());
  layout::Span LibrarySpan(config::WidgetType type) const;
  float RenderAddPage(ui::Canvas& canvas, const ui::RectF& viewport, float scroll);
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
                     int selected, bool disabled = false, int disabled_index = -1);
  void DrawTextInput(ui::Canvas& canvas, int id, const ui::RectF& frame, const std::string& value,
                     bool multiline = false, bool read_only = false, int max_chars = 0,
                     bool error = false);
  void DrawSelector(ui::Canvas& canvas, int id, const ui::RectF& frame,
                    const std::wstring& value, bool disabled = false);
  void DrawSlider(ui::Canvas& canvas, int id, const ui::RectF& track, float value,
                  const std::wstring& label = std::wstring());
  void DrawCard(ui::Canvas& canvas, const ui::RectF& rect);
  void AddHit(int id, const ui::RectF& rect, const std::wstring& name,
              const std::wstring& role = L"button", bool focusable = true,
              const std::wstring& tooltip = L"", bool disabled = false);
  const HitTarget* HitTest(float x, float y) const;
  void ClearHits();
  void OpenPopup(int owner, const ui::RectF& anchor, std::vector<PopupEntry> entries,
                 int selected, std::function<void(const std::string&)> on_select);
  void ClosePopup();
  void SelectPopupValue(std::string value);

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
  void CommitGlassSettings();
  // 单窗口访问历史。仅保存可恢复的标识和浏览位置，编辑草稿仍由原容器持有。
  struct Visit {
    int page, tab, category, focus;
    float scroll, list, form, sidebar;
    std::string widget, search, filter, screen, connection;
    layout::Span span;
    std::map<config::WidgetType,size_t> styles;
    std::map<config::WidgetType,layout::Span> card_sizes;
  };
  std::vector<Visit> past_, future_;
  std::string nav_filter_;
  float sidebar_scroll_=0,sidebar_max_=0;
  ui::RectF sidebar_track_{};
  int last_focus_=0;
  bool replay_=false;
  Visit CurrentVisit() const;
  void Remember();
  bool Travel(bool forward);
  bool HeaderControl(float x,float y) const override;
  bool CanTile() const override { return popup_.owner==0 && edits_.empty(); }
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
  std::shared_ptr<release::Job> update_=std::make_shared<release::Job>();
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
  std::string todo_list_value_;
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
  std::map<int, ui::RectF> slider_tracks_;
  gfx::GlassPreviewPattern glass_pattern_ = gfx::GlassPreviewPattern::Text;
  bool glass_settings_dirty_ = false;
  float opacity_value_ = 1.0f;
  int scale_percent_ = 100;
  int pending_anchor_ = -1;
  int launch_action_index_ = -1;
  bool dirty_ = false;
  bool discard_all_on_close_ = false;
  bool opacity_from_slider_ = false;
  bool capture_mode_ = false;
  bool rebuilding_ = false;
  bool sync_pending_ = false;
  bool syncing_edits_ = false;

  int error_field_ = 0;
  PopupState popup_;
  ColorPickerWindow dropper_;
  ui::Color picked_{};
  bool color_quick_=true;
  int color_tab_=2;
  float color_level_=1;
  int color_drag_=0;
  std::vector<ui::Color> recent_colors_;
  void PaintColors(ui::Canvas& canvas);
  void PickColorAt(float x,float y,bool drag);
  ui::RectF popup_rect_;
  ui::RectF opacity_track_;
  float property_scroll_ = 0.0f;
  float list_scroll_ = 0.0f;
  std::vector<std::pair<ui::RectF,std::string>> usage_rows_;
  int usage_day_=0;
  bool show_guide_ = false;
  float scroll_[10] = {};
  PageMetrics metrics_[10];
  // 组件库与屏幕页的临时状态；不写入配置，只有明确“添加/应用”才提交。
  int library_category_ = -1;
  std::string pending_key_, pending_hotkey_;
  std::string library_search_;
  layout::Span library_size_{2, 2};
  // 按类型保存卡片的局部选择，搜索或切换分类不会让尺寸跟着行号移动。
  std::map<config::WidgetType,layout::Span> library_card_sizes_;
  std::string library_screen_;
  std::map<config::WidgetType, std::pair<layout::Span, LibraryPreview>> library_previews_;
  std::string screen_id_;
  ui::RectF library_screen_anchor_;
  ui::RectF params_anchor_;
  ui::RectF container_anchor_;
  int selected_screen_ = 0;
  layout::Region screen_draft_;
  std::string screen_draft_id_;
  std::string scheme_name_;
  std::vector<config::WidgetType> library_visible_;
  std::string page_status_;
  bool page_status_error_ = false;
  // AI 连接草稿：普通编辑先写草稿，保存时才更新 ai.json；密钥单独即时写入。
  ai::Connection ai_draft_;
  bool ai_draft_new_ = false;
  std::string ai_selected_id_;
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
