/*
 * 功能：管理中心窗口生命周期、表单输入与业务命令分发。
 * 主要函数：Show、SyncNativeEdits、Activate、ApplyDraft。
 * 资源：窗口和 D2D 目标归 ui::Window；原生文本输入子窗口由本文件同步和释放。
 * 线程：全部工作在创建窗口的 UI 线程；业务写入只经 ManagementHost。
 */
#include "widget/content_labels.h"
#include "ui/calculator_icon.h"
#include "app/manager/management_window.h"
#include "ui/menu.h"
#include "ui/bitmap_transfer.h"
#include <commdlg.h>
#include <set>
#include "workspace/tools/monitor_window.h"
#include "common/time_util.h"
#include "widget/atlas/atlas.h"
#include <shlwapi.h>

#include <commctrl.h>
#include <windowsx.h>
#include <wincodec.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cwchar>
#include <map>
#include <memory>
#include <set>
#include <span>
#include <string>
#include <vector>

#include "workspace/shared/input_dialog.h"
#include "app/desktop/layout_service.h"
#include "widget/scene_builder.h"
#include "common/json.h"
#include "common/log.h"
#include "common/path.h"
#include "common/strings.h"
#include "common/time_util.h"
#include "cJSON.h"
#include "i18n/localization.h"
#include "gfx/scene_painter.h"
#include "ui/controls.h"
#include "geometry/geometry.h"
#include "widget/registry.h"
#include "widget/widget_settings.h"
#include "window/monitor.h"
#pragma comment(lib, "comctl32.lib")

#include "workspace/shared/workspace_rail.h"
#include "app/manager/management_controls.h"
namespace dw::app {
using namespace management_detail;
namespace {

COLORREF ToColorRef(const ui::Color& color) {
  const auto channel = [](float value) {
    return static_cast<BYTE>(std::lround(std::clamp(value, 0.0f, 1.0f) * 255.0f));
  };
  return RGB(channel(color.r), channel(color.g), channel(color.b));
}

std::string Trim(const std::string& text) { return TrimAscii(text); }

bool ParseDoubleText(const std::string& text, double* value) {
  return ParseDoubleStrict(Trim(text), value);
}

// 功能：为没有可见标签的自绘输入框提供稳定的读屏名称。
std::wstring AccessibleFieldName(int id) {
  switch (id) {
    case kNameEdit: return WF(S::kPropName);
    case kFontFamilyEdit: return WF(S::kPropFontFamily);
    case kFontSizeEdit: return WF(S::kPropFontSize);
    case kTextColorEdit: return WF(S::kPropTextColor);
    case kBgColorEdit: return WF(S::kPropBgColor);
    case kBgOpacityEdit: return WF(S::kPropBgOpacity);
    case kGridColumnEdit: return WF(S::kGridColumn);
    case kGridRowEdit: return WF(S::kGridRow);
    case kContentTextEdit: return WF(S::kPropContent);
    case kImagePathEdit: return WF(S::kTypeImage);
    case kDataTitleEdit: return WF(S::kPropName);
    case kHotkeyEdit: return WF(S::kSettingsHotkey);
    case kMonitorSelect: return WF(S::kPropMonitor);
    case kGridSpanSelect: return WF(S::kGridSpan);
    case kTodoSelect: return WF(S::kPropTodoList);
    case kDataLayoutSelect: return WF(S::kPropAppearance);
    case kClockFaceSelect: return WF(S::kClockFace);
    case kDataMetricSelect: return WF(S::kDataAddMetric);
    case kCountdownTargetEdit: return WF(S::kCountdownTarget);
    case kPomodoroFocusEdit: return WF(S::kPomodoroFocusMinutes);
    case kPomodoroShortEdit: return WF(S::kPomodoroShortMinutes);
    case kPomodoroLongEdit: return WF(S::kPomodoroLongMinutes);
    case kPomodoroRoundsEdit: return WF(S::kPomodoroRoundsBeforeLong);
    case kLaunchAddItem: return WF(S::kLaunchAdd);
    case kOpacitySlider: return WF(S::kAppearanceOpacity);
    case kGlassBlurSlider: return WF(S::kGlassBlur);
    case kGlassBandSlider: return WF(S::kGlassBand);
    case kGlassTransparencySlider: return WF(S::kGlassTransparency);
    case kGlassModeBase + 2:
    case kGlassModeBase + 3:
    case kGlassModeBase:
    case kGlassModeBase + 1: return WF(S::kGlassSettingsTitle);
    case kDraggable + 100: return WF(S::kClockShowDate);
    case kDraggable + 101: return WF(S::kClockShowWeekday);
    case kDraggable + 102: return WF(S::kClockUse24h);
    case kDraggable + 103: return WF(S::kClockShowSeconds);
    default: return {};
  }
}

// 功能：原生 EDIT 的键盘桥接，只拦截焦点遍历、取消和单行回车。
// 线程：只在 UI 线程由窗口过程调用；不改变 IME、选择、剪贴板和撤销行为。
LRESULT CALLBACK EditSubclassProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam,
                                  UINT_PTR, DWORD_PTR) {
  if (message == WM_KEYDOWN) {
    const int id = static_cast<int>(reinterpret_cast<INT_PTR>(
        GetPropW(hwnd, L"DesktopWidget.EditId")));
    if (wparam == VK_TAB) {
      PostMessageW(GetParent(hwnd), kMsgEditTab, (GetKeyState(VK_SHIFT) & 0x8000) ? 1 : 0, id);
      return 0;
    }
    if (wparam == VK_ESCAPE) {
      PostMessageW(GetParent(hwnd), kMsgEditEscape, 0, id);
      return 0;
    }
    if (wparam == VK_RETURN) {
      const bool multiline = (GetWindowLongPtrW(hwnd, GWL_STYLE) & ES_MULTILINE) != 0;
      if (!multiline || (GetKeyState(VK_CONTROL) & 0x8000)) {
        PostMessageW(GetParent(hwnd), kMsgEditEnter, 0, id);
        return 0;
      }
    }
  }
  if (message == WM_NCDESTROY) RemoveWindowSubclass(hwnd, EditSubclassProc, 0);
  return DefSubclassProc(hwnd, message, wparam, lparam);
}

}  // namespace

ManagementWindow::~ManagementWindow() = default;

bool ManagementWindow::Show(HWND owner, ManagementHost* host, gfx::RenderDevice* render_device,
                            int page, std::string* error) {
  if (!host) {
    if (error) *error = "management center requires a host";
    return false;
  }
  if (ui::Window::hwnd()) {
    host_ = host;
    if (render_device) render_device_ = render_device;
    if (page >= 0) SetPage(std::clamp(page, 0, 9));
    ShowWindow(ui::Window::hwnd(), IsIconic(ui::Window::hwnd()) ? SW_RESTORE : SW_SHOW);
    SetForegroundWindow(ui::Window::hwnd());
    sync_pending_ = false;
    Invalidate();
    return true;
  }
  host_ = host;
  render_device_ = render_device;
  ui::ThemePreference theme_preference = ui::ThemePreference::kSystem;
  ui::ParseThemePreference(host_->Settings().ui_theme, &theme_preference);
  ui::Window::Options options;
  options.class_name = kWindowClass;
  options.title = Utf8ToUtf16(std::string(T(S::kAppTitle)));
  options.width_dip = 1080;
  options.height_dip = 760;
  options.min_width_dip = 800;
  options.min_height_dip = 560;
  options.close_hides = true;
  options.inset_sidebar = true;
  options.render_device = render_device_;
  std::string create_error;
  if (!Create(owner, options, &create_error)) {
    if (error) *error = create_error;
    return false;
  }
  hwnd_ = ui::Window::hwnd();
  edit_parent_ = hwnd_;
  // Create() 期间的首次 WM_PAINT 还没有 edit_parent，不能把同步标志永久留在 true。
  sync_pending_ = false;
  page_ = std::clamp(page < 0 ? 0 : page, 0, 9);
  ApplyEditFont();
  ApplyEditColors();
  ApplyUiThemeFromSettings();
  RebuildFromHost();
  SetPage(page_);
  SetStatus(WF(S::kStatusLoaded));
  ShowWindow(hwnd_, SW_SHOWNORMAL);
  SetForegroundWindow(hwnd_);
  LogInfo("management.open", {{"page", std::to_string(page_)},
                              {"backend", backend_name()},
                              {"theme", theme().id}});
  return true;
}

void ManagementWindow::Close() {
  ClosePopup();
  Destroy();
  host_ = nullptr;
  render_device_ = nullptr;
}

bool ManagementWindow::visible() const { return ui::Window::visible(); }

void ManagementWindow::FocusWidget(const std::string& id) {
  if (!host_ || !host_->Config().FindWidget(id)) return;
  if (page_==0 && id!=selected_widget_id_) Remember();
  SetPage(0);
  SelectWidget(id);
  ShowWindow(hwnd_, SW_SHOWNORMAL);
  SetForegroundWindow(hwnd_);
  Invalidate();
}

void ManagementWindow::FocusContentTab() {
  property_tab_ = 0;
  property_scroll_ = 0;
  focus_id_ = kPropTabBase;
  Invalidate();
}

void ManagementWindow::OnDestroyed() {
  DestroyNativeEdits();
  if (edit_font_) {
    DeleteObject(edit_font_);
    edit_font_ = nullptr;
  }
  if (edit_brush_) {
    DeleteObject(edit_brush_);
    edit_brush_ = nullptr;
  }
  hwnd_ = nullptr;
  edit_parent_ = nullptr;
  host_ = nullptr;
  render_device_ = nullptr;
}

void ManagementWindow::OnLocaleChanged() {
  UpdatePageTitle();
  OnResize();
}

void ManagementWindow::UpdatePageTitle() {
  const S titles[] = {S::kNavDesktop, S::kNavLibrary, S::kNavScreens,  S::kNavGeneral,
                      S::kNavServices, S::kNavAppearance, S::kNavSchemes,
                      S::kNavAdvanced, S::kNavAbout, S::kTypeScreenTime};
  SetTitle(Utf8ToUtf16(std::string(T(S::kAppTitle)) + " - " + T(titles[page_])));
}

void ManagementWindow::OnResize() {
  if (!edit_parent_) return;
  Invalidate();
}

void ManagementWindow::OnMinimized() {
  DestroyNativeEdits();
}

void ManagementWindow::OnRestored() {
  sync_pending_ = false;
  Invalidate();
}

void ManagementWindow::OnDpiChanged() {
  library_previews_.clear();
  ApplyEditFont();
  ApplyEditColors();
  Invalidate();
}

void ManagementWindow::OnThemeChanged() {
  library_previews_.clear();
  ApplyEditColors();
  ApplyEditFont();
  Invalidate();
}

void ManagementWindow::ApplyUiThemeFromSettings() {
  if (!host_) return;
  ui::ThemePreference preference = ui::ThemePreference::kSystem;
  ui::ParseThemePreference(host_->Settings().ui_theme, &preference);
  SetTheme(preference, host_->Settings().ui_accent);
}

void ManagementWindow::RebuildFromHost() {
  if (!host_) return;
  widget_ids_.clear();
  for (const auto& widget : host_->Config().widgets) widget_ids_.push_back(widget.id);
  if (selected_widget_id_.empty() ||
      std::find(widget_ids_.begin(), widget_ids_.end(), selected_widget_id_) ==
          widget_ids_.end()) {
    selected_widget_id_ = widget_ids_.empty() ? std::string() : widget_ids_.front();
  }
  for (auto it = drafts_.begin(); it != drafts_.end();) {
    if (std::find(widget_ids_.begin(), widget_ids_.end(), it->first) == widget_ids_.end()) {
      it = drafts_.erase(it);
    } else {
      ++it;
    }
  }
  // 未提交草稿不因内容/配置刷新被覆盖；干净草稿跟随 host 的最新基线。
  for (const auto& widget : host_->Config().widgets) {
    auto& draft = drafts_[widget.id];
    if (!draft.dirty) {
      draft.baseline = widget;
      draft.value = widget;
      draft.fields.clear();
    }
  }
  RebuildTodoIds();
  trash_ids_.clear();
  for (const auto& entry : host_->Content().trash()) trash_ids_.push_back(entry.id);
  SyncDraftProjection();
  dirty_ = CurrentDraft() ? CurrentDraft()->dirty : false;
  dirty_edits_.clear();
  Invalidate();
}

ManagementWindow::WidgetDraft* ManagementWindow::CurrentDraft() {
  if (!host_ || selected_widget_id_.empty()) return nullptr;
  auto it = drafts_.find(selected_widget_id_);
  if (it == drafts_.end()) {
    const config::Widget* widget = SelectedWidget();
    if (!widget) return nullptr;
    WidgetDraft draft;
    draft.baseline = *widget;
    draft.value = *widget;
    it = drafts_.emplace(selected_widget_id_, std::move(draft)).first;
  }
  return &it->second;
}

const ManagementWindow::WidgetDraft* ManagementWindow::CurrentDraft() const {
  if (selected_widget_id_.empty()) return nullptr;
  const auto it = drafts_.find(selected_widget_id_);
  return it == drafts_.end() ? nullptr : &it->second;
}

config::Widget* ManagementWindow::DraftWidget() {
  WidgetDraft* draft = CurrentDraft();
  return draft ? &draft->value : nullptr;
}

const config::Widget* ManagementWindow::DraftWidget() const {
  const WidgetDraft* draft = CurrentDraft();
  return draft ? &draft->value : nullptr;
}

std::string ManagementWindow::FieldValue(int id, const std::string& fallback) const {
  const WidgetDraft* draft = CurrentDraft();
  if (!draft) return fallback;
  const auto it = draft->fields.find(id);
  return it == draft->fields.end() ? fallback : it->second;
}

void ManagementWindow::MarkDraftDirty() {
  WidgetDraft* draft = CurrentDraft();
  if (!draft) return;
  draft->dirty = true;
  dirty_ = true;
}

void ManagementWindow::SyncDraftProjection() {
  config::Widget* widget = DraftWidget();
  if (!widget) {
    dirty_ = false;
    return;
  }
  EnsurePropertyState(*widget);
  dirty_ = CurrentDraft() ? CurrentDraft()->dirty : false;
}

bool ManagementWindow::AnyDraftDirty() const {
  for (const auto& entry : drafts_) {
    if (entry.second.dirty) return true;
  }
  return false;
}

void ManagementWindow::EnsurePropertyState(const config::Widget& widget) {
  todo_list_value_ = widget.list_id;
  opacity_value_ = widget.background_opacity >= 0 ? static_cast<float>(widget.background_opacity)
                                                  : 1.0f;
  scale_percent_ = 100;
  pending_anchor_ = -1;
  error_field_ = 0;
}

void ManagementWindow::RebuildTodoIds() {
  todo_list_ids_.clear();
  if (!host_) return;
  for (const auto& list : host_->Content().lists()) todo_list_ids_.push_back(list.id);
  if (todo_list_value_.empty() && !todo_list_ids_.empty()) todo_list_value_ = todo_list_ids_.front();
}

void ManagementWindow::SelectWidget(const std::string& id) {
  selected_widget_id_ = id;
  const auto* widget = DraftWidget();
  if (widget && widget::HasSettingsPreview(widget->type) && property_tab_ == 5) property_tab_ = 0;
  property_scroll_ = 0.0f;
  dirty_edits_.clear();
  opacity_from_slider_ = false;
  DestroyNativeEdits();
  SyncDraftProjection();
  ClosePopup();
  Invalidate();
}

config::Widget* ManagementWindow::SelectedWidget() {
  if (!host_ || selected_widget_id_.empty()) return nullptr;
  for (auto& widget : const_cast<config::AppConfig&>(host_->Config()).widgets) {
    if (widget.id == selected_widget_id_) return &widget;
  }
  return nullptr;
}

const config::Widget* ManagementWindow::SelectedWidget() const {
  if (!host_ || selected_widget_id_.empty()) return nullptr;
  for (const auto& widget : host_->Config().widgets) {
    if (widget.id == selected_widget_id_) return &widget;
  }
  return nullptr;
}

bool ManagementWindow::HasWidget() const { return SelectedWidget() != nullptr; }

int ManagementWindow::SelectedWidgetIndex() const {
  if (!host_ || selected_widget_id_.empty()) return -1;
  const auto& widgets = host_->Config().widgets;
  for (size_t i = 0; i < widgets.size(); ++i) {
    if (widgets[i].id == selected_widget_id_) return static_cast<int>(i);
  }
  return -1;
}

float ManagementWindow::Scale(float dip) const { return dip * dpi() / 96.0f; }

RectF ManagementWindow::SidebarRect() const {
  const RectF body = body_rect();
  const float width = body.Width() < 900.0f ? tokens().sizes.sidebar_compact
                                            : tokens().sizes.sidebar;
  return RectF{body.left+9, body.top+8, body.left+9+width, body.bottom-8};
}

