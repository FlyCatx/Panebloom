// 页面骨架、导航和交互控件。由管理窗口在 UI 线程绘制，控件与命中区域同帧更新。
#include "workspace/tools/monitor_window.h"
#include <shlwapi.h>
#include "app/manager/management_window.h"
#include "app/manager/management_controls.h"
#include "ui/controls.h"
#include "widget/registry.h"
#include "widget/widget_settings.h"
#include "ui/menu.h"
#include "common/time_util.h"
#include "app/desktop/layout_service.h"
#include "workspace/shared/workspace_rail.h"
#include "widget/usage.h"
#include "widget/content_labels.h"
#include <algorithm>
#include <cmath>

namespace dw::app {
using namespace management_detail;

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
                      S::kNavAdvanced, S::kNavAbout, S::kTypeScreenTime};
  const S subtitles[] = {S::kPageDesktopSubtitle, S::kPageLibrarySubtitle,
                         S::kPageScreensSubtitle, S::kPageGeneralSubtitle,
                         S::kPageServicesSubtitle, S::kPageAppearanceSubtitle,
                         S::kPageSchemesSubtitle, S::kPageAdvancedSubtitle,
                         S::kPageAboutSubtitle,S::kUsageApps};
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
    case 9: {
#include "app/manager/usage_settings.inc"
      break;
    }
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
  [[maybe_unused]] const bool zh=i18n::CurrentLocale()==i18n::Locale::kZhCN;
  PaintRail(canvas,side,theme().dark);
  canvas.PushRoundClip(side,16);
  const float x=side.left+10;
  const RectF search{x,side.top+53,side.right-10,side.top+81};
  canvas.FillRoundRect(search,14,p.control);
  if (focus_id_==kNavSearch) canvas.DrawFocusRing(search,14,p.focus,1);
  canvas.StrokeRoundRect({x+10,search.top+9,x+19,search.top+18},4.5f,p.secondary,1.25f);
  canvas.DrawLine(x+18,search.top+17,x+22,search.top+21,p.secondary,1.25f);
  DrawTextInput(canvas,kNavSearch,{x+20,search.top,search.right-3,search.bottom},nav_filter_,false,false,64);
  auto label=ui::BodyStyle(tokens());
  label.size=13; label.weight=600; label.ellipsis=true;
  if (nav_filter_.empty() && active_edit_id_!=kNavSearch)
    canvas.DrawText(i18n::TW(i18n::S::kUiSearch),{x+29,search.top,search.right-6,search.bottom},label,p.secondary);
  const float top=search.bottom+12;
  canvas.DrawBrand({x+6,top,x+44,top+38});
  canvas.DrawText(WF(S::kBrandName),{x+53,top,side.right-10,top+20},label,p.text);
  auto caption=ui::CaptionStyle(tokens());
  caption.size=11;
  canvas.DrawText(Utf8ToUtf16(host_ ? host_->Version() : ""),
                  {x+53,top+19,side.right-6,top+37},caption,p.secondary);
  const RectF list{x,side.top+149,side.right-6,side.bottom-6};
  const auto categories=widget::Categories();
  const bool library=page_==1 && nav_filter_.empty();
  const float extent=nav_filter_.empty() ? 380.f+(library ? static_cast<float>(categories.size()+1)*28.f+8 : 0) : 0.f;
  sidebar_max_=std::max(0.f,extent-list.Height());
  sidebar_scroll_=std::clamp(sidebar_scroll_,0.f,sidebar_max_);
  float y=list.top-sidebar_scroll_;
  const S items[]={S::kNavDesktop,S::kNavLibrary,S::kNavScreens,S::kNavGeneral,S::kNavServices,
                   S::kNavAppearance,S::kNavSchemes,S::kNavAdvanced,S::kNavAbout,S::kTypeScreenTime,S::kNavEditor};
  const wchar_t icons[]={0xE7F4,0xE8F1,0xE7F8,0xE713,0xE774,0xE790,0xE74E,0xE74C,0xE946,0xE916,0xE70F};
  const ui::Color colors[]={{.02f,.54f,1,1},{.35f,.35f,.88f,1},{.13f,.61f,.87f,1},
    {.52f,.53f,.57f,1},{.12f,.74f,.39f,1},{.73f,.31f,.92f,1},{1,.55f,.08f,1},
    {.26f,.29f,.34f,1},{.03f,.55f,1,1},{.38f,.33f,.92f,1},{.97f,.32f,.29f,1}};
  current_clip_=list;
  canvas.PushClip(list);
  bool found=false;
  for (int i=0;i<11;++i) {
    const auto name=WF(items[i]);
    if (!nav_filter_.empty() && !StrStrIW(name.c_str(),Utf8ToUtf16(nav_filter_).c_str())) continue;
    found=true;
    if ((i==3 || i==10) && nav_filter_.empty()) y+=14;
    const int id=i==10 ? kOpenEditor : NavIdForPage(i);
    const RectF row{x,y,side.right-27,y+32};
    const bool selected=i==page_;
    if (selected || hover_id_==id || pressed_id_==id)
      canvas.FillRoundRect(row,8,selected ? p.accent : pressed_id_==id ? p.pressed : p.hover);
    if (focus_id_==id && !selected) canvas.DrawFocusRing(row.Inset(1),8,p.focus,1);
    const RectF box{x+7,y+6,x+27,y+26};
    canvas.FillRoundRect(box,5,colors[i]);
    canvas.DrawGlyph(icons[i],box,14,p.white);
    canvas.DrawText(name,{x+33,y,row.right-3,y+32},label,selected ? p.white : p.text);
    AddHit(id,row,name,i==10 ? L"button" : L"tab",true,name);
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
  if (!found) canvas.DrawText(i18n::TW(i18n::S::kUiNoMatchingPages),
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
  [[maybe_unused]] const bool zh=i18n::CurrentLocale()==i18n::Locale::kZhCN;
  for (int i=0;i<2;++i) {
    const bool enabled=i ? !future_.empty() : !past_.empty();
    const int id=i ? kForward : kBack;
    const RectF half{x+i*36.5f,8,x+(i+1)*36.5f,44};
    if (enabled && (hover_id_==id || pressed_id_==id))
      canvas.FillRoundRect(half.Inset(2),16,pressed_id_==id ? p.pressed : p.hover);
    if (enabled && focus_id_==id) canvas.DrawFocusRing(half.Inset(2),16,p.focus,1);
    canvas.DrawChevron({half.left+7,13,half.right-7,39},i!=0,enabled ? p.text : ui::WithAlpha(p.text,.31f),1.5f);
    const auto name=i ? (i18n::TW(i18n::S::kUiForward)) : (i18n::TW(i18n::S::kUiBack));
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
  const bool library_error = page_ == 1 && page_status_error_ && !page_status_.empty();
  canvas.DrawText(WF(static_cast<S>(title_id)),{x+85,8,library_error ? x+188 : right-6,44},title,p.text);
  if (library_error) {
    auto hint = ui::CaptionStyle(tokens());
    hint.wrap = true;
    hint.ellipsis = true;
    canvas.DrawText(Utf8ToUtf16(page_status_), {x+192,3,right-4,49}, hint, p.error);
  }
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
  AddHit(id, frame, id==kNavSearch || id==kLibSearchEdit ? (i18n::TW(i18n::S::kUiSearch)) : L"", L"edit", true);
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
  // 拖动与松手时保持相同直径，用颜色区分焦点，避免双环和尺寸跳变。
  canvas.FillCircle(knob_x, bar.Center().y, 6.0f, focus_id_ == id ? palette.focus : palette.accent);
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
    canvas.DrawText(label, RectF{rect.left + 8.f, rect.top, rect.right - 60.0f, rect.bottom},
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
                                     bool disabled, int disabled_index) {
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
    state.disabled = disabled || static_cast<int>(i) == disabled_index;
    state.selected = !state.disabled && static_cast<int>(i) == selected;
    state.hover = hover_id_ == choice_id;
    state.pressed = pressed_id_ == choice_id;
    state.focused = focus_id_ == choice_id;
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
    AddHit(choice_id, item, choices[i], L"radio", !state.disabled, L"", state.disabled);
    if (!state.disabled) focus_order_.push_back(choice_id);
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

}  // namespace dw::app
