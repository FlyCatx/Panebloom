/*
 * 功能：管理中心窗口的布局、自绘、输入和业务命令分发。
 * 主要函数：Show、OnPaint、RenderDesktopPage、RenderPropertiesForTab、Activate。
 * 资源：窗口和 D2D 目标归 ui::Window；原生文本输入子窗口由本文件同步和释放。
 * 线程：全部工作在创建窗口的 UI 线程；业务写入只经 ManagementHost。
 */
#include "app/management_window.h"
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

#include "app/input_dialog.h"
#include "app/layout_service.h"
#include "app/scene_builder.h"
#include "common/json.h"
#include "common/log.h"
#include "common/path.h"
#include "common/strings.h"
#include "common/time_util.h"
#include "cJSON.h"
#include "i18n/localization.h"
#include "gfx/scene_painter.h"
#include "ui/controls.h"
#include "ui/geometry.h"
#include "widget/registry.h"
#include "widget/widget_settings.h"
#include "window/monitor.h"
#pragma comment(lib, "comctl32.lib")

namespace dw::app {
namespace {

using i18n::S;
using i18n::T;
using ui::RectF;

constexpr wchar_t kWindowClass[] = L"DesktopWidget.ManagementCenter.UI";
constexpr UINT kMsgSyncEdits = WM_APP + 60;
constexpr UINT kMsgEditTab = WM_APP + 61;
constexpr UINT kMsgEditEscape = WM_APP + 62;
constexpr UINT kMsgEditEnter = WM_APP + 63;

constexpr int kBack=9401,kForward=9402,kNavSearch=9403,kSidebarTrack=9404;

constexpr int kNavBase = 100;
constexpr int kOpenEditor = 110;
constexpr int kAddWidget = 200;
constexpr int kOpenEditorHeader = 201;
constexpr int kBtnShow = 210;
constexpr int kBtnHide = 211;
constexpr int kBtnLocate = 212;
constexpr int kBtnRename = 213;
constexpr int kBtnDuplicate = 214;
constexpr int kBtnRemove = 215;

constexpr int kPropTabBase = 300;
constexpr int kApplyProps = 310;
constexpr int kNoteEdit = 311;
constexpr int kNoteDelete = 312;
constexpr int kTodoNew = 313;
constexpr int kTodoRename = 314;
constexpr int kTodoDelete = 315;
constexpr int kTodoHideDone = 316;
constexpr int kLocateProp = 317;

constexpr int kDraggable = 320;
constexpr int kReadOnly = 321;

constexpr int kMonitorSelect = 330;
constexpr int kGridSpanSelect = 331;
constexpr int kTodoSelect = 332;
constexpr int kDataLayoutSelect = 333;
constexpr int kClockFaceSelect = 334;
constexpr int kDataMetricSelect = 335;
constexpr int kShowcaseDefaults = 336;
constexpr int kStyleToggle = 3391;
constexpr int kClockNumbersToggle = 337;
constexpr int kDataRowUpBase = 13000;
constexpr int kDataRowDownBase = 13020;
constexpr int kDataRowRemoveBase = 13040;
constexpr int kMaxMetricRows = 12;

struct DisplayChoice {
  const char* value;
  S name;
};
constexpr DisplayChoice kClockFaces[] = {
    {"auto", S::kClockFaceAuto}, {"digital", S::kClockFaceDigital},
    {"analog", S::kTypeAnalogClock},
    {"ticks", S::kClockFaceTicks}, {"split", S::kClockFaceSplit}};
constexpr DisplayChoice kPrimaryMetrics[] = {
    {"cpu.usage", S::kDataCpu}, {"memory.usage", S::kDataRam},
    {"memory.used", S::kDataUsed},
    {"net.rx", S::kDataDownload}, {"net.tx", S::kDataUpload},
    {"battery.percent", S::kDataBattery}};

constexpr int kNameEdit = 400;
constexpr int kFontFamilyEdit = 401;
constexpr int kFontSizeEdit = 402;
constexpr int kTextColorEdit = 403;
constexpr int kBgColorEdit = 404;
constexpr int kBgOpacityEdit = 405;
constexpr int kGridColumnEdit = 407;
constexpr int kGridRowEdit = 408;
constexpr int kContentTextEdit = 411;
constexpr int kImagePathEdit = 412;
constexpr int kDataTitleEdit = 413;
constexpr int kHotkeyEdit = 414;

constexpr int kAddTypeBase = 500;
constexpr int kThemeBase = 600;
constexpr int kAccentBase = 610;
constexpr int kOpacitySlider = 630;
constexpr int kScaleBase = 631;
constexpr int kAlignBase = 640;
constexpr int kAppearanceApply = 650;
constexpr int kAppearanceReset = 651;
constexpr int kEditMode = 652;
constexpr int kShowAll = 653;
constexpr int kHideAll = 654;

constexpr int kDraftCancel = 660;
constexpr int kDraftApply = 661;
constexpr int kDraftSave = 662;
constexpr int kDraftScaleBase = 670;
constexpr int kGlassModeBase = 940;
constexpr int kGlassBlurSlider = 950;
constexpr int kGlassTransparencySlider = 951;
constexpr int kDraftAnchorBase = 680;
constexpr int kLaunchItemBase = 800;
constexpr int kLaunchAddItem = 790;
constexpr int kLaunchEditBase = 820;
constexpr int kLaunchDeleteBase = 840;
constexpr int kLaunchUpBase = 860;
constexpr int kLaunchDownBase = 880;
constexpr int kCountdownTargetEdit = 900;
constexpr int kCountdownRemindToggle = 901;
constexpr int kCountdownReset = 902;
constexpr int kPomodoroFocusEdit = 910;
constexpr int kPomodoroShortEdit = 911;
constexpr int kPomodoroLongEdit = 912;
constexpr int kPomodoroRoundsEdit = 913;
constexpr int kPomodoroAutoToggle = 914;
constexpr int kPomodoroToggle = 915;
constexpr int kPomodoroSkip = 916;
constexpr int kPomodoroReset = 917;
constexpr int kNoteFix = 920;
constexpr int kTodoFix = 921;
constexpr int kPageScrollTrack = 930;
constexpr int kListScrollTrack = 931;
constexpr int kPropertyScrollTrack = 932;

constexpr int kExtReset = 700;
constexpr int kExtOpen = 701;

constexpr int kLangBase = 710;
constexpr int kWeekBase = 712;
constexpr int kOpenManagerToggle = 714;
constexpr int kAutostartToggle = 715;
constexpr int kHotkeyApply = 716;
constexpr int kFindOffscreen = 718;
constexpr int kOpenData = 719;
constexpr int kSettingsOpenAppearance = 724;
constexpr int kSettingsOpenExtensions = 725;
constexpr int kSettingsOpenAbout = 726;

constexpr int kCopyDiag = 720;
constexpr int kExportDiag = 721;
constexpr int kOpenConfig = 722;
constexpr int kTrashEmpty = 723;

constexpr int kPopupItemBase = 4000;
constexpr int kWidgetRowBase = 2000;
constexpr int kTrashRowBase = 3000;
constexpr int kAccessibleTrafficBase = 9001;

constexpr float kRowGap = 8.0f;

std::wstring W(const char* text) { return Utf8ToUtf16(std::string(text ? text : "")); }
std::wstring WF(S id) { return W(T(id)); }
std::wstring WFmt(S id, const std::string& value) {
  return Utf8ToUtf16(i18n::F(id, value));
}
std::wstring WNumber(double value, int decimals = 0) {
  return Utf8ToUtf16(FormatDouble(value, decimals));
}

ui::Color ColorFromPalette(const ui::Color& color, float alpha) {
  return ui::WithAlpha(color, alpha);
}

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
    if (page >= 0) SetPage(std::clamp(page, 0, 8));
    ShowWindow(ui::Window::hwnd(), SW_SHOWNORMAL);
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
  page_ = std::clamp(page < 0 ? 0 : page, 0, 8);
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

void ManagementWindow::OnResize() {
  if (!edit_parent_) return;
  Invalidate();
}

void ManagementWindow::OnMinimized() {
  for (const auto& item : edits_) ShowWindow(item.second, SW_HIDE);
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
  if (monitor.empty() || monitor == "primary") return WF(S::kCommonPrimaryMonitor);
  return Utf8ToUtf16(monitor);
}

std::wstring ManagementWindow::ThemeLabel() const {
  if (theme().preference == ui::ThemePreference::kDark) return WF(S::kThemeDark);
  if (theme().preference == ui::ThemePreference::kLight) return WF(S::kThemeLight);
  return WF(S::kThemeSystem);
}

int ManagementWindow::NavIdForPage(int page) const { return kNavBase + page; }

bool ManagementWindow::IsPageNav(int id) const {
  return id >= kNavBase && id < kNavBase + 9;
}

bool ManagementWindow::HeaderControl(float x,float y) const {
  return HitTest(x,y)!=nullptr || popup_.owner!=0;
}

ManagementWindow::Visit ManagementWindow::CurrentVisit() const {
  return {page_,property_tab_,library_category_,last_focus_,scroll_[page_],list_scroll_,
          property_scroll_,sidebar_scroll_,selected_widget_id_,library_search_,nav_filter_,
          screen_id_,ai_selected_id_,library_size_,library_styles_};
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
  library_previews_.clear();
  const int clamped = std::clamp(page, 0, 8);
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
  const S titles[] = {S::kNavDesktop, S::kNavLibrary, S::kNavScreens,  S::kNavGeneral,
                      S::kNavServices, S::kNavAppearance, S::kNavSchemes,
                      S::kNavAdvanced, S::kNavAbout};
  SetTitle(Utf8ToUtf16(std::string(T(S::kAppTitle)) + " - " + T(titles[page_])));
  if (hwnd_) NotifyWinEvent(EVENT_OBJECT_REORDER, hwnd_, OBJID_CLIENT, CHILDID_SELF);
  Invalidate();
}

void ManagementWindow::OnPaint(ui::Canvas& canvas) {
  hits_.clear();
  focus_order_.clear();
  desired_edits_.clear();
  popup_rect_ = RectF{};
  current_clip_ = body_rect();
  const RectF body = body_rect();
  const ui::Palette& palette = theme().palette;

  RenderSidebar(canvas, body);
  const S titles[] = {S::kNavDesktop, S::kNavLibrary, S::kNavScreens,  S::kNavGeneral,
                      S::kNavServices, S::kNavAppearance, S::kNavSchemes,
                      S::kNavAdvanced, S::kNavAbout};
  const S subtitles[] = {S::kPageDesktopSubtitle, S::kPageLibrarySubtitle,
                         S::kPageScreensSubtitle, S::kPageGeneralSubtitle,
                         S::kPageServicesSubtitle, S::kPageAppearanceSubtitle,
                         S::kPageSchemesSubtitle, S::kPageAdvancedSubtitle,
                         S::kPageAboutSubtitle};
  RenderHeader(canvas, body, static_cast<int>(titles[page_]), static_cast<int>(subtitles[page_]),
               page_ == 0);

  const RectF viewport = ContentViewport();
  const float max_scroll =
      std::max(0.0f, metrics_[page_].content_height - metrics_[page_].viewport_height);
  scroll_[page_] = std::clamp(scroll_[page_], 0.0f, max_scroll);
  float content_height = 0.0f;
  canvas.PushClip(viewport);
  current_clip_ = viewport;
  switch (page_) {
    case 0: content_height = RenderDesktopPage(canvas, viewport, scroll_[page_]); break;
    case 1: content_height = RenderLibraryPage(canvas, viewport, scroll_[page_]); break;
    case 2: content_height = RenderScreensPage(canvas, viewport, scroll_[page_]); break;
    case 3: content_height = RenderGeneralPage(canvas, viewport, scroll_[page_]); break;
    case 4: content_height = RenderServicesPage(canvas, viewport, scroll_[page_]); break;
    case 5: content_height = RenderAppearancePage(canvas, viewport, scroll_[page_]); break;
    case 6: content_height = RenderSchemesPage(canvas, viewport, scroll_[page_]); break;
    case 7: content_height = RenderAdvancedPage(canvas, viewport, scroll_[page_]); break;
    case 8: content_height = RenderAboutPage(canvas, viewport, scroll_[page_]); break;
    default: break;
  }
  current_clip_ = body;
  canvas.PopClip();
  metrics_[page_].content_height = content_height;
  metrics_[page_].viewport_height = viewport.Height();
  const float new_max =
      std::max(0.0f, content_height - viewport.Height());
  if (scroll_[page_] > new_max) {
    // 内容缩短或首次测量后立即钳制，下一帧即处于合法范围，不出现底部回弹。
    scroll_[page_] = new_max;
    if (hwnd_) InvalidateRect(hwnd_, nullptr, FALSE);
  }
  if (content_height > viewport.Height()) {
    const float visible = viewport.Height() / content_height;
    const float travel = std::max(1.0f, content_height - viewport.Height());
    page_track_ = RectF{viewport.right + 4.0f, viewport.top, viewport.right + 10.0f,
                        viewport.bottom};
    ui::DrawScrollbar(canvas, palette, page_track_, scroll_[page_] / travel, visible);
    AddHit(kPageScrollTrack, page_track_, WF(S::kCommonScrollBar), L"scrollbar");
  } else {
    page_track_ = RectF{};
  }

  if (DraftBarVisible()) {
    ShowDraftBar(canvas, viewport);
  } else if (status_error_ && !status_.empty()) {
    ui::TextStyle error_style = ui::CaptionStyle(tokens());
    canvas.DrawText(Utf8ToUtf16(status_),
                    RectF{viewport.left, body.bottom - 24.0f, viewport.right,
                          body.bottom - 4.0f},
                    error_style, palette.error);
  }
  if (popup_.owner != 0) RenderPopup(canvas);
  if (!capture_mode_ && !sync_pending_) {
    sync_pending_ = true;
    if (!PostMessageW(hwnd_, kMsgSyncEdits, 0, 0)) sync_pending_ = false;
  }
}

void ManagementWindow::RenderSidebar(ui::Canvas& canvas, const RectF&) {
  const auto& p=theme().palette;
  const auto side=SidebarRect();
  const bool zh=i18n::CurrentLocale()==i18n::Locale::kZhCN;
  canvas.FillRoundRect(side,16,p.sidebar);
  canvas.StrokeRoundRect(side.Inset(.5f),16,ui::WithAlpha(p.focus,.24f),1);
  canvas.PushRoundClip(side,16);
  const float x=side.left+10;
  const RectF search{x,side.top+53,side.right-10,side.top+81};
  canvas.FillRoundRect(search,14,theme().dark ? ui::Color{.173f,.196f,.216f,1} : p.control);
  if (focus_id_==kNavSearch) canvas.DrawFocusRing(search,14,p.focus,1);
  canvas.StrokeRoundRect({x+10,search.top+9,x+19,search.top+18},4.5f,p.secondary,1.25f);
  canvas.DrawLine(x+18,search.top+17,x+22,search.top+21,p.secondary,1.25f);
  DrawTextInput(canvas,kNavSearch,{x+20,search.top,search.right-3,search.bottom},nav_filter_,false,false,64);
  auto label=ui::BodyStyle(tokens());
  label.size=13; label.weight=600; label.ellipsis=true;
  if (nav_filter_.empty() && active_edit_id_!=kNavSearch)
    canvas.DrawText(zh ? L"搜索" : L"Search",{x+29,search.top,search.right-6,search.bottom},label,p.secondary);
  const float top=search.bottom+12;
  canvas.FillCircle(x+25,top+19,19,p.accent);
  canvas.DrawGlyph(0xE7F4,{x+6,top,x+44,top+38},20,p.white);
  canvas.DrawText(zh ? L"本地工作区" : L"Local workspace",{x+53,top,side.right-10,top+20},label,p.text);
  auto caption=ui::CaptionStyle(tokens());
  caption.size=11;
  canvas.DrawText(L"Desktop Widget  "+Utf8ToUtf16(host_ ? host_->Version() : ""),
                  {x+53,top+19,side.right-6,top+37},caption,p.secondary);
  const RectF list{x,side.top+149,side.right-6,side.bottom-6};
  const auto categories=widget::Categories();
  const bool library=page_==1 && nav_filter_.empty();
  const float extent=nav_filter_.empty() ? 348.f+(library ? static_cast<float>(categories.size()+1)*28.f+8 : 0) : 0.f;
  sidebar_max_=std::max(0.f,extent-list.Height());
  sidebar_scroll_=std::clamp(sidebar_scroll_,0.f,sidebar_max_);
  float y=list.top-sidebar_scroll_;
  const S items[]={S::kNavDesktop,S::kNavLibrary,S::kNavScreens,S::kNavGeneral,S::kNavServices,
                   S::kNavAppearance,S::kNavSchemes,S::kNavAdvanced,S::kNavAbout,S::kNavEditor};
  const wchar_t icons[]={0xE7F4,0xE8F1,0xE7F8,0xE713,0xE774,0xE790,0xE74E,0xE74C,0xE946,0xE70F};
  const ui::Color colors[]={{.02f,.54f,1,1},{.35f,.35f,.88f,1},{.13f,.61f,.87f,1},
    {.52f,.53f,.57f,1},{.12f,.74f,.39f,1},{.73f,.31f,.92f,1},{1,.55f,.08f,1},
    {.26f,.29f,.34f,1},{.03f,.55f,1,1},{.97f,.32f,.29f,1}};
  current_clip_=list;
  canvas.PushClip(list);
  bool found=false;
  for (int i=0;i<10;++i) {
    const auto name=WF(items[i]);
    if (!nav_filter_.empty() && !StrStrIW(name.c_str(),Utf8ToUtf16(nav_filter_).c_str())) continue;
    found=true;
    if ((i==3 || i==9) && nav_filter_.empty()) y+=14;
    const int id=i==9 ? kOpenEditor : NavIdForPage(i);
    const RectF row{x,y,side.right-27,y+32};
    const bool selected=i==page_;
    if (selected || hover_id_==id || pressed_id_==id)
      canvas.FillRoundRect(row,8,selected ? p.accent : pressed_id_==id ? p.pressed : p.hover);
    if (focus_id_==id && !selected) canvas.DrawFocusRing(row.Inset(1),8,p.focus,1);
    const RectF box{x+7,y+6,x+27,y+26};
    canvas.FillRoundRect(box,5,colors[i]);
    canvas.DrawGlyph(icons[i],box,14,p.white);
    canvas.DrawText(name,{x+33,y,row.right-3,y+32},label,selected ? p.white : p.text);
    AddHit(id,row,name,i==9 ? L"button" : L"tab",true,name);
    focus_order_.push_back(id);
    y+=32;
    if (library && i==1) {
      for (size_t n=0;n<=categories.size();++n) {
        const int action=kLibCategoryBase+static_cast<int>(n);
        const auto title=n==0 ? WF(S::kLibraryAllCategories) : WF(widget::CategoryLabel(categories[n-1]));
        const RectF chip{x+25,y,row.right,y+28};
        const bool chosen=static_cast<int>(n)-1==library_category_;
        if (chosen || hover_id_==action) canvas.FillRoundRect(chip,7,chosen ? p.selected : p.hover);
        if (focus_id_==action) canvas.DrawFocusRing(chip.Inset(1),7,p.focus,1);
        canvas.DrawText(title,{chip.left+9,y,chip.right,y+28},caption,chosen ? p.text : p.secondary);
        AddHit(action,chip,title,L"radio");
        focus_order_.push_back(action);
        y+=28;
      }
      y+=8;
    }
  }
  if (!found) canvas.DrawText(zh ? L"没有匹配的页面" : L"No matching pages",
      {x+8,y,list.right,y+32},caption,p.secondary);
  canvas.PopClip();
  current_clip_=body_rect();
  if (sidebar_max_>0) {
    sidebar_track_={side.right-14,list.top,side.right-3,list.bottom};
    ui::DrawScrollbar(canvas,p,sidebar_track_,sidebar_scroll_/sidebar_max_,list.Height()/extent);
    AddHit(kSidebarTrack,sidebar_track_,WF(S::kCommonScrollBar),L"scrollbar");
  }
  canvas.PopRoundClip();
}

void ManagementWindow::RenderHeader(ui::Canvas& canvas,const RectF& body,int title_id,
                                    int,bool desktop_actions) {
  const auto& p=theme().palette;
  const float x=SidebarRect().right+8;
  const RectF capsule{x,8,x+73,44};
  canvas.FillRoundRect(capsule,18,ui::Mix(p.window,p.control,.52f));
  canvas.StrokeRoundRect(capsule.Inset(.5f),18,ui::WithAlpha(p.focus,.24f),1);
  canvas.DrawLine(x+36.5f,16,x+36.5f,36,p.divider,1);
  const bool zh=i18n::CurrentLocale()==i18n::Locale::kZhCN;
  for (int i=0;i<2;++i) {
    const bool enabled=i ? !future_.empty() : !past_.empty();
    const int id=i ? kForward : kBack;
    const RectF half{x+i*36.5f,8,x+(i+1)*36.5f,44};
    if (enabled && (hover_id_==id || pressed_id_==id))
      canvas.FillRoundRect(half.Inset(2),16,pressed_id_==id ? p.pressed : p.hover);
    if (enabled && focus_id_==id) canvas.DrawFocusRing(half.Inset(2),16,p.focus,1);
    canvas.DrawChevron({half.left+7,13,half.right-7,39},i!=0,enabled ? p.text : ui::WithAlpha(p.text,.31f),1.5f);
    const auto name=i ? (zh ? L"前进" : L"Forward") : (zh ? L"返回" : L"Back");
    AddHit(id,half,name,L"button",enabled,name,!enabled);
    if (enabled) focus_order_.push_back(id);
  }
  float right=body.right-21;
  if (desktop_actions) {
    DrawActionButton(canvas,kAddWidget,{right-110,12,right,40},L"+ "+WF(S::kNavLibrary),ui::ButtonKind::kPrimary);
    right-=118;
    if (right-x>360) {
      DrawActionButton(canvas,kOpenEditorHeader,{right-130,12,right,40},WF(S::kEditorOpen),ui::ButtonKind::kSecondary);
      right-=138;
    }
  }
  auto title=ui::SectionStyle(tokens());
  title.size=16;
  title.weight=700;
  canvas.DrawText(WF(static_cast<S>(title_id)),{x+85,8,right-6,44},title,p.text);
}

void ManagementWindow::ShowDraftBar(ui::Canvas& canvas, const RectF& viewport) {
  const ui::Palette& palette = theme().palette;
  const float top = viewport.bottom + 8.0f;
  const RectF bar{viewport.left, top, viewport.right + 14.0f, top + 44.0f};
  DrawCard(canvas, bar);
  // 固定操作区只显示真实错误；已加载/已应用等常驻提示不再占用底部。
  if (status_error_ && !status_.empty()) {
    ui::TextStyle hint = ui::CaptionStyle(tokens());
    hint.wrap = true;
    canvas.DrawText(Utf8ToUtf16(status_),
                    RectF{bar.left + 14.0f, bar.top + 4.0f, bar.right - 310.0f,
                          bar.bottom - 4.0f},
                    hint, palette.error);
  }
  const float height = 32.0f;
  const float bottom = bar.bottom - 6.0f;
  const RectF save{bar.right - 112.0f, bottom - height, bar.right - 14.0f, bottom};
  const RectF apply{save.left - 8.0f - 94.0f, bottom - height, save.left - 8.0f, bottom};
  const RectF cancel{apply.left - 8.0f - 94.0f, bottom - height, apply.left - 8.0f, bottom};
  DrawActionButton(canvas, kDraftCancel, cancel, WF(S::kCommonCancel),
                   ui::ButtonKind::kSecondary);
  DrawActionButton(canvas, kDraftApply, apply, WF(S::kDraftApply),
                   ui::ButtonKind::kSecondary,
                   !(CurrentDraft() && CurrentDraft()->dirty));
  DrawActionButton(canvas, kDraftSave, save, WF(S::kDraftSave),
                   ui::ButtonKind::kPrimary);
}

void ManagementWindow::DrawSectionTitle(ui::Canvas& canvas, const RectF& rect,
                                        const std::wstring& text,
                                        const std::wstring& subtitle) {
  const ui::Palette& palette = theme().palette;
  ui::TextStyle style = ui::SectionStyle(tokens());
  canvas.DrawText(text, RectF{rect.left, rect.top, rect.right, rect.top + 24.0f}, style,
                  palette.text);
  if (!subtitle.empty()) {
    ui::TextStyle caption = ui::CaptionStyle(tokens());
    caption.wrap = true;
    caption.valign = ui::TextVAlign::kTop;
    canvas.DrawText(subtitle,
                    RectF{rect.left, rect.top + 26.0f, rect.right, rect.top + 48.0f},
                    caption, palette.secondary);
  }
}

void ManagementWindow::DrawLabel(ui::Canvas& canvas, const RectF& rect,
                                 const std::wstring& text, const ui::Color& color,
                                 bool section) {
  ui::TextStyle style = section ? ui::SectionStyle(tokens()) : ui::BodyStyle(tokens());
  style.wrap = true;
  canvas.DrawText(text, rect, style, color);
}

bool ManagementWindow::DrawActionButton(ui::Canvas& canvas, int id, const RectF& rect,
                                        const std::wstring& label, ui::ButtonKind kind,
                                        bool disabled, const std::wstring& tooltip) {
  const ui::Palette& palette = theme().palette;
  ui::ControlState state;
  state.hover = hover_id_ == id;
  state.pressed = pressed_id_ == id;
  state.focused = focus_id_ == id;
  state.disabled = disabled;
  ui::DrawButton(canvas, palette, rect, label, state, kind, tokens().radii.control);
  AddHit(id, rect, label, L"button", !disabled, tooltip, disabled);
  if (!disabled) focus_order_.push_back(id);
  return !disabled;
}

void ManagementWindow::DrawCard(ui::Canvas& canvas, const RectF& rect) {
  canvas.FillRoundRect(rect,tokens().radii.card,theme().palette.card);
}

void ManagementWindow::AddHit(int id, const RectF& rect, const std::wstring& name,
                              const std::wstring& role, bool focusable,
                              const std::wstring& tooltip, bool disabled) {
  HitTarget target;
  target.id = id;
  target.rect = rect;
  target.clip = current_clip_.Width() > 0.0f ? current_clip_ : body_rect();
  target.name = name;
  target.role = role;
  target.tooltip = tooltip;
  target.focusable = focusable;
  target.disabled = disabled;
  hits_.push_back(std::move(target));
}

const ManagementWindow::HitTarget* ManagementWindow::HitTest(float x, float y) const {
  if (popup_.owner != 0) {
    if (!popup_rect_.Contains(x, y)) return nullptr;
    for (auto it = hits_.rbegin(); it != hits_.rend(); ++it) {
      if (it->id >= kPopupItemBase && it->rect.Contains(x, y) && it->clip.Contains(x, y)) {
        return &*it;
      }
    }
    return nullptr;
  }
  for (auto it = hits_.rbegin(); it != hits_.rend(); ++it) {
    if (it->rect.Contains(x, y) && it->clip.Contains(x, y)) return &*it;
  }
  return nullptr;
}

void ManagementWindow::ClearHits() { hits_.clear(); }

void ManagementWindow::DrawTextInput(ui::Canvas& canvas, int id, const RectF& frame,
                                     const std::string& value, bool multiline, bool read_only,
                                     int max_chars, bool error) {
  const ui::Palette& palette = theme().palette;
  const std::string effective = id==kAiKeyEdit ? std::string() : id==kNavSearch || id==kLibSearchEdit ? value : FieldValue(id, value);
  ui::ControlState state;
  state.focused = focus_id_ == id;
  state.disabled = read_only;
  state.error = error;
  if (id!=kNavSearch) ui::DrawInputFrame(canvas, palette, frame, state, tokens().radii.control);
  if (capture_mode_ || active_edit_id_!=id) {
    ui::TextStyle style = ui::BodyStyle(tokens());
    style.valign = multiline ? ui::TextVAlign::kTop : ui::TextVAlign::kCenter;
    style.wrap = multiline;
    style.ellipsis = !multiline;
    const RectF inner = frame.Inset(1.5f);
    canvas.DrawText(id==kAiKeyEdit && !pending_key_.empty() ? L"••••••••" : Utf8ToUtf16(effective), RectF{inner.left + 9.0f, inner.top + 2.0f,
                                                  inner.right - 9.0f, inner.bottom - 2.0f},
                    style, palette.text);
  }
  AddHit(id, frame, id==kNavSearch || id==kLibSearchEdit ? (i18n::CurrentLocale()==i18n::Locale::kZhCN ? L"搜索" : L"Search") : L"", L"edit", true);
  focus_order_.push_back(id);
  EditSpec spec;
  spec.id = id;
  spec.value = effective;
  spec.frame = frame;
  spec.multiline = multiline;
  spec.read_only = read_only;
  spec.max_chars = max_chars;
  desired_edits_.push_back(std::move(spec));
}

void ManagementWindow::DrawSelector(ui::Canvas& canvas, int id, const RectF& frame,
                                    const std::wstring& value, bool disabled) {
  const ui::Palette& palette = theme().palette;
  ui::ControlState state;
  state.hover = hover_id_ == id;
  state.pressed = pressed_id_ == id;
  state.focused = focus_id_ == id;
  state.disabled = disabled;
  ui::DrawDropdownFrame(canvas, palette, frame, value, state, tokens().radii.control);
  AddHit(id, frame, value, L"combobox", !disabled, L"", disabled);
  if (!disabled) focus_order_.push_back(id);
}

void ManagementWindow::DrawSlider(ui::Canvas& canvas, int id, const RectF& track, float value,
                                  const std::wstring& label) {
  const ui::Palette& palette = theme().palette;
  const RectF bar{track.left, track.Center().y - 2.0f, track.right, track.Center().y + 2.0f};
  canvas.FillRoundRect(bar, 2.0f, palette.control);
  const float width = bar.Width() * std::clamp(value, 0.0f, 1.0f);
  if (width > 0.0f) {
    canvas.FillRoundRect(RectF{bar.left, bar.top, bar.left + width, bar.bottom}, 2.0f,
                         palette.accent);
  }
  const float knob_x = bar.left + width;
  canvas.FillCircle(knob_x, bar.Center().y, 8.0f, palette.card);
  canvas.FillCircle(knob_x, bar.Center().y, 6.0f, palette.accent);
  if (focus_id_ == id) {
    canvas.DrawFocusRing(RectF{knob_x - 10.0f, bar.Center().y - 10.0f, knob_x + 10.0f,
                               bar.Center().y + 10.0f},
                         10.0f, palette.focus, 2.0f);
  }
  AddHit(id, track.Inset(-10.0f), label.empty() ? WF(S::kAppearanceOpacity) : label, L"slider");
  focus_order_.push_back(id);
  slider_tracks_[id] = track;
  if (id == kOpacitySlider) opacity_track_ = track;
}

void ManagementWindow::DrawToggleRow(ui::Canvas& canvas, int id, const RectF& rect,
                                     const std::wstring& label, const std::wstring& note,
                                     bool on, bool disabled) {
  const ui::Palette& palette = theme().palette;
  const bool hover = hover_id_ == id;
  if (hover && !disabled) canvas.FillRoundRect(rect, 8.0f, palette.hover);
  if (focus_id_ == id) canvas.DrawFocusRing(rect.Inset(1.0f), 8.0f, palette.focus, 2.0f);
  ui::TextStyle body = ui::BodyStyle(tokens());
  if (note.empty()) {
    // 单行开关文案与右侧开关共用同一条垂直中心线。
    canvas.DrawText(label, RectF{rect.left + 8.0f, rect.top, rect.right - 60.0f, rect.bottom},
                    body, disabled ? palette.disabled : palette.text);
  } else {
    const float block_top = rect.top + 4;
    canvas.DrawText(label,
                    RectF{rect.left + 8.0f, block_top, rect.right - 60.0f, block_top + 20.0f},
                    body, disabled ? palette.disabled : palette.text);
    ui::TextStyle caption = ui::CaptionStyle(tokens());
    caption.size = 11.5f;
    caption.wrap = true;
    caption.valign = ui::TextVAlign::kTop;
    canvas.DrawText(note,
                    RectF{rect.left + 8.0f, block_top + 20.0f, rect.right - 60.0f,
                          rect.bottom - 2.0f},
                    caption, palette.secondary);
  }
  ui::ControlState state;
  state.hover = hover;
  state.pressed = pressed_id_ == id;
  state.focused = focus_id_ == id;
  state.disabled = disabled;
  const RectF toggle_rect{rect.right-48,rect.Center().y-10,rect.right-4,rect.Center().y+10};
  ui::DrawToggle(canvas, palette, toggle_rect, on, state);
  AddHit(id, rect, label, L"checkbox", !disabled, L"", disabled);
  if (!disabled) focus_order_.push_back(id);
}

void ManagementWindow::DrawChoiceRow(ui::Canvas& canvas, int id, const RectF& rect,
                                     const std::wstring& label,
                                     const std::vector<std::wstring>& choices, int selected,
                                     bool disabled) {
  const ui::Palette& palette = theme().palette;
  ui::TextStyle body = ui::BodyStyle(tokens());
  canvas.DrawText(label, RectF{rect.left, rect.top, rect.right, rect.top + 24.0f}, body,
                  disabled ? palette.disabled : palette.text);
  const float segment_top = rect.top + (label.empty() ? 4.0f : 24.0f);
  const float total_width = rect.Width();
  const float gap = 4.0f;
  const float width = (total_width - gap * static_cast<float>(choices.size() - 1)) /
                      static_cast<float>(choices.size());
  for (size_t i = 0; i < choices.size(); ++i) {
    const int choice_id = id + static_cast<int>(i);
    const RectF item{rect.left + static_cast<float>(i) * (width + gap), segment_top,
                     rect.left + static_cast<float>(i) * (width + gap) + width,
                     segment_top + 24.0f};
    ui::ControlState state;
    state.selected = static_cast<int>(i) == selected;
    state.hover = hover_id_ == choice_id;
    state.pressed = pressed_id_ == choice_id;
    state.focused = focus_id_ == choice_id;
    state.disabled = disabled;
    if (state.selected) {
      canvas.FillRoundRect(item, 7.0f, palette.selected);
      canvas.StrokeRoundRect(item, 7.0f, palette.accent, 1.0f);
    } else {
      ui::DrawButton(canvas, palette, item, choices[i], state, ui::ButtonKind::kSecondary,
                     tokens().radii.control);
    }
    if (state.selected) {
      ui::TextStyle choice_style = ui::BodyStyle(tokens());
      choice_style.align = ui::TextAlign::kCenter;
      choice_style.weight = 600;
      canvas.DrawText(choices[i],
                      RectF{item.left + 8.0f, item.top, item.right - 8.0f, item.bottom},
                      choice_style, disabled ? palette.disabled : palette.text);
    }
    AddHit(choice_id, item, choices[i], L"radio", !disabled, L"", disabled);
    if (!disabled) focus_order_.push_back(choice_id);
  }
}

void ManagementWindow::SetStatus(const std::wstring& text, bool error) {
  status_ = Utf16ToUtf8(text);
  status_error_ = error;
  Invalidate();
}

void ManagementWindow::SetStatusError(const std::string& error) {
  SetStatus(Utf8ToUtf16(i18n::F(S::kStatusSaveFailed, error)), true);
}

float ManagementWindow::RenderDesktopPage(ui::Canvas& canvas, const RectF& viewport,
                                          float scroll) {
  (void)scroll;
  const ui::Palette& palette = theme().palette;
  const float width = viewport.Width();
  const float list_width = std::clamp(width * 0.44f, 250.0f, 390.0f);
  const RectF list_card{viewport.left, viewport.top, viewport.left + list_width,
                        viewport.bottom};
  DrawCard(canvas, list_card);

  ui::TextStyle section = ui::SectionStyle(tokens());
  canvas.DrawText(i18n::CurrentLocale()==i18n::Locale::kZhCN ? L"组件" : L"Widgets",
                  RectF{list_card.left + 16.0f, list_card.top + 12.0f,
                        list_card.right - 16.0f, list_card.top + 36.0f},
                  section, palette.text);
  ui::TextStyle caption = ui::CaptionStyle(tokens());
  caption.align = ui::TextAlign::kRight;
  canvas.DrawText(Utf8ToUtf16(i18n::F(S::kDeskCount, std::to_string(widget_ids_.size()))),
                  RectF{list_card.left + 16.0f, list_card.top + 14.0f,
                        list_card.right - 16.0f, list_card.top + 34.0f},
                  caption, palette.secondary);

  const float actions_height = 70.0f;
  const RectF rows_area{list_card.left + 8.0f, list_card.top + 42.0f, list_card.right - 22.0f,
                        list_card.bottom - actions_height - 8.0f};
  if (widget_ids_.empty()) {
    ui::TextStyle empty = ui::BodyStyle(tokens());
    empty.wrap = true;
    empty.align = ui::TextAlign::kCenter;
    canvas.DrawText(WF(S::kDeskEmpty),
                    RectF{rows_area.left + 12.0f, rows_area.top + 30.0f,
                          rows_area.right - 12.0f, rows_area.top + 120.0f},
                    empty, palette.secondary);
  } else {
    const float row_height = viewport.Height() < 500.0f ? 48.0f : 54.0f;
    const float visible_height = rows_area.Height();
    const float total_height = static_cast<float>(widget_ids_.size()) * (row_height + 4.0f);
    const float max_list_scroll = std::max(0.0f, total_height - visible_height);
    list_scroll_ = std::clamp(list_scroll_, 0.0f, max_list_scroll);
    canvas.PushClip(rows_area);
    for (size_t i = 0; i < widget_ids_.size(); ++i) {
      const float top = rows_area.top + static_cast<float>(i) * (row_height + 4.0f) - list_scroll_;
      if (top + row_height < rows_area.top || top > rows_area.bottom) continue;
      const config::Widget* widget = nullptr;
      for (const auto& candidate : host_->Config().widgets) {
        if (candidate.id == widget_ids_[i]) {
          widget = &candidate;
          break;
        }
      }
      if (!widget) continue;
      const bool selected = widget->id == selected_widget_id_;
      const RectF row{rows_area.left, top, rows_area.right, top + row_height};
      const bool hover = hover_id_ == kWidgetRowBase + static_cast<int>(i);
      canvas.FillRoundRect(row, 8.0f,
                           selected ? palette.selected
                                    : (hover ? palette.hover : WithAlpha(palette.control, 0.0f)));
      // 选中态保留蓝色描边框，不使用左侧竖线；hover 与键盘焦点独立绘制。
      if (selected) {
        canvas.StrokeRoundRect(row, 8.0f, WithAlpha(palette.accent, 0.85f), 1.5f);
      }
      const RectF icon{row.left + 12.0f, row.Center().y - 14.0f, row.left + 40.0f,
                       row.Center().y + 14.0f};
      canvas.FillRoundRect(icon, 8.0f,
                           selected ? WithAlpha(palette.accent, 0.20f) : palette.control);
      const wchar_t glyph = [&]() {
        switch (widget->type) {
          case config::WidgetType::kNote: return L'\uE70F';
          case config::WidgetType::kTodo: return L'\uE73A';
          case config::WidgetType::kCalendar: return L'\uE787';
          case config::WidgetType::kClock: return L'\uE823';
          case config::WidgetType::kData: return L'\uE9D9';
          case config::WidgetType::kWeather: return L'\uE753';
          default: return L'\uE7C3';
        }
      }();
      canvas.DrawGlyph(glyph, icon, 15.0f, selected ? palette.accent : palette.secondary);
      ui::TextStyle name = ui::BodyStyle(tokens());
      name.weight = selected ? 600 : 400;
      canvas.DrawText(DisplayName(*widget),
                      RectF{row.left + 50.0f, row.top + 8.0f, row.right - 70.0f,
                            row.top + 29.0f},
                      name, palette.text);
      std::wstring detail = TypeLabel(widget->type) + L" · " +
                            MonitorLabel(widget->monitor);
      if (!host_->IsWidgetVisible(widget->id)) detail += L" · " + WF(S::kDeskStatusHidden);
      ui::TextStyle detail_style = ui::CaptionStyle(tokens());
      canvas.DrawText(detail,
                      RectF{row.left + 50.0f, row.top + 28.0f, row.right - 24.0f,
                            row.bottom - 4.0f},
                      detail_style, palette.secondary);
      const bool visible = host_->IsWidgetVisible(widget->id);
      const ui::Color dot = visible ? palette.success : palette.secondary;
      canvas.FillCircle(row.right - 18.0f, row.top + 18.0f, 3.5f, dot);
      AddHit(kWidgetRowBase + static_cast<int>(i), row, DisplayName(*widget), L"listitem");
      focus_order_.push_back(kWidgetRowBase + static_cast<int>(i));
    }
    canvas.PopClip();
    list_extent_ = total_height;
    if (total_height > visible_height) {
      const float fraction = visible_height / total_height;
      list_track_ = RectF{list_card.right - 12.0f, rows_area.top,
                          list_card.right - 6.0f, rows_area.bottom};
      ui::DrawScrollbar(canvas, palette, list_track_,
                        max_list_scroll > 0.0f ? list_scroll_ / max_list_scroll : 0.0f,
                        fraction);
      AddHit(kListScrollTrack, list_track_, WF(S::kCommonScrollBar), L"scrollbar");
    } else {
      list_track_ = RectF{};
    }
  }

  const bool has_selection = HasWidget();
  const float actions_top = list_card.bottom - actions_height + 4.0f;
  const float button_gap = 6.0f;
  const float button_width = (list_card.Width() - 24.0f - button_gap * 2.0f) / 3.0f;
  const struct {
    int id;
    S label;
  } action_buttons[] = {{kBtnShow, S::kBtnShow},   {kBtnHide, S::kBtnHide},
                        {kBtnLocate, S::kBtnLocate}, {kBtnRename, S::kBtnRename},
                        {kBtnDuplicate, S::kBtnDuplicate}, {kBtnRemove, S::kBtnRemove}};
  for (int i = 0; i < 6; ++i) {
    const int row = i / 3;
    const int column = i % 3;
    const RectF button{list_card.left + 12.0f + column * (button_width + button_gap),
                       actions_top + row * 32.0f,
                       list_card.left + 12.0f + column * (button_width + button_gap) +
                           button_width,
                       actions_top + row * 32.0f + 28.0f};
    DrawActionButton(canvas, action_buttons[i].id, button, WF(action_buttons[i].label),
                     action_buttons[i].id == kBtnRemove ? ui::ButtonKind::kDanger
                                                        : ui::ButtonKind::kSecondary,
                     !has_selection);
  }

  const float panel_left = list_card.right + kRowGap;
  const RectF panel{panel_left, viewport.top, viewport.right, viewport.bottom};
  DrawCard(canvas, panel);
  RenderDesktopProperties(canvas, panel);
  return viewport.Height();
}

void ManagementWindow::RenderDesktopProperties(ui::Canvas& canvas, const RectF& panel) {
  const ui::Palette& palette = theme().palette;
  const config::Widget* widget = DraftWidget();
  ui::TextStyle section = ui::SectionStyle(tokens());
  canvas.DrawText(WF(S::kPropPanelTitle),
                  RectF{panel.left + 16.0f, panel.top + 12.0f, panel.right - 16.0f,
                        panel.top + 36.0f},
                  section, palette.text);
  if (!widget) {
    ui::TextStyle hint = ui::BodyStyle(tokens());
    hint.wrap = true;
    hint.align = ui::TextAlign::kCenter;
    canvas.DrawText(WF(S::kDeskSelectHint),
                    RectF{panel.left + 24.0f, panel.top + 80.0f, panel.right - 24.0f,
                          panel.top + 150.0f},
                    hint, palette.secondary);
    return;
  }

  ui::TextStyle label = ui::CaptionStyle(tokens());
  canvas.DrawText(WF(S::kPropName), RectF{panel.left + 16.0f, panel.top + 42.0f,
                                          panel.left + 68.0f, panel.top + 64.0f},
                  label, palette.secondary);
  DrawTextInput(canvas, kNameEdit,
                RectF{panel.left + 70.0f, panel.top + 42.0f, panel.right - 16.0f,
                      panel.top + 72.0f},
                DisplayName(*widget).empty() ? Utf16ToUtf8(DisplayName(*widget))
                                             : Utf16ToUtf8(DisplayName(*widget)),
                false, false, 120, error_field_ == kNameEdit);

  const float tabs_top = panel.top + 82.0f;
  const float gap = 4.0f;
  const bool has_preview = widget::HasSettingsPreview(widget->type);
  const int tab_count = has_preview ? 5 : 6;
  const float tab_width = (panel.Width() - 32.0f - gap * (tab_count - 1)) / tab_count;
  const S tabs[] = {has_preview ? S::kShowcaseSettings : S::kPropContentTab,
                    S::kPropAppearanceTab, S::kPropPositionTab, S::kPropInteractionTab,
                    S::kPropLayerTab, S::kPropParamsTab};
  for (int i = 0; i < tab_count; ++i) {
    const int id = kPropTabBase + i;
    const RectF tab{panel.left + 16.0f + i * (tab_width + gap), tabs_top,
                    panel.left + 16.0f + i * (tab_width + gap) + tab_width,
                    tabs_top + 30.0f};
    ui::ControlState state;
    state.selected = property_tab_ == i;
    state.hover = hover_id_ == id;
    state.pressed = pressed_id_ == id;
    state.focused = focus_id_ == id;
    if (state.selected || state.hover || state.pressed)
      canvas.FillRoundRect(tab,7,state.selected ? palette.selected : state.pressed ? palette.pressed : palette.hover);
    if (state.selected || state.focused)
      canvas.StrokeRoundRect(tab.Inset(.5f),7,state.focused ? palette.focus : palette.accent,1);
    auto tab_style=ui::CaptionStyle(tokens());
    tab_style.align=ui::TextAlign::kCenter;
    tab_style.weight=600;
    const wchar_t* compact[]={L"内容",L"外观",L"位置",L"交互",L"层级",L"参数"};
    const wchar_t* short_en[]={L"Item",L"Style",L"Pos",L"Input",L"Layer",L"More"};
    const auto title=tab_width<84 ? std::wstring(i18n::CurrentLocale()==i18n::Locale::kZhCN ?
        compact[i] : short_en[i]) : WF(tabs[i]);
    if (tab_width<44) tab_style.size=10;
    canvas.DrawText(title,tab,tab_style,state.selected ? palette.text : palette.secondary);
    AddHit(id, tab, WF(tabs[i]), L"tab");
    focus_order_.push_back(id);
  }

  const RectF form{panel.left + 16.0f, tabs_top + 40.0f, panel.right - 26.0f,
                   panel.bottom - 12.0f};
  property_form_ = form;
  canvas.PushClip(form);
  current_clip_ = form;
  float preview_height = 0;
  if (has_preview && property_tab_ == 0 && render_device_) {
    config::Widget preview = *widget;
    if (const WidgetDraft* draft = CurrentDraft()) {
      const auto& fields = widget::Fields(preview.type);
      for (size_t index = 0; index < fields.size(); ++index) {
        const auto value = draft->fields.find(kComponentFieldBase + static_cast<int>(index));
        if (value != draft->fields.end()) {
          widget::SetFieldValue(&preview, fields[index], value->second, nullptr);
        }
      }
    }
    host_->UpdateWidgetPreviewSize(&preview);
    const float width = static_cast<float>(std::max(1.0, preview.width));
    const float height = static_cast<float>(std::max(1.0, preview.height));
    const float scale = std::min({1.0f, form.Width() / width, 116.0f / height});
    const float y = form.top - property_scroll_ + 6.0f;
    const float x = form.left + (form.Width() - width * scale) / 2;
    if (scale > 0 && form.top < y + height * scale && y < form.bottom) {
      const float corner = std::max(ui::kWidgetCornerRadius,
                                    static_cast<float>(host_->Theme().corner_radius));
      canvas.PushRoundClip(RectF{x, y, x + width * scale, y + height * scale}, corner * scale);
      auto* target = canvas.target();
      D2D1::Matrix3x2F original;
      target->GetTransform(&original);
      target->SetTransform(D2D1::Matrix3x2F::Scale(scale, scale) *
                           D2D1::Matrix3x2F::Translation(x, y) * original);
      gfx::ScenePainter painter(*render_device_, target, {},
                                static_cast<float>(GetDpiForWindow(hwnd_)));
      painter.DrawCommands(host_->BuildWidgetPreview(preview), nullptr);
      target->SetTransform(original);
      canvas.PopRoundClip();
    }
    preview_height = height * scale + 18;
    if (widget::CanResetSettings(widget->type)) {
      const float reset_y = y + height * scale + 8;
      DrawActionButton(canvas, kShowcaseDefaults,
                       RectF{form.left, reset_y, form.right, reset_y + 28},
                       WF(S::kShowcaseReset), ui::ButtonKind::kSecondary);
      preview_height += 32;
    }
  }
  const RectF fields{form.left, form.top + preview_height, form.right, form.bottom};
  const float extent = preview_height +
      RenderPropertiesForTab(canvas, fields, property_tab_, *widget);
  current_clip_ = body_rect();
  canvas.PopClip();
  property_extent_ = extent;
  const float max_scroll = std::max(0.0f, extent - form.Height());
  if (property_scroll_ > max_scroll) {
    property_scroll_ = max_scroll;
    if (hwnd_) InvalidateRect(hwnd_, nullptr, FALSE);
  }
  if (extent > form.Height()) {
    property_track_ = RectF{form.right + 4.0f, form.top, form.right + 10.0f, form.bottom};
    ui::DrawScrollbar(canvas, theme().palette, property_track_,
                      property_scroll_ / std::max(1.0f, max_scroll),
                      form.Height() / extent);
    AddHit(kPropertyScrollTrack, property_track_, WF(S::kCommonScrollBar), L"scrollbar");
  } else {
    property_scroll_ = 0.0f;
    property_track_ = RectF{};
  }
}

float ManagementWindow::RenderPropertiesForTab(ui::Canvas& canvas, const RectF& area, int tab,
                                               const config::Widget& widget) {
  const ui::Palette& palette = theme().palette;
  const float row_height = 38.0f;
  float y = area.top - property_scroll_;
  const auto field = [&](const std::wstring& label, int id, const std::string& value,
                         bool multiline = false) {
    ui::TextStyle caption = ui::CaptionStyle(tokens());
    canvas.DrawText(label, RectF{area.left, y + 6.0f, area.left + 88.0f, y + 30.0f}, caption,
                    palette.secondary);
    const float height = multiline ? 88.0f : 32.0f;
    DrawTextInput(canvas, id,
                  RectF{area.left + 92.0f, y, area.right, y + height}, value, multiline, false,
                  0, error_field_ == id);
    y += height + 6.0f;
  };
  const auto two_fields = [&](const std::wstring& left_label, int left_id,
                              const std::string& left_value, const std::wstring& right_label,
                              int right_id, const std::string& right_value) {
    ui::TextStyle caption = ui::CaptionStyle(tokens());
    const float half = (area.Width() - 8.0f) / 2.0f;
    canvas.DrawText(left_label, RectF{area.left, y + 6.0f, area.left + 66.0f, y + 30.0f},
                    caption, palette.secondary);
    DrawTextInput(canvas, left_id,
                  RectF{area.left + 70.0f, y, area.left + half - 4.0f, y + 32.0f},
                  left_value, false, false, 0, error_field_ == left_id);
    canvas.DrawText(right_label,
                    RectF{area.left + half + 4.0f, y + 6.0f, area.left + half + 70.0f,
                          y + 30.0f},
                    caption, palette.secondary);
    DrawTextInput(canvas, right_id,
                  RectF{area.left + half + 74.0f, y, area.right, y + 32.0f}, right_value,
                  false, false, 0, error_field_ == right_id);
    y += row_height;
  };

  switch (tab) {
    case 0: {
      switch (widget.type) {
        case config::WidgetType::kNote: {
          const content::Note* note = host_->Content().FindNote(widget.note_id);
          if (!note) {
            const bool trashed =
                host_->Content().FindTrashEntity("note", widget.note_id) != nullptr;
            const std::wstring message =
                Utf8ToUtf16(i18n::T(trashed ? S::kNoteInTrash : S::kNoteMissingBody));
            ui::TextStyle preview_style = ui::BodyStyle(tokens());
            preview_style.wrap = true;
            preview_style.valign = ui::TextVAlign::kTop;
            canvas.FillRoundRect(RectF{area.left, y, area.right, y + 92.0f}, 8.0f,
                                 palette.control);
            canvas.DrawText(message,
                            RectF{area.left + 10.0f, y + 8.0f, area.right - 10.0f,
                                  y + 84.0f},
                            preview_style, palette.warning);
            y += 100.0f;
            DrawActionButton(canvas, kNoteFix,
                             RectF{area.left, y, area.right, y + 30.0f},
                             WF(trashed ? S::kNoteRestoreAction : S::kNoteCreateNew),
                             ui::ButtonKind::kPrimary);
            y += 38.0f;
            break;
          }
          std::wstring preview = Utf8ToUtf16(note->body);
          if (preview.empty()) preview = WF(S::kPropNotePreviewEmpty);
          ui::TextStyle preview_style = ui::BodyStyle(tokens());
          preview_style.wrap = true;
          preview_style.ellipsis = true;
          preview_style.valign = ui::TextVAlign::kTop;
          canvas.FillRoundRect(RectF{area.left, y, area.right, y + 92.0f}, 8.0f,
                               palette.control);
          canvas.DrawText(preview,
                          RectF{area.left + 10.0f, y + 8.0f, area.right - 10.0f,
                                y + 84.0f},
                          preview_style, palette.secondary);
          y += 100.0f;
          const float note_button = (area.Width() - 8.0f) / 2.0f;
          DrawActionButton(canvas, kNoteEdit,
                           RectF{area.left, y, area.left + note_button, y + 30.0f},
                           WF(S::kPropNoteEdit), ui::ButtonKind::kSecondary);
          DrawActionButton(canvas, kNoteDelete,
                           RectF{area.left + note_button + 8.0f, y, area.right, y + 30.0f},
                           WF(S::kPropNoteDelete), ui::ButtonKind::kDanger);
          y += 38.0f;
          break;
        }
        case config::WidgetType::kTodo: {
          ui::TextStyle caption = ui::CaptionStyle(tokens());
          canvas.DrawText(WF(S::kPropTodoList),
                          RectF{area.left, y + 6.0f, area.left + 88.0f, y + 30.0f}, caption,
                          palette.secondary);
          const content::TaskList* list = host_->Content().FindList(todo_list_value_);
          DrawSelector(canvas, kTodoSelect,
                       RectF{area.left + 92.0f, y, area.right, y + 32.0f},
                       list ? Utf8ToUtf16(list->name) : WF(S::kCommonNone));
          y += row_height;
          if (!list) {
            ui::TextStyle missing = ui::CaptionStyle(tokens());
            missing.wrap = true;
            canvas.DrawText(WF(S::kTodoListMissingHint),
                            RectF{area.left, y, area.right, y + 32.0f}, missing,
                            palette.warning);
            y += 36.0f;
            DrawActionButton(canvas, kTodoFix,
                             RectF{area.left, y, area.right, y + 30.0f},
                             WF(S::kTodoListMissingAction), ui::ButtonKind::kPrimary);
            y += 38.0f;
          }
          const float todo_button = (area.Width() - 12.0f) / 3.0f;
          DrawActionButton(canvas, kTodoNew,
                           RectF{area.left, y, area.left + todo_button, y + 28.0f},
                           WF(S::kBtnNewList), ui::ButtonKind::kSecondary);
          DrawActionButton(canvas, kTodoRename,
                           RectF{area.left + todo_button + 6.0f, y,
                                 area.left + todo_button * 2.0f + 6.0f, y + 28.0f},
                           WF(S::kBtnRename), ui::ButtonKind::kSecondary, !list);
          DrawActionButton(canvas, kTodoDelete,
                           RectF{area.left + todo_button * 2.0f + 12.0f, y, area.right,
                                 y + 28.0f},
                           WF(S::kCommonDelete), ui::ButtonKind::kDanger, !list);
          y += 36.0f;
          DrawToggleRow(canvas, kTodoHideDone,
                        RectF{area.left, y, area.right, y + 52.0f},
                        WF(S::kPropTodoHideDone), L"", widget.hide_done);
          y += 56.0f;
          break;
        }
        case config::WidgetType::kCalendar:
          break;
        case config::WidgetType::kCountdown: {
          field(WF(S::kPropName), kDataTitleEdit, widget.text);
          field(WF(S::kCountdownTarget), kCountdownTargetEdit,
                widget.countdown_target_unix_ms > 0
                    ? FormatLocalDateTimeMs(widget.countdown_target_unix_ms, false)
                    : std::string());
          DrawToggleRow(canvas, kCountdownRemindToggle,
                        RectF{area.left, y, area.right, y + 40.0f},
                        WF(S::kCountdownRemind), L"", widget.countdown_remind);
          y += 44.0f;
          DrawActionButton(canvas, kCountdownReset,
                           RectF{area.left, y, area.left + 160.0f, y + 30.0f},
                           WF(S::kCountdownReset), ui::ButtonKind::kSecondary);
          y += 38.0f;
          ui::TextStyle hint = ui::CaptionStyle(tokens());
          hint.wrap = true;
          canvas.DrawText(WF(S::kCountdownEditHint),
                          RectF{area.left, y, area.right, y + 48.0f}, hint,
                          palette.secondary);
          y += 56.0f;
          break;
        }
        case config::WidgetType::kPomodoro: {
          two_fields(WF(S::kPomodoroFocusMinutes), kPomodoroFocusEdit,
                     std::to_string(widget.pomodoro_focus_minutes),
                     WF(S::kPomodoroShortMinutes), kPomodoroShortEdit,
                     std::to_string(widget.pomodoro_short_minutes));
          two_fields(WF(S::kPomodoroLongMinutes), kPomodoroLongEdit,
                     std::to_string(widget.pomodoro_long_minutes),
                     WF(S::kPomodoroRoundsBeforeLong), kPomodoroRoundsEdit,
                     std::to_string(widget.pomodoro_rounds_before_long));
          DrawToggleRow(canvas, kPomodoroAutoToggle,
                        RectF{area.left, y, area.right, y + 40.0f},
                        WF(S::kPomodoroAutoStart), L"", widget.pomodoro_auto_start);
          y += 44.0f;
          const float pomodoro_button = (area.Width() - 12.0f) / 3.0f;
          DrawActionButton(canvas, kPomodoroToggle,
                           RectF{area.left, y, area.left + pomodoro_button, y + 30.0f},
                           WF(widget.pomodoro_running ? S::kPomodoroPause : S::kPomodoroStart),
                           ui::ButtonKind::kPrimary);
          DrawActionButton(canvas, kPomodoroSkip,
                           RectF{area.left + pomodoro_button + 6.0f, y,
                                 area.left + pomodoro_button * 2.0f + 6.0f, y + 30.0f},
                           WF(S::kPomodoroSkip), ui::ButtonKind::kSecondary);
          DrawActionButton(canvas, kPomodoroReset,
                           RectF{area.left + pomodoro_button * 2.0f + 12.0f, y, area.right,
                                 y + 30.0f},
                           WF(S::kPomodoroReset), ui::ButtonKind::kSecondary);
          y += 38.0f;
          ui::TextStyle phase = ui::CaptionStyle(tokens());
          phase.wrap = true;
          canvas.DrawText(
              Utf8ToUtf16(i18n::F(S::kPomodoroRounds,
                                   std::to_string(widget.pomodoro_completed_rounds + 1))),
              RectF{area.left, y, area.right, y + 28.0f}, phase, palette.secondary);
          y += 36.0f;
          break;
        }
        case config::WidgetType::kQuickLaunch: {
          if (widget.launches.empty()) {
            ui::TextStyle hint = ui::CaptionStyle(tokens());
            hint.wrap = true;
            canvas.DrawText(WF(S::kLaunchEmpty),
                            RectF{area.left, y, area.right, y + 44.0f}, hint,
                            palette.secondary);
            y += 50.0f;
          }
          const float row = 34.0f;
          const float small_button = 40.0f;
          for (size_t index = 0; index < widget.launches.size(); ++index) {
            const auto& item = widget.launches[index];
            const float buttons_width = small_button * 4.0f + 18.0f;
            canvas.DrawText(Utf8ToUtf16(item.name),
                            RectF{area.left, y, std::max(area.left + 20.0f,
                                                        area.right - buttons_width),
                                  y + row},
                            ui::BodyStyle(tokens()), palette.text);
            const int base = static_cast<int>(index);
            DrawActionButton(canvas, kLaunchEditBase + base,
                             RectF{area.right - buttons_width, y,
                                   area.right - buttons_width + small_button, y + 28.0f},
                             WF(S::kLaunchItemEdit), ui::ButtonKind::kSecondary);
            DrawActionButton(canvas, kLaunchDeleteBase + base,
                             RectF{area.right - buttons_width + small_button + 4.0f, y,
                                   area.right - buttons_width + small_button * 2.0f + 4.0f,
                                   y + 28.0f},
                             WF(S::kLaunchItemDelete), ui::ButtonKind::kDanger);
            DrawActionButton(canvas, kLaunchUpBase + base,
                             RectF{area.right - buttons_width + small_button * 2.0f + 8.0f, y,
                                   area.right - buttons_width + small_button * 3.0f + 8.0f,
                                   y + 28.0f},
                             L"↑", ui::ButtonKind::kSecondary);
            DrawActionButton(canvas, kLaunchDownBase + base,
                             RectF{area.right - buttons_width + small_button * 3.0f + 12.0f,
                                   y,
                                   area.right - buttons_width + small_button * 4.0f + 12.0f,
                                   y + 28.0f},
                             L"↓", ui::ButtonKind::kSecondary);
            y += row + 2.0f;
          }
          DrawActionButton(canvas, kLaunchAddItem,
                           RectF{area.left, y, area.left + 170.0f, y + 30.0f},
                           WF(S::kLaunchAdd), ui::ButtonKind::kPrimary);
          y += 38.0f;
          break;
        }
        case config::WidgetType::kAnalogClock:
        case config::WidgetType::kGlass:
        case config::WidgetType::kControlCenter:
          return RenderComponentSettingsPage(canvas, area, widget);
        case config::WidgetType::kClock: {
          const auto face = std::find_if(std::begin(kClockFaces), std::end(kClockFaces),
              [&](const DisplayChoice& choice) { return widget.clock_face == choice.value; });
          canvas.DrawText(WF(S::kClockFace), RectF{area.left, y, area.left + 92, y + 32},
                          ui::CaptionStyle(tokens()), palette.secondary);
          DrawSelector(canvas, kClockFaceSelect, RectF{area.left + 92, y, area.right, y + 32},
                       WF(face == std::end(kClockFaces) ? S::kClockFaceAuto : face->name));
          y += row_height;
          const auto toggle = [&](int id, S label, bool enabled) {
            DrawToggleRow(canvas, id, RectF{area.left, y, area.right, y + 34},
                          WF(label), L"", enabled);
            y += 36;
          };
          const bool analog = widget.clock_face == "analog" ||
              (widget.clock_face == "auto" && widget.span_columns == 1 && widget.span_rows == 1);
          if (analog) {
            toggle(kClockNumbersToggle, S::kClockHideNumbers, widget.clock_hide_numbers);
          } else {
            if (widget.span_rows >= 2 || widget.clock_face == "split") {
              toggle(kDraggable + 100, S::kClockShowDate, widget.clock_show_date);
              toggle(kDraggable + 101, S::kClockShowWeekday, widget.clock_show_weekday);
            }
            toggle(kDraggable + 102, S::kClockUse24h, widget.clock_24h);
          }
          if (analog || (widget.span_rows >= 2 && widget.span_columns >= 2)) {
            toggle(kDraggable + 103, analog ? S::kClockShowSecondHand : S::kClockShowSeconds,
                   widget.clock_show_seconds);
          }
          break;
        }
        case config::WidgetType::kData: {
          field(WF(S::kPropName), kDataTitleEdit, widget.text);
          const auto caption = ui::CaptionStyle(tokens());
          canvas.DrawText(WF(S::kPropAppearance),
                          RectF{area.left, y + 6, area.left + 88, y + 30}, caption,
                          palette.secondary);
          DrawSelector(canvas, kDataLayoutSelect, RectF{area.left + 92, y, area.right, y + 32},
                       WF(widget.data_layout == "detailed" ? S::kDataDetailed : S::kDataCompact));
          y += row_height;
          const std::vector<std::string> rows = widget.rows.empty()
              ? std::vector<std::string>{"cpu.usage", "memory.usage"} : widget.rows;
          canvas.DrawText(WF(S::kDataMetricOrder),
                          RectF{area.left, y, area.right, y + 22}, caption, palette.secondary);
          y += 24;
          for (int index = 0; index < static_cast<int>(rows.size()); ++index) {
            const auto metric = std::find_if(std::begin(kPrimaryMetrics), std::end(kPrimaryMetrics),
                [&](const DisplayChoice& choice) { return rows[index] == choice.value; });
            const auto name = metric == std::end(kPrimaryMetrics) ? Utf8ToUtf16(rows[index])
                                                                 : WF(metric->name);
            canvas.DrawText(std::to_wstring(index + 1) + L". " + name,
                            RectF{area.left, y, area.right - 108, y + 28}, caption, palette.text);
            DrawActionButton(canvas, kDataRowUpBase + index,
                             RectF{area.right - 104, y, area.right - 74, y + 28},
                             L"↑", ui::ButtonKind::kSecondary, index == 0);
            DrawActionButton(canvas, kDataRowDownBase + index,
                             RectF{area.right - 70, y, area.right - 40, y + 28},
                             L"↓", ui::ButtonKind::kSecondary,
                             index + 1 == static_cast<int>(rows.size()));
            DrawActionButton(canvas, kDataRowRemoveBase + index,
                             RectF{area.right - 36, y, area.right, y + 28},
                             WF(S::kCommonDelete), ui::ButtonKind::kSecondary, rows.size() <= 1);
            y += 34;
          }
          const bool available = std::any_of(std::begin(kPrimaryMetrics), std::end(kPrimaryMetrics),
              [&](const DisplayChoice& choice) {
                return std::find(rows.begin(), rows.end(), choice.value) == rows.end();
              });
          DrawActionButton(canvas, kDataMetricSelect, RectF{area.left, y, area.right, y + 30},
                           WF(S::kDataAddMetric), ui::ButtonKind::kSecondary,
                           !available || static_cast<int>(rows.size()) >= kMaxMetricRows);
          y += 36;
          break;
        }
        case config::WidgetType::kText: {
          ui::TextStyle caption = ui::CaptionStyle(tokens());
          canvas.DrawText(WF(S::kPropContent),
                          RectF{area.left, y, area.right, y + 22.0f}, caption,
                          palette.secondary);
          y += 24.0f;
          DrawTextInput(canvas, kContentTextEdit,
                        RectF{area.left, y, area.right, y + 120.0f}, widget.text, true);
          y += 128.0f;
          break;
        }
        case config::WidgetType::kImage:
          field(WF(S::kTypeImage), kImagePathEdit, widget.image);
          break;
        case config::WidgetType::kPlugin:
          canvas.DrawText(WF(S::kTypePlugin) + L": " + Utf8ToUtf16(widget.plugin_id),
                          RectF{area.left, y, area.right, y + 30.0f},
                          ui::BodyStyle(tokens()), palette.secondary);
          y += 38.0f;
          break;
        default:
          return RenderComponentSettingsPage(canvas, area, widget);
      }
      break;
    }
    case 1: {
      // 外观选项独立于材质，切换时不改动绑定的内容。
      using Type = config::WidgetType;
      const bool en = i18n::CurrentLocale() == i18n::Locale::kEnUS;
      const wchar_t* style =
          widget.type == Type::kMedia         ? (en ? L"Vinyl" : L"黑胶唱片")
          : widget.type == Type::kQuickLaunch ? (en ? L"Icon grid" : L"图标宫格")
          : widget.type == Type::kSlideshow   ? (en ? L"Album captions" : L"相册回忆")
          : widget.type == Type::kAnalogClock || widget.type == Type::kClock
              ? (en ? L"Dark analog dial" : L"深色模拟表盘")
          : widget.type == Type::kBattery     ? (en ? L"Ring on large cards" : L"大卡使用电量环")
                                              : nullptr;
      if (style) {
        DrawToggleRow(canvas, kStyleToggle, RectF{area.left, y, area.right, y + 38}, style, L"",
                      widget.alternate_style);
        y += 40;
      }
      field(WF(S::kPropFontFamily), kFontFamilyEdit, widget.font_family);
      field(WF(S::kPropFontSize), kFontSizeEdit,
            widget.font_size > 0 ? FormatDouble(widget.font_size, 2) : std::string());
      field(WF(S::kPropTextColor), kTextColorEdit, widget.text_color);
      if (config::UsesNativeSurface(widget.type)) break;
      field(WF(S::kPropBgColor), kBgColorEdit, widget.background_color);
      field(WF(S::kPropBgOpacity), kBgOpacityEdit,
            widget.background_opacity >= 0 ? FormatDouble(widget.background_opacity, 2)
                                           : std::string());
      break;
    }
    case 2: {
      const auto caption = ui::CaptionStyle(tokens());
      canvas.DrawText(WF(S::kPropMonitor),
                      RectF{area.left, y, area.left + 88, y + 32}, caption, palette.secondary);
      DrawSelector(canvas, kMonitorSelect, RectF{area.left + 92, y, area.right, y + 32},
                   MonitorLabel(widget.screen_id));
      y += row_height;
      canvas.DrawText(WF(S::kGridSpan),
                      RectF{area.left, y, area.left + 88, y + 32}, caption, palette.secondary);
      DrawSelector(canvas, kGridSpanSelect, RectF{area.left + 92, y, area.right, y + 32},
                   std::to_wstring(widget.span_columns) + L" × " +
                   std::to_wstring(widget.span_rows));
      y += row_height;
      two_fields(WF(S::kGridColumn), kGridColumnEdit, std::to_string(widget.grid_column + 1),
                 WF(S::kGridRow), kGridRowEdit, std::to_string(widget.grid_row + 1));
      if (widget.placement == "placed") {
        DrawActionButton(canvas, kLocateProp, RectF{area.left, y, area.right, y + 28},
                         WF(S::kBtnLocate), ui::ButtonKind::kSecondary);
        y += 36;
      }
      break;
    }
    case 3: {
      DrawToggleRow(canvas, kDraggable, RectF{area.left, y, area.right, y + 34.0f},
                    WF(S::kPropDraggable), L"", widget.draggable);
      y += 36.0f;
      DrawToggleRow(canvas, kReadOnly, RectF{area.left, y, area.right, y + 34.0f},
                    WF(S::kPropReadOnly), L"", widget.content_readonly);
      y += 40.0f;
      break;
    }
    case 4: {
      auto text_style = ui::BodyStyle(tokens());
      text_style.wrap = true;
      canvas.DrawText(WF(S::kGridDesktopLayerHint),
                      RectF{area.left, y, area.right, y + 54}, text_style, palette.secondary);
      y += 58;
      break;
    }
    case 5:
      return RenderComponentSettingsPage(canvas, area, widget);
    default: break;
  }
  return y + property_scroll_ - area.top;
}

float ManagementWindow::RenderAddPage(ui::Canvas& canvas, const RectF& viewport, float scroll) {
  const ui::Palette& palette = theme().palette;
  const float width = viewport.Width();
  const float gap = 14.0f;
  const int columns = width >= 760.0f ? 3 : 2;
  const float card_width = (width - gap * (columns - 1)) / columns;
  const float card_height = 184.0f;
  const struct {
    S title;
    S description;
    config::WidgetType type;
    wchar_t glyph;
  } cards[] = {
      {S::kAddNoteTitle, S::kAddNoteDesc, config::WidgetType::kNote, 0xE70F},
      {S::kAddTodoTitle, S::kAddTodoDesc, config::WidgetType::kTodo, 0xE73A},
      {S::kAddCalendarTitle, S::kAddCalendarDesc, config::WidgetType::kCalendar, 0xE787},
      {S::kTypeClock, S::kAddClockDesc, config::WidgetType::kClock, 0xE823},
      {S::kTypeData, S::kAddDataDesc, config::WidgetType::kData, 0xE9D9},
      {S::kTypeCountdown, S::kAddCountdownDesc, config::WidgetType::kCountdown, 0xE916},
      {S::kTypePomodoro, S::kAddPomodoroDesc, config::WidgetType::kPomodoro, 0xE916},
      {S::kTypeQuickLaunch, S::kAddQuickLaunchDesc, config::WidgetType::kQuickLaunch,
       0xE774},
      {S::kAddWeatherTitle, S::kAddWeatherDesc, config::WidgetType::kWeather, 0xE753},
  };
  float y = viewport.top - scroll;
  int index = 0;
  for (const auto& card : cards) {
    const int column = index % columns;
    const int row = index / columns;
    const RectF rect{viewport.left + column * (card_width + gap), y + row * (card_height + gap),
                     viewport.left + column * (card_width + gap) + card_width,
                     y + row * (card_height + gap) + card_height};
    ui::DrawCard(canvas, palette, rect, tokens().radii.card, false);
    const RectF icon{rect.left + 16.0f, rect.top + 16.0f, rect.left + 48.0f,
                     rect.top + 48.0f};
    canvas.FillRoundRect(icon, 10.0f, palette.selected);
    canvas.DrawGlyph(card.glyph, icon, 18.0f, palette.accent);
    ui::TextStyle title = ui::SectionStyle(tokens());
    canvas.DrawText(WF(card.title),
                    RectF{rect.left + 58.0f, rect.top + 16.0f, rect.right - 12.0f,
                          rect.top + 40.0f},
                    title, palette.text);
    ui::TextStyle desc = ui::CaptionStyle(tokens());
    desc.wrap = true;
    desc.valign = ui::TextVAlign::kTop;
    canvas.DrawText(WF(card.description),
                    RectF{rect.left + 16.0f, rect.top + 56.0f, rect.right - 16.0f,
                          rect.top + 118.0f},
                    desc, palette.secondary);
    DrawActionButton(canvas, kAddTypeBase + index,
                     RectF{rect.left + 16.0f, rect.bottom - 46.0f, rect.right - 16.0f,
                           rect.bottom - 16.0f},
                     L"+ " + WF(S::kAddToDesktop), ui::ButtonKind::kPrimary);
    ++index;
  }
  const int rows = (static_cast<int>(sizeof(cards) / sizeof(cards[0])) + columns - 1) / columns;
  y += rows * (card_height + gap) + 4.0f;
  const RectF hint{viewport.left, y, viewport.right, y + 84.0f};
  canvas.FillRoundRect(hint, 10.0f, palette.control);
  ui::TextStyle note = ui::BodyStyle(tokens());
  note.wrap = true;
  canvas.DrawText(WF(S::kAddDeferred),
                  RectF{hint.left + 14.0f, hint.top + 10.0f, hint.right - 14.0f,
                        hint.top + 36.0f},
                  note, palette.text);
  canvas.DrawText(WF(S::kAddCommunityHint),
                  RectF{hint.left + 14.0f, hint.top + 40.0f, hint.right - 14.0f,
                        hint.bottom - 8.0f},
                  ui::CaptionStyle(tokens()), palette.secondary);
  return (y + 84.0f) - viewport.top + scroll;
}

float ManagementWindow::RenderAppearancePage(ui::Canvas& canvas, const RectF& viewport,
                                             float scroll) {
  const ui::Palette& palette = theme().palette;
  float y = viewport.top - scroll;
  const float card_gap = 12.0f;
  ui::TextStyle caption = ui::CaptionStyle(tokens());
  caption.wrap = true;

  // 全局材质：左侧是白底黑字的大底 + 较小的 GlassClone 预览，右侧是模式/模糊/透明度。
  const RectF glass_card{viewport.left, y, viewport.right, y + 206.0f};
  DrawCard(canvas, glass_card);
  DrawSectionTitle(canvas,
                   RectF{glass_card.left + 16.0f, glass_card.top + 12.0f,
                         glass_card.right - 16.0f, glass_card.top + 42.0f},
                   WF(S::kGlassSettingsTitle), L"");
  const float preview_w = std::clamp(glass_card.Width() * 0.34f, 160.0f, 230.0f);
  const float preview_h = 132.0f;
  const RectF preview_rect{glass_card.left + 16.0f, glass_card.top + 50.0f,
                           glass_card.left + 16.0f + preview_w,
                           glass_card.top + 50.0f + preview_h};
  canvas.FillRoundRect(preview_rect, 12.0f, palette.control);
  if (render_device_ && host_) {
    config::Widget style;
    style.type = config::WidgetType::kGlass;
    style.panel = true;
    style.width = preview_w;
    style.height = preview_h;
    style.settings_json = "{}";
    const scene::Scene preview_scene =
        host_->BuildGlassPreview(style, static_cast<int>(preview_w),
                                 static_cast<int>(preview_h));
    canvas.PushRoundClip(preview_rect, 12.0f);
    auto* target = canvas.target();
    D2D1::Matrix3x2F original;
    target->GetTransform(&original);
    target->SetTransform(D2D1::Matrix3x2F::Translation(preview_rect.left, preview_rect.top) *
                         original);
    gfx::ScenePainter painter(*render_device_, target, {},
                              static_cast<float>(GetDpiForWindow(hwnd_)));
    painter.DrawCommands(preview_scene, nullptr);
    target->SetTransform(original);
    canvas.PopRoundClip();
  }

  const config::GlassPreferences& glass = host_->Settings().glass;
  const float controls_left = preview_rect.right + 20.0f;
  const float controls_right = glass_card.right - 16.0f;
  const bool english_material = i18n::CurrentLocale() == i18n::Locale::kEnUS;
  const int glass_mode = glass.mode == "plain" ? 1 : glass.mode == "auto" ? 2 : glass.mode == "solid" ? 3 : 0;
  DrawChoiceRow(canvas, kGlassModeBase,
                RectF{controls_left, glass_card.top + 48.0f, controls_right,
                      glass_card.top + 92.0f},
                WF(S::kGlassMode), {WF(S::kGlassMaterial), WF(S::kGlassPlain),
                    english_material ? L"Auto" : L"\u81ea\u52a8",
                    english_material ? L"Solid" : L"\u5b9e\u8272"}, glass_mode);
  const float blur_pct = static_cast<float>(glass.blur / 48.0);
  canvas.DrawText(WF(S::kGlassBlur),
                  RectF{controls_left, glass_card.top + 102.0f, controls_left + 110.0f,
                        glass_card.top + 124.0f},
                  caption, palette.secondary);
  canvas.DrawText(std::to_wstring(static_cast<int>(std::lround(glass.blur))) + L" DIP",
                  RectF{controls_right - 94.0f, glass_card.top + 102.0f, controls_right,
                        glass_card.top + 124.0f},
                  caption, palette.secondary);
  DrawSlider(canvas, kGlassBlurSlider,
             RectF{controls_left + 112.0f, glass_card.top + 114.0f, controls_right - 100.0f,
                   glass_card.top + 130.0f},
             blur_pct, WF(S::kGlassBlur));
  const float transparency = 1.0f - static_cast<float>(glass.background_opacity);
  canvas.DrawText(WF(S::kGlassTransparency),
                  RectF{controls_left, glass_card.top + 142.0f, controls_left + 126.0f,
                        glass_card.top + 164.0f},
                  caption, palette.secondary);
  canvas.DrawText(std::to_wstring(static_cast<int>(std::lround(transparency * 100.0f))) +
                      L"%",
                  RectF{controls_right - 94.0f, glass_card.top + 142.0f, controls_right,
                        glass_card.top + 164.0f},
                  caption, palette.secondary);
  DrawSlider(canvas, kGlassTransparencySlider,
             RectF{controls_left + 128.0f, glass_card.top + 154.0f, controls_right - 100.0f,
                   glass_card.top + 170.0f},
             transparency, WF(S::kGlassTransparency));
  y += glass_card.Height() + card_gap;

  const RectF theme_card{viewport.left, y, viewport.right, y + 104.0f};
  DrawCard(canvas, theme_card);
  DrawSectionTitle(canvas,
                   RectF{theme_card.left + 16.0f, theme_card.top + 12.0f,
                         theme_card.right - 16.0f, theme_card.top + 56.0f},
                   WFmt(S::kAppearanceTheme, Utf16ToUtf8(ThemeLabel())), L"");
  const int theme_index = host_->Settings().ui_theme == "dark"
                              ? 1
                              : (host_->Settings().ui_theme == "light" ? 2 : 0);
  DrawChoiceRow(canvas, kThemeBase,
                RectF{theme_card.left + 16.0f, theme_card.top + 44.0f,
                      theme_card.right - 16.0f, theme_card.top + 94.0f},
                L"", {WF(S::kThemeSystem), WF(S::kThemeDark), WF(S::kThemeLight)}, theme_index);
  y += theme_card.Height() + card_gap;

  const RectF accent_card{viewport.left, y, viewport.right, y + 110.0f};
  DrawCard(canvas, accent_card);
  ui::TextStyle section = ui::SectionStyle(tokens());
  canvas.DrawText(WF(S::kAppearanceAccent),
                  RectF{accent_card.left + 16.0f, accent_card.top + 12.0f,
                        accent_card.right - 16.0f, accent_card.top + 36.0f},
                  section, palette.text);
  const char* accents[] = {"", "#0A84FF", "#8E5CFF", "#FF4D8D", "#FF9F0A", "#30D158", "#8E8E93"};
  const float swatch_y = accent_card.top + 62.0f;
  for (int i = 0; i < 7; ++i) {
    const float center_x = accent_card.left + 34.0f + i * 38.0f;
    const RectF hit{center_x - 16.0f, swatch_y - 16.0f, center_x + 16.0f, swatch_y + 16.0f};
    ui::Color color;
    if (i == 0) {
      color = palette.secondary;
    } else {
      ui::ParseColor(accents[i], &color);
    }
    const bool selected = host_->Settings().ui_accent == accents[i];
    canvas.FillCircle(center_x, swatch_y, 13.0f, color);
    if (selected) {
      canvas.DrawFocusRing(RectF{center_x - 15.0f, swatch_y - 15.0f, center_x + 15.0f,
                                 swatch_y + 15.0f},
                           15.0f, palette.focus, 2.0f);
      canvas.DrawCheck(RectF{center_x - 5.0f, swatch_y - 5.0f, center_x + 5.0f,
                             swatch_y + 5.0f},
                       palette.white, 1.8f);
    }
    AddHit(kAccentBase + i, hit,
           i == 0 ? WF(S::kAccentSystem) : Utf8ToUtf16(accents[i]), L"radio");
    focus_order_.push_back(kAccentBase + i);
  }
  y += accent_card.Height() + card_gap;

  const bool selected = HasWidget();
  const RectF widget_card{viewport.left, y, viewport.right, y + 286.0f};
  DrawCard(canvas, widget_card);
  DrawSectionTitle(canvas,
                   RectF{widget_card.left + 16.0f, widget_card.top + 12.0f,
                         widget_card.right - 16.0f, widget_card.top + 56.0f},
                   WF(S::kAppearanceWidgetTitle),
                   selected && DraftWidget() ? DisplayName(*DraftWidget())
                                             : WF(S::kAppearanceNoSelection));
  const float control_left = widget_card.left + 16.0f;
  const float control_right = widget_card.right - 16.0f;
  canvas.DrawText(WF(S::kAppearanceOpacity),
                  RectF{control_left, widget_card.top + 64.0f, control_left + 90.0f,
                        widget_card.top + 88.0f},
                  caption, selected ? palette.secondary : palette.disabled);
  canvas.DrawText(std::to_wstring(static_cast<int>(std::lround(opacity_value_ * 100.0f))) +
                      L"%",
                  RectF{control_right - 54.0f, widget_card.top + 64.0f, control_right,
                        widget_card.top + 88.0f},
                  caption, selected ? palette.secondary : palette.disabled);
  const RectF slider_track{control_left + 96.0f, widget_card.top + 76.0f,
                           control_right - 62.0f, widget_card.top + 92.0f};
  if (selected && DraftWidget() && !config::UsesNativeSurface(DraftWidget()->type)) {
    DrawSlider(canvas, kOpacitySlider, slider_track, opacity_value_);
  } else {
    canvas.FillRoundRect(RectF{slider_track.left, slider_track.Center().y - 2.0f,
                               slider_track.right, slider_track.Center().y + 2.0f},
                         2.0f, palette.control);
    canvas.FillCircle(slider_track.left + slider_track.Width() * opacity_value_,
                      slider_track.Center().y, 6.0f, palette.disabled);
  }

  const int scale_index = scale_percent_ == 75 ? 0 : (scale_percent_ == 125 ? 2
                                                       : (scale_percent_ == 150 ? 3 : 1));
  DrawChoiceRow(canvas, kScaleBase,
                RectF{control_left, widget_card.top + 100.0f, control_right,
                      widget_card.top + 148.0f},
                WF(S::kAppearanceScale), {L"75%", L"100%", L"125%", L"150%"}, scale_index,
                !selected);

  canvas.DrawText(WF(S::kAppearanceAlign),
                  RectF{control_left, widget_card.top + 154.0f, control_left + 160.0f,
                        widget_card.top + 178.0f},
                  caption, selected ? palette.secondary : palette.disabled);
  const int anchor = pending_anchor_ >= 0
                         ? pending_anchor_
                         : (selected && DraftWidget()
                                ? static_cast<int>(DraftWidget()->anchor)
                                : 4);
  const float grid_left = control_left + 100.0f;
  for (int row = 0; row < 3; ++row) {
    for (int column = 0; column < 3; ++column) {
      const int index = row * 3 + column;
      const RectF cell{grid_left + column * 28.0f, widget_card.top + 154.0f + row * 24.0f,
                       grid_left + column * 28.0f + 24.0f,
                       widget_card.top + 154.0f + row * 24.0f + 20.0f};
      ui::ControlState state;
      state.selected = index == anchor;
      state.hover = hover_id_ == kAlignBase + index;
      state.disabled = !selected;
      canvas.FillRoundRect(cell, 5.0f,
                           state.selected ? palette.selected
                                          : (state.hover ? palette.hover : palette.control));
      canvas.StrokeRoundRect(cell, 5.0f,
                             state.selected ? palette.accent : palette.divider, 1.0f);
      if (state.selected) {
        canvas.FillCircle(cell.Center().x, cell.Center().y, 3.0f,
                          selected ? palette.accent : palette.disabled);
      }
      AddHit(kAlignBase + index, cell, WF(S::kAppearanceAlign), L"radio", selected, L"",
             !selected);
      if (selected) focus_order_.push_back(kAlignBase + index);
    }
  }
  DrawActionButton(canvas, kAppearanceReset,
                   RectF{control_left, widget_card.top + 232.0f, control_left + 220.0f,
                         widget_card.top + 264.0f},
                   WF(S::kPropResetAppearance), ui::ButtonKind::kSecondary, !selected);
  y += widget_card.Height() + card_gap;

  const RectF layout_card{viewport.left, y, viewport.right, y + 128.0f};
  DrawCard(canvas, layout_card);
  DrawToggleRow(canvas, kEditMode,
                RectF{layout_card.left + 16.0f, layout_card.top + 10.0f,
                      layout_card.right - 16.0f, layout_card.top + 62.0f},
                WF(S::kAppearanceEditMode), WF(S::kEditModeNote), host_->IsEditMode());
  DrawActionButton(canvas, kShowAll,
                   RectF{layout_card.left + 16.0f, layout_card.top + 78.0f,
                         layout_card.left + 164.0f, layout_card.top + 108.0f},
                   WF(S::kAppearanceShowAll), ui::ButtonKind::kSecondary);
  DrawActionButton(canvas, kHideAll,
                   RectF{layout_card.left + 172.0f, layout_card.top + 78.0f,
                         layout_card.left + 320.0f, layout_card.top + 108.0f},
                   WF(S::kAppearanceHideAll), ui::ButtonKind::kSecondary);
  y += layout_card.Height();
  return y - viewport.top + scroll;
}

float ManagementWindow::RenderExtensionsPage(ui::Canvas& canvas, const RectF& viewport,
                                             float scroll) {
  const ui::Palette& palette = theme().palette;
  float y = viewport.top - scroll;
  const auto plugins = host_->Plugins();
  const float row_height = 44.0f;
  const float table_height = 44.0f + std::max(1, static_cast<int>(plugins.size())) * row_height;
  const RectF table{viewport.left, y, viewport.right, y + table_height};
  DrawCard(canvas, table);
  canvas.FillRoundRect(RectF{table.left, table.top, table.right, table.top + 36.0f}, 8.0f,
                       palette.control);
  const float columns[] = {0.36f, 0.16f, 0.20f, 0.28f};
  const S headers[] = {S::kExtColumnsName, S::kExtColumnsVersion, S::kExtColumnsStatus,
                       S::kExtColumnsCapability};
  float x = table.left + 14.0f;
  for (int i = 0; i < 4; ++i) {
    ui::TextStyle head = ui::CaptionStyle(tokens());
    head.weight = 600;
    canvas.DrawText(WF(headers[i]),
                    RectF{x, table.top + 8.0f, x + table.Width() * columns[i] - 8.0f,
                          table.top + 30.0f},
                    head, palette.secondary);
    x += table.Width() * columns[i];
  }
  if (plugins.empty()) {
    ui::TextStyle empty = ui::BodyStyle(tokens());
    empty.align = ui::TextAlign::kCenter;
    canvas.DrawText(WF(S::kExtNone),
                    RectF{table.left, table.top + 50.0f, table.right, table.bottom - 12.0f},
                    empty, palette.secondary);
  } else {
    float row_y = table.top + 38.0f;
    for (const auto& plugin : plugins) {
      ui::TextStyle body = ui::BodyStyle(tokens());
      canvas.DrawText(Utf8ToUtf16(plugin.id),
                      RectF{table.left + 14.0f, row_y + 6.0f,
                            table.left + 14.0f + table.Width() * columns[0] - 8.0f,
                            row_y + 32.0f},
                      body, palette.text);
      canvas.DrawText(Utf8ToUtf16(plugin.version),
                      RectF{table.left + 14.0f + table.Width() * columns[0], row_y + 6.0f,
                            table.left + 14.0f + table.Width() * (columns[0] + columns[1]) - 8.0f,
                            row_y + 32.0f},
                      ui::CaptionStyle(tokens()), palette.secondary);
      const bool ready = plugin.status.find("故障") == std::string::npos &&
                         plugin.status.find("Fault") == std::string::npos &&
                         plugin.status.find("error") == std::string::npos;
      canvas.FillCircle(table.left + 14.0f + table.Width() * (columns[0] + columns[1]) + 8.0f,
                        row_y + 20.0f, 3.5f, ready ? palette.success : palette.error);
      canvas.DrawText(Utf8ToUtf16(plugin.status),
                      RectF{table.left + 14.0f + table.Width() * (columns[0] + columns[1]) + 18.0f,
                            row_y + 6.0f,
                            table.left + 14.0f + table.Width() * (columns[0] + columns[1] + columns[2]) -
                                8.0f,
                            row_y + 32.0f},
                      ui::CaptionStyle(tokens()), palette.secondary);
      canvas.DrawText(Utf8ToUtf16(plugin.capability),
                      RectF{table.left + 14.0f + table.Width() * (columns[0] + columns[1] + columns[2]),
                            row_y + 6.0f, table.right - 14.0f, row_y + 32.0f},
                      ui::CaptionStyle(tokens()), palette.secondary);
      canvas.DrawLine(table.left + 14.0f, row_y + row_height - 1.0f, table.right - 14.0f,
                      row_y + row_height - 1.0f, palette.divider, 1.0f);
      row_y += row_height;
    }
  }
  y += table_height + 12.0f;
  DrawActionButton(canvas, kExtReset,
                   RectF{viewport.left, y, viewport.left + 150.0f, y + 30.0f},
                   WF(S::kExtReset), ui::ButtonKind::kSecondary);
  DrawActionButton(canvas, kExtOpen,
                   RectF{viewport.left + 158.0f, y, viewport.left + 316.0f, y + 30.0f},
                   WF(S::kExtOpenFolder), ui::ButtonKind::kSecondary);
  y += 38.0f;
  return y - viewport.top + scroll;
}

float ManagementWindow::RenderSettingsPage(ui::Canvas& canvas, const RectF& viewport,
                                           float scroll) {
  const ui::Palette& palette = theme().palette;
  float y = viewport.top - scroll;
  const float card_gap=10;
  auto caption=ui::CaptionStyle(tokens());
  caption.size=11.5f;
  caption.wrap=true;
  auto body=ui::BodyStyle(tokens());
  body.size=13;
  body.weight=600;
  const float x=viewport.left+12,right=viewport.right-12;
  const auto divider=[&](float line) { canvas.DrawLine(x,line,right,line,palette.divider,1); };
  constexpr float row_h=44;
  DrawCard(canvas,{viewport.left,y,viewport.right,y+row_h+44});
  const RectF icon{x,y+9,x+26,y+35};
  canvas.FillRoundRect(icon,7,palette.accent);
  canvas.DrawGlyph(0xE768,icon,16,palette.white);
  DrawToggleRow(canvas,kAutostartToggle,{x+30,y+2,right+4,y+row_h},
                WF(S::kSettingsAutostart),L"",host_->Settings().autostart);
  y+=row_h;
  divider(y);
  DrawToggleRow(canvas,kOpenManagerToggle,{x-8,y,right+4,y+44},
                WF(S::kSettingsOpenManager),L"",host_->Settings().open_manager_on_start);
  y+=44+card_gap;
  constexpr float language_h=44;
  DrawCard(canvas,{viewport.left,y,viewport.right,y+language_h+44});
  auto choices=[&](int id,const std::wstring& name,const std::vector<std::wstring>& values,int selected,float h) {
    const float end=right-198;
    canvas.DrawText(name,{x,y,end,y+(h==44 ? h : 27)},body,palette.text);
    DrawChoiceRow(canvas,id,{end+6,y+h/2-16,right,y+h/2+16},L"",values,selected);
  };
  choices(kLangBase,WF(S::kSettingsLanguage),{W(i18n::LocaleNativeName(i18n::Locale::kZhCN)),
          W(i18n::LocaleNativeName(i18n::Locale::kEnUS))},i18n::CurrentLocale()==i18n::Locale::kEnUS ? 1 : 0,language_h);
  y+=language_h;
  divider(y);
  choices(kWeekBase,WF(S::kSettingsWeekStart),{WF(S::kSettingsMonday),WF(S::kSettingsSunday)},
          host_->Settings().week_start==calendar::WeekStart::kSunday ? 1 : 0,44);
  y+=44+card_gap;
  DrawCard(canvas,{viewport.left,y,viewport.right,y+48});
  canvas.DrawText(WF(S::kSettingsSectionAppearance),{x,y,right-134,y+48},body,palette.text);
  DrawActionButton(canvas,kSettingsOpenAppearance,{right-124,y+12,right,y+36},WF(S::kNavAppearance),
                   ui::ButtonKind::kSecondary);
  y+=48+card_gap;

  // 共用操作列右边界，只有数据目录保留第二行。
  const float column=std::min(184.f,(right-x-16)/3);
  auto action=[&](int id,S title,int index) {
    const float end=right-(column+8)*index;
    DrawActionButton(canvas,id,{end-column,y+10,end,y+34},WF(title),ui::ButtonKind::kSecondary);
  };
  constexpr float edit_h=44;
  DrawCard(canvas,{viewport.left,y,viewport.right,y+edit_h+44});
  DrawToggleRow(canvas,kEditMode,{x-8,y,right+4,y+edit_h},
                WF(S::kAppearanceEditMode),L"",host_->IsEditMode());
  y+=edit_h;
  divider(y);
  action(kFindOffscreen,S::kSettingsFindOffscreen,2);
  action(kShowAll,S::kAppearanceShowAll,1);
  action(kHideAll,S::kAppearanceHideAll,0);
  y+=44+card_gap;

  auto group=[&](S title,const std::wstring& detail,bool path=false) {
    auto style=caption;
    style.wrap=!path;
    style.ellipsis=path;
    const float height=path ? 54.f : 40.f;
    DrawCard(canvas,{viewport.left,y,viewport.right,y+height+44});
    canvas.DrawText(WF(title),{x,y+4,right,y+(path?26:36)},body,palette.text);
    if (path) canvas.DrawText(detail,{x,y+24,right,y+height-5},style,palette.secondary);
    y+=height;
    divider(y);
  };
  group(S::kSettingsSectionShortcut,L"");
  canvas.DrawText(WF(S::kSettingsHotkey),{x,y,x+126,y+44},caption,palette.secondary);
  DrawTextInput(canvas,kHotkeyEdit,{x+130,y+7,right-134,y+37},
                pending_hotkey_.empty() ? host_->Settings().edit_shortcut : pending_hotkey_);
  DrawActionButton(canvas,kHotkeyApply,{right-126,y+10,right,y+34},
                   WF(S::kSettingsApplyHotkey),ui::ButtonKind::kPrimary);
  y+=44+card_gap;
  group(S::kSettingsDataDir,Utf8ToUtf16(host_->DataDir()),true);
  action(kOpenData,S::kSettingsOpenData,1);
  action(kOpenConfig,S::kAboutOpenConfig,0);
  y+=44+card_gap;
  group(S::kSettingsSectionExtensionAbout,L"");
  action(kExtReset,S::kExtReset,2);
  action(kExtOpen,S::kExtOpenFolder,1);
  action(kSettingsOpenExtensions,S::kNavExtensions,0);
  y+=44+card_gap;
  group(S::kSettingsSectionAboutDiag,L"");
  action(kCopyDiag,S::kAboutCopyDiag,2);
  action(kExportDiag,S::kAboutExportDiag,1);
  action(kSettingsOpenAbout,S::kMenuAboutDiagnostics,0);
  y+=44;
  return y - viewport.top + scroll;
}

float ManagementWindow::RenderAboutPage(ui::Canvas& canvas, const RectF& viewport,
                                        float scroll) {
  const ui::Palette& palette = theme().palette;
  float y = viewport.top - scroll;
  // 展示项目自己的桌面图标，所有属性均来自当前宿主。
  const float center=viewport.Center().x;
  y+=30;
  canvas.FillRoundRect({center-61,y,center+61,y+84},5,{.035f,.04f,.05f,1});
  canvas.FillRect({center-57,y+4,center+57,y+73},palette.accent);
  for (int i=0;i<4;++i) {
    const float x=center-43+(i%2)*26.f,top=y+14+(i/2)*26.f;
    canvas.FillRoundRect({x,top,x+(i%2 ? 60 : 22),top+22},5,ui::WithAlpha(palette.white,.85f-.13f*i));
  }
  canvas.FillRoundRect({center-62,y+74,center+62,y+85},3,palette.secondary);
  canvas.FillRect({center-8,y+85,center+8,y+97},palette.secondary);
  canvas.FillRoundRect({center-23,y+97,center+23,y+100},1.5f,palette.secondary);
  auto heading=ui::TitleStyle(tokens());
  heading.align=ui::TextAlign::kCenter;
  heading.size=24;
  heading.weight=700;
  canvas.DrawText(L"Desktop Widget",{viewport.left,y+104,viewport.right,y+144},heading,palette.text);
  y+=162;
  const RectF info{viewport.left,y,viewport.right,y+9*37+46};
  DrawCard(canvas,info);
  const struct {
    S label;
    std::string value;
  } rows[] = {
      {S::kAboutVersion, host_->Version()},
      {S::kAboutCommit, host_->Commit()},
      {S::kAboutBuild, host_->BuildType()},
      {S::kAboutOs, host_->OsText()},
      {S::kAboutBackend, backend_name()},
      {S::kAboutTheme, std::string(theme().id)},
      {S::kWallpaperStatus, host_->WallpaperStatus()},
      {S::kAboutDataDir, host_->DataDir()},
      {S::kAboutConfigDir, host_->ConfigDir()},
  };
  float row_y=info.top;
  auto label=ui::BodyStyle(tokens());
  label.size=13;
  auto value=label;
  value.align=ui::TextAlign::kRight;
  value.ellipsis=true;
  for (const auto& row : rows) {
    canvas.DrawText(WF(row.label),{info.left+12,row_y,info.left+158,row_y+37},label,palette.text);
    canvas.DrawText(Utf8ToUtf16(row.value),{info.left+162,row_y,info.right-12,row_y+37},value,palette.secondary);
    row_y+=37;
    canvas.DrawLine(info.left+12,row_y,info.right-12,row_y,palette.divider,1);
  }
  const int ids[]={kCopyDiag,kExportDiag,kOpenConfig};
  const S names[]={S::kAboutCopyDiag,S::kAboutExportDiag,S::kAboutOpenConfig};
  const float stride=std::min(158.f,(info.Width()-16)/3);
  for (int i=0;i<3;++i) {
    const float x=info.right-12-(3-i)*stride+8;
    DrawActionButton(canvas,ids[i],{x,row_y+11,x+stride-8,row_y+35},WF(names[i]),ui::ButtonKind::kSecondary);
  }
  y += info.Height() + 12.0f;

  const auto& trash = host_->Content().trash();
  const float trash_height = 92.0f + static_cast<int>(trash.size()) * 42.0f;
  const RectF trash_card{viewport.left, y, viewport.right, y + trash_height};
  DrawCard(canvas, trash_card);
  DrawSectionTitle(canvas,
                   RectF{trash_card.left + 16.0f, trash_card.top + 10.0f,
                         trash_card.right - 16.0f, trash_card.top + 58.0f},
                   WF(S::kTrashTitle) + L"  " + std::to_wstring(trash.size()), L"");
  float trash_y = trash_card.top + 44.0f;
  if (!trash.empty()) {
    for (size_t i = 0; i < trash.size(); ++i) {
      const auto& entry = trash[i];
      std::wstring kind = entry.kind == "note" ? WF(S::kTypeNote) : WF(S::kTypeTodo);
      canvas.DrawText(L"[" + kind + L"] " + Utf8ToUtf16(entry.title),
                      RectF{trash_card.left + 16.0f, trash_y + 4.0f,
                            trash_card.right - 110.0f, trash_y + 30.0f},
                      ui::BodyStyle(tokens()), palette.text);
      const RectF restore{trash_card.right - 100.0f, trash_y + 2.0f, trash_card.right - 16.0f,
                          trash_y + 30.0f};
      DrawActionButton(canvas, kTrashRowBase + static_cast<int>(i), restore,
                       WF(S::kCommonRestore), ui::ButtonKind::kSecondary);
      canvas.DrawLine(trash_card.left + 16.0f, trash_y + 36.0f, trash_card.right - 16.0f,
                      trash_y + 36.0f, palette.divider, 1.0f);
      trash_y += 42.0f;
    }
  }
  DrawActionButton(canvas, kTrashEmpty,
                   RectF{trash_card.left + 16.0f, trash_card.bottom - 34.0f,
                         trash_card.left + 176.0f, trash_card.bottom - 8.0f},
                   WF(S::kTrashEmpty), ui::ButtonKind::kDanger);
  y += trash_card.Height();
  return y - viewport.top + scroll;
}

void ManagementWindow::SyncNativeEdits() {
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

void ManagementWindow::SelectPopupValue(const std::string& value) {
  const auto callback = popup_.on_select;
  ClosePopup();
  if (callback) callback(value);
  Invalidate();
}

std::wstring ManagementWindow::PopupValue(const PopupState& popup) const {
  if (popup.selected < 0 || popup.selected >= static_cast<int>(popup.entries.size())) return {};
  return popup.entries[static_cast<size_t>(popup.selected)].label;
}

void ManagementWindow::RenderPopup(ui::Canvas& canvas) {
  if (popup_.owner == 0 || popup_.entries.empty()) return;
  const ui::Palette& palette = theme().palette;
  const float width = std::max(180.0f, popup_.anchor.Width());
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
  canvas.StrokeRoundRect(popup_rect_, tokens().radii.menu, palette.border, 1.0f);
  const int visible = static_cast<int>((height - 8.0f) / item_height);
  const int first = std::clamp(static_cast<int>(popup_.scroll / item_height), 0,
                              std::max(0, static_cast<int>(popup_.entries.size()) - visible));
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
                      0.0f, static_cast<float>(visible) / popup_.entries.size());
  }
  current_clip_ = body_rect();
}

void ManagementWindow::UpdateScrollDrag(float y) {
  const auto fraction = [&](const RectF& track) {
    if (track.Height() <= 1.0f) return 0.0f;
    return std::clamp((y - track.top) / track.Height(), 0.0f, 1.0f);
  };
  if (scroll_drag_ == kSidebarTrack) { sidebar_scroll_=fraction(sidebar_track_)*sidebar_max_; }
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
  if (popup_.owner != 0) {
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
      target->id == kGlassTransparencySlider) {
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
    popup_.scroll = std::max(0.0f, popup_.scroll - step);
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
    if (virtual_key == VK_UP || virtual_key == VK_DOWN) {
      const int count = static_cast<int>(popup_.entries.size());
      popup_.hot = std::clamp(popup_.hot + (virtual_key == VK_DOWN ? 1 : -1), 0, count - 1);
      const float visible_top = popup_.scroll / 32.0f;
      if (popup_.hot < static_cast<int>(visible_top)) {
        popup_.scroll = popup_.hot * 32.0f;
      } else if (popup_.hot >= static_cast<int>(visible_top) + 8) {
        popup_.scroll = (popup_.hot - 7) * 32.0f;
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
    if (GetKeyState(VK_CONTROL)&0x8000) SetPage((page_+(reverse ? 8 : 1))%9);
    else FocusNext(reverse);
    return true;
  }
  if (virtual_key == VK_ESCAPE) {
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
  if (host_ && (focus_id_ == kGlassBlurSlider || focus_id_ == kGlassTransparencySlider) &&
      (virtual_key == VK_LEFT || virtual_key == VK_RIGHT)) {
    const float delta = virtual_key == VK_RIGHT ? 0.05f : -0.05f;
    if (focus_id_ == kGlassBlurSlider) {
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
  ClosePopup();
  pressed_id_ = 0;
  focus_id_ = 0;
  scroll_drag_ = 0;
  if (AnyDraftDirty()) {
    const int answer = MessageBoxW(
        hwnd_,
        WF(S::kDraftDiscardText).c_str(), WF(S::kDraftDiscardTitle).c_str(),
        MB_YESNOCANCEL | MB_ICONQUESTION);
    if (answer == IDCANCEL) return true;
    if (answer == IDYES) {
      std::string error;
      if (!CommitAllDrafts(&error)) {
        SetStatusError(error);
        return true;
      }
    } else {
      drafts_.clear();
      dirty_ = false;
      dirty_edits_.clear();
    }
  }
  for (const auto& item : edits_) ShowWindow(item.second, SW_HIDE);
  ShowWindow(hwnd_, SW_HIDE);
  return true;
}

LRESULT ManagementWindow::OnMessage(UINT message, WPARAM wparam, LPARAM lparam) {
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
  if (message == WM_MOVE || message == WM_SHOWWINDOW) {
    if (IsWindowVisible(hwnd_)) SyncNativeEdits();
    return 0;
  }
  return 0;
}

void ManagementWindow::Activate(int id) {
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
    if (widget->rows.empty()) widget->rows = {"cpu.usage", "memory.usage"};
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
  if (id >= kAddTypeBase && id < kAddTypeBase + 9) {
    const config::WidgetType types[] = {config::WidgetType::kNote, config::WidgetType::kTodo,
                                        config::WidgetType::kCalendar,
                                        config::WidgetType::kClock, config::WidgetType::kData,
                                        config::WidgetType::kCountdown,
                                        config::WidgetType::kPomodoro,
                                        config::WidgetType::kQuickLaunch,
                                        config::WidgetType::kWeather};
    AddWidget(types[id - kAddTypeBase]);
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
  if (id >= kScaleBase && id < kScaleBase + 4) {
    config::Widget* widget = DraftWidget();
    if (!widget) return;
    const double scale = static_cast<double>((id == kScaleBase)     ? 75
                                             : (id == kScaleBase + 1) ? 100
                                             : (id == kScaleBase + 2) ? 125
                                                                      : 150) /
                         100.0;
    widget->width = std::clamp(widget->width * scale, 16.0, 4096.0);
    widget->height = std::clamp(widget->height * scale, 16.0, 4096.0);
    MarkDraftDirty();
    Invalidate();
    return;
  }
  if (id >= kAlignBase && id < kAlignBase + 9) {
    config::Widget* widget = DraftWidget();
    if (!widget) return;
    widget->anchor = static_cast<config::Anchor>(id - kAlignBase);
    pending_anchor_ = id - kAlignBase;
    MarkDraftDirty();
    Invalidate();
    return;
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
      if (MessageBoxW(hwnd_, message.c_str(), WF(S::kDlgDeleteTitle).c_str(),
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
          draft->span_columns = span.columns;
          draft->span_rows = span.rows;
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
        entries.push_back({Utf8ToUtf16(list.name), list.id, list.id == todo_list_value_});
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
          ? std::vector<std::string>{"cpu.usage", "memory.usage"} : widget->rows;
      const std::span<const DisplayChoice> choices = clock
          ? std::span<const DisplayChoice>(kClockFaces)
          : std::span<const DisplayChoice>(kPrimaryMetrics);
      std::vector<PopupEntry> entries;
      int selected = 0;
      for (const auto& choice : choices) {
        if (!clock && std::find(rows.begin(), rows.end(), choice.value) != rows.end()) continue;
        const bool active = current == choice.value;
        if (active) selected = static_cast<int>(entries.size());
        entries.push_back({WF(choice.name), choice.value, active});
      }
      OpenPopup(id, RectF{}, entries, selected, [this, clock](const std::string& value) {
        if (config::Widget* draft = DraftWidget()) {
          if (clock) {
            draft->clock_face = value;
          } else {
            if (draft->rows.empty()) draft->rows = {"cpu.usage", "memory.usage"};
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
    case kAutostartToggle: SetAutostart(!host_->Settings().autostart); return;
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
      return fail(kTextColorEdit, "text_color 必须为 #RRGGBB 或 #RRGGBBAA");
    }
    widget.text_color = text;
  }
  if (read_field(kBgColorEdit, &text)) {
    text = Trim(text);
    ui::Color color;
    if (!text.empty() && !ui::ParseColor(text, &color)) {
      return fail(kBgColorEdit, "background_color 必须为 #RRGGBB 或 #RRGGBBAA");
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

  if (const widget::ListSpec* list_spec = widget::List(widget.type)) {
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
            if (value.size() != 5 || value[2] != ':' ||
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
    for (const auto& item : edits_) ShowWindow(item.second, SW_HIDE);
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
  if (MessageBoxW(hwnd_, message.c_str(), WF(S::kDlgDeleteTitle).c_str(),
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
  if (MessageBoxW(hwnd_, message.c_str(), WF(S::kDlgDeleteTitle).c_str(),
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
  if (MessageBoxW(hwnd_, WF(S::kTrashEmptyConfirm).c_str(), WF(S::kDlgDeleteTitle).c_str(),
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
  SetCaptureLayout(width_dip, height_dip);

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

bool ManagementWindow::RunInteractionSelfTest(std::string* error) {
  if (!host_ || !hwnd_) {
    if (error) *error = "management host is not ready";
    return false;
  }
  SetPage(0);
  // 用实际窗口消息验收绿键菜单，随后恢复测试窗口。
  RECT before{},after{},expected{};
  MONITORINFO monitor{};
  monitor.cbSize=sizeof(monitor);
  const int scale=static_cast<int>(dpi());
  if (GetMonitorInfoW(MonitorFromWindow(hwnd_,MONITOR_DEFAULTTONEAREST),&monitor) &&
      ui::TileBounds(monitor.rcWork,0,MulDiv(800,scale,96),MulDiv(560,scale,96),&expected)) {
    GetWindowRect(hwnd_,&before);
    auto point=[&](int x,int y){return MAKELPARAM(MulDiv(x,scale,96),MulDiv(y,scale,96));};
    SendMessageW(hwnd_,WM_MOUSEMOVE,0,point(73,26));
    SendMessageW(hwnd_,WM_TIMER,0x9401,0);
    SendMessageW(hwnd_,WM_MOUSEMOVE,0,point(76,90));
    SendMessageW(hwnd_,WM_LBUTTONDOWN,MK_LBUTTON,point(76,90));
    SendMessageW(hwnd_,WM_LBUTTONUP,0,point(76,90));
    GetWindowRect(hwnd_,&after);
    SetWindowPos(hwnd_,nullptr,before.left,before.top,before.right-before.left,before.bottom-before.top,
                 SWP_NOZORDER|SWP_NOACTIVATE);
    if (!EqualRect(&after,&expected)) {
      if (error) *error="green button did not tile to the left work area";
      return false;
    }
    LogInfo("management.tile.verified",{{"width",std::to_string(after.right-after.left)}});
  }
  past_.clear();
  future_.clear();
  SetPage(1);
  library_search_="天气";
  scroll_[1]=48;
  sidebar_scroll_=92;
  last_focus_=kLibSearchEdit;
  SetPage(1);
  SetPage(5);
  SetPage(4);
  SendMessageW(hwnd_,WM_SYSKEYDOWN,VK_LEFT,1L<<29);
  if (page_!=5 || past_.size()!=2 ||
      !SendMessageW(hwnd_,WM_XBUTTONUP,MAKEWPARAM(0,XBUTTON1),0) ||
      page_!=1 || library_search_!="天气" || scroll_[1]!=48 ||
      sidebar_scroll_!=92 || focus_id_!=kLibSearchEdit || !Travel(true) || page_!=5) {
    if (error) *error="navigation state did not survive history traversal";
    return false;
  }
  SetPage(8);
  if (!future_.empty() || Travel(true)) {
    if (error) *error="forward history survived a branch";
    return false;
  }
  library_search_.clear();
  scroll_[1]=0;
  SetPage(0);
  past_.clear();
  const config::Widget* link = nullptr;
  for (const config::Widget& widget : host_->Config().widgets) {
    if (widget.type == config::WidgetType::kLinks) link = &widget;
  }
  if (!link) {
    std::string add_error;
    if (!host_->AddWidget(config::WidgetType::kLinks, &add_error)) {
      if (error) *error = add_error;
      return false;
    }
    for (const config::Widget& widget : host_->Config().widgets) {
      if (widget.type == config::WidgetType::kLinks) link = &widget;
    }
  }
  if (!link) {
    if (error) *error = "cannot create links widget";
    return false;
  }
  const std::string widget_id = link->id;
  SelectWidget(widget_id);
  FocusContentTab();
  RedrawWindow(hwnd_, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);
  const auto click = [this](int id) {
    const HitTarget* target = nullptr;
    for (const HitTarget& hit : hits_) {
      if (hit.id == id) {
        target = &hit;
        break;
      }
    }
    if (!target) return false;
    const HitTarget* verify = HitTest(target->rect.Center().x, target->rect.Center().y);
    if (!verify || verify->id != id) {
      LogInfo("ui.self_test.hit_mismatch",
              {{"wanted", std::to_string(id)},
               {"actual", verify ? std::to_string(verify->id) : std::string("none")}});
      return false;
    }
    // 命中区域已确认后发送真实鼠标消息，验证“命中 → 按下/抬起 → Activate”整条链路。
    const float scale = static_cast<float>(GetDpiForWindow(hwnd_)) / 96.0f;
    const int x = static_cast<int>(std::lround(target->rect.Center().x * scale));
    const int y = static_cast<int>(std::lround(target->rect.Center().y * scale));
    const LPARAM position = MAKELPARAM(x, y);
    SendMessageW(hwnd_, WM_LBUTTONDOWN, MK_LBUTTON, position);
    SendMessageW(hwnd_, WM_LBUTTONUP, 0, position);
    RedrawWindow(hwnd_, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);
    return true;
  };
  // 功能：演示配置包含真实组件时，从设置控件走到同一份保存配置并重开。
  const auto check_showcase = [&](std::string_view id) {
    if (!host_->Config().FindWidget(std::string(id))) return true;
    SelectWidget(std::string(id));
    FocusContentTab();
    RedrawWindow(hwnd_, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);
    if (id == "demo-clock" || id == "clock") {
      if (!click(kClockFaceSelect)) return false;
      SelectPopupValue("analog");
      RedrawWindow(hwnd_, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);
      if (!click(kClockNumbersToggle)) return false;
    } else if (id == "demo-system" || id == "sysmon") {
      if (!click(kDataRowDownBase)) return false;
    } else {
      if (!click(kComponentFieldBase)) return false;
      SelectPopupValue("plain");
      RedrawWindow(hwnd_, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);
      if (std::any_of(hits_.begin(), hits_.end(),
                      [](const HitTarget& hit) { return hit.id == kComponentFieldBase + 3; })) {
        return false;
      }
    }
    WidgetDraft* staged = CurrentDraft();
    if (!staged || !CommitDraft(*staged, error)) return false;
    SelectWidget(std::string(id));
    const auto* saved = SelectedWidget();
    if (!saved) return false;
    if (id == "demo-clock" || id == "clock") {
      if (saved->clock_face != "analog" || !saved->clock_hide_numbers) return false;
      if (id != "clock") return true;
      // 主程序默认配置验证位置页绑定网格，而不是旧版像素偏移。
      if (!click(kPropTabBase + 2)) return false;
      layout::Metrics metrics;
      const std::string screen = saved->screen_id;
      const auto monitors = window::EnumerateMonitors();
      if (!layout_service::MetricsForScreen(host_->Config(), screen, monitors, &metrics)) return false;
      const auto occupied = layout_service::OccupantsFor(host_->Config(), screen, saved->region_id);
      const auto fit = layout::FirstFit(metrics, occupied, {2, 2});
      if (!fit) return false;
      WidgetDraft* grid_draft = CurrentDraft();
      if (!grid_draft) return false;
      grid_draft->fields[kGridColumnEdit] = std::to_string(fit->column + 1);
      grid_draft->fields[kGridRowEdit] = std::to_string(fit->row + 1);
      if (!CommitDraft(*grid_draft, error)) return false;
      const auto* moved = host_->Config().FindWidget(std::string(id));
      if (!moved || moved->grid_column != fit->column || moved->grid_row != fit->row) return false;
      LogInfo("ui.self_test.grid", {{"widget", std::string(id)}});
      return true;
    }
    if (id == "demo-system" || id == "sysmon") return !saved->rows.empty() && saved->rows[0] == "memory.usage";
    return widget::FieldValue(*saved, widget::Fields(saved->type).front()) == "plain";
  };
  for (const std::string_view id : {"clock", "sysmon", "liquid-glass",
                                   "demo-clock", "demo-system", "demo-glass"}) {
    if (!check_showcase(id)) {
      if (error && error->empty()) *error = "showcase settings failed: " + std::string(id);
      return false;
    }
    if (host_->Config().FindWidget(std::string(id))) {
      LogInfo("ui.self_test.showcase", {{"widget", std::string(id)}});
    }
  }
  SelectWidget(widget_id);
  FocusContentTab();
  RedrawWindow(hwnd_, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);
  const auto item_count = [&]() -> int {
    const config::Widget* current = host_->Config().FindWidget(widget_id);
    if (!current) return -1;
    json::Document document;
    if (!json::Document::Parse(current->settings_json.empty() ? "{}" : current->settings_json,
                               json::Limits{}, &document, nullptr) ||
        !document.root()) {
      return -1;
    }
    const cJSON* items = cJSON_GetObjectItemCaseSensitive(document.root(), "items");
    return items && cJSON_IsArray(items) ? cJSON_GetArraySize(items) : 0;
  };
  if (item_count() != 0) {
    if (error) *error = "links self-test requires an empty list";
    return false;
  }
  if (!click(kListAdd)) {
    if (error) *error = "add-item hit region is missing";
    return false;
  }
  if (item_count() != 1) {
    const config::Widget* current = host_->Config().FindWidget(widget_id);
    LogInfo("ui.self_test.debug",
            {{"draft", CurrentDraft() ? "1" : "0"},
             {"selected", selected_widget_id_},
             {"type", current ? current->type_name : std::string("missing")},
             {"status", page_status_},
             {"status_error", page_status_error_ ? "1" : "0"},
             {"items", std::to_string(item_count())}});
    if (error) *error = "clicking add did not create an item";
    return false;
  }
  if (!click(kListRemoveBase)) {
    if (error) *error = "remove-item hit region is missing";
    return false;
  }
  if (item_count() != 0) {
    if (error) *error = "clicking remove did not delete the item";
    return false;
  }

  // 页面动作回归：屏幕页调整列数并应用，确认按钮确实进入 ManagementHost 写入，
  // 而不是被弹窗/其它 ID 区间提前吞掉。
  if (!host_->Config().screens.empty()) {
    const std::string screen_id = host_->Config().screens.front().id;
    const double original_gap = host_->Config().screens.front().region.gap;
    SetPage(2);
    RedrawWindow(hwnd_, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);
    if (!click(kScreenGapMinus)) {
      if (error) *error = "gap-minus hit region is missing";
      return false;
    }
    if (!click(kScreenApply)) {
      if (error) *error = "screen-apply hit region is missing";
      return false;
    }
    const config::ScreenLayout* screen = host_->Config().FindScreen(screen_id);
    if (!screen || std::fabs(screen->region.gap - (original_gap - 2.0)) > 0.01) {
      LogInfo("ui.self_test.screen_debug",
              {{"screens", std::to_string(host_->Config().screens.size())},
               {"draft_id", screen_draft_id_},
               {"draft_gap", std::to_string(screen_draft_.gap)},
               {"popup", std::to_string(popup_.owner)},
               {"saved_gap", screen ? std::to_string(screen->region.gap)
                                    : std::string("missing")},
               {"status", page_status_}});
      if (error) *error = "screen apply did not persist the new gap";
      return false;
    }
    SetPage(2);
    RedrawWindow(hwnd_, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);
    if (!click(kScreenGapPlus)) {
      if (error) *error = "gap-plus hit region is missing";
      return false;
    }
    if (!click(kScreenApply)) {
      if (error) *error = "screen-apply restore hit region is missing";
      return false;
    }
    screen = host_->Config().FindScreen(screen_id);
    if (!screen || std::fabs(screen->region.gap - original_gap) > 0.01) {
      if (error) *error = "screen apply restore failed";
      return false;
    }
  }

  // 快捷启动行按钮回归：第二行删除必须映射到索引 1，而不是只响应索引 0。
  const config::Widget* launch = nullptr;
  for (const config::Widget& widget : host_->Config().widgets) {
    if (widget.type == config::WidgetType::kQuickLaunch) launch = &widget;
  }
  if (!launch) {
    std::string add_error;
    if (!host_->AddWidget(config::WidgetType::kQuickLaunch, &add_error)) {
      if (error) *error = add_error;
      return false;
    }
    for (const config::Widget& widget : host_->Config().widgets) {
      if (widget.type == config::WidgetType::kQuickLaunch) launch = &widget;
    }
  }
  if (launch) {
    config::Widget updated = *launch;
    updated.launches.clear();
    for (int i = 0; i < 2; ++i) {
      config::LaunchItem item;
      item.id = "self-test-" + std::to_string(i);
      item.name = "Item " + std::to_string(i);
      item.target = "C:\\Windows\\notepad.exe";
      item.kind = "app";
      updated.launches.push_back(item);
    }
    std::string apply_error;
    if (!host_->ApplyWidget(updated, &apply_error)) {
      if (error) *error = apply_error;
      return false;
    }
    SelectWidget(updated.id);
    SetPage(0);
    property_tab_ = 0;
    RedrawWindow(hwnd_, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);
    if (!click(kLaunchDeleteBase + 1)) {
      const config::Widget* current = host_->Config().FindWidget(updated.id);
      std::string ids;
      for (const HitTarget& hit : hits_) {
        if (hit.id >= 780 && hit.id < 910) {
          if (!ids.empty()) ids += ",";
          ids += std::to_string(hit.id);
        }
      }
      LogInfo("ui.self_test.launch_debug",
              {{"launches", std::to_string(current ? current->launches.size() : 0)},
               {"draft_launches",
                std::to_string(DraftWidget() ? DraftWidget()->launches.size() : 0)},
               {"hits", std::to_string(hits_.size())},
               {"ids", ids},
               {"tab", std::to_string(property_tab_)}});
      if (error) *error = "second launch-row delete hit is missing";
      return false;
    }
    if (!click(kDraftApply)) {
      if (error) *error = "apply-properties hit is missing";
      return false;
    }
    const config::Widget* applied = host_->Config().FindWidget(updated.id);
    if (!applied || applied->launches.size() != 1 ||
        applied->launches.front().id != "self-test-0") {
      if (error) *error = "launch-row delete did not remove index 1";
      return false;
    }
  }

  // 组件库首张类型卡的添加按钮回归：必须进入 AddWidgetOnScreen 并增加组件。
  const size_t widgets_before = host_->Config().widgets.size();
  SetPage(1);
  RedrawWindow(hwnd_, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);
  const auto categories = widget::Categories();
  for (int category : {0, 2, -1}) {
    if (!click(kLibCategoryBase + category + 1) || library_category_ != category) {
      if (error) *error = "library category did not change";
      return false;
    }
    RedrawWindow(hwnd_, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);
    if (library_visible_.empty() ||
        (category >= 0 && std::any_of(library_visible_.begin(), library_visible_.end(),
                                     [&](config::WidgetType type) {
                                       const auto* entry = widget::Find(type);
                                       return !entry ||
                                           entry->category != categories[static_cast<size_t>(category)];
                                     }))) {
      if (error) *error = "library result did not follow selected category";
      return false;
    }
  }
  if (!click(kLibTypeBase)) {
    if (error) *error = "library type card hit is missing";
    return false;
  }
  const auto preview_matches = [this](layout::Span expected) {
    const auto it = library_previews_.find(library_visible_.front());
    if (it == library_previews_.end() || !(it->second.first == expected)) return false;
    const auto& sample = it->second.second;
    return sample.width > 0 && sample.height > 0 && !sample.scene.commands.empty() &&
           (expected.columns > expected.rows ? sample.width > sample.height : sample.width == sample.height);
  };
  if (!click(kLibSizeBase + 5) || !preview_matches({4, 2}) ||
      !click(kLibCardSizeBase) || !preview_matches({1, 1}) || !(library_size_ == layout::Span{1, 1}) ||
      !(LibrarySpan(config::WidgetType::kTranslate) == layout::Span{4, 2})) {
    if (error) *error = "library global, card, or fallback size did not synchronize";
    return false;
  }
  if (!click(kLibAdd)) {
    if (error) *error = "library add hit is missing";
    return false;
  }
  if (host_->Config().widgets.size() != widgets_before + 1) {
    if (error) *error = "library add did not create a widget";
    return false;
  }

  const config::Widget& added = host_->Config().widgets.back();
  if (added.span_columns != 1 || added.span_rows != 1) {
    if (error) *error = "library did not place its selected span";
    return false;
  }

  // AI 连接页“新建 → 保存”回归：保存必须真正写入 ai.json 配置。
  if (ai::Service* service = host_->Ai()) {
    const size_t connections_before = service->Config().config().connections.size();
    SetPage(4);
    RedrawWindow(hwnd_, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);
    if (!click(kAiAdd)) {
      if (error) *error = "AI add hit is missing";
      return false;
    }
    scroll_[4] = 10000.0f;
    RedrawWindow(hwnd_, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);
    if (!click(kAiSave)) {
      if (error) *error = "AI save hit is missing";
      return false;
    }
    if (service->Config().config().connections.size() != connections_before + 1) {
      if (error) *error = "AI save did not create a connection";
      return false;
    }
    if (!click(kAiTest)) {
      if (error) *error = "AI test hit is missing";
      return false;
    }
    if (!page_status_error_ || page_status_.empty()) {
      if (error) *error = "AI test without a key did not report an error";
      return false;
    }
  }

  // 配置方案保存/删除回归：保存按钮必须写盘，删除按钮必须移除对应方案。
  const std::vector<SchemeSummary> schemes_before = host_->LayoutSchemes();
  SetPage(6);
  scheme_name_ = "self-test-scheme";
  RedrawWindow(hwnd_, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);
  if (!click(kSchemeSave)) {
    if (error) *error = "scheme save hit is missing";
    return false;
  }
  if (host_->LayoutSchemes().size() != schemes_before.size() + 1) {
    if (error) *error = "scheme save did not create a scheme";
    return false;
  }
  const std::filesystem::path export_path =
      host_->Config().config_dir / L"self-test-scheme-export.json";
  std::string scheme_error;
  if (!host_->ExportLayoutScheme("self-test-scheme", export_path, &scheme_error)) {
    if (error) *error = "scheme export failed: " + scheme_error;
    return false;
  }
  RedrawWindow(hwnd_, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);
  if (!click(kSchemeDeleteBase)) {
    if (error) *error = "scheme delete hit is missing";
    return false;
  }
  if (host_->LayoutSchemes().size() != schemes_before.size()) {
    if (error) *error = "scheme delete did not remove the scheme";
    return false;
  }
  if (!host_->ImportLayoutScheme(export_path, &scheme_error)) {
    if (error) *error = "scheme import failed: " + scheme_error;
    return false;
  }
  if (host_->LayoutSchemes().size() != schemes_before.size() + 1) {
    if (error) *error = "scheme import did not restore the scheme";
    return false;
  }
  host_->DeleteLayoutScheme("self-test-scheme", &scheme_error);
  std::error_code cleanup_error;
  std::filesystem::remove(export_path, cleanup_error);
  return true;
}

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
  library_search_="天气";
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
  } else if (hit.id >= kNavBase && hit.id < kNavBase + 9) {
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
  } else if (hit.id >= kGlassModeBase && hit.id < kGlassModeBase + 4) {
    const auto mode = host_ ? host_->Settings().glass.mode : "auto";
    const int selected = mode == "plain" ? 1 : mode == "auto" ? 2 : mode == "solid" ? 3 : 0;
    node->selected = hit.id - kGlassModeBase == selected;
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
  } else if (hit.id >= kScaleBase && hit.id < kScaleBase + 4) {
    const int scales[] = {75, 100, 125, 150};
    node->selected = scale_percent_ == scales[hit.id - kScaleBase];
  } else if (hit.id >= kAlignBase && hit.id < kAlignBase + 9) {
    const int anchor = pending_anchor_ >= 0 ? pending_anchor_
                                            : (HasWidget() ? static_cast<int>(SelectedWidget()->anchor)
                                                           : 4);
    node->selected = hit.id - kAlignBase == anchor;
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