RectF ManagementWindow::ContentViewport() const {
  const RectF body = body_rect();
  const RectF sidebar = SidebarRect();
  const float margin = 20.0f;
  // 内容视口末端为滚动条槽预留固定宽度；滚动条不覆盖卡片、文字和输入框。
  const float scroll_gutter = 14.0f;
  const float bar_height = DraftBarVisible() ? 62.0f : 12.0f;
  return RectF{sidebar.right + margin, body.top + 52.0f,
               body.right - 7 - scroll_gutter, body.bottom - bar_height};
}

bool ManagementWindow::DraftBarVisible() const {
  return host_ && HasWidget() && (page_ == 0 || page_ == 2);
}

float ManagementWindow::PageWidth() const { return ContentViewport().Width(); }

std::wstring ManagementWindow::TypeLabel(config::WidgetType type) const {
  if (const widget::WidgetDefinition* definition = widget::Find(type)) {
    return WF(definition->name);
  }
  return WF(S::kTypeUnknown);
}

std::wstring ManagementWindow::DisplayName(const config::Widget& widget) const {
  if (!widget.display_name.empty()) return Utf8ToUtf16(widget.display_name);
  return Utf8ToUtf16(DefaultWidgetName(widget));
}

std::wstring ManagementWindow::MonitorLabel(const std::string& monitor) const {
  const bool primary = monitor.empty() || monitor == "primary";
  for (const auto& screen : host_->Screens())
    if (primary ? screen.primary : screen.id == monitor) return Utf8ToUtf16(screen.label);
  return WF(S::kCommonUnavailable);
}

std::wstring ManagementWindow::ThemeLabel() const {
  if (theme().preference == ui::ThemePreference::kDark) return WF(S::kThemeDark);
  if (theme().preference == ui::ThemePreference::kLight) return WF(S::kThemeLight);
  return WF(S::kThemeSystem);
}

int ManagementWindow::NavIdForPage(int page) const { return kNavBase + page; }

bool ManagementWindow::IsPageNav(int id) const {
  return id >= kNavBase && id < kNavBase + 10;
}

bool ManagementWindow::HeaderControl(float x,float y) const {
  return HitTest(x,y)!=nullptr || popup_.owner!=0;
}

ManagementWindow::Visit ManagementWindow::CurrentVisit() const {
  return {page_,property_tab_,library_category_,last_focus_,scroll_[page_],list_scroll_,
          property_scroll_,sidebar_scroll_,selected_widget_id_,library_search_,nav_filter_,
          screen_id_,ai_selected_id_,library_size_,library_styles_,library_card_sizes_};
}

void ManagementWindow::Remember() {
  if (replay_ || capture_mode_) return;
  if (past_.size()>=100) past_.erase(past_.begin());
  past_.push_back(CurrentVisit());
  future_.clear();
}

bool ManagementWindow::Travel(bool forward) {
  if (popup_.owner || capture_mode_) return false;
  auto& source=forward ? future_ : past_;
  auto& destination=forward ? past_ : future_;
  while (!source.empty()) {
    const Visit visit=source.back();
    source.pop_back();
    if (visit.page==0 && !visit.widget.empty() &&
        std::find(widget_ids_.begin(),widget_ids_.end(),visit.widget)==widget_ids_.end()) continue;
    if (visit.page==4 && !visit.connection.empty() && visit.connection!=ai_selected_id_ && host_->Ai()) {
      const auto& connections=host_->Ai()->Config().mutable_config().connections;
      const auto item=std::find_if(connections.begin(),connections.end(),
          [&](const auto& connection){return connection.id==visit.connection;});
      if (item==connections.end()) continue;
      destination.push_back(CurrentVisit());
      pending_key_.clear();
      ai_draft_=*item;
      ai_selected_id_=item->id;
      ai_draft_new_=false;
    } else destination.push_back(CurrentVisit());
    replay_=true;
    SetPage(visit.page);
    if (page_==0 && !visit.widget.empty()) SelectWidget(visit.widget);
    property_tab_=visit.tab;
    library_search_=visit.search;
    library_category_=visit.category;
    library_size_=visit.span;
    library_styles_=visit.styles;
    library_card_sizes_=visit.card_sizes;
    library_previews_.clear();
    nav_filter_=visit.filter;
    screen_id_=visit.screen;
    scroll_[page_]=visit.scroll;
    metrics_[page_].content_height=std::max(metrics_[page_].content_height,visit.scroll+metrics_[page_].viewport_height);
    property_scroll_=visit.form;
    list_scroll_=visit.list;
    sidebar_scroll_=visit.sidebar;
    focus_id_=last_focus_=visit.focus;
    replay_=false;
    Invalidate();
    return true;
  }
  Invalidate();
  return false;
}

void ManagementWindow::SetPage(int page) {
  if (page != page_) {
    status_.clear(); status_error_ = false; error_field_ = 0;
    page_status_.clear();
    page_status_error_ = false;
  }
  if (page != 1) show_guide_ = false;
  library_previews_.clear();
  const int clamped = std::clamp(page, 0, 9);
  if (clamped != page_) {
    Remember();
    pending_key_.clear();
    nav_filter_.clear();
    sidebar_scroll_=0;
    focus_id_=last_focus_=NavIdForPage(clamped);
    ClosePopup();
    property_scroll_ = 0.0f;
    active_edit_id_ = 0;
    DestroyNativeEdits();
  }
  page_ = clamped;
  if (page_==1) {
    atlas::Tiles(atlas::View{},300,300);
    auto& model=atlas::Model();
    for(size_t i=0;i<std::min<size_t>(6,model.Watch().size());++i)
      atlas::Prices(model.Watch()[i]);
  }
  UpdatePageTitle();
  if (hwnd_) NotifyWinEvent(EVENT_OBJECT_REORDER, hwnd_, OBJID_CLIENT, CHILDID_SELF);
  Invalidate();
}

void ManagementWindow::SyncNativeEdits() {
  if (!hwnd_ || !IsWindowVisible(hwnd_) || IsIconic(hwnd_)) {
    DestroyNativeEdits();
    return;
  }
  if (!edit_parent_ || capture_mode_) return;
  syncing_edits_ = true;
  // 只让当前活动字段拥有输入宿主；切换字段时销毁旧宿主，文字已由
  // EN_CHANGE 写入组件草稿，不会因宿主销毁而丢失。
  const EditSpec* active = nullptr;
  if (active_edit_id_ != 0 && !capture_mode_) {
    for (const auto& spec : desired_edits_) {
      if (spec.id == active_edit_id_) {
        active = &spec;
        break;
      }
    }
  }
  if (active) {
    for (const auto& hit : hits_) {
      if (hit.id!=active->id) continue;
      if (active->frame.top<hit.clip.top || active->frame.bottom>hit.clip.bottom) {
        active_edit_id_=0;
        active=nullptr;
        Invalidate();
      }
      break;
    }
  }
  if (!active) {
    for (const auto& item : edits_) {
      if (item.second) DestroyWindow(item.second);
    }
    edits_.clear();
    dirty_edits_.clear();
    syncing_edits_ = false;
    return;
  }
  auto it = edits_.find(active->id);
  HWND edit = it == edits_.end() ? nullptr : it->second;
  if (!edit) {
    // DirectComposition 内容会覆盖子 HWND；文本内核使用所有者窗口承载的
    // 无边框顶层 EDIT，保留 IME/选择/撤销，但同一时刻只存在一个宿主。
    DWORD style = WS_POPUP | WS_VISIBLE | ES_LEFT | ES_AUTOHSCROLL;
    if (active->multiline) {
      style |= ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN | WS_VSCROLL;
    }
    if (active->read_only) style |= ES_READONLY;
    if (active->id==kAiKeyEdit) style |= ES_PASSWORD;
    edit = CreateWindowExW(WS_EX_TOOLWINDOW, L"EDIT", Utf8ToUtf16(active->id==kAiKeyEdit ? pending_key_ : active->value).c_str(),
                           style, 0, 0, 10, 10, edit_parent_, nullptr,
                           GetModuleHandleW(nullptr), nullptr);
    if (edit) {
      SetWindowLongPtrW(edit, GWLP_ID, static_cast<LONG_PTR>(active->id));
      SetPropW(edit, L"DesktopWidget.EditId",
               reinterpret_cast<HANDLE>(static_cast<INT_PTR>(active->id)));
      LONG_PTR edit_style = GetWindowLongPtrW(edit, GWL_STYLE);
      edit_style &= ~(WS_BORDER | WS_DLGFRAME | WS_CAPTION | WS_THICKFRAME);
      SetWindowLongPtrW(edit, GWL_STYLE, edit_style);
      SetWindowLongPtrW(edit, GWL_EXSTYLE, WS_EX_TOOLWINDOW);
    }
    if (!edit) {
      LogWarn("management.edit.create_failed",
              {{"id", std::to_string(active->id)}, {"error", Win32ErrorText(GetLastError())}});
      syncing_edits_ = false;
      return;
    }
    edits_[active->id] = edit;
    SetWindowSubclass(edit, EditSubclassProc, 0, 0);
    SendMessageW(edit, WM_SETFONT, reinterpret_cast<WPARAM>(edit_font_), TRUE);
    SendMessageW(edit, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(2, 2));
    if (active->max_chars > 0) SendMessageW(edit, EM_SETLIMITTEXT, active->max_chars, 0);
  }
  for (auto other = edits_.begin(); other != edits_.end();) {
    if (other->first != active->id) {
      dirty_edits_.erase(other->first);
      DestroyWindow(other->second);
      other = edits_.erase(other);
    } else {
      ++other;
    }
  }
  const float inset_x = 10.0f;
  const float top_pad = active->multiline ? 6.0f : 5.0f;
  POINT origin{};
  ClientToScreen(hwnd_, &origin);
  const int x =
      origin.x + static_cast<int>(std::lround(Scale(active->frame.left + inset_x)));
  const int y =
      origin.y + static_cast<int>(std::lround(Scale(active->frame.top + top_pad)));
  const int width = std::max(
      10, static_cast<int>(std::lround(Scale(active->frame.Width() - inset_x * 2.0f))));
  const int height = std::max(
      10, static_cast<int>(std::lround(Scale(active->frame.Height() - top_pad * 2.0f))));
  SetWindowPos(edit, HWND_TOP, x, y, width, height, SWP_NOACTIVATE | SWP_SHOWWINDOW);
  const bool focused = GetFocus() == edit;
  if (!focused && dirty_edits_.find(active->id) == dirty_edits_.end()) {
    const std::wstring desired = Utf8ToUtf16(active->id==kAiKeyEdit ? pending_key_ : active->value);
    const int length = GetWindowTextLengthW(edit);
    std::wstring current(static_cast<size_t>(std::max(0, length)) + 1, L'\0');
    if (length > 0) GetWindowTextW(edit, current.data(), length + 1);
    current.resize(static_cast<size_t>(std::max(0, length)));
    if (current != desired) SetWindowTextW(edit, desired.c_str());
  }
  EnableWindow(edit, active->read_only ? FALSE : TRUE);
  ShowWindow(edit, SW_SHOWNA);
  syncing_edits_ = false;
}

void ManagementWindow::DestroyNativeEdits() {
  syncing_edits_ = true;
  for (const auto& item : edits_) {
    if (item.second) DestroyWindow(item.second);
  }
  edits_.clear();
  dirty_edits_.clear();
  active_edit_id_ = 0;
  syncing_edits_ = false;
}

void ManagementWindow::ApplyEditFont() {
  if (!edit_parent_) return;
  if (edit_font_) DeleteObject(edit_font_);
  LOGFONTW logfont{};
  const int size = static_cast<int>(std::lround(tokens().typography.body.size));
  logfont.lfHeight = -MulDiv(size, static_cast<int>(dpi()), 96);
  logfont.lfWeight = FW_NORMAL;
  logfont.lfCharSet = DEFAULT_CHARSET;
  const std::wstring family =
      i18n::CurrentLocale() == i18n::Locale::kEnUS
          ? Utf8ToUtf16(tokens().typography.latin_family)
          : Utf8ToUtf16(tokens().typography.cjk_family);
  wcsncpy_s(logfont.lfFaceName, family.c_str(), _TRUNCATE);
  edit_font_ = CreateFontIndirectW(&logfont);
  for (const auto& item : edits_) {
    SendMessageW(item.second, WM_SETFONT, reinterpret_cast<WPARAM>(edit_font_), TRUE);
  }
}

void ManagementWindow::ApplyEditColors() {
  if (!edit_parent_) return;
  if (edit_brush_) DeleteObject(edit_brush_);
  const ui::Color& control = theme().palette.control;
  edit_brush_ = CreateSolidBrush(ToColorRef(control));
  edit_text_color_ = ToColorRef(theme().palette.text);
  for (const auto& item : edits_) {
    InvalidateRect(item.second, nullptr, TRUE);
  }
}

void ManagementWindow::FocusId(int id) {
  if (!IsPageNav(id) && id!=kBack && id!=kForward) last_focus_=id;
  focus_id_ = id;
  for (const auto& hit : hits_) {
    if (hit.id!=id || hit.clip.left!=SidebarRect().left+10 || hit.clip.top!=SidebarRect().top+149) continue;
    const float delta=std::min(0.f,hit.rect.top-hit.clip.top)+std::max(0.f,hit.rect.bottom-hit.clip.bottom);
    sidebar_scroll_=std::clamp(sidebar_scroll_+delta,0.f,sidebar_max_);
    break;
  }
  active_edit_id_ = id;
  auto it = edits_.find(id);
  if (it == edits_.end()) {
    SyncNativeEdits();
    it = edits_.find(id);
  }
  if (it != edits_.end()) {
    ShowWindow(it->second, SW_SHOWNA);
    SetFocus(it->second);
    SendMessageW(it->second, EM_SETSEL, 0, -1);
  } else {
    SetFocus(hwnd_);
  }
  NotifyAccessibleFocus(id);
  Invalidate();
}

void ManagementWindow::FocusNext(bool reverse, int from_id) {
  if (focus_order_.empty()) return;
  int current = from_id > 0 ? from_id : focus_id_;
  auto it = std::find(focus_order_.begin(), focus_order_.end(), current);
  int index = 0;
  if (it != focus_order_.end()) {
    index = static_cast<int>(it - focus_order_.begin());
    index = reverse ? (index - 1 + static_cast<int>(focus_order_.size())) %
                          static_cast<int>(focus_order_.size())
                    : (index + 1) % static_cast<int>(focus_order_.size());
  } else {
    index = reverse ? static_cast<int>(focus_order_.size()) - 1 : 0;
  }
  FocusId(focus_order_[static_cast<size_t>(index)]);
}

void ManagementWindow::NotifyAccessibleFocus(int action_id) {
  int child = CHILDID_SELF;
  const int count = AccessibleChildCount();
  for (int i = 0; i < count; ++i) {
    ui::AccessibleNode node;
    if (AccessibleChild(i, &node) && node.action_id == action_id) {
      child = node.child_id;
      break;
    }
  }
  NotifyWinEvent(EVENT_OBJECT_FOCUS, hwnd_, OBJID_CLIENT, child);
}

void ManagementWindow::HandleEditTab(int id, bool reverse) { FocusNext(reverse, id); }

void ManagementWindow::HandleEditEscape(int id) {
  (void)id;
  if (popup_.owner != 0) {
    ClosePopup();
  } else {
    SetFocus(hwnd_);
    active_edit_id_=0;
    SyncNativeEdits();
    focus_id_ = 0;
    Invalidate();
  }
}

void ManagementWindow::HandleEditEnter(int id) {
  if (id == kHotkeyEdit) {
    ApplyHotkey();
    return;
  }
  FocusNext(false, id);
}

std::string ManagementWindow::ReadEdit(int id) const {
  auto it = edits_.find(id);
  if (it == edits_.end() || !it->second) return {};
  const int length = GetWindowTextLengthW(it->second);
  if (length <= 0) return {};
  std::vector<wchar_t> buffer(static_cast<size_t>(length) + 1, L'\0');
  GetWindowTextW(it->second, buffer.data(), length + 1);
  return Utf16ToUtf8(std::wstring(buffer.data(), static_cast<size_t>(length)));
}

void ManagementWindow::OpenPopup(int owner, const RectF& anchor, std::vector<PopupEntry> entries,
                                 int selected, std::function<void(const std::string&)> on_select) {
  if (entries.empty()) return;
  popup_.owner = owner;
  popup_.anchor = anchor;
  popup_.entries = std::move(entries);
  popup_.selected = std::clamp(selected, 0, static_cast<int>(popup_.entries.size()) - 1);
  popup_.hot = popup_.selected;
  popup_.scroll = 0.0f;
  popup_.on_select = std::move(on_select);
  popup_rect_ = RectF{};
  Invalidate();
}

void ManagementWindow::ClosePopup() {
  popup_ = PopupState{};
  popup_rect_ = RectF{};
  Invalidate();
}

void ManagementWindow::SelectPopupValue(std::string value) {
  const auto callback = popup_.on_select;
  ClosePopup();
  if (callback) callback(value);
  Invalidate();
}

std::wstring ManagementWindow::PopupValue(const PopupState& popup) const {
  if (popup.selected < 0 || popup.selected >= static_cast<int>(popup.entries.size())) return {};
  return popup.entries[static_cast<size_t>(popup.selected)].label;
}

