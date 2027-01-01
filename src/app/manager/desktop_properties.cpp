// 桌面组件列表、属性及设置选项。由管理窗口在 UI 线程绘制，控件与命中区域同帧更新。
#include "app/manager/management_window.h"
#include "app/manager/management_controls.h"
#include "ui/controls.h"
#include "widget/registry.h"
#include "widget/widget_settings.h"
#include "ui/menu.h"
#include "common/time_util.h"
#include "app/desktop/layout_service.h"
#include "widget/scene_builder.h"
#include "widget/atlas/atlas.h"
#include "widget/content_labels.h"
#include "gfx/scene_painter.h"
#include "ui/bitmap_transfer.h"
#include "ui/calculator_icon.h"
#include "workspace/tools/monitor_window.h"
#include <algorithm>
#include <cmath>

namespace dw::app {
using namespace management_detail;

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
  canvas.DrawText(i18n::TW(i18n::S::kUiWidgets),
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
          case config::WidgetType::kMap: return L'\uE707';
          case config::WidgetType::kStocks: return L'\uE9D9';
          case config::WidgetType::kWeather: return L'\uE753';
          default: return L'\uE7C3';
        }
      }();
      const auto ink=selected?palette.accent:palette.secondary;
      const auto mid=icon.Center();
      if(widget->type==config::WidgetType::kCalculator) {
        ui::DrawCalculatorIcon(canvas,icon,ink);
      } else if (widget->type==config::WidgetType::kStocks) {
        canvas.DrawLine(mid.x-9,mid.y+5,mid.x-3,mid.y-2,ink,1.8f);
        canvas.DrawLine(mid.x-3,mid.y-2,mid.x+2,mid.y+1,ink,1.8f);
        canvas.DrawLine(mid.x+2,mid.y+1,mid.x+9,mid.y-7,ink,1.8f);
      } else if (widget->type==config::WidgetType::kMap) {
        canvas.FillCircle(mid.x,mid.y-3,6,ink);
        canvas.FillCircle(mid.x,mid.y-3,2.5f,palette.card);
        canvas.DrawLine(mid.x,mid.y+3,mid.x,mid.y+9,ink,2);
      } else if (widget->type==config::WidgetType::kSchedule || widget->type==config::WidgetType::kDate) {
        canvas.StrokeRoundRect(icon.Inset(6),3,ink,1.4f);
        canvas.DrawLine(mid.x-8,mid.y-3,mid.x+8,mid.y-3,ink,1.4f);
        canvas.FillCircle(mid.x,mid.y+2,2,ink);
      } else canvas.DrawGlyph(glyph, icon, 15.0f, ink);
      ui::TextStyle name = ui::BodyStyle(tokens());
      name.weight = selected ? 600 : 400;
      canvas.DrawText(DisplayName(*widget),
                      RectF{row.left + 50.0f, row.top + 8.0f, row.right - 70.0f,
                            row.top + 29.0f},
                      name, palette.text);
      std::wstring binding=TypeLabel(widget->type);
      auto& model=atlas::Model();
      if (widget->type==config::WidgetType::kMap && model.maps.contains(widget->id))
        binding=Utf8ToUtf16(model.maps.at(widget->id).place.name);
      if (widget->type==config::WidgetType::kStocks)
        binding=Utf8ToUtf16(widget->alternate_style?model.list:atlas::Name(model.Symbol(widget->id)));
      if (widget->type==config::WidgetType::kWeather) binding=Utf8ToUtf16(widget->weather_location);
      std::wstring detail=binding+L" · "+std::to_wstring(widget->span_columns)+L"×"+
          std::to_wstring(widget->span_rows)+L" · "+MonitorLabel(widget->monitor);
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
    const wchar_t* compact[]={i18n::TW(i18n::S::kPropContentTab),i18n::TW(i18n::S::kSettingsSectionAppearance),i18n::TW(i18n::S::kPropPositionTab),i18n::TW(i18n::S::kPropInteractionTab),i18n::TW(i18n::S::kMenuLayer),i18n::TW(i18n::S::kPropParamsTab)};
    const auto title=tab_width<84 ? std::wstring(compact[i]) : WF(tabs[i]);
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
    if(id==kFontFamilyEdit || id==kFontSizeEdit || id==kTextColorEdit){
      DrawSelector(canvas,id,{area.left+92,y,area.right,y+height},
        value.empty()?(i18n::TW(i18n::S::kUiDefaultValue)):Utf8ToUtf16(value));
      ui::Color swatch;
      if(id==kTextColorEdit && ui::ParseColor(value,&swatch))
        canvas.FillCircle(area.right-43,y+16,8,swatch);
    }else DrawTextInput(canvas, id,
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
                       list ? Utf8ToUtf16(ListLabel(*list)) : WF(S::kCommonNone));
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
              ? widget.MonitorDefaults() : widget.rows;
          canvas.DrawText(WF(S::kDataMetricOrder),
                          RectF{area.left, y, area.right, y + 22}, caption, palette.secondary);
          y += 24;
          for (int index = 0; index < static_cast<int>(rows.size()); ++index) {
            const auto metric = std::find_if(std::begin(kPrimaryMetrics), std::end(kPrimaryMetrics),
                [&](const DisplayChoice& choice) { return rows[index] == choice.value; });
            const auto name = metric == std::end(kPrimaryMetrics) ? Utf8ToUtf16(rows[index])
                                                                 : MetricLabel(*metric);
            canvas.DrawText(std::to_wstring(index + 1) + L". " + name,
                            RectF{area.left, y, area.right - 136, y + 28}, caption, palette.text);
            DrawActionButton(canvas, kDataRowUpBase + index,
                             RectF{area.right - 132, y, area.right - 102, y + 28},
                             L"↑", ui::ButtonKind::kSecondary, index == 0);
            DrawActionButton(canvas, kDataRowDownBase + index,
                             RectF{area.right - 98, y, area.right - 68, y + 28},
                             L"↓", ui::ButtonKind::kSecondary,
                             index + 1 == static_cast<int>(rows.size()));
            DrawActionButton(canvas, kDataRowRemoveBase + index,
                             RectF{area.right - 64, y, area.right, y + 28},
                             WF(S::kCommonDelete), ui::ButtonKind::kSecondary, rows.size() <= 1);
            y += 34;
          }
          const bool available = std::any_of(std::begin(kPrimaryMetrics), std::end(kPrimaryMetrics),
              [&](const DisplayChoice& choice) {
                return std::find(rows.begin(), rows.end(), choice.value) == rows.end();
              });
          DrawActionButton(canvas, kDataMetricSelect, RectF{area.left, y, area.right, y + 30},
                           WF(S::kDataAddMetric), ui::ButtonKind::kSecondary,
                           !available || static_cast<int>(rows.size()) >= (widget.span_columns==2?kMaxMetricRows:widget.span_rows==4?5:4));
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
      [[maybe_unused]] const bool en = i18n::CurrentLocale() == i18n::Locale::kEnUS;
      if (widget.panel) {
        const auto mode=widget.focus_glass?widget.card_style:"color";
        DrawChoiceRow(canvas,kLocalStyleBase,{area.left,y,area.right,y+52},
            i18n::TW(i18n::S::kUiWidgetStyle),
            {i18n::TW(i18n::S::kUiGlobal),i18n::TW(i18n::S::kUiAuto),i18n::TW(i18n::S::kUiColor),i18n::TW(i18n::S::kUiMono)},
            mode=="auto"?1:mode=="color"?2:mode=="mono"?3:0);
        y+=58;
      }
      const wchar_t* style =
          widget.type == Type::kStocks ? (i18n::TW(i18n::S::kUiWatchlist2))
          : widget.type == Type::kMedia         ? (i18n::TW(i18n::S::kUiVinyl))
          : widget.type == Type::kQuickLaunch ? (i18n::TW(i18n::S::kUiIconGrid))
          : widget.type == Type::kSlideshow   ? (i18n::TW(i18n::S::kUiAlbumCaptions))
          : widget.type == Type::kAnalogClock || widget.type == Type::kClock
              ? (i18n::TW(i18n::S::kUiDarkAnalogDial))
          : widget.type == Type::kBattery     ? (i18n::TW(i18n::S::kUiRingOnLargeCards))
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

}  // namespace dw::app