#include "app/manager/color_panel.inc"

void ManagementWindow::RenderPopup(ui::Canvas& canvas) {
  if(popup_.owner==kTextColorEdit){PaintColors(canvas);return;}
  if (popup_.owner == 0 || popup_.entries.empty()) return;
  const ui::Palette& palette = theme().palette;
  const float width = std::min(body_rect().Width()-16.f,std::max(100.f,popup_.anchor.Width()));
  const float item_height = 32.0f;
  const float max_height = 9.0f * item_height + 8.0f;
  const float height = std::min(max_height, popup_.entries.size() * item_height + 8.0f);
  float left = popup_.anchor.left;
  float top = popup_.anchor.bottom + 4.0f;
  if (left + width > body_rect().right - 8.0f) left = body_rect().right - width - 8.0f;
  if (top + height > body_rect().bottom - 36.0f) top = popup_.anchor.top - height - 4.0f;
  top = std::max(body_rect().top + 48.0f, top);
  popup_rect_ = RectF{left, top, left + width, top + height};
  canvas.FillRoundRect(popup_rect_.Offset(0.0f, 3.0f), tokens().radii.menu,
                       ui::WithAlpha(palette.shadow, 0.45f));
  canvas.FillRoundRect(popup_rect_, tokens().radii.menu, palette.card);
  ui::DrawPopupEdge(canvas, popup_rect_, tokens().radii.menu, palette.card,
                    theme().high_contrast, palette.border);
  const int visible = static_cast<int>((height - 8.0f) / item_height);
  const int first = std::clamp(static_cast<int>(popup_.scroll / item_height), 0,
                              std::max(0, static_cast<int>(popup_.entries.size()) - visible));
  popup_.scroll=first*item_height;
  current_clip_ = popup_rect_;
  for (int row = 0; row < visible; ++row) {
    const int index = first + row;
    if (index >= static_cast<int>(popup_.entries.size())) break;
    const RectF item{popup_rect_.left + 4.0f, popup_rect_.top + 4.0f + row * item_height,
                     popup_rect_.right - 4.0f,
                     popup_rect_.top + 4.0f + row * item_height + item_height};
    const bool hot = index == popup_.hot;
    if (hot) canvas.FillRoundRect(item, 7.0f, palette.hover);
    ui::TextStyle style = ui::BodyStyle(tokens());
    const auto& entry=popup_.entries[static_cast<size_t>(index)];
    if(popup_.owner==kFontFamilyEdit && !entry.value.empty())style.family=entry.value;
    ui::Color swatch;
    if(popup_.owner==kTextColorEdit && ui::ParseColor(entry.value,&swatch))
      canvas.FillCircle(item.right-43,item.top+16,9,swatch);
    canvas.DrawText(popup_.entries[static_cast<size_t>(index)].label,
                    RectF{item.left + 10.0f, item.top, item.right - 30.0f, item.bottom}, style,
                    palette.text);
    if (popup_.entries[static_cast<size_t>(index)].checked) {
      canvas.DrawCheck(RectF{item.right - 22.0f, item.Center().y - 7.0f, item.right - 8.0f,
                             item.Center().y + 7.0f},
                       palette.accent, 2.0f);
    }
    AddHit(kPopupItemBase + index, item, popup_.entries[static_cast<size_t>(index)].label,
           L"menuitem");
    focus_order_.push_back(kPopupItemBase + index);
  }
  if (popup_.entries.size() > static_cast<size_t>(visible)) {
    ui::DrawScrollbar(canvas, palette,
                      RectF{popup_rect_.right - 4.0f, popup_rect_.top + 4.0f,
                            popup_rect_.right - 1.0f, popup_rect_.bottom - 4.0f},
                      static_cast<float>(first)/(popup_.entries.size()-visible), static_cast<float>(visible) / popup_.entries.size());
  }
  current_clip_ = body_rect();
}

void ManagementWindow::UpdateScrollDrag(float y) {
  const auto fraction = [&](const RectF& track) {
    if (track.Height() <= 1.0f) return 0.0f;
    return std::clamp((y - track.top) / track.Height(), 0.0f, 1.0f);
  };
  if(scroll_drag_==kPopupTrack && popup_.owner){
    const int count=int(popup_.entries.size());
    const float track=popup_rect_.Height()-8;
    const float thumb=std::min(track-1,std::max(18.f,track*9/count));
    float pos=std::clamp((y-popup_rect_.top-4-thumb/2)/(track-thumb),0.f,1.f);
    popup_.scroll=std::round(pos*(count-9))*32;
    popup_.hot=-1;
  }
  else if (scroll_drag_ == kSidebarTrack) { sidebar_scroll_=fraction(sidebar_track_)*sidebar_max_; }
  else if (scroll_drag_ == kPageScrollTrack) {
    const float max_scroll =
        std::max(0.0f, metrics_[page_].content_height - metrics_[page_].viewport_height);
    scroll_[page_] = fraction(page_track_) * max_scroll;
  } else if (scroll_drag_ == kListScrollTrack) {
    const float max_scroll = std::max(0.0f, list_extent_ - list_track_.Height());
    list_scroll_ = fraction(list_track_) * max_scroll;
  } else if (scroll_drag_ == kPropertyScrollTrack) {
    const float max_scroll = std::max(0.0f, property_extent_ - property_form_.Height());
    property_scroll_ = fraction(property_track_) * max_scroll;
  }
  Invalidate();
}

void ManagementWindow::OnMouseMove(float x, float y, bool down) {
  if(down && color_drag_ && popup_.owner==kTextColorEdit){PickColorAt(x,y,true);return;}
  last_mouse_ = RectF{x, y, x, y};
  if (down && scroll_drag_ != 0) {
    UpdateScrollDrag(y);
    return;
  }
  const HitTarget* target = HitTest(x, y);
  const int id = target ? target->id : 0;
  if (id != hover_id_) {
    hover_id_ = id;
    Invalidate();
  }
  if (slider_drag_id_ != 0 && down) {
    const auto track = slider_tracks_.find(slider_drag_id_);
    if (track == slider_tracks_.end()) return;
    const float fraction = std::clamp(
        (x - track->second.left) / std::max(1.0f, track->second.Width()), 0.0f, 1.0f);
    if (slider_drag_id_ == kOpacitySlider) {
      opacity_value_ = fraction;
      opacity_from_slider_ = true;
      if (config::Widget* widget = DraftWidget()) widget->background_opacity = fraction;
      MarkDraftDirty();
    } else if (slider_drag_id_ == kGlassBandSlider && host_) {
      host_->Settings().glass.band_dip = 16.0 + std::round(fraction * 4.0);
      glass_settings_dirty_ = true;
    } else if (slider_drag_id_ == kGlassBlurSlider && host_) {
      host_->Settings().glass.blur = fraction * 48.0;
      glass_settings_dirty_ = true;
    } else if (slider_drag_id_ == kGlassTransparencySlider && host_) {
      host_->Settings().glass.background_opacity = 1.0 - fraction;
      glass_settings_dirty_ = true;
    }
    Invalidate();
  }
}

bool ManagementWindow::OnMouseDown(float x, float y, int button) {
  if (button != 0) return false;
  last_mouse_ = RectF{x, y, x, y};
  if(popup_.owner==kTextColorEdit){
    if(popup_rect_.Contains(x,y)) PickColorAt(x,y,false);else ClosePopup();
    return true;
  }
  if (popup_.owner != 0) {
    if(popup_.entries.size()>9 && popup_rect_.Contains(x,y) && x>=popup_rect_.right-12){
      scroll_drag_=kPopupTrack;
      SetCapture(hwnd_);
      UpdateScrollDrag(y);
      return true;
    }
    const HitTarget* target = HitTest(x, y);
    if (target && target->id >= kPopupItemBase) {
      const int index = target->id - kPopupItemBase;
      if (index >= 0 && index < static_cast<int>(popup_.entries.size())) {
        popup_.selected = index;
        SelectPopupValue(popup_.entries[static_cast<size_t>(index)].value);
      }
    } else {
      ClosePopup();
    }
    return true;
  }
  const HitTarget* target = HitTest(x, y);
  if (!target) {
    focus_id_ = 0;
    active_edit_id_ = 0;
    SyncNativeEdits();
    SetFocus(hwnd_);
    Invalidate();
    return true;
  }
  if (target->disabled) return true;
  if (target->role == L"edit") {
    FocusId(target->id);
    return true;
  }
  if (active_edit_id_ != 0) {
    active_edit_id_ = 0;
    SyncNativeEdits();
  }
  if (target->id == kSidebarTrack || target->id == kPageScrollTrack || target->id == kListScrollTrack ||
      target->id == kPropertyScrollTrack) {
    scroll_drag_ = target->id;
    SetCapture(hwnd_);
    UpdateScrollDrag(y);
    return true;
  }
  if (!IsPageNav(target->id) && target->id!=kBack && target->id!=kForward)
    last_focus_=target->id;
  focus_id_ = target->id;
  pressed_id_ = target->id;
  SetCapture(hwnd_);
  if (target->id == kOpacitySlider || target->id == kGlassBlurSlider ||
      target->id == kGlassTransparencySlider || target->id == kGlassBandSlider) {
    slider_drag_id_ = target->id;
    const auto track = slider_tracks_.find(target->id);
    if (track != slider_tracks_.end()) {
      const float fraction = std::clamp(
          (x - track->second.left) / std::max(1.0f, track->second.Width()), 0.0f, 1.0f);
      if (target->id == kOpacitySlider) {
        opacity_value_ = fraction;
        opacity_from_slider_ = true;
        if (config::Widget* widget = DraftWidget()) widget->background_opacity = fraction;
        MarkDraftDirty();
      } else if (target->id == kGlassBandSlider && host_) {
        host_->Settings().glass.band_dip = 16.0 + std::round(fraction * 4.0);
        glass_settings_dirty_ = true;
      } else if (target->id == kGlassBlurSlider && host_) {
        host_->Settings().glass.blur = fraction * 48.0;
        glass_settings_dirty_ = true;
      } else if (target->id == kGlassTransparencySlider && host_) {
        host_->Settings().glass.background_opacity = 1.0 - fraction;
        glass_settings_dirty_ = true;
      }
    }
  }
  Invalidate();
  return true;
}

void ManagementWindow::OnMouseUp(float x, float y, int button) {
  color_drag_=0;
  (void)button;
  const int pressed = pressed_id_;
  pressed_id_ = 0;
  slider_drag_id_ = 0;
  scroll_drag_ = 0;
  if (GetCapture() == hwnd_) ReleaseCapture();
  if (pressed != 0) {
    const HitTarget* target = HitTest(x, y);
    if (target && target->id == pressed && !target->disabled) Activate(pressed);
  }
  if (glass_settings_dirty_) CommitGlassSettings();
  Invalidate();
}

void ManagementWindow::OnMouseDoubleClick(float x, float y) {
  (void)y;
  const HitTarget* target = HitTest(x, y);
  if (!target) return;
  if (target->id >= kWidgetRowBase && target->id < kWidgetRowBase + 200) {
    const int index = target->id - kWidgetRowBase;
    if (index >= 0 && index < static_cast<int>(widget_ids_.size())) {
      if (selected_widget_id_!=widget_ids_[static_cast<size_t>(index)]) Remember();
      SelectWidget(widget_ids_[static_cast<size_t>(index)]);
      const config::Widget* widget = SelectedWidget();
      if (widget && widget->type == config::WidgetType::kNote && !widget->note_id.empty()) {
        host_->OpenNote(widget->note_id, widget->content_readonly);
      }
    }
  }
}

void ManagementWindow::OnMouseWheel(float x, float y, int delta) {
  if (!popup_.owner && SidebarRect().Contains(x,y)) {
    sidebar_scroll_=std::clamp(sidebar_scroll_-delta*48.f/WHEEL_DELTA,0.f,sidebar_max_);
    Invalidate();
    return;
  }
  (void)y;
  if (popup_.owner != 0) {
    const float step = static_cast<float>(delta) / WHEEL_DELTA * 32.0f;
    popup_.scroll = std::clamp(popup_.scroll - step,0.f,32.f*std::max(0,int(popup_.entries.size())-9));
    popup_.hot = std::clamp(
        static_cast<int>((popup_.scroll + 4.0f) / 32.0f), 0,
        static_cast<int>(popup_.entries.size()) - 1);
    Invalidate();
    return;
  }
  if (page_ == 0) {
    const RectF viewport = ContentViewport();
    const float list_width = std::clamp(viewport.Width() * 0.44f, 250.0f, 390.0f);
    if (property_extent_ > property_form_.Height() && x >= property_form_.left - 8.0f &&
        x <= property_track_.right + 4.0f && y >= property_form_.top &&
        y <= property_form_.bottom) {
      const float max_scroll = std::max(0.0f, property_extent_ - property_form_.Height());
      property_scroll_ = std::clamp(
          property_scroll_ - static_cast<float>(delta) / WHEEL_DELTA * 48.0f, 0.0f,
          max_scroll);
      Invalidate();
      return;
    }
    if (x >= viewport.left && x <= viewport.left + list_width) {
      const float visible = std::max(1.0f, list_track_.Height() > 0.0f
                                                ? list_track_.Height()
                                                : viewport.Height() - 120.0f);
      const float max_scroll = std::max(0.0f, list_extent_ - visible);
      list_scroll_ = std::clamp(
          list_scroll_ - static_cast<float>(delta) / WHEEL_DELTA * 48.0f, 0.0f, max_scroll);
      Invalidate();
      return;
    }
    return;
  }
  const float max_scroll =
      std::max(0.0f, metrics_[page_].content_height - metrics_[page_].viewport_height);
  scroll_[page_] = std::clamp(
      scroll_[page_] - static_cast<float>(delta) / WHEEL_DELTA * 56.0f, 0.0f, max_scroll);
  Invalidate();
}

bool ManagementWindow::OnKeyDown(UINT virtual_key, UINT repeat_count, UINT flags) {
  (void)repeat_count;
  if (popup_.owner != 0) {
    if (virtual_key == VK_ESCAPE) {
      ClosePopup();
      return true;
    }
    if(popup_.owner==kTextColorEdit){
      if(virtual_key==VK_RETURN)SelectPopupValue(ui::FormatColor(picked_));
      else if(virtual_key==VK_LEFT || virtual_key==VK_RIGHT){
        color_quick_=false;
        color_tab_=(color_tab_+(virtual_key==VK_LEFT?4:1))%5;
        Invalidate();
      }
      return true;
    }
    if (virtual_key == VK_UP || virtual_key == VK_DOWN) {
      const int count = static_cast<int>(popup_.entries.size());
      popup_.hot = std::clamp(popup_.hot + (virtual_key == VK_DOWN ? 1 : -1), 0, count - 1);
      const float visible_top = popup_.scroll / 32.0f;
      if (popup_.hot < static_cast<int>(visible_top)) {
        popup_.scroll = popup_.hot * 32.0f;
      } else if (popup_.hot >= static_cast<int>(visible_top) + 9) {
        popup_.scroll = (popup_.hot - 8) * 32.0f;
      }
      Invalidate();
      return true;
    }
    if (virtual_key == VK_RETURN || virtual_key == VK_SPACE) {
      if (popup_.hot >= 0 && popup_.hot < static_cast<int>(popup_.entries.size())) {
        popup_.selected = popup_.hot;
        SelectPopupValue(popup_.entries[static_cast<size_t>(popup_.hot)].value);
      }
      return true;
    }
    return false;
  }
  if (virtual_key == VK_TAB) {
    const bool reverse=(GetKeyState(VK_SHIFT)&0x8000)!=0;
    if (GetKeyState(VK_CONTROL)&0x8000) SetPage((page_+(reverse ? 9 : 1))%10);
    else FocusNext(reverse);
    return true;
  }
  if (virtual_key == VK_ESCAPE) {
    if (show_guide_) { Activate(kGuideSkip); return true; }
    SetFocus(hwnd_);
    active_edit_id_=0;
    SyncNativeEdits();
    focus_id_ = 0;
    Invalidate();
    return true;
  }
  (void)flags;
  if (virtual_key == VK_PRIOR || virtual_key == VK_NEXT || virtual_key == VK_HOME ||
      virtual_key == VK_END) {
    const float max_scroll =
        std::max(0.0f, metrics_[page_].content_height - metrics_[page_].viewport_height);
    if (virtual_key == VK_HOME) {
      scroll_[page_] = 0.0f;
    } else if (virtual_key == VK_END) {
      scroll_[page_] = max_scroll;
    } else {
      const float direction = virtual_key == VK_PRIOR ? -1.0f : 1.0f;
      scroll_[page_] =
          std::clamp(scroll_[page_] + direction * 280.0f, 0.0f, max_scroll);
    }
    Invalidate();
    return true;
  }
  if (page_==0 && (virtual_key == VK_UP || virtual_key == VK_DOWN) && property_extent_ >
      property_form_.Height()) {
    const float max_scroll = std::max(0.0f, property_extent_ - property_form_.Height());
    property_scroll_ = std::clamp(
        property_scroll_ + (virtual_key == VK_DOWN ? 32.0f : -32.0f), 0.0f, max_scroll);
    Invalidate();
    return true;
  }
  if (focus_id_ == kOpacitySlider &&
      (virtual_key == VK_LEFT || virtual_key == VK_RIGHT)) {
    opacity_value_ = std::clamp(opacity_value_ + (virtual_key == VK_RIGHT ? 0.05f : -0.05f),
                                0.0f, 1.0f);
    opacity_from_slider_ = true;
    if (config::Widget* widget = DraftWidget()) widget->background_opacity = opacity_value_;
    MarkDraftDirty();
    Invalidate();
    return true;
  }
  if (host_ && (focus_id_ == kGlassBlurSlider || focus_id_ == kGlassTransparencySlider ||
                focus_id_ == kGlassBandSlider) &&
      (virtual_key == VK_LEFT || virtual_key == VK_RIGHT)) {
    const float delta = virtual_key == VK_RIGHT ? 0.05f : -0.05f;
    if (focus_id_ == kGlassBandSlider) {
      auto& g=host_->Settings().glass;
      if (g.mode=="solid" || g.mode=="plain") return false;
      g.band_dip=std::clamp(std::round(g.band_dip)+(delta>0?1.0:-1.0),16.0,20.0);
    } else if (focus_id_ == kGlassBlurSlider) {
      host_->Settings().glass.blur =
          std::clamp(host_->Settings().glass.blur + delta * 48.0, 0.0, 48.0);
    } else {
      host_->Settings().glass.background_opacity =
          std::clamp(host_->Settings().glass.background_opacity - delta, 0.0, 1.0);
    }
    glass_settings_dirty_ = true;
    CommitGlassSettings();
    Invalidate();
    return true;
  }
  if (virtual_key == VK_SPACE || virtual_key == VK_RETURN) {
    if (focus_id_ > 0) {
      Activate(focus_id_);
      return true;
    }
  }
  return false;
}

bool ManagementWindow::WantsHandCursor(float x, float y) {
  const HitTarget* target = HitTest(x, y);
  return target && !target->disabled;
}

bool ManagementWindow::OnClose() {
  show_guide_ = false;
  ClosePopup();
  pressed_id_ = 0;
  focus_id_ = 0;
  scroll_drag_ = 0;
  if (AnyDraftDirty()) {
    const int answer = ShowAlert(
        hwnd_,
        WF(S::kDraftDiscardText).c_str(), WF(S::kDraftDiscardTitle).c_str(),
        MB_YESNOCANCEL | MB_ICONQUESTION, true);
    if (answer == IDCANCEL) return true;
    if (answer == IDYES) {
      std::string error;
      if (!CommitAllDrafts(&error)) {
        SetStatusError(error);
        return true;
      }
    } else {
      DiscardAllDrafts();
      return true;
    }
  }
  DestroyNativeEdits();
  ShowWindow(hwnd_, SW_HIDE);
  return true;
}

LRESULT ManagementWindow::OnMessage(UINT message, WPARAM wparam, LPARAM lparam) {
  if(message==WM_APP+0x3A4){
    ShowAlert(hwnd(),i18n::TW(wparam==1?S::kPackRemoved:wparam==2?S::kPackReady:S::kPackError),L"Bergamot",MB_OK);
    Invalidate();return 0;
  }
  if(message==WM_RBUTTONUP && page_==9){
    POINT pt{static_cast<short>(LOWORD(lparam)),static_cast<short>(HIWORD(lparam))};
    for(const auto& row:usage_rows_) if(row.first.Contains(pt.x*96.f/dpi(),pt.y*96.f/dpi())){
      const auto name=row.second;
      const int group=UsageCategory(name);
      ClientToScreen(hwnd(),&pt);
      ui::PopupMenu menu;
      int choice=menu.ShowContext(hwnd(),pt,{{WF(S::kUsageComm),L"",1,false,group==0},
        {WF(S::kUsageWork),L"",2,false,group==1},{WF(S::kUsageOther),L"",3,false,group==2}});
      if(choice){SetUsageCategory(name,choice-1);if(host_)host_->RefreshUsageCards();Invalidate();}
      return 0;
    }
  }
  if (message==WM_TIMER && wparam==kReleaseTimer) {
    if (!update_->Busy()) {
      KillTimer(hwnd(),kReleaseTimer);
      if (update_->phase==release::Phase::Notes) release::OpenNotes(update_->info.tag);
    }
    Invalidate();
    return 0;
  }
  if ((message==WM_SYSKEYDOWN && (lparam&(1LL<<29)) && (wparam==VK_LEFT || wparam==VK_RIGHT)) ||
      message==WM_XBUTTONUP) {
    if (!popup_.owner && !edits_.count(active_edit_id_)) {
      Travel(message==WM_XBUTTONUP ? HIWORD(wparam)==XBUTTON2 : wparam==VK_RIGHT);
      return TRUE;
    }
  }
  if (message == kMsgSyncEdits) {
    sync_pending_ = false;
    SyncNativeEdits();
    return 0;
  }
  if (message == kMsgEditTab) {
    HandleEditTab(static_cast<int>(lparam), wparam != 0);
    return 0;
  }
  if (message == kMsgEditEscape) {
    HandleEditEscape(static_cast<int>(lparam));
    return 0;
  }
  if (message == kMsgEditEnter) {
    HandleEditEnter(static_cast<int>(lparam));
    return 0;
  }
  if (message == WM_COMMAND) {
    int id = LOWORD(wparam);
    const int code = HIWORD(wparam);
    const HWND source = reinterpret_cast<HWND>(lparam);
    if (source) {
      for (const auto& entry : edits_) {
        if (entry.second == source) {
          id = entry.first;
          break;
        }
      }
    }
    if (code == EN_CHANGE && edits_.count(id) && !syncing_edits_) {
      if (id==kNavSearch || id==kLibSearchEdit) {
        if (id==kNavSearch) { nav_filter_=ReadEdit(id); sidebar_scroll_=0; }
        else { library_search_=ReadEdit(id); scroll_[1]=0; }
        Invalidate();
        return 0;
      }
      switch (id) {
        case kHotkeyEdit: pending_hotkey_=ReadEdit(id); break;
        case kSchemeNameEdit: scheme_name_=ReadEdit(id); break;
        case kAiNameEdit: ai_draft_.name=ReadEdit(id); break;
        case kAiBaseEdit: ai_draft_.base_url=ReadEdit(id); break;
        case kAiChatEdit: ai_draft_.chat_url=ReadEdit(id); break;
        case kAiModelsEdit: ai_draft_.models_url=ReadEdit(id); break;
        case kAiModelEdit: ai_draft_.model=ReadEdit(id); break;
        case kAiKeyEdit: pending_key_=ReadEdit(id); break;
      }
      WidgetDraft* draft = page_==0 ? CurrentDraft() : nullptr;
      if (draft) {
        draft->fields[id] = ReadEdit(id);
        MarkDraftDirty();
      }
      dirty_edits_.insert(id);
      Invalidate();
      return 0;
    }
    if (code == EN_SETFOCUS && edits_.count(id)) {
      focus_id_ = id;
      NotifyAccessibleFocus(id);
      Invalidate();
      return 0;
    }
    if (code == EN_KILLFOCUS && edits_.count(id)) {
      Invalidate();
      return 0;
    }
    return 0;
  }
  if (message == WM_CTLCOLOREDIT) {
    HDC dc = reinterpret_cast<HDC>(wparam);
    SetTextColor(dc, edit_text_color_);
    SetBkColor(dc, ToColorRef(theme().palette.control));
    if (edit_brush_) return reinterpret_cast<LRESULT>(edit_brush_);
    return 0;
  }
  if (message == WM_SETTINGCHANGE || message == WM_SYSCOLORCHANGE ||
      message == WM_THEMECHANGED) {
    ApplyUiThemeFromSettings();
    Invalidate();
    return 0;
  }
  if (message==WM_SHOWWINDOW && !wparam) { DestroyNativeEdits(); return 0; }
  if (message == WM_MOVE || message == WM_SHOWWINDOW) {
    if ((message==WM_SHOWWINDOW || !edits_.empty()) && IsWindowVisible(hwnd_)) SyncNativeEdits();
    return 0;
  }
  return 0;
}

void ManagementWindow::Activate(int id) {
  if(id==kImportProfile){host_->ImportProfile();return;}
  if(id==kAutostartToggle){SetAutostart(!host_->Settings().autostart);return;}
  if (id==kReleaseCheck || id==kReleaseNotes) {
    using release::Phase;
    const auto phase=update_->phase.load();
    if (phase==Phase::Checking || phase==Phase::Downloading || phase==Phase::Verifying) {
      if (id==kReleaseNotes) return;
      update_->cancel=true;
      update_=std::make_shared<release::Job>();
      KillTimer(hwnd(),kReleaseTimer);
    } else if (id==kReleaseNotes && phase==Phase::NoTag) {
      release::OpenNotes({});
    } else if (id==kReleaseNotes && !update_->info.tag.empty() && phase!=Phase::Latest) {
      release::OpenNotes(update_->info.tag);
    } else if (phase==Phase::Ready && id==kReleaseCheck) {
      if (ShowAlert(hwnd(),WF(S::kUpdateConfirm).c_str(),L"PaneBloom",MB_YESNO|MB_ICONQUESTION)==IDYES &&
          host_->ExitForUpdate()) {
        if(release::Launch(*update_)){PostQuitMessage(0);return;}
        update_->phase=Phase::Failed;
      }
    } else {
      update_=release::Start(host_->Version(),id==kReleaseNotes,
        phase==Phase::Available && id==kReleaseCheck?&update_->info:nullptr);
      SetTimer(hwnd(),kReleaseTimer,120,nullptr);
    }
    Invalidate();
    return;
  }
  if (id == kGuideSkip) {
    show_guide_ = false;
    focus_id_ = 0;
    scroll_[1] = 0;
    Invalidate();
    return;
  }
  if (id>=21270 && id<=21273) {
    if(id==21270) ToggleUsage();
    else usage_day_=id==21272?0:std::clamp(usage_day_+(id==21271?1:-1),0,6);
    Invalidate(); return;
  }
  if (id==kBack || id==kForward) { Travel(id==kForward); return; }
  if (IsPageNav(id)) {
    SetPage(id - kNavBase);
    return;
  }
  if (popup_.owner != 0 && id >= kPopupItemBase) {
    const int index = id - kPopupItemBase;
    if (index >= 0 && index < static_cast<int>(popup_.entries.size())) {
      popup_.selected = index;
      SelectPopupValue(popup_.entries[static_cast<size_t>(index)].value);
    }
    return;
  }
  if (id >= kDataRowUpBase && id < kDataRowRemoveBase + kMaxMetricRows) {
    config::Widget* widget = DraftWidget();
    if (!widget || widget->type != config::WidgetType::kData) return;
    if (widget->rows.empty()) widget->rows = widget->MonitorDefaults();
    auto& rows = widget->rows;
    const int base = id >= kDataRowRemoveBase ? kDataRowRemoveBase
                    : id >= kDataRowDownBase ? kDataRowDownBase : kDataRowUpBase;
    const int index = id - base;
    const int count = static_cast<int>(rows.size());
    if (index >= count) return;
    if (base == kDataRowRemoveBase && count > 1) {
      rows.erase(rows.begin() + index);
    } else if (base == kDataRowDownBase && index + 1 < count) {
      std::swap(rows[index], rows[index + 1]);
    } else if (base == kDataRowUpBase && index > 0) {
      std::swap(rows[index], rows[index - 1]);
    } else {
      return;
    }
    MarkDraftDirty();
    Invalidate();
    return;
  }
  if (id >= kWidgetRowBase && id < kWidgetRowBase + 200) {
    const int index = id - kWidgetRowBase;
    if (index >= 0 && index < static_cast<int>(widget_ids_.size())) {
      if (selected_widget_id_!=widget_ids_[static_cast<size_t>(index)]) Remember();
      SelectWidget(widget_ids_[static_cast<size_t>(index)]);
    }
    return;
  }
  if (id >= kTrashRowBase && id < kTrashRowBase + 200) {
    const int index = id - kTrashRowBase;
    if (index >= 0 && index < static_cast<int>(trash_ids_.size())) {
      RestoreTrash(trash_ids_[static_cast<size_t>(index)]);
    }
    return;
  }
  if (id >= kPropTabBase && id < kPropTabBase + 6) {
    if (property_tab_!=id-kPropTabBase) Remember();
    property_tab_ = id - kPropTabBase;
    // 切换标签不销毁草稿：字段原始值保存在 WidgetDraft.fields 中。
    Invalidate();
    return;
  }
  if (id >= kAddTypeBase && id < kAddTypeBase + 12) {
    const config::WidgetType types[] = {config::WidgetType::kNote, config::WidgetType::kTodo,
                                        config::WidgetType::kCalendar,
                                        config::WidgetType::kClock, config::WidgetType::kData,
                                        config::WidgetType::kCountdown,
                                        config::WidgetType::kPomodoro,
                                        config::WidgetType::kQuickLaunch,
                                        config::WidgetType::kWeather, config::WidgetType::kMap,
                                        config::WidgetType::kStocks,config::WidgetType::kScreenTime};
    AddWidget(types[id - kAddTypeBase]);
    return;
  }
  if (id>=kLocalStyleBase && id<kLocalStyleBase+4) {
    if (auto* item=DraftWidget()) {
      constexpr const char* values[]={"follow","auto","color","mono"};
      item->focus_glass=true;
      item->card_style=values[id-kLocalStyleBase];
      MarkDraftDirty();
      Invalidate();
    }
    return;
  }
  if (id>=kCardStyleBase && id<kCardStyleBase+3 && host_) {
    constexpr const char* styles[]={"auto","color","mono"};
    host_->Settings().glass.card_style=styles[id-kCardStyleBase];
    glass_settings_dirty_=true;
    CommitGlassSettings();
    return;
  }
  if (id>=kGlassPatternBase && id<kGlassPatternBase+3) {
    glass_pattern_=static_cast<gfx::GlassPreviewPattern>(id-kGlassPatternBase);
    Invalidate();
    return;
  }
  if (id >= kGlassModeBase && id < kGlassModeBase + 4) {
    if (!host_) return;
    constexpr const char* modes[] = {"glass", "plain", "auto", "solid"};
    host_->Settings().glass.mode = modes[id - kGlassModeBase];
    glass_settings_dirty_ = true;
    CommitGlassSettings();
    return;
  }
  if(id>=kWidgetScaleBase && id<kWidgetScaleBase+5){
    auto& scale=host_->Settings().widget_scale;
    double old=scale;
    scale=kWidgetScales[id-kWidgetScaleBase];
    std::string error;
    if(!host_->SaveSettings(&error)){scale=old;SetStatusError(error);}
    else {screen_draft_id_.clear();host_->NotifySettingsChanged();}
    Invalidate();
    return;
  }
  if (id==kTaskStyleBase || id==kTaskStyleBase+1) {
    auto& mode=host_->Settings().task_style;
    auto old=mode;
    mode=id==kTaskStyleBase?"activity":"classic";
    std::string error;
    if(!host_->SaveSettings(&error)) {mode=old;SetStatusError(error);}
    else host_->NotifySettingsChanged();
    Invalidate();
    return;
  }
  if (id==kSheetBase) return;
  const bool menuMaterial=id>=kMenuMaterialBase && id<kMenuMaterialBase+3;
  if (menuMaterial || (id>kSheetBase && id<kSheetBase+3)) {
    auto& mode=menuMaterial?host_->Settings().menu_material:host_->Settings().ui_material;
    const auto old=mode;
    constexpr const char* modes[]={"glass","blur","solid"};
    mode=modes[id-(menuMaterial?kMenuMaterialBase:kSheetBase)];
    std::string error;
    if(!host_->SaveSettings(&error)) {mode=old;SetStatusError(error);}
    else host_->NotifySettingsChanged();
    Invalidate();
    return;
  }
  if (id >= kThemeBase && id < kThemeBase + 3) {
    const char* themes[] = {"system", "dark", "light"};
    SaveUiTheme(themes[id - kThemeBase], host_->Settings().ui_accent);
    return;
  }
  if (id >= kAccentBase && id < kAccentBase + 7) {
    const char* accents[] = {"", "#0A84FF", "#8E5CFF", "#FF4D8D", "#FF9F0A", "#30D158",
                             "#8E8E93"};
    SaveUiTheme(host_->Settings().ui_theme, accents[id - kAccentBase]);
    return;
  }
  if(id>=kStartupMethod&&id<kStartupMethod+3&&host_->Settings().autostart){
    const char* methods[]={"registry","task","service"};
    auto next=std::string(methods[id-kStartupMethod]);
    auto old=host_->Settings().startup_method;
    if(next==old)return;
    std::string error;
    if(!host_->SetAutostart(false,&error)){SetStatusError(error);return;}
    host_->Settings().startup_method=next;
    if(!host_->SetAutostart(true,&error)){
      host_->Settings().startup_method=old;
      std::string rollback;if(!host_->SetAutostart(true,&rollback))error+=" / "+rollback;
      SetStatusError(error);
    }else SetStatus(WF(S::kStatusApplied));
    Invalidate();return;
  }
  if (id >= kLangBase && id < kLangBase + 2) {
    SetLanguage(id == kLangBase ? i18n::Locale::kZhCN : i18n::Locale::kEnUS);
    return;
  }
  if (id >= kWeekBase && id < kWeekBase + 2) {
    SetWeekStart(id == kWeekBase ? calendar::WeekStart::kMonday
                                 : calendar::WeekStart::kSunday);
    return;
  }
  if (id >= kComponentFieldBase && id < kComponentFieldBase + 256) {
    if (HandleComponentSettingAction(id)) return;
  }
  // 快捷启动的每行按钮使用 20 个连续 ID；先换算到对应基址，复用统一 case。
  if (id >= kLaunchEditBase && id < kLaunchDownBase + 20) {
    int base = 0;
    if (id >= kLaunchEditBase && id < kLaunchEditBase + 20) base = kLaunchEditBase;
    if (id >= kLaunchDeleteBase && id < kLaunchDeleteBase + 20) base = kLaunchDeleteBase;
    if (id >= kLaunchUpBase && id < kLaunchUpBase + 20) base = kLaunchUpBase;
    if (id >= kLaunchDownBase && id < kLaunchDownBase + 20) base = kLaunchDownBase;
    if (base != 0) {
      launch_action_index_ = id - base;
      id = base;
    }
  }
  switch (id) {
    case kOpenEditor:
    case kOpenEditorHeader: OpenEditorShell(); return;
    case kAddWidget: SetPage(1); return;
    case kBtnShow:
    case kBtnHide: {
      if (!HasWidget()) {
        SetStatus(WF(S::kStatusSelectWidget), true);
        return;
      }
      std::string error;
      if (!host_->SetWidgetVisible(selected_widget_id_, id == kBtnShow, &error)) {
        SetStatusError(error);
      } else {
        SetStatus(WF(S::kStatusApplied));
      }
      Invalidate();
      return;
    }
    case kBtnLocate:
      if (HasWidget()) host_->LocateWidget(selected_widget_id_);
      return;
    case kBtnRename: FocusId(kNameEdit); return;
    case kBtnDuplicate: DuplicateSelectedWidget(); return;
    case kBtnRemove: DeleteSelectedWidget(); return;
    case kApplyProps: ApplyDraft(false); return;
    case kDraftCancel: CancelDraft(); return;
    case kDraftApply: ApplyDraft(false); return;
    case kDraftSave: ApplyDraft(true); return;
    case kShowcaseDefaults: {
      WidgetDraft* draft = CurrentDraft();
      if (!draft || !widget::ResetSettings(&draft->value)) return;
      for (size_t i = 0; i < widget::Fields(draft->value.type).size(); ++i) {
        draft->fields.erase(kComponentFieldBase + static_cast<int>(i));
      }
      error_field_ = 0;
      DestroyNativeEdits();
      MarkDraftDirty();
      Invalidate();
      return;
    }
    case kNoteEdit: {
      const config::Widget* widget = SelectedWidget();
      if (widget && !widget->note_id.empty()) {
        host_->OpenNote(widget->note_id, widget->content_readonly);
      }
      return;
    }
    case kNoteDelete: {
      const config::Widget* widget = SelectedWidget();
      if (!widget || widget->note_id.empty()) return;
      const content::Note* note = host_->Content().FindNote(widget->note_id);
      if (!note) return;
      const std::wstring message =
          Utf8ToUtf16(i18n::F(S::kDlgDeleteNoteConfirm,
                              note->title.empty() ? std::string(T(S::kTypeNote)) : note->title));
      if (ShowAlert(hwnd_, message.c_str(), WF(S::kDlgDeleteTitle).c_str(),
                      MB_YESNO | MB_ICONQUESTION) != IDYES) {
        return;
      }
      const content::Result result = host_->Content().DeleteNote(widget->note_id);
      if (!result.ok() && !result.save_failed()) {
        SetStatusError(result.message);
        return;
      }
      host_->NotifyContentChanged();
      SetStatus(WF(S::kStatusApplied), false);
      RebuildFromHost();
      return;
    }
    case kTodoNew: AddTodoList(); return;
    case kTodoRename: RenameTodoList(); return;
    case kTodoDelete: DeleteTodoList(); return;
    case kTodoHideDone: {
      config::Widget* widget = DraftWidget();
      if (!widget) return;
      widget->hide_done = !widget->hide_done;
      MarkDraftDirty();
      Invalidate();
      return;
    }
    case kDraggable:
    case kReadOnly: {
      config::Widget* widget = DraftWidget();
      if (!widget) return;
      if (id == kDraggable) widget->draggable = !widget->draggable;
      if (id == kReadOnly) widget->content_readonly = !widget->content_readonly;
      MarkDraftDirty();
      Invalidate();
      return;
    }
    case kStyleToggle:
    case kClockNumbersToggle:
    case kDraggable + 100:
    case kDraggable + 101:
    case kDraggable + 102:
    case kDraggable + 103: {
      config::Widget* widget = DraftWidget();
      if (!widget) return;
      if (id == kStyleToggle) widget->alternate_style = !widget->alternate_style;
      if (id == kClockNumbersToggle) widget->clock_hide_numbers = !widget->clock_hide_numbers;
      if (id == kDraggable + 100) widget->clock_show_date = !widget->clock_show_date;
      if (id == kDraggable + 101) widget->clock_show_weekday = !widget->clock_show_weekday;
      if (id == kDraggable + 102) widget->clock_24h = !widget->clock_24h;
      if (id == kDraggable + 103) widget->clock_show_seconds = !widget->clock_show_seconds;
      MarkDraftDirty();
      Invalidate();
      return;
    }
    case kPomodoroAutoToggle:
    case kCountdownRemindToggle: {
      config::Widget* widget = DraftWidget();
      if (!widget) return;
      if (id == kPomodoroAutoToggle) {
        widget->pomodoro_auto_start = !widget->pomodoro_auto_start;
      } else {
        widget->countdown_remind = !widget->countdown_remind;
      }
      MarkDraftDirty();
      Invalidate();
      return;
    }
    case kPomodoroToggle:
    case kPomodoroSkip:
    case kPomodoroReset: {
      const config::Widget* widget = DraftWidget();
      if (!widget) return;
      std::string error;
      const std::string action = id == kPomodoroToggle
                                     ? "toggle"
                                     : (id == kPomodoroSkip ? "skip" : "reset");
      if (!host_->ApplyPomodoroAction(widget->id, action, &error)) SetStatusError(error);
      else SetStatus(WF(S::kStatusApplied));
      return;
    }
    case kCountdownReset: {
      const config::Widget* widget = DraftWidget();
      if (!widget) return;
      std::string error;
      if (!host_->ApplyCountdownReset(widget->id, &error)) SetStatusError(error);
      else SetStatus(WF(S::kStatusApplied));
      return;
    }
    case kNoteFix: {
      const config::Widget* widget = DraftWidget();
      if (!widget) return;
      std::string error;
      if (host_->Content().FindTrashEntity("note", widget->note_id)) {
        if (!host_->RestoreNoteForWidget(widget->id, &error)) SetStatusError(error);
      } else if (!host_->CreateNoteForWidget(widget->id, &error)) {
        SetStatusError(error);
      } else {
        SetStatus(WF(S::kStatusApplied));
      }
      return;
    }
    case kTodoFix: {
      const config::Widget* widget = DraftWidget();
      if (!widget) return;
      std::string error;
      if (!host_->CreateListForWidget(widget->id, &error)) SetStatusError(error);
      else SetStatus(WF(S::kStatusApplied));
      return;
    }
    case kLaunchAddItem: {
      config::Widget* widget = DraftWidget();
      if (!widget) return;
      std::vector<InputField> fields;
      fields.push_back({WF(S::kLaunchName), L"", false, {}});
      fields.push_back({WF(S::kLaunchTarget), L"", false, {}});
      fields.push_back({WF(S::kLaunchArgs), L"", false, {}});
      fields.push_back({WF(S::kLaunchKind), WF(S::kLaunchKindFile), false,
                        {WF(S::kLaunchKindApp), WF(S::kLaunchKindFile),
                         WF(S::kLaunchKindFolder), WF(S::kLaunchKindUrl)}});
      fields.push_back({WF(S::kLaunchIcon), WF(S::kLaunchIconApp), false,
                        {WF(S::kLaunchIconApp), WF(S::kLaunchIconFolder),
                         WF(S::kLaunchIconFile), WF(S::kLaunchIconWeb),
                         WF(S::kLaunchIconStar), WF(S::kLaunchIconPlay)}});
      if (!ShowInputDialog(hwnd_, WF(S::kLaunchAddTitle), &fields)) return;
      config::LaunchItem item;
      item.id = "launch-" + RandomHex(4);
      item.name = TrimAscii(Utf16ToUtf8(fields[0].value));
      item.target = TrimAscii(Utf16ToUtf8(fields[1].value));
      item.arguments = Utf16ToUtf8(fields[2].value);
      item.kind = "file";
      if (fields[3].value == WF(S::kLaunchKindApp)) item.kind = "app";
      if (fields[3].value == WF(S::kLaunchKindFolder)) item.kind = "folder";
      if (fields[3].value == WF(S::kLaunchKindUrl)) item.kind = "url";
      item.icon = "app";
      if (fields[4].value == WF(S::kLaunchIconFolder)) item.icon = "folder";
      if (fields[4].value == WF(S::kLaunchIconFile)) item.icon = "file";
      if (fields[4].value == WF(S::kLaunchIconWeb)) item.icon = "web";
      if (fields[4].value == WF(S::kLaunchIconStar)) item.icon = "star";
      if (fields[4].value == WF(S::kLaunchIconPlay)) item.icon = "play";
      if (item.name.empty()) {
        SetStatus(WF(S::kLaunchNameEmpty), true);
        return;
      }
      if (item.target.empty()) {
        SetStatus(WF(S::kLaunchTargetEmpty), true);
        return;
      }
      if (item.kind == "url") {
        const std::string lowered = ToLowerAscii(item.target);
        if (!StartsWith(lowered, "http://") && !StartsWith(lowered, "https://")) {
          SetStatus(WF(S::kLaunchUrlScheme), true);
          return;
        }
      }
      widget->launches.push_back(std::move(item));
      MarkDraftDirty();
      Invalidate();
      return;
    }
    case kLaunchEditBase:
    case kLaunchDeleteBase:
    case kLaunchUpBase:
    case kLaunchDownBase: {
      config::Widget* widget = DraftWidget();
      if (!widget) {
        launch_action_index_ = -1;
        return;
      }
      int base = kLaunchEditBase;
      if (id >= kLaunchDeleteBase && id < kLaunchDeleteBase + 20) base = kLaunchDeleteBase;
      if (id >= kLaunchUpBase && id < kLaunchUpBase + 20) base = kLaunchUpBase;
      if (id >= kLaunchDownBase && id < kLaunchDownBase + 20) base = kLaunchDownBase;
      const int index =
          launch_action_index_ >= 0 ? launch_action_index_ : id - base;
      launch_action_index_ = -1;
      if (index < 0 || index >= static_cast<int>(widget->launches.size())) return;
      if (base == kLaunchDeleteBase) {
        widget->launches.erase(widget->launches.begin() + index);
        MarkDraftDirty();
      } else if (base == kLaunchEditBase) {
        config::LaunchItem& item = widget->launches[static_cast<size_t>(index)];
        std::vector<InputField> fields;
        fields.push_back({WF(S::kLaunchName), Utf8ToUtf16(item.name), false, {}});
        fields.push_back({WF(S::kLaunchTarget), Utf8ToUtf16(item.target), false, {}});
        fields.push_back({WF(S::kLaunchArgs), Utf8ToUtf16(item.arguments), false, {}});
        const std::wstring kinds[] = {WF(S::kLaunchKindApp), WF(S::kLaunchKindFile),
                                      WF(S::kLaunchKindFolder), WF(S::kLaunchKindUrl)};
        const wchar_t* kind_values[] = {L"app", L"file", L"folder", L"url"};
        std::wstring current_kind = kinds[1];
        for (int k = 0; k < 4; ++k) {
          if (item.kind == Utf16ToUtf8(kind_values[k])) current_kind = kinds[k];
        }
        fields.push_back({WF(S::kLaunchKind), current_kind, false,
                          {kinds[0], kinds[1], kinds[2], kinds[3]}});
        const std::wstring icons[] = {WF(S::kLaunchIconApp), WF(S::kLaunchIconFolder),
                                      WF(S::kLaunchIconFile), WF(S::kLaunchIconWeb),
                                      WF(S::kLaunchIconStar), WF(S::kLaunchIconPlay)};
        const wchar_t* icon_values[] = {L"app", L"folder", L"file", L"web", L"star", L"play"};
        std::wstring current_icon = icons[0];
        for (int k = 0; k < 6; ++k) {
          if (item.icon == Utf16ToUtf8(icon_values[k])) current_icon = icons[k];
        }
        fields.push_back({WF(S::kLaunchIcon), current_icon, false,
                          {icons[0], icons[1], icons[2], icons[3], icons[4], icons[5]}});
        if (!ShowInputDialog(hwnd_, WF(S::kLaunchEditTitle), &fields)) return;
        const std::string name = TrimAscii(Utf16ToUtf8(fields[0].value));
        const std::string target = TrimAscii(Utf16ToUtf8(fields[1].value));
        if (name.empty()) {
          SetStatus(WF(S::kLaunchNameEmpty), true);
          return;
        }
        if (target.empty()) {
          SetStatus(WF(S::kLaunchTargetEmpty), true);
          return;
        }
        item.name = name;
        item.target = target;
        item.arguments = Utf16ToUtf8(fields[2].value);
        item.kind = "file";
        if (fields[3].value == kinds[0]) item.kind = "app";
        if (fields[3].value == kinds[2]) item.kind = "folder";
        if (fields[3].value == kinds[3]) item.kind = "url";
        if (item.kind == "url") {
          const std::string lowered = ToLowerAscii(item.target);
          if (!StartsWith(lowered, "http://") && !StartsWith(lowered, "https://")) {
            SetStatus(WF(S::kLaunchUrlScheme), true);
            return;
          }
        }
        item.icon = "app";
        if (fields[4].value == icons[1]) item.icon = "folder";
        if (fields[4].value == icons[2]) item.icon = "file";
        if (fields[4].value == icons[3]) item.icon = "web";
        if (fields[4].value == icons[4]) item.icon = "star";
        if (fields[4].value == icons[5]) item.icon = "play";
        MarkDraftDirty();
      } else if (base == kLaunchUpBase && index > 0) {
        std::swap(widget->launches[static_cast<size_t>(index)],
                  widget->launches[static_cast<size_t>(index - 1)]);
        MarkDraftDirty();
      } else if (base == kLaunchDownBase &&
                 index + 1 < static_cast<int>(widget->launches.size())) {
        std::swap(widget->launches[static_cast<size_t>(index)],
                  widget->launches[static_cast<size_t>(index + 1)]);
        MarkDraftDirty();
      }
      Invalidate();
      return;
    }
    case kFontFamilyEdit:
    case kFontSizeEdit:
    case kTextColorEdit: {
      const auto* draft=DraftWidget();
      if(!draft)return;
      [[maybe_unused]] const bool zh=i18n::CurrentLocale()==i18n::Locale::kZhCN;
      const auto current=id==kFontFamilyEdit?draft->font_family:id==kTextColorEdit?draft->text_color:
        draft->font_size>0?FormatDouble(draft->font_size,0):std::string();
      std::vector<PopupEntry> entries{{i18n::TW(i18n::S::kUiDefaultValue),"",current.empty()}};
      auto append=[&](const std::string& value){entries.push_back({Utf8ToUtf16(value),value,value==current});};
      if(id==kFontFamilyEdit){
        std::set<std::wstring> families;
        LOGFONTW lf{};lf.lfCharSet=DEFAULT_CHARSET;
        HDC dc=GetDC(hwnd());
        if(dc){
          EnumFontFamiliesExW(dc,&lf,[](const LOGFONTW* font,const TEXTMETRICW*,DWORD,LPARAM data)->int{
            if(font->lfFaceName[0]!=L'@')reinterpret_cast<std::set<std::wstring>*>(data)->insert(font->lfFaceName);
            return 1;
          },reinterpret_cast<LPARAM>(&families),0);
          ReleaseDC(hwnd(),dc);
        }
        for(const auto& name:families)append(Utf16ToUtf8(name));
      }else if(id==kFontSizeEdit){
        for(int size:{6,8,9,10,11,12,13,14,15,16,17,18,20,22,24,26,28,32,36,40,48,56,64,72,96,128})append(std::to_string(size));
      }else{
        entries.push_back({i18n::TW(i18n::S::kUiCustomColor),"custom",false});
        for(auto hex:{"#FFFFFF","#000000","#FFB900","#FF8C00","#F7630C","#CA5010","#DA3B01","#EF6950","#D13438","#FF4343",
          "#E74856","#E81123","#EA005E","#C30052","#E3008C","#BF0077","#C239B3","#9A0089",
          "#0078D7","#0063B1","#8E8CD8","#6B69D6","#8764B8","#744DA9","#B146C2","#881798",
          "#0099BC","#2D7D9A","#00B7C3","#038387","#00B294","#018574","#00CC6A","#10893E",
          "#7A7574","#5D5A58","#68768A","#515C6B","#567C73","#486860","#498205","#107C10",
          "#767676","#4C4A48","#69797E","#4A5459","#647C64","#525E54","#847545","#7E735F"}) append(hex);
      }
      int selected=0;
      for(size_t j=1;j<entries.size();++j)if(entries[j].checked)selected=int(j);
      if(!selected && !current.empty()){selected=int(entries.size());append(current);}
      OpenPopup(id,RectF{},std::move(entries),selected,[this,id](std::string value){
        if(value=="custom" && id==kTextColorEdit){
          std::vector<InputField> fields{{L"Hex",Utf8ToUtf16(ui::FormatColor(picked_))}};
          if(!ShowInputDialog(hwnd_,L"RGB",&fields,[](const std::vector<InputField>& input)->std::wstring{
            ui::Color parsed{};
            return ui::ParseColor(Utf16ToUtf8(input[0].value),&parsed)?L"":L"#RRGGBB / #RRGGBBAA";
          }))return;
          value=Utf16ToUtf8(fields.front().value);
        }
        if(auto* target=DraftWidget()){
          if(id==kFontFamilyEdit)target->font_family=value;
          else if(id==kTextColorEdit)target->text_color=value;
          else target->font_size=value.empty()?0:std::atoi(value.c_str());
          MarkDraftDirty();Invalidate();
        }
      });
      if(id==kTextColorEdit){
        picked_=theme().palette.text;
        ui::ParseColor(current,&picked_);
        color_quick_=true;color_tab_=0;color_level_=std::max({picked_.r,picked_.g,picked_.b});color_drag_=0;
      }
      popup_.scroll=std::max(0,selected-4)*32.f;
      for(const auto& hit:hits_)if(hit.id==id)popup_.anchor=hit.rect;
      return;
    }
    case kMonitorSelect: {
      const auto* widget = DraftWidget();
      if (!widget) return;
      std::vector<PopupEntry> entries;
      int selected = 0;
      for (const ScreenView& screen : host_->Screens()) {
        if (!screen.connected) continue;
        const bool active = screen.id == widget->screen_id;
        if (active) selected = static_cast<int>(entries.size());
        entries.push_back({Utf8ToUtf16(screen.label), screen.id, active});
      }
      if (entries.empty()) return;
      OpenPopup(id, RectF{}, std::move(entries), selected, [this](const std::string& value) {
        if (auto* draft = DraftWidget()) {
          draft->screen_id = value;
          draft->region_id = "main";
          MarkDraftDirty();
          Invalidate();
        }
      });
      for (const auto& hit : hits_) {
        if (hit.id == id) popup_.anchor = hit.rect;
      }
      return;
    }
    case kGridSpanSelect: {
      const auto* widget = DraftWidget();
      if (!widget) return;
      const layout::Span current{widget->span_columns, widget->span_rows};
      std::vector<PopupEntry> entries;
      int selected = 0;
      for (const auto& span : layout::kSpans) {
        if (!widget::Supports(widget->type, span)) continue;
        if (span == current) selected = static_cast<int>(entries.size());
        entries.push_back({std::to_wstring(span.columns) + L" × " + std::to_wstring(span.rows),
                           layout::SpanName(span), span == current});
      }
      if (entries.empty()) return;
      OpenPopup(id, RectF{}, std::move(entries), selected, [this](const std::string& value) {
        auto* draft = DraftWidget();
        if (!draft) return;
        for (const auto& span : layout::kSpans) {
          if (layout::SpanName(span) != value) continue;
          const bool defaults=draft->type==config::WidgetType::kData && draft->rows==draft->MonitorDefaults();
          draft->span_columns = span.columns;
          draft->span_rows = span.rows;
          if(defaults)draft->rows=draft->MonitorDefaults();
          MarkDraftDirty();
          Invalidate();
          break;
        }
      });
      for (const auto& hit : hits_) {
        if (hit.id == id) popup_.anchor = hit.rect;
      }
      return;
    }
    case kTodoSelect: {
      std::vector<PopupEntry> entries;
      for (const auto& list : host_->Content().lists()) {
        entries.push_back({Utf8ToUtf16(ListLabel(list)), list.id, list.id == todo_list_value_});
      }
      OpenPopup(id, RectF{}, entries, 0, [this](const std::string& value) {
        todo_list_value_ = value;
        if (config::Widget* widget = DraftWidget()) widget->list_id = value;
        MarkDraftDirty();
        Invalidate();
      });
      for (const auto& hit : hits_) {
        if (hit.id == id) popup_.anchor = hit.rect;
      }
      return;
    }
    case kClockFaceSelect:
    case kDataMetricSelect: {
      const config::Widget* widget = DraftWidget();
      if (!widget) return;
      const bool clock = id == kClockFaceSelect;
      const std::string current = clock ? widget->clock_face : std::string();
      const std::vector<std::string> rows = widget->rows.empty()
          ? widget->MonitorDefaults() : widget->rows;
      const std::span<const DisplayChoice> choices = clock
          ? std::span<const DisplayChoice>(kClockFaces)
          : std::span<const DisplayChoice>(kPrimaryMetrics);
      std::vector<PopupEntry> entries;
      int selected = 0;
      for (const auto& choice : choices) {
        if (!clock && std::find(rows.begin(), rows.end(), choice.value) != rows.end()) continue;
        const bool active = current == choice.value;
        if (active) selected = static_cast<int>(entries.size());
        entries.push_back({clock?WF(choice.name):MetricLabel(choice), choice.value, active});
      }
      OpenPopup(id, RectF{}, entries, selected, [this, clock](const std::string& value) {
        if (config::Widget* draft = DraftWidget()) {
          if (clock) {
            draft->clock_face = value;
          } else {
            if (draft->rows.empty()) draft->rows = draft->MonitorDefaults();
            if (static_cast<int>(draft->rows.size()) < kMaxMetricRows) draft->rows.push_back(value);
          }
          MarkDraftDirty();
          Invalidate();
        }
      });
      for (const auto& hit : hits_) {
        if (hit.id == id) popup_.anchor = hit.rect;
      }
      return;
    }
    case kDataLayoutSelect: {
      const auto* widget = DraftWidget();
      if (!widget) return;
      const bool detailed = widget->data_layout == "detailed";
      std::vector<PopupEntry> entries = {
          {WF(S::kDataCompact), "compact", !detailed},
          {WF(S::kDataDetailed), "detailed", detailed}};
      OpenPopup(id, RectF{}, entries, detailed ? 1 : 0,
                [this](const std::string& value) {
                  if (config::Widget* widget = DraftWidget()) widget->data_layout = value;
                  MarkDraftDirty();
                  Invalidate();
                });
      for (const auto& hit : hits_) {
        if (hit.id == id) popup_.anchor = hit.rect;
      }
      return;
    }
    case kLocateProp:
      if (HasWidget()) host_->LocateWidget(selected_widget_id_);
      return;
    case kAppearanceApply: ApplyDraft(false); return;
    case kAppearanceReset: ResetDraftAppearance(); return;
    case kEditMode: ToggleEditMode(); return;
    case kShowAll: SetAllVisibility(true); return;
    case kHideAll: SetAllVisibility(false); return;
    case kExtReset: host_->ResetPluginCircuits(); SetStatus(WF(S::kStatusApplied)); return;
    case kExtOpen: host_->OpenPluginFolder(); return;
    case kOpenManagerToggle:
      SaveOpenManager(!host_->Settings().open_manager_on_start);
      return;

    case kHotkeyApply: ApplyHotkey(); return;
    case kFindOffscreen: {
      std::string error;
      if (!host_->FindOffscreen(&error)) SetStatusError(error);
      else SetStatus(WF(S::kStatusApplied));
      return;
    }
    case kOpenData: host_->OpenDataFolder(); return;
    case kCopyDiag: CopyDiagnostics(); return;
    case kExportDiag: ExportDiagnostics(); return;
    case kOpenConfig: host_->OpenConfigFolder(); return;
    case kSettingsOpenAppearance: SetPage(5); return;
    case kSettingsOpenExtensions: SetPage(7); return;
    case kSettingsOpenAbout: SetPage(8); return;
    case kTrashEmpty: EmptyTrash(); return;
    default:
      if (HandlePageAction(id)) return;
      break;
  }
  SetStatus(WF(S::kStatusLoaded));
}

bool ManagementWindow::CommitDraft(WidgetDraft& draft, std::string* error) {
  config::Widget widget = draft.value;
  error_field_ = 0;
  const auto read_field = [&](int id, std::string* value) {
    // EN_CHANGE 已把用户输入写入草稿字段；优先使用它，避免焦点/重绘把
    // 原生 EDIT 恢复为旧值时丢失尚未提交的文字。
    const auto stored = draft.fields.find(id);
    if (stored != draft.fields.end()) {
      *value = stored->second;
      return true;
    }
    const auto live = edits_.find(id);
    if (live != edits_.end()) {
      *value = ReadEdit(id);
      return true;
    }
    return false;
  };
  const auto fail = [&](int field, const std::string& message) {
    error_field_ = field;
    if (error) *error = message;
    return false;
  };

  std::string name;
  if (read_field(kNameEdit, &name)) {
    if (name.size() > 128) return fail(kNameEdit, i18n::T(i18n::S::kPropName));
    widget.display_name = Trim(name);
  }
  std::string text;
  if (read_field(kContentTextEdit, &text)) widget.text = text;
  if (read_field(kDataTitleEdit, &text)) widget.text = text;
  if (read_field(kImagePathEdit, &text)) widget.image = Trim(text);
  if (read_field(kFontFamilyEdit, &text)) widget.font_family = Trim(text);
  if (read_field(kFontSizeEdit, &text)) {
    text = Trim(text);
    if (text.empty()) {
      widget.font_size = 0;
    } else {
      double size = 0;
      if (!ParseDoubleText(text, &size) || size < 6 || size > 256) {
        return fail(kFontSizeEdit, i18n::F(S::kPropInvalidNumber, text));
      }
      widget.font_size = size;
    }
  }
  if (read_field(kTextColorEdit, &text)) {
    text = Trim(text);
    ui::Color color;
    if (!text.empty() && !ui::ParseColor(text, &color)) {
      return fail(kTextColorEdit, i18n::T(i18n::S::kManagementWindowTextColorMustBeRrggbb));
    }
    widget.text_color = text;
  }
  if (read_field(kBgColorEdit, &text)) {
    text = Trim(text);
    ui::Color color;
    if (!text.empty() && !ui::ParseColor(text, &color)) {
      return fail(kBgColorEdit, i18n::T(i18n::S::kManagementWindowBackgroundColorMustBeRrggbb));
    }
    widget.background_color = text;
  }
  if (!opacity_from_slider_ && read_field(kBgOpacityEdit, &text)) {
    text = Trim(text);
    if (text.empty()) {
      widget.background_opacity = -1;
    } else {
      double opacity = 0;
      if (!ParseDoubleText(text, &opacity) || opacity < 0 || opacity > 1) {
        return fail(kBgOpacityEdit, i18n::F(S::kPropInvalidNumber, text));
      }
      widget.background_opacity = opacity;
    }
  }
  // UI 使用从 1 开始的列和行；配置中的网格索引从 0 开始。
  const auto read_grid = [&](int id, int* coordinate) {
    std::string value;
    if (!read_field(id, &value)) return true;
    double parsed = 0;
    if (!ParseDoubleText(Trim(value), &parsed) ||
        parsed < 1 || parsed > 64 || std::floor(parsed) != parsed) {
      return fail(id, i18n::F(S::kPropInvalidNumber, value));
    }
    *coordinate = static_cast<int>(parsed) - 1;
    widget.placement = "placed";
    return true;
  };
  if (!read_grid(kGridColumnEdit, &widget.grid_column) ||
      !read_grid(kGridRowEdit, &widget.grid_row)) return false;
  if (widget.type == config::WidgetType::kCountdown) {
    if (read_field(kCountdownTargetEdit, &text)) {
      text = Trim(text);
      if (text.empty()) {
        widget.countdown_target_unix_ms = 0;
        widget.countdown_reminded_target = 0;
      } else {
        int64_t target = 0;
        if (!ParseLocalDateTimeMs(text, &target) || target <= 0) {
          return fail(kCountdownTargetEdit, i18n::T(i18n::S::kCountdownInvalidTime));
        }
        if (target != widget.countdown_target_unix_ms) {
          widget.countdown_reminded_target = 0;
          widget.countdown_duration_ms = std::max<int64_t>(0, target - NowUnixMs());
        }
        widget.countdown_target_unix_ms = target;
      }
    }
  }
  if (widget.type == config::WidgetType::kPomodoro) {
    const auto read_minutes = [&](int id, int* target, int minimum, int maximum) {
      std::string value;
      if (!read_field(id, &value)) return true;
      double parsed = 0;
      if (!ParseDoubleText(Trim(value), &parsed) || parsed < minimum ||
          parsed > maximum || std::floor(parsed) != parsed) {
        return fail(id, i18n::F(S::kPropInvalidNumber, value));
      }
      *target = static_cast<int>(parsed);
      return true;
    };
    if (!read_minutes(kPomodoroFocusEdit, &widget.pomodoro_focus_minutes, 1, 240) ||
        !read_minutes(kPomodoroShortEdit, &widget.pomodoro_short_minutes, 1, 120) ||
        !read_minutes(kPomodoroLongEdit, &widget.pomodoro_long_minutes, 1, 240) ||
        !read_minutes(kPomodoroRoundsEdit, &widget.pomodoro_rounds_before_long, 2, 12)) {
      return false;
    }
    if (!widget.pomodoro_running) {
      const int64_t duration =
          std::max(1, widget.pomodoro_phase == "short"
                           ? widget.pomodoro_short_minutes
                           : (widget.pomodoro_phase == "long" ? widget.pomodoro_long_minutes
                                                              : widget.pomodoro_focus_minutes)) *
          60000;
      if (widget.pomodoro_remaining_ms <= 0 ||
          widget.pomodoro_remaining_ms > 240 * 60000) {
        widget.pomodoro_remaining_ms = duration;
      }
    }
  }

  const std::vector<widget::Field>& component_fields = widget::Fields(widget.type);
  for (size_t i = 0; i < component_fields.size(); ++i) {
    const int id = kComponentFieldBase + static_cast<int>(i);
    const std::string_view key = component_fields[i].key;
    const bool inactive = widget.type == config::WidgetType::kGlass &&
        key != "mode" && key != "blur" && key != "tint" &&
        widget::FieldValue(widget, component_fields.front()) == "plain";
    std::string value;
    if (!read_field(id, &value)) continue;
    std::string field_error;
    if (!widget::SetFieldValue(&widget, component_fields[i], value, &field_error) && !inactive) {
      return fail(id, field_error.empty() ? i18n::T(i18n::S::kParamsInvalid) : field_error);
    }
  }

  if (const widget::ListSpec* list_spec = widget.type==config::WidgetType::kTimetable?nullptr:widget::List(widget.type)) {
    json::Document document;
    std::string list_error;
    if (!json::Document::Parse(widget.settings_json.empty() ? "{}" : widget.settings_json,
                               json::Limits{}, &document, &list_error) ||
        !document.root() || !cJSON_IsObject(document.root())) {
      return fail(0, list_error);
    }
    cJSON* array =
        cJSON_GetObjectItemCaseSensitive(document.root(), list_spec->array_key);
    if (array && cJSON_IsArray(array)) {
      const int count = std::min(cJSON_GetArraySize(array), list_spec->maximum_items);
      for (int row = 0; row < count; ++row) {
        cJSON* item = cJSON_GetArrayItem(array, row);
        if (!item) continue;
        for (size_t column = 0; column < list_spec->fields.size(); ++column) {
          const widget::ListField& field = list_spec->fields[column];
          const int id = kListEditBase + row * 8 + static_cast<int>(column);
          std::string value;
          if (!read_field(id, &value)) continue;
          if ((std::string(field.key)=="start" || std::string(field.key)=="end") && value.size()==4 && value[1]==':') value.insert(0,"0");
          if (value.size() > static_cast<size_t>(field.maximum_length)) {
            return fail(id, i18n::T(i18n::S::kListInvalid));
          }
          if (field.numeric) {
            char* end = nullptr;
            const long day_value = std::strtol(value.c_str(), &end, 10);
            if (!end || *end != '\0' || day_value < 1 || day_value > 7) {
              return fail(id, i18n::T(i18n::S::kListInvalid));
            }
            cJSON_DeleteItemFromObjectCaseSensitive(item, field.key);
            cJSON_AddNumberToObject(item, field.key, day_value);
            continue;
          }
          const bool time_field = std::string(field.key) == "start" ||
                                  std::string(field.key) == "end";
          const bool date_field = std::string(field.key) == "date";
          if (time_field && !value.empty()) {
            if (value.size() != 5 || value.substr(0,2) > "23" || value[3] > '5' || value[2] != ':' ||
                !std::isdigit(static_cast<unsigned char>(value[0])) ||
                !std::isdigit(static_cast<unsigned char>(value[1])) ||
                !std::isdigit(static_cast<unsigned char>(value[3])) ||
                !std::isdigit(static_cast<unsigned char>(value[4]))) {
              return fail(id, i18n::T(i18n::S::kListInvalid));
            }
          }
          if (date_field && !value.empty()) {
            if (value.size() != 10 || value[4] != '-' || value[7] != '-') {
              return fail(id, i18n::T(i18n::S::kListInvalid));
            }
          }
          cJSON_DeleteItemFromObjectCaseSensitive(item, field.key);
          cJSON_AddStringToObject(item, field.key, value.c_str());
        }
      }
      widget.settings_json = json::PrintUnformatted(document.root());
    }
  }

  std::string apply_error;
  if (!host_->ApplyWidget(widget, &apply_error)) {
    if (error) *error = apply_error;
    return false;
  }
  const config::Widget* applied = host_->Config().FindWidget(widget.id);
  draft.baseline = applied ? *applied : widget;
  draft.value = draft.baseline;
  draft.fields.clear();
  draft.dirty = false;
  dirty_edits_.clear();
  opacity_from_slider_ = false;
  return true;
}

bool ManagementWindow::CommitAllDrafts(std::string* error) {
  for (auto& entry : drafts_) {
    if (!entry.second.dirty) continue;
    if (!CommitDraft(entry.second, error)) return false;
  }
  return true;
}

void ManagementWindow::ApplyDraft(bool close_after) {
  WidgetDraft* draft = CurrentDraft();
  if (!draft) {
    SetStatus(WF(S::kStatusSelectWidget), true);
    return;
  }
  if (!draft->dirty && !close_after) {
    SetStatus(WF(S::kDraftNothing));
    Invalidate();
    return;
  }
  std::string error;
  const bool saved = close_after ? CommitAllDrafts(&error) : CommitDraft(*draft, &error);
  if (!saved) {
    LogWarn("management.draft.apply_failed", {{"error", error}});
    SetStatusError(error);
    Invalidate();
    return;
  }
  dirty_ = CurrentDraft() && CurrentDraft()->dirty;
  error_field_ = 0;
  SetStatus(close_after ? WF(S::kDraftSaved) : WF(S::kStatusApplied));
  Invalidate();
  if (close_after) {
    pressed_id_ = 0;
    focus_id_ = 0;
    DestroyNativeEdits();
    ShowWindow(hwnd_, SW_HIDE);
  }
}

void ManagementWindow::CancelDraft() {
  WidgetDraft* draft = CurrentDraft();
  const config::Widget* widget = SelectedWidget();
  if (!draft || !widget) return;
  draft->baseline = *widget;
  draft->value = *widget;
  draft->fields.clear();
  draft->dirty = false;
  dirty_ = false;
  dirty_edits_.clear();
  opacity_from_slider_ = false;
  error_field_ = 0;
  DestroyNativeEdits();
  SyncDraftProjection();
  SetStatus(WF(S::kDraftRestored));
  Invalidate();
}

void ManagementWindow::DiscardAllDrafts() {
  if (!host_) return;
  for (auto& entry : drafts_) {
    const config::Widget* widget = host_->Config().FindWidget(entry.first);
    if (!widget) continue;
    entry.second.baseline = *widget;
    entry.second.value = *widget;
    entry.second.fields.clear();
    entry.second.dirty = false;
  }
  dirty_ = false;
  dirty_edits_.clear();
  opacity_from_slider_ = false;
  error_field_ = 0;
  DestroyNativeEdits();
  SyncDraftProjection();
  Invalidate();
}

void ManagementWindow::ResetDraftAppearance() {
  WidgetDraft* draft = CurrentDraft();
  if (!draft) return;
  draft->value.background_opacity = -1;
  draft->value.background_color.clear();
  draft->value.text_color.clear();
  draft->value.font_family.clear();
  draft->value.font_size = 0;
  draft->value.font_weight = 400;
  draft->value.panel_radius = -1;
  draft->value.padding = -1;
  draft->value.text_opacity = 1.0;
  for (int id : {kFontFamilyEdit, kFontSizeEdit, kTextColorEdit, kBgColorEdit,
                 kBgOpacityEdit}) {
    draft->fields.erase(id);
  }
  MarkDraftDirty();
  SyncDraftProjection();
  Invalidate();
}

void ManagementWindow::CommitGlassSettings() {
  if (!host_ || !glass_settings_dirty_) return;
  std::string error;
  if (!host_->SaveSettings(&error)) {
    SetStatusError(error);
    return;
  }
  glass_settings_dirty_ = false;
  host_->NotifySettingsChanged();
  Invalidate();
}

void ManagementWindow::SaveUiTheme(const std::string& theme_name, const std::string& accent) {
  if (!host_) return;
  const std::string old_theme = host_->Settings().ui_theme;
  const std::string old_accent = host_->Settings().ui_accent;
  host_->Settings().ui_theme = theme_name;
  host_->Settings().ui_accent = accent;
  std::string error;
  if (!host_->SaveSettings(&error)) {
    host_->Settings().ui_theme = old_theme;
    host_->Settings().ui_accent = old_accent;
    SetStatusError(error);
    return;
  }
  ApplyUiThemeFromSettings();
  host_->NotifySettingsChanged();
  SetStatus(WF(S::kStatusThemeSaved));
  Invalidate();
}

void ManagementWindow::AddWidget(config::WidgetType type) {
  std::string error;
  if (!host_->AddWidget(type, &error)) {
    SetStatus(Utf8ToUtf16(error), true);
    return;
  }
  if (!host_->Config().widgets.empty()) selected_widget_id_ = host_->Config().widgets.back().id;
  SetPage(0);
  RebuildFromHost();
  SetStatus(WF(S::kStatusApplied));
}

void ManagementWindow::DeleteSelectedWidget() {
  const config::Widget* widget = SelectedWidget();
  if (!widget) return;
  const std::wstring message =
      Utf8ToUtf16(i18n::F(S::kDeskRemoveConfirm, Utf16ToUtf8(DisplayName(*widget))));
  if (ShowAlert(hwnd_, message.c_str(), WF(S::kDlgDeleteTitle).c_str(),
                  MB_YESNO | MB_ICONQUESTION) != IDYES) {
    return;
  }
  std::string error;
  if (!host_->RemoveWidget(widget->id, &error)) {
    SetStatusError(error);
    return;
  }
  selected_widget_id_.clear();
  RebuildFromHost();
  SetStatus(WF(S::kStatusApplied));
}

void ManagementWindow::DuplicateSelectedWidget() {
  if (!HasWidget()) return;
  std::string error;
  if (!host_->DuplicateWidget(selected_widget_id_, &error)) {
    SetStatusError(error);
    return;
  }
  if (!host_->Config().widgets.empty()) selected_widget_id_ = host_->Config().widgets.back().id;
  RebuildFromHost();
  SetStatus(WF(S::kStatusApplied));
}

void ManagementWindow::RenameSelectedWidget() { FocusId(kNameEdit); }

void ManagementWindow::AddTodoList() {
  std::vector<InputField> fields;
  fields.push_back({WF(S::kTodoListName), L"", false});
  if (!ShowInputDialog(hwnd_, WF(S::kDlgNewListTitle), &fields)) return;
  std::string name = Utf16ToUtf8(fields[0].value);
  if (Trim(name).empty()) {
    SetStatus(WF(S::kDlgNameEmpty), true);
    return;
  }
  std::string id;
  const content::Result result = host_->Content().CreateList(name, &id);
  if (!result.ok() && !result.save_failed()) {
    SetStatusError(result.message);
    return;
  }
  host_->NotifyContentChanged();
  todo_list_value_ = id;
  RebuildFromHost();
  SetStatus(WF(S::kStatusApplied));
}

void ManagementWindow::RenameTodoList() {
  const content::TaskList* list = host_->Content().FindList(todo_list_value_);
  if (!list) return;
  std::vector<InputField> fields;
  fields.push_back({WF(S::kTodoListName), Utf8ToUtf16(list->name), false});
  if (!ShowInputDialog(hwnd_, WF(S::kTodoRenameList), &fields)) return;
  const content::Result result =
      host_->Content().RenameList(list->id, list->revision, Utf16ToUtf8(fields[0].value));
  if (!result.ok() && !result.save_failed()) {
    SetStatusError(result.message);
    return;
  }
  host_->NotifyContentChanged();
  SetStatus(WF(S::kStatusApplied));
}

void ManagementWindow::DeleteTodoList() {
  const content::TaskList* list = host_->Content().FindList(todo_list_value_);
  if (!list) return;
  const std::wstring message = Utf8ToUtf16(i18n::F(S::kTodoListDeleteConfirm, list->name));
  if (ShowAlert(hwnd_, message.c_str(), WF(S::kDlgDeleteTitle).c_str(),
                  MB_YESNO | MB_ICONQUESTION) != IDYES) {
    return;
  }
  const content::Result result = host_->Content().DeleteList(list->id);
  if (!result.ok() && !result.save_failed()) {
    SetStatusError(result.message);
    return;
  }
  host_->NotifyContentChanged();
  todo_list_value_.clear();
  RebuildFromHost();
  SetStatus(WF(S::kStatusApplied));
}

void ManagementWindow::ToggleEditMode() {
  host_->SetEditMode(!host_->IsEditMode());
  SetStatus(WF(S::kStatusApplied));
  Invalidate();
}

void ManagementWindow::SetAllVisibility(bool visible) {
  host_->SetAllWidgetsVisible(visible);
  SetStatus(WF(S::kStatusApplied));
  Invalidate();
}

void ManagementWindow::ApplyHotkey() {
  std::string error;
  if (!host_->ApplyHotkey(pending_hotkey_.empty() ? host_->Settings().edit_shortcut : pending_hotkey_, &error)) {
    SetStatusError(error);
    return;
  }
  SetStatus(WF(S::kSettingsHotkeyOk));
}

void ManagementWindow::SetLanguage(i18n::Locale locale) {
  std::string error;
  if (!host_->SetLanguage(locale, &error)) {
    SetStatusError(error);
    return;
  }
  OnLanguageChanged();
  SetStatus(WF(S::kStatusLanguageChanged));
}

void ManagementWindow::SetWeekStart(calendar::WeekStart start) {
  const auto previous = host_->Settings().week_start;
  host_->Settings().week_start = start;
  std::string error;
  if (!host_->SaveSettings(&error)) {
    host_->Settings().week_start = previous;
    SetStatusError(error);
    return;
  }
  host_->NotifySettingsChanged();
  SetStatus(WF(S::kStatusApplied));
}

void ManagementWindow::SaveOpenManager(bool enabled) {
  const bool previous = host_->Settings().open_manager_on_start;
  host_->Settings().open_manager_on_start = enabled;
  std::string error;
  if (!host_->SaveSettings(&error)) {
    host_->Settings().open_manager_on_start = previous;
    SetStatusError(error);
    return;
  }
  SetStatus(WF(S::kStatusApplied));
}

void ManagementWindow::SetAutostart(bool enabled) {
  std::string error;
  if (!host_->SetAutostart(enabled, &error)) {
    SetStatusError(error);
    return;
  }
  Invalidate();
  SetStatus(WF(S::kStatusApplied));
}

void ManagementWindow::RestoreTrash(const std::string& id) {
  const content::Result result = host_->Content().RestoreTrash(id);
  if (!result.ok() && !result.save_failed()) {
    SetStatusError(result.message);
    return;
  }
  host_->NotifyContentChanged();
  RebuildFromHost();
  SetStatus(WF(S::kStatusApplied));
}

void ManagementWindow::EmptyTrash() {
  if (ShowAlert(hwnd_, WF(S::kTrashEmptyConfirm).c_str(), WF(S::kDlgDeleteTitle).c_str(),
                  MB_YESNO | MB_ICONQUESTION) != IDYES) {
    return;
  }
  const content::Result result = host_->Content().PurgeTrash();
  if (!result.ok() && !result.save_failed()) {
    SetStatusError(result.message);
    return;
  }
  host_->NotifyContentChanged();
  RebuildFromHost();
  SetStatus(WF(S::kStatusApplied));
}

void ManagementWindow::ExportDiagnostics() {
  std::string path;
  std::string error;
  if (!host_->ExportDiagnostics(&path, &error)) {
    SetStatusError(error);
    return;
  }
  SetStatus(Utf8ToUtf16(i18n::F(S::kAboutDiagnosticsSaved, path)));
}

void ManagementWindow::CopyDiagnostics() {
  host_->CopyDiagnostics();
  SetStatus(WF(S::kStatusApplied));
}

void ManagementWindow::OpenEditorShell() {
  if (host_) host_->OpenEditorShell();
}

void ManagementWindow::ResetSelectedAppearance() {
  config::Widget* selected = SelectedWidget();
  if (!selected) return;
  config::Widget widget = *selected;
  widget.font_family.clear();
  widget.font_size = 0;
  widget.font_weight = 400;
  widget.text_color.clear();
  widget.background_color.clear();
  widget.background_opacity = -1;
  widget.panel_radius = -1;
  widget.padding = -1;
  std::string error;
  if (!host_->ApplyWidget(widget, &error)) {
    SetStatusError(error);
    return;
  }
  opacity_value_ = 1.0f;
  scale_percent_ = 100;
  pending_anchor_ = -1;
  SetStatus(WF(S::kStatusApplied));
  Invalidate();
}

void ManagementWindow::OnContentChanged() {
  if (hwnd_ == nullptr) return;
  RebuildFromHost();
}

void ManagementWindow::OnConfigChanged() {
  library_previews_.clear();
  if (!hwnd_) return;
  RebuildFromHost();
}

void ManagementWindow::OnLanguageChanged() {
  library_previews_.clear();
  if (!hwnd_) return;
  ApplyEditFont();
  ApplyEditColors();
  DestroyNativeEdits();
  RebuildFromHost();
  SetPage(page_);
  Invalidate();
}

bool ManagementWindow::CapturePageToPng(const std::filesystem::path& path, int page,
                                        ui::ThemePreference theme_preference,
                                        i18n::Locale locale, float width_dip, float height_dip,
                                        float dpi, std::string* error) {
  if (!render_device_ || !render_device_->dwrite_factory()) {
    if (error) *error = "capture requires a DWrite factory";
    return false;
  }
  Microsoft::WRL::ComPtr<IWICImagingFactory> wic;
  HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&wic));
  if (FAILED(hr)) {
    if (error) *error = "WIC factory creation failed";
    return false;
  }
  const UINT pixel_width =
      static_cast<UINT>(std::lround(width_dip * dpi / 96.0f));
  const UINT pixel_height =
      static_cast<UINT>(std::lround(height_dip * dpi / 96.0f));
  Microsoft::WRL::ComPtr<IWICBitmap> bitmap;
  hr = wic->CreateBitmap(pixel_width, pixel_height, GUID_WICPixelFormat32bppPBGRA,
                         WICBitmapCacheOnLoad, &bitmap);
  if (FAILED(hr)) {
    if (error) *error = "WIC bitmap creation failed";
    return false;
  }
  Microsoft::WRL::ComPtr<ID2D1Factory> d2d_factory;
  if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2d_factory.GetAddressOf()))) {
    if (error) *error = "D2D factory creation failed";
    return false;
  }
  const D2D1_RENDER_TARGET_PROPERTIES properties = D2D1::RenderTargetProperties(
      D2D1_RENDER_TARGET_TYPE_DEFAULT,
      D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), dpi,
      dpi);
  Microsoft::WRL::ComPtr<ID2D1RenderTarget> target;
  hr = d2d_factory->CreateWicBitmapRenderTarget(bitmap.Get(), properties, &target);
  if (FAILED(hr)) {
    if (error) *error = "WIC render target creation failed";
    return false;
  }

  i18n::SetLocale(locale);
  const ui::EffectiveTheme saved_theme = theme();
  const int saved_page = page_;
  const int saved_tab = property_tab_;
  const bool saved_capture = capture_mode_;
  const float saved_scroll = scroll_[page];
  const bool saved_dirty=dirty_;
  const std::string saved_status = status_;
  status_ = T(S::kStatusLoaded);
  SetTheme(theme_preference, "");
  capture_mode_ = true;
  page_ = page;
  property_tab_ = 0;
  if (path.filename().wstring().find(L"history-")!=0) scroll_[page_] = 0;
  dirty_ = false;
  DestroyNativeEdits();
  UpdateClientLayout(width_dip, height_dip);

  ui::Canvas canvas(target.Get(), render_device_->dwrite_factory(), tokens());
  target->BeginDraw();
  canvas.Clear({0,0,0,0});
  const RectF bounds{0,0,width_dip,height_dip};
  canvas.PushRoundClip(bounds,tokens().radii.window);
  canvas.FillRoundRect(bounds,tokens().radii.window,theme().palette.window);
  OnPaint(canvas);
  const bool menu=path.filename().wstring().find(L"tile-menu")!=std::wstring::npos;
  ui::DrawChrome(canvas,theme().palette,tokens(),ui::LayoutChrome(width_dip,tokens(),true),L"",
                 true,false,menu,menu ? ui::ChromeAction::kMaximize : ui::ChromeAction::kNone,ui::ChromeAction::kNone);
  if (menu) DrawTileMenu(canvas,0);
  canvas.StrokeRoundRect(bounds.Inset(.5f),tokens().radii.window,{0,0,0,.72f},1);
  canvas.StrokeRoundRect(bounds.Inset(1.5f),tokens().radii.window-1,{1,1,1,.13f},1);
  canvas.PopRoundClip();
  const HRESULT end = target->EndDraw();
  capture_mode_ = saved_capture;
  page_ = saved_page;
  property_tab_ = saved_tab;
  scroll_[page] = saved_scroll;
  dirty_=saved_dirty;
  status_ = saved_status;
  if (FAILED(end)) {
    if (error) *error = "capture EndDraw failed";
    return false;
  }

  Microsoft::WRL::ComPtr<IWICStream> stream;
  hr = wic->CreateStream(&stream);
  if (FAILED(hr)) {
    if (error) *error = "WIC stream creation failed";
    return false;
  }
  hr = stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE);
  if (FAILED(hr)) {
    if (error) *error = "cannot open capture output";
    return false;
  }
  Microsoft::WRL::ComPtr<IWICBitmapEncoder> encoder;
  hr = wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder);
  if (FAILED(hr)) {
    if (error) *error = "PNG encoder creation failed";
    return false;
  }
  hr = encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache);
  if (FAILED(hr)) {
    if (error) *error = "PNG encoder initialization failed";
    return false;
  }
  Microsoft::WRL::ComPtr<IWICBitmapFrameEncode> frame;
  hr = encoder->CreateNewFrame(&frame, nullptr);
  if (FAILED(hr)) {
    if (error) *error = "PNG frame creation failed";
    return false;
  }
  hr = frame->Initialize(nullptr);
  if (FAILED(hr) || FAILED(frame->SetSize(pixel_width, pixel_height)) ||
      FAILED(frame->WriteSource(bitmap.Get(), nullptr)) || FAILED(frame->Commit()) ||
      FAILED(encoder->Commit())) {
    if (error) *error = "PNG commit failed";
    return false;
  }
  SetTheme(saved_theme.preference, "");
  if (error) error->clear();
  return true;
}

#ifdef DW_ACCEPTANCE_HOST
#include "gui/management_window_acceptance.inc"
#endif
bool ManagementWindow::CapturePages(const std::filesystem::path& directory,
                                    std::string* error) {
  if (!host_) {
    if (error) *error = "no host";
    return false;
  }
  std::string directory_error;
  if (!path::EnsureDirectory(directory, &directory_error)) {
    if (error) *error = directory_error;
    return false;
  }
  const i18n::Locale saved_locale = i18n::CurrentLocale();
  const ui::ThemePreference themes[] = {ui::ThemePreference::kDark, ui::ThemePreference::kLight};
  const char* theme_names[] = {"dark", "light"};
  const i18n::Locale locales[] = {i18n::Locale::kZhCN, i18n::Locale::kEnUS};
  const int initial_page=page_;
  SetPage(0);
  past_.clear();
  future_.clear();
  auto snapshot=[&](const wchar_t* name) {
    return CapturePageToPng(directory/name,page_,themes[0],locales[0],800,560,96,error);
  };
  if (!snapshot(L"history-01-desktop.png")) return false;
  SetPage(1);
  library_search_=i18n::T(i18n::S::kAddWeatherTitle);
  sidebar_scroll_=92;
  focus_id_=last_focus_=kLibSearchEdit;
  if (!snapshot(L"history-02-library.png")) return false;
  SetPage(5);
  if (!snapshot(L"history-03-appearance.png")) return false;
  SetPage(4);
  if (!snapshot(L"history-04-services.png") ||
      !Travel(false) || !snapshot(L"history-05-back.png") ||
      !Travel(false) || !snapshot(L"history-06-restored.png") ||
      !Travel(true) || !snapshot(L"history-07-forward.png")) return false;
  SetPage(8);
  if (!snapshot(L"history-08-branch.png")) return false;
  library_search_.clear();
  SetPage(3);
  for (int page : {3,8,9}) {
    if (page==8) SetPage(8);
    const auto file=page==3 ? L"settings.png" : page==8 ? L"about.png" : L"tile-menu.png";
    if (!CapturePageToPng(directory/file,page==9 ? 8 : page,themes[0],locales[0],725,625,96,error)) return false;
  }
  SetPage(3);
  scroll_[3]=10000;
  if (!snapshot(L"history-09-scroll.png")) return false;
  scroll_[3]=0;
  for (int page:{4,8}) {
    SetPage(page);
    scroll_[page]=10000;
    if (!CapturePageToPng(directory/(page==4?L"history-services-bottom.png":L"history-about-bottom.png"),
                          page,themes[0],locales[0],1080,760,144,error)) return false;
    scroll_[page]=0;
  }
  SetPage(initial_page);
  past_.clear();
  future_.clear();
  for (int t = 0; t < 2; ++t) {
    i18n::SetLocale(locales[0]);
    for (int page = 0; page < 9; ++page) {
      std::filesystem::path path =
          directory / (std::string("manager-") + theme_names[t] + "-zh-p" +
                       std::to_string(page) + ".png");
      std::string page_error;
      if (!CapturePageToPng(path, page, themes[t], locales[0], 1080.0f, 760.0f, 144.0f,
                            &page_error)) {
        i18n::SetLocale(saved_locale);
        if (error) *error = page_error;
        return false;
      }
    }
    i18n::SetLocale(locales[1]);
    for (int page = 0; page < 9; ++page) {
      std::filesystem::path path =
          directory / (std::string("manager-") + theme_names[t] + "-en-p" +
                       std::to_string(page) + ".png");
      std::string page_error;
      if (!CapturePageToPng(path, page, themes[t], locales[1], 1080.0f, 760.0f, 144.0f,
                            &page_error)) {
        i18n::SetLocale(saved_locale);
        if (error) *error = page_error;
        return false;
      }
    }
    // 小工作区/DPI 矩阵：固定 800×560 DIP，验证滚动与紧凑导航。实际显示器测试另记。
    const int dpi_values[] = {96, 120, 144, 168, 192};
    const int responsive_pages[] = {0, 1, 2, 3, 4, 5, 6, 7, 8};
    for (int dpi_value : dpi_values) {
      for (int page : responsive_pages) {
        std::filesystem::path path =
            directory / (std::string("responsive-") + theme_names[t] + "-p" +
                         std::to_string(page) + "-dpi" + std::to_string(dpi_value) + ".png");
        std::string page_error;
        if (!CapturePageToPng(path, page, themes[t], locales[0], 800.0f, 560.0f,
                              static_cast<float>(dpi_value), &page_error)) {
          i18n::SetLocale(saved_locale);
          if (error) *error = page_error;
          return false;
        }
      }
    }
  }
  i18n::SetLocale(saved_locale);
  ApplyUiThemeFromSettings();
  RebuildFromHost();
  SetPage(page_);
  return true;
}

int ManagementWindow::AccessibleChildCount() const {
  return 3 + static_cast<int>(hits_.size());
}

bool ManagementWindow::AccessibleChild(int index, ui::AccessibleNode* node) const {
  if (!node || index < 0 || index >= AccessibleChildCount()) return false;
  const ui::ChromeLayout chrome = ui::LayoutChrome(body_rect().Width(), tokens(),true);
  if (index < 3) {
    const ui::RectF rects[] = {chrome.close, chrome.minimize, chrome.maximize};
    const S labels[] = {S::kTrafficClose, S::kTrafficMinimize, S::kTrafficMaximize};
    node->child_id = index + 1;
    node->action_id = kAccessibleTrafficBase + index;
    node->name = WF(labels[index]);
    node->role = L"button";
    node->rect = rects[index];
    node->description = node->name;
    return true;
  }
  const size_t hit_index = static_cast<size_t>(index - 3);
  if (hit_index >= hits_.size()) return false;
  const HitTarget& hit = hits_[hit_index];
  node->child_id = index + 1;
  node->action_id = hit.id;
  node->name = hit.name.empty() ? AccessibleFieldName(hit.id) : hit.name;
  if (node->name.empty()) node->name = WF(S::kTypeUnknown);
  node->role = hit.role.empty() ? L"button" : hit.role;
  node->rect = hit.rect;
  node->disabled = hit.disabled;
  node->focused = focus_id_ == hit.id;
  node->description = hit.tooltip.empty() ? node->name : hit.tooltip;
  const int count = host_ ? static_cast<int>(host_->Config().widgets.size()) : 0;
  if (hit.id >= kWidgetRowBase && hit.id < kWidgetRowBase + count) {
    const size_t row = static_cast<size_t>(hit.id - kWidgetRowBase);
    if (row < widget_ids_.size()) {
      node->selected = widget_ids_[row] == selected_widget_id_;
      node->name = DisplayName(host_->Config().widgets[row]);
    }
  } else if (hit.id >= kTrashRowBase && hit.id < kTrashRowBase + 100) {
    const size_t row = static_cast<size_t>(hit.id - kTrashRowBase);
    if (row < trash_ids_.size()) {
      node->selected = false;
      node->name = WF(S::kTrashRestore);
    }
  } else if (hit.id >= kPropTabBase && hit.id < kPropTabBase + 6) {
    node->selected = property_tab_ == hit.id - kPropTabBase;
  } else if (hit.id >= kNavBase && hit.id < kNavBase + 10) {
    node->selected = page_ == hit.id - kNavBase;
  } else if (hit.id >= kLibSizeBase && hit.id < kLibSizeBase + kLibSpanCount) {
    node->selected = library_size_ == kLibSpans[hit.id - kLibSizeBase];
  } else if (hit.id >= kLibCardSizeBase && hit.id < kLibCardSizeBase + 64 * kLibSpanCount) {
    const int offset = hit.id - kLibCardSizeBase;
    const size_t row = offset / kLibSpanCount;
    node->selected = row < library_visible_.size() &&
        LibrarySpan(library_visible_[row]) == kLibSpans[offset % kLibSpanCount];
  } else if (hit.id >= kLibCategoryBase && hit.id < kLibCategoryBase + 16) {
    node->selected = (hit.id == kLibCategoryBase && library_category_ < 0) ||
                     (hit.id > kLibCategoryBase &&
                      library_category_ == hit.id - kLibCategoryBase - 1);
  } else if (hit.id>=kLocalStyleBase && hit.id<kLocalStyleBase+4 && DraftWidget()) {
    const auto value=DraftWidget()->focus_glass?DraftWidget()->card_style:"color";
    node->selected=hit.id-kLocalStyleBase==(value=="auto"?1:value=="color"?2:value=="mono"?3:0);
  } else if (hit.id>=kCardStyleBase && hit.id<kCardStyleBase+3 && host_) {
    const auto& s=host_->Settings().glass.card_style;
    node->selected=hit.id-kCardStyleBase==(s=="color"?1:s=="mono"?2:0);
  } else if (hit.id >= kGlassModeBase && hit.id < kGlassModeBase + 4) {
    const auto mode = host_ ? host_->Settings().glass.mode : "glass";
    const int selected = mode == "plain" ? 1 : mode == "auto" ? 2 : mode == "solid" ? 3 : 0;
    node->selected = hit.id - kGlassModeBase == selected;
  } else if (hit.id>=kGlassPatternBase && hit.id<kGlassPatternBase+3) {
    node->selected=hit.id-kGlassPatternBase==static_cast<int>(glass_pattern_);
  } else if (hit.id==kGlassBandSlider && host_) {
    node->value=std::to_wstring(std::lround(host_->Settings().glass.band_dip))+L" DIP";
  } else if (hit.id == kGlassBlurSlider && host_) {
    node->value = std::to_wstring(static_cast<int>(std::lround(host_->Settings().glass.blur)));
  } else if (hit.id == kGlassTransparencySlider && host_) {
    node->value = std::to_wstring(static_cast<int>(std::lround(
        (1.0 - host_->Settings().glass.background_opacity) * 100.0)));
  } else if (hit.id == kThemeBase || (hit.id > kThemeBase && hit.id < kThemeBase + 3)) {
    const int selected = host_ && host_->Settings().ui_theme == "dark"
                             ? 1
                             : (host_ && host_->Settings().ui_theme == "light" ? 2 : 0);
    node->selected = hit.id - kThemeBase == selected;
  } else if (hit.id >= kLangBase && hit.id < kLangBase + 2) {
    node->selected = (i18n::CurrentLocale() == i18n::Locale::kEnUS ? 1 : 0) ==
                     hit.id - kLangBase;
  } else if (hit.id >= kWeekBase && hit.id < kWeekBase + 2) {
    const int week = host_ && host_->Settings().week_start == calendar::WeekStart::kSunday ? 1 : 0;
    node->selected = hit.id - kWeekBase == week;
  } else if (hit.id >= kAccentBase && hit.id < kAccentBase + 7) {
    const char* accents[] = {"", "#0A84FF", "#8E5CFF", "#FF4D8D", "#FF9F0A", "#30D158",
                             "#8E8E93"};
    node->selected = host_ && host_->Settings().ui_accent == accents[hit.id - kAccentBase];
    node->value = Utf8ToUtf16(accents[hit.id - kAccentBase]);
  } else if (hit.id == kOpenManagerToggle) {
    node->selected = host_ && host_->Settings().open_manager_on_start;
  } else if (hit.id == kAutostartToggle) {
    node->selected = host_ && host_->Settings().autostart;
  } else if (hit.id == kEditMode) {
    node->selected = host_ && host_->IsEditMode();
  } else if (hit.id == kTodoHideDone) {
    node->selected = HasWidget() && SelectedWidget()->hide_done;
  } else if (hit.id >= kDraggable + 100 && hit.id <= kDraggable + 103) {
    const config::Widget* widget = SelectedWidget();
    if (widget) {
      node->selected = (hit.id == kDraggable + 100 && widget->clock_show_date) ||
                       (hit.id == kDraggable + 101 && widget->clock_show_weekday) ||
                       (hit.id == kClockNumbersToggle && widget->clock_hide_numbers) ||
                       (hit.id == kDraggable + 102 && widget->clock_24h) ||
                       (hit.id == kDraggable + 103 && widget->clock_show_seconds);
    }
  } else if (hit.id == kDraggable) {
    node->selected = HasWidget() && SelectedWidget()->draggable;
  } else if (hit.id == kReadOnly) {
    node->selected = HasWidget() && SelectedWidget()->content_readonly;
  }
  if (hit.role == L"edit" || hit.role == L"combobox" || hit.role == L"slider") {
    const auto it = edits_.find(hit.id);
    if (it != edits_.end()) {
      const int length = GetWindowTextLengthW(it->second);
      if (length > 0) {
        std::wstring value(static_cast<size_t>(length) + 1, L'\0');
        GetWindowTextW(it->second, value.data(), length + 1);
        value.resize(static_cast<size_t>(length));
        node->value = value;
      }
    }
  }
  return true;
}

bool ManagementWindow::AccessibleHitTest(float x, float y, int* action_id) const {
  if (!action_id) return false;
  const ui::ChromeLayout chrome = ui::LayoutChrome(body_rect().Width(), tokens(),true);
  const ui::ChromeAction action = ui::HitTestChrome(chrome, x, y);
  if (action != ui::ChromeAction::kNone) {
    *action_id = kAccessibleTrafficBase + static_cast<int>(action) - 1;
    return true;
  }
  const HitTarget* hit = HitTest(x, y);
  if (!hit) return false;
  *action_id = hit->id;
  return true;
}

void ManagementWindow::AccessibleInvoke(int action_id) {
  if (action_id >= kAccessibleTrafficBase && action_id <= kAccessibleTrafficBase + 2) {
    const int index = action_id - kAccessibleTrafficBase;
    if (index == 0) PostMessageW(hwnd_, WM_CLOSE, 0, 0);
    else if (index == 1) ShowWindow(hwnd_, SW_MINIMIZE);
    else ShowWindow(hwnd_, IsZoomed(hwnd_) ? SW_RESTORE : SW_MAXIMIZE);
    return;
  }
  if ((action_id >= kNameEdit && action_id <= kHotkeyEdit) ||
      action_id == kMonitorSelect || action_id == kGridSpanSelect ||
      action_id == kTodoSelect || action_id == kDataLayoutSelect ||
      action_id == kClockFaceSelect || action_id == kDataMetricSelect ||
      action_id == kOpacitySlider) {
    FocusId(action_id);
    return;
  }
  Activate(action_id);
}

void ManagementWindow::AccessibleFocus(int action_id) {
  if (action_id >= kAccessibleTrafficBase) return;
  FocusId(action_id);
}

}  // namespace dw::app
