/*
 * 功能：管理中心的 0.2.0 页面（组件库、屏幕与布局、常规、数据与服务、配置方案、
 * 高级）。页面只读取 host 快照并通过 ManagementHost 提交事务。
 * 所有权：窗口拥有画布与命中表；页面草稿在窗口内，切换页面不丢输入。
 * 线程：只在 UI 线程绘制与响应。
 */
#include <windows.h>
#include <commdlg.h>

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

#include "app/management_window.h"
#include "common/json.h"
#include "common/log.h"
#include "common/strings.h"
#include "cJSON.h"
#include "i18n/localization.h"
#include "layout/grid.h"
#include "gfx/scene_painter.h"
#include "ui/ui_standard.h"
#include "widget/registry.h"
#include "widget/widget_settings.h"

namespace dw::app {
namespace {

using ui::RectF;

constexpr int kLibSearchEdit = 20001;
constexpr int kSchemeNameEdit = 20002;
constexpr int kLibScreen = 20011;
constexpr int kSchemeApplyBase = 20310;
constexpr int kSchemeExportBase = 20350;
constexpr int kSchemeImport = 20370;
constexpr int kScreenSelectBase = 20400;
constexpr int kScreenRowsMinus = 20412;
constexpr int kScreenRowsPlus = 20413;
constexpr int kScreenPitchMinus = 20414;
constexpr int kScreenPitchPlus = 20415;
constexpr int kScreenOriginXMinus = 20418;
constexpr int kScreenOriginXPlus = 20419;
constexpr int kScreenOriginYMinus = 20420;
constexpr int kScreenOriginYPlus = 20421;
constexpr int kScreenReset = 20431;
constexpr int kUnplacedPlaceBase = 20450;
constexpr int kSchemeExportPick = 20369;
constexpr int kServicesOpenAdvanced = 20380;
constexpr int kAiNameEdit = 21001;
constexpr int kAiBaseEdit = 21002;
constexpr int kAiChatEdit = 21003;
constexpr int kAiModelsEdit = 21004;
constexpr int kAiModelEdit = 21005;
constexpr int kAiKeyEdit = 21006;
constexpr int kAiProtocol = 21010;
constexpr int kAiThinking = 21011;
constexpr int kAiDefault = 21022;
constexpr int kAiRowBase = 21100;

std::wstring WF(i18n::S id) { return Utf8ToUtf16(i18n::T(id)); }
std::wstring W(const std::string& text) { return Utf8ToUtf16(text); }

std::string LowerAscii(const std::string& text) {
  std::string result = text;
  for (char& c : result) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  return result;
}

std::string TrimAscii(const std::string& text) {
  size_t start = 0;
  while (start < text.size() && (text[start] == ' ' || text[start] == '\t')) ++start;
  size_t end = text.size();
  while (end > start && (text[end - 1] == ' ' || text[end - 1] == '\t')) --end;
  return text.substr(start, end - start);
}

std::string SizeListText(const widget::WidgetDefinition& definition) {
  std::string text;
  for (const layout::Span& span : definition.spans) {
    if (!text.empty()) text += "  ";
    text += layout::SpanName(span);
  }
  return text;
}

bool SpanSupported(const widget::WidgetDefinition& definition, int columns, int rows) {
  return std::find(definition.spans.begin(), definition.spans.end(),
                   layout::Span{columns, rows}) != definition.spans.end();
}

// 功能：把参数规范值映射为当前语言的显示文本；未知值原样显示，便于诊断。
std::wstring ChoiceText(const widget::Field& field, const std::string& value) {
  if (field.key == std::string("mode")) {
    if (value == "glass") return WF(i18n::S::kGlassMaterial);
    if (value == "plain") return WF(i18n::S::kGlassPlain);
  }
  if (field.key == std::string("fit")) {
    return value == "stretch" ? L"stretch" : L"contain";
  }
  if (field.key == std::string("kind")) {
    if (value == "mute") return WF(i18n::S::kControlMute);
    if (value == "volume") return WF(i18n::S::kControlVolume);
    if (value == "wifi") return L"Wi-Fi";
    if (value == "bluetooth") return L"Bluetooth";
    if (value == "brightness") return WF(i18n::S::kControlBrightness);
  }
  if (field.key == std::string("click")) {
    if (value == "expand") return WF(i18n::S::kAiExpand);
    if (value == "window") return WF(i18n::S::kAiOpenWindow);
  }
  if (field.key == std::string("category")) {
    if (value == "length") return WF(i18n::S::kConverterLength);
    if (value == "weight") return WF(i18n::S::kConverterWeight);
    if (value == "temperature") return WF(i18n::S::kConverterTemperature);
    if (value == "volume") return WF(i18n::S::kConverterVolume);
  }
  return W(value);
}

}  // namespace

float ManagementWindow::RenderComponentSettingsPage(ui::Canvas& canvas, const RectF& area,
                                                    const config::Widget& widget) {
  const ui::Palette& palette = theme().palette;
  if (widget::List(widget.type)) {
    return RenderListSettingsPage(canvas, area, widget);
  }
  if (widget.type == config::WidgetType::kStack ||
      widget.type == config::WidgetType::kGroup) {
    json::Document document;
    cJSON* root = nullptr;
    if (json::Document::Parse(widget.settings_json.empty() ? "{}" : widget.settings_json,
                              json::Limits{}, &document, nullptr) &&
        document.root() && cJSON_IsObject(document.root())) {
      root = document.root();
    }
    const cJSON* children =
        root ? cJSON_GetObjectItemCaseSensitive(root, "children") : nullptr;
    const int count =
        children && cJSON_IsArray(children) ? cJSON_GetArraySize(children) : 0;
    float y = area.top - property_scroll_;
    canvas.DrawText(WF(i18n::S::kContainerChildren) + L" (" + std::to_wstring(count) + L")",
                    RectF{area.left, y, area.right, y + 26.0f},
                    ui::BodyStyle(tokens()), palette.text);
    y += 30.0f;
    if (count == 0) {
      canvas.DrawText(WF(i18n::S::kContainerNoChildren),
                      RectF{area.left, y, area.right, y + 26.0f},
                      ui::CaptionStyle(tokens()), palette.secondary);
      y += 30.0f;
    }
    for (int i = 0; i < count; ++i) {
      const cJSON* child = cJSON_GetArrayItem(children, i);
      const cJSON* type_item =
          child ? cJSON_GetObjectItemCaseSensitive(child, "type") : nullptr;
      const std::string type_name =
          cJSON_IsString(type_item) && type_item->valuestring ? type_item->valuestring : "";
      const widget::WidgetDefinition* definition = widget::FindByName(type_name);
      std::wstring label =
          definition ? WF(definition->name) : WF(i18n::S::kTypeUnknown);
      if (widget.type == config::WidgetType::kGroup) {
        const cJSON* column =
            child ? cJSON_GetObjectItemCaseSensitive(child, "column") : nullptr;
        const cJSON* row = child ? cJSON_GetObjectItemCaseSensitive(child, "row") : nullptr;
        label += L"  " + std::to_wstring(cJSON_IsNumber(column)
                                             ? static_cast<int>(column->valuedouble)
                                             : 0) +
                 L"," + std::to_wstring(cJSON_IsNumber(row)
                                            ? static_cast<int>(row->valuedouble)
                                            : 0);
      }
      const RectF row{area.left, y, area.right, y + 34.0f};
      canvas.DrawText(label, RectF{row.left, row.top + 7.0f, row.right - 84.0f, row.bottom},
                      ui::CaptionStyle(tokens()), palette.text);
      DrawActionButton(canvas, kContainerRemoveBase + i,
                       RectF{row.right - 76.0f, row.top, row.right, row.top + 30.0f},
                       WF(i18n::S::kContainerRemoveChild), ui::ButtonKind::kSecondary);
      y += 38.0f;
    }
    if (count < 8) {
      container_anchor_ = RectF{area.left, y, area.left + 160.0f, y + 32.0f};
      DrawActionButton(canvas, kContainerAdd, container_anchor_,
                       WF(i18n::S::kContainerAddChild), ui::ButtonKind::kSecondary);
      y += 38.0f;
    } else {
      canvas.DrawText(WF(i18n::S::kContainerLimit),
                      RectF{area.left, y, area.right, y + 24.0f},
                      ui::CaptionStyle(tokens()), palette.secondary);
      y += 28.0f;
    }
    return y + property_scroll_ - area.top;
  }
  const std::vector<widget::Field>& fields = widget::Fields(widget.type);
  if (fields.empty()) {
    ui::TextStyle body = ui::BodyStyle(tokens());
    body.wrap = true;
    canvas.DrawText(WF(i18n::S::kParamsNone),
                    RectF{area.left, area.top, area.right, area.top + 40.0f}, body,
                    palette.secondary);
    canvas.DrawText(WF(i18n::S::kParamsRuntimeHint),
                    RectF{area.left, area.top + 44.0f, area.right, area.top + 84.0f},
                    ui::CaptionStyle(tokens()), palette.secondary);
    return 84.0f;
  }
  WidgetDraft* draft = CurrentDraft();
  float y = area.top - property_scroll_;
  const float label_width = 116.0f;
  bool plain = false;
  if (widget.type == config::WidgetType::kGlass) {
    plain = FieldValue(kComponentFieldBase, widget::FieldValue(widget, fields.front())) == "plain";
  }
  for (size_t i = 0; i < fields.size(); ++i) {
    const widget::Field& field = fields[i];
    const std::string_view key = field.key;
    if (plain && key != "mode" && key != "blur" && key != "tint") continue;
    const int id = kComponentFieldBase + static_cast<int>(i);
    std::string value;
    bool have_value = false;
    if (draft) {
      const auto stored = draft->fields.find(id);
      if (stored != draft->fields.end()) {
        value = stored->second;
        have_value = true;
      }
    }
    if (!have_value) value = widget::FieldValue(widget, field);
    if (field.type == widget::FieldType::kBool) {
      DrawToggleRow(canvas, id, RectF{area.left, y, area.right, y + 44.0f},
                    WF(field.label), L"", value == "1");
      y += 50.0f;
      continue;
    }
    canvas.DrawText(WF(field.label),
                    RectF{area.left, y + 7.0f, area.left + label_width - 6.0f, y + 30.0f},
                    ui::CaptionStyle(tokens()), palette.secondary);
    const RectF control{area.left + label_width, y, area.right, y + 34.0f};
    if (field.type == widget::FieldType::kChoice) {
      params_anchor_ = control;
      DrawSelector(canvas, id, control, ChoiceText(field, value));
      y += 42.0f;
      continue;
    }
    DrawTextInput(canvas, id, control, value, false, false, field.maximum_length,
                  error_field_ == id);
    y += 42.0f;
  }
  return y + property_scroll_ - area.top;
}

float ManagementWindow::RenderListSettingsPage(ui::Canvas& canvas, const RectF& area,
                                               const config::Widget& widget) {
  const ui::Palette& palette = theme().palette;
  const widget::ListSpec* spec = widget::List(widget.type);
  if (!spec) return 0.0f;
  json::Document document;
  cJSON* root = nullptr;
  if (json::Document::Parse(widget.settings_json.empty() ? "{}" : widget.settings_json,
                            json::Limits{}, &document, nullptr) &&
      document.root() && cJSON_IsObject(document.root())) {
    root = document.root();
  }
  const cJSON* array =
      root ? cJSON_GetObjectItemCaseSensitive(root, spec->array_key) : nullptr;
  const int count =
      std::min(array && cJSON_IsArray(array) ? cJSON_GetArraySize(array) : 0,
               spec->maximum_items);
  float y = area.top - property_scroll_;
  const float remove_width = 72.0f;
  const float grid_width = area.Width() - remove_width - 8.0f;
  const float column_width =
      spec->fields.empty() ? grid_width : grid_width / spec->fields.size();
  for (size_t column = 0; column < spec->fields.size(); ++column) {
    canvas.DrawText(WF(spec->fields[column].label),
                    RectF{area.left + column * column_width, y,
                          area.left + (column + 1) * column_width - 6.0f, y + 22.0f},
                    ui::CaptionStyle(tokens()), palette.secondary);
  }
  y += 24.0f;
  if (count == 0) {
    canvas.DrawText(WF(i18n::S::kListEmpty),
                    RectF{area.left, y, area.right, y + 28.0f},
                    ui::CaptionStyle(tokens()), palette.secondary);
    y += 32.0f;
  }
  for (int row = 0; row < count; ++row) {
    const cJSON* item = cJSON_GetArrayItem(array, row);
    for (size_t column = 0; column < spec->fields.size(); ++column) {
      const widget::ListField& field = spec->fields[column];
      const cJSON* value =
          item ? cJSON_GetObjectItemCaseSensitive(item, field.key) : nullptr;
      std::string text;
      if (field.numeric && cJSON_IsNumber(value)) {
        text = std::to_string(static_cast<int>(value->valuedouble));
      } else if (!field.numeric && cJSON_IsString(value) && value->valuestring) {
        text = value->valuestring;
      }
      DrawTextInput(canvas, kListEditBase + row * 8 + static_cast<int>(column),
                    RectF{area.left + column * column_width, y,
                          area.left + (column + 1) * column_width - 6.0f, y + 32.0f},
                    text);
    }
    DrawActionButton(canvas, kListRemoveBase + row,
                     RectF{area.right - remove_width, y, area.right, y + 30.0f},
                     WF(i18n::S::kListRemove), ui::ButtonKind::kSecondary);
    y += 38.0f;
  }
  if (count < spec->maximum_items) {
    DrawActionButton(canvas, kListAdd,
                     RectF{area.left, y, area.left + 120.0f, y + 32.0f},
                     WF(i18n::S::kListAdd), ui::ButtonKind::kSecondary);
    y += 38.0f;
  } else {
    canvas.DrawText(WF(i18n::S::kListLimit),
                    RectF{area.left, y, area.right, y + 24.0f},
                    ui::CaptionStyle(tokens()), palette.secondary);
    y += 28.0f;
  }
  return y + property_scroll_ - area.top;
}

bool ManagementWindow::HandleComponentSettingAction(int id) {
  WidgetDraft* draft = CurrentDraft();
  const config::Widget* widget = SelectedWidget();
  if (!draft || !widget) return false;
  const widget::ListSpec* list_spec = widget::List(widget->type);
  if (list_spec && (id == kListAdd || (id >= kListRemoveBase &&
                                      id < kListRemoveBase + 32))) {
    config::Widget updated = *widget;
    json::Document document;
    std::string error;
    if (!json::Document::Parse(updated.settings_json.empty() ? "{}" : updated.settings_json,
                               json::Limits{}, &document, &error) ||
        !document.root() || !cJSON_IsObject(document.root())) {
      SetStatusError(error);
      return true;
    }
    cJSON* root = document.root();
    cJSON* array = cJSON_GetObjectItemCaseSensitive(root, list_spec->array_key);
    if (!array || !cJSON_IsArray(array)) {
      cJSON_DeleteItemFromObjectCaseSensitive(root, list_spec->array_key);
      array = cJSON_AddArrayToObject(root, list_spec->array_key);
    }
    if (id == kListAdd) {
      if (cJSON_GetArraySize(array) >= list_spec->maximum_items) {
        SetStatusError(i18n::T(i18n::S::kListLimit));
        return true;
      }
      cJSON* item = cJSON_CreateObject();
      for (const widget::ListField& field : list_spec->fields) {
        if (field.numeric) {
          cJSON_AddNumberToObject(item, field.key, 1);
        } else {
          cJSON_AddStringToObject(item, field.key, "");
        }
      }
      cJSON_AddItemToArray(array, item);
    } else {
      const int index = id - kListRemoveBase;
      if (index >= cJSON_GetArraySize(array)) return true;
      cJSON_DeleteItemFromArray(array, index);
    }
    updated.settings_json = json::PrintUnformatted(root);
    if (!host_->ApplyWidget(updated, &error)) {
      SetStatusError(error);
      return true;
    }
    SetStatus(WF(i18n::S::kStatusApplied));
    Invalidate();
    return true;
  }
  if (id == kContainerAdd) {
    std::vector<PopupEntry> entries;
    for (const widget::WidgetDefinition& definition : widget::All()) {
      if (definition.type == config::WidgetType::kStack ||
          definition.type == config::WidgetType::kGroup) {
        continue;
      }
      if (!widget::Supports(definition.type, layout::Span{2, 2})) continue;
      entries.push_back({WF(definition.name), definition.type_name, false});
    }
    const std::string container_id = widget->id;
    OpenPopup(id, container_anchor_, std::move(entries), 0,
              [this, container_id](const std::string& type_name) {
                const config::Widget* selected = host_->Config().FindWidget(container_id);
                if (!selected) return;
                config::Widget updated = *selected;
                json::Document document;
                std::string error;
                if (!json::Document::Parse(
                        updated.settings_json.empty() ? "{}" : updated.settings_json,
                        json::Limits{}, &document, &error) ||
                    !document.root() || !cJSON_IsObject(document.root())) {
                  SetStatusError(error);
                  return;
                }
                cJSON* root = document.root();
                cJSON* children = cJSON_GetObjectItemCaseSensitive(root, "children");
                if (!children || !cJSON_IsArray(children)) {
                  cJSON_DeleteItemFromObjectCaseSensitive(root, "children");
                  children = cJSON_AddArrayToObject(root, "children");
                }
                if (cJSON_GetArraySize(children) >= 8) {
                  SetStatusError(i18n::T(i18n::S::kContainerLimit));
                  return;
                }
                cJSON* child = cJSON_CreateObject();
                std::string child_id;
                for (int suffix = cJSON_GetArraySize(children); suffix < 1000; ++suffix) {
                  child_id = container_id + ".child" + std::to_string(suffix);
                  bool taken = false;
                  for (int i = 0; i < cJSON_GetArraySize(children); ++i) {
                    const cJSON* existing = cJSON_GetArrayItem(children, i);
                    const cJSON* existing_id =
                        existing ? cJSON_GetObjectItemCaseSensitive(existing, "id") : nullptr;
                    if (cJSON_IsString(existing_id) && existing_id->valuestring &&
                        child_id == existing_id->valuestring) {
                      taken = true;
                    }
                  }
                  if (!taken) break;
                }
                cJSON_AddStringToObject(child, "id", child_id.c_str());
                cJSON_AddStringToObject(child, "type", type_name.c_str());
                cJSON_AddItemToObject(child, "settings", cJSON_CreateObject());
                if (updated.type == config::WidgetType::kStack) {
                  cJSON_AddNumberToObject(child, "columns", updated.span_columns);
                  cJSON_AddNumberToObject(child, "rows", updated.span_rows);
                }
                if (updated.type == config::WidgetType::kGroup) {
                  bool occupied[4][4] = {};
                  for (int i = 0; i < cJSON_GetArraySize(children); ++i) {
                    const cJSON* item = cJSON_GetArrayItem(children, i);
                    const int column = cJSON_IsNumber(
                                           cJSON_GetObjectItemCaseSensitive(item, "column"))
                                           ? static_cast<int>(
                                                 cJSON_GetObjectItemCaseSensitive(item,
                                                                                 "column")
                                                     ->valuedouble)
                                           : 0;
                    const int row = cJSON_IsNumber(
                                        cJSON_GetObjectItemCaseSensitive(item, "row"))
                                        ? static_cast<int>(
                                              cJSON_GetObjectItemCaseSensitive(item, "row")
                                                  ->valuedouble)
                                        : 0;
                    const int columns = cJSON_IsNumber(
                                            cJSON_GetObjectItemCaseSensitive(item, "columns"))
                                            ? static_cast<int>(
                                                  cJSON_GetObjectItemCaseSensitive(item,
                                                                                  "columns")
                                                      ->valuedouble)
                                            : 2;
                    const int rows =
                        cJSON_IsNumber(cJSON_GetObjectItemCaseSensitive(item, "rows"))
                            ? static_cast<int>(
                                  cJSON_GetObjectItemCaseSensitive(item, "rows")->valuedouble)
                            : 2;
                    for (int r = row; r < row + rows && r < 4; ++r) {
                      for (int c = column; c < column + columns && c < 4; ++c) {
                        if (r >= 0 && c >= 0) occupied[r][c] = true;
                      }
                    }
                  }
                  bool placed = false;
                  for (int r = 0; r + 2 <= 4 && !placed; r += 2) {
                    for (int c = 0; c + 2 <= 4 && !placed; c += 2) {
                      if (occupied[r][c] || occupied[r][c + 1] || occupied[r + 1][c] ||
                          occupied[r + 1][c + 1]) {
                        continue;
                      }
                      cJSON_AddNumberToObject(child, "column", c);
                      cJSON_AddNumberToObject(child, "row", r);
                      cJSON_AddNumberToObject(child, "columns", 2);
                      cJSON_AddNumberToObject(child, "rows", 2);
                      placed = true;
                    }
                  }
                  if (!placed) {
                    cJSON_Delete(child);
                    SetStatusError(i18n::T(i18n::S::kContainerLimit));
                    return;
                  }
                }
                cJSON_AddItemToArray(children, child);
                updated.settings_json = json::PrintUnformatted(root);
                std::string apply_error;
                if (!host_->ApplyWidget(updated, &apply_error)) {
                  SetStatusError(apply_error);
                  return;
                }
                SetStatus(WF(i18n::S::kStatusApplied));
                Invalidate();
              });
    return true;
  }
  if (id >= kContainerRemoveBase && id < kContainerRemoveBase + 32) {
    const int index = id - kContainerRemoveBase;
    const std::string container_id = widget->id;
    const config::Widget* selected = host_->Config().FindWidget(container_id);
    if (!selected) return false;
    config::Widget updated = *selected;
    json::Document document;
    std::string error;
    if (!json::Document::Parse(updated.settings_json.empty() ? "{}" : updated.settings_json,
                               json::Limits{}, &document, &error) ||
        !document.root() || !cJSON_IsObject(document.root())) {
      SetStatusError(error);
      return true;
    }
    cJSON* children = cJSON_GetObjectItemCaseSensitive(document.root(), "children");
    if (!children || !cJSON_IsArray(children) || index >= cJSON_GetArraySize(children)) {
      return true;
    }
    cJSON_DeleteItemFromArray(children, index);
    updated.settings_json = json::PrintUnformatted(document.root());
    if (!host_->ApplyWidget(updated, &error)) {
      SetStatusError(error);
      return true;
    }
    SetStatus(WF(i18n::S::kStatusApplied));
    Invalidate();
    return true;
  }
  const std::vector<widget::Field>& fields = widget::Fields(widget->type);
  const int index = id - kComponentFieldBase;
  if (index < 0 || index >= static_cast<int>(fields.size())) return false;
  const widget::Field& field = fields[static_cast<size_t>(index)];
  if (field.type == widget::FieldType::kBool) {
    std::string value = draft->fields.count(id) ? draft->fields[id]
                                                : widget::FieldValue(*widget, field);
    draft->fields[id] = value == "1" ? "0" : "1";
    MarkDraftDirty();
    Invalidate();
    return true;
  }
  if (field.type == widget::FieldType::kChoice) {
    std::vector<PopupEntry> entries;
    std::string current = draft->fields.count(id) ? draft->fields[id]
                                                  : widget::FieldValue(*widget, field);
    int selected = 0;
    for (int i = 0; i < field.choice_count; ++i) {
      const std::string value = field.choices[i];
      entries.push_back({ChoiceText(field, value), value, value == current});
      if (value == current) selected = i;
    }
    OpenPopup(id, params_anchor_, std::move(entries), selected,
              [this, id](const std::string& value) {
                if (WidgetDraft* active = CurrentDraft()) {
                  active->fields[id] = value;
                  MarkDraftDirty();
                  Invalidate();
                }
              });
    return true;
  }
  return false;
}

float ManagementWindow::RenderLibraryPage(ui::Canvas& canvas, const RectF& viewport,
                                          float scroll) {
  if (!host_) return 0.0f;
  const ui::Palette& palette = theme().palette;
  // 搜索框：原生编辑保证 IME；每帧读取当前文本用于过滤。
  if (edits_.count(kLibSearchEdit) != 0) {
    const std::string typed = TrimAscii(ReadEdit(kLibSearchEdit));
    if (typed != library_search_) {
      library_search_ = typed;
      Invalidate();
    }
  }
  float y = viewport.top - scroll;
  const RectF search_card{viewport.left, y, viewport.right, y + 60.0f};
  DrawCard(canvas, search_card);
  DrawTextInput(canvas, kLibSearchEdit,
                RectF{search_card.left + 14.0f, search_card.top + 14.0f,
                      search_card.right - 14.0f, search_card.top + 46.0f},
                library_search_);
  y += search_card.Height() + 12.0f;

  const std::vector<widget::Category> categories = widget::Categories();
  const std::vector<ScreenView> screens = host_->Screens();
  if (screen_id_.empty()) {
    const ScreenView* preferred = nullptr;
    for (const ScreenView& screen : screens) {
      if (!screen.connected) continue;
      if (!preferred || (screen.primary && !preferred->primary)) preferred = &screen;
    }
    if (preferred) screen_id_ = preferred->id;
  }
  std::wstring screen_value = screen_id_.empty()
                                  ? (screens.empty() ? L"-" : W(screens.front().label))
                                  : W(screen_id_);
  const int category_columns = viewport.Width() >= 520.0f ? 3 : 2;
  const float category_gap = 8.0f;
  const float category_chip_width =
      (viewport.Width() - 28.0f - category_gap * (category_columns - 1)) / category_columns;
  const int category_count = static_cast<int>(categories.size()) + 1;
  const int category_rows = (category_count + category_columns - 1) / category_columns;
  const float category_card_height = 16.0f + category_rows * 36.0f + 10.0f;
  const RectF category_card{viewport.left, y, viewport.right, y + category_card_height};
  DrawCard(canvas, category_card);
  for (int index = 0; index < category_count; ++index) {
    const int column = index % category_columns;
    const int row = index / category_columns;
    const RectF chip{category_card.left + 14.0f + column * (category_chip_width + category_gap),
                     category_card.top + 8.0f + row * 36.0f,
                     category_card.left + 14.0f + column * (category_chip_width + category_gap) +
                         category_chip_width,
                     category_card.top + 38.0f + row * 36.0f};
    const bool all = index == 0;
    const int category_index = index - 1;
    const bool selected = all ? library_category_ < 0 : library_category_ == category_index;
    const std::wstring label = all ? WF(i18n::S::kLibraryAllCategories)
                                   : WF(widget::CategoryLabel(
                                         categories[static_cast<size_t>(category_index)]));
    ui::ControlState state;
    state.selected = selected;
    state.hover = hover_id_ == kLibCategoryBase + index;
    state.pressed = pressed_id_ == kLibCategoryBase + index;
    ui::DrawButton(canvas, palette, chip, label, state, ui::ButtonKind::kSecondary,
                   tokens().radii.control);
    AddHit(kLibCategoryBase + index, chip, label, L"radio");
    focus_order_.push_back(kLibCategoryBase + index);
  }
  y += category_card.Height() + 12.0f;

  const RectF filter_card{viewport.left, y, viewport.right, y + 52.0f};
  DrawCard(canvas, filter_card);
  library_screen_anchor_ = RectF{filter_card.left + 14.0f, filter_card.top + 10.0f,
                                 filter_card.right - 14.0f, filter_card.top + 42.0f};
  DrawSelector(canvas, kLibScreen, library_screen_anchor_, screen_value);
  y += filter_card.Height() + 12.0f;

  // 尺寸选择器：只列出该类型支持的七档；不支持的档位不可添加。
  library_visible_.clear();
  for (const widget::WidgetDefinition& definition : widget::All()) {
    if (library_category_ >= 0 && library_category_ < static_cast<int>(categories.size()) &&
        definition.category != categories[static_cast<size_t>(library_category_)]) {
      continue;
    }
    if (!library_search_.empty()) {
      const std::string needle = LowerAscii(library_search_);
      const std::string name = LowerAscii(i18n::T(definition.name));
      if (LowerAscii(definition.type_name).find(needle) == std::string::npos &&
          name.find(needle) == std::string::npos) {
        continue;
      }
    }
    library_visible_.push_back(definition.type);
  }

  const RectF size_card{viewport.left, y, viewport.right, y + 92.0f};
  DrawCard(canvas, size_card);
  DrawSectionTitle(canvas,
                   RectF{size_card.left + 14.0f, size_card.top + 8.0f,
                         size_card.right - 14.0f, size_card.top + 34.0f},
                   WF(i18n::S::kPropGridSize), L"");
  const layout::Span spans[7] = {{1, 1}, {1, 2}, {2, 1}, {2, 2},
                                 {2, 4}, {4, 2}, {4, 4}};
  const float chip_width = (size_card.Width() - 28.0f - 6 * 6.0f) / 7.0f;
  for (int i = 0; i < 7; ++i) {
    const RectF chip{size_card.left + 14.0f + i * (chip_width + 6.0f),
                     size_card.top + 40.0f,
                     size_card.left + 14.0f + i * (chip_width + 6.0f) + chip_width,
                     size_card.top + 78.0f};
    const bool selected = library_size_columns_ == spans[i].columns &&
                          library_size_rows_ == spans[i].rows;
    ui::ControlState state;
    state.selected = selected;
    state.hover = hover_id_ == kLibSizeBase + i;
    state.pressed = pressed_id_ == kLibSizeBase + i;
    ui::DrawButton(canvas, palette, chip, W(layout::SpanName(spans[i])), state,
                   ui::ButtonKind::kSecondary, tokens().radii.control);
    AddHit(kLibSizeBase + i, chip,
           Utf8ToUtf16(layout::SpanName(spans[i])), L"radio");
  }
  y += size_card.Height() + 12.0f;

  const float gap = 12.0f;
  const int columns = viewport.Width() > 760.0f ? 3 : 2;
  const float card_width = (viewport.Width() - gap * (columns - 1)) / columns;
  const float card_height = 176.0f;
  for (size_t i = 0; i < library_visible_.size(); ++i) {
    const widget::WidgetDefinition* definition = widget::Find(library_visible_[i]);
    if (!definition) continue;
    const int column = static_cast<int>(i) % columns;
    const int row = static_cast<int>(i) / columns;
    const RectF card{viewport.left + column * (card_width + gap),
                     y + row * (card_height + gap),
                     viewport.left + column * (card_width + gap) + card_width,
                     y + row * (card_height + gap) + card_height};
    const bool selected = library_type_ == definition->type;
    DrawCard(canvas, card);
    if (selected) {
      canvas.DrawFocusRing(card, tokens().radii.card, palette.focus, 2.0f);
    }
    ui::TextStyle title = ui::SectionStyle(tokens());
    title.weight = 600;
    canvas.DrawText(Utf8ToUtf16(i18n::T(definition->name)),
                    RectF{card.left + 12.0f, card.top + 10.0f, card.right - 12.0f,
                          card.top + 34.0f},
                    title, palette.text);
    const bool supported = SpanSupported(*definition, library_size_columns_,
                                         library_size_rows_);
    if (selected && supported) {
      canvas.DrawText(WF(i18n::S::kLibraryPreview),
                      RectF{card.left + card.Width() * 0.56f, card.top + 10, card.right - 8, card.top + 34},
                      ui::CaptionStyle(tokens()), palette.secondary);
    }
    if (selected && supported && render_device_ &&
        card.top < viewport.bottom && card.bottom > viewport.top) {
      const auto preview = host_->BuildLibraryPreview(definition->type, screen_id_,
          {library_size_columns_, library_size_rows_});
      if (preview.width > 0 && preview.height > 0) {
        const float width = static_cast<float>(preview.width);
        const float height = static_cast<float>(preview.height);
        const float scale = std::min({1.0f, (card.Width() - 24) / width, 100.0f / height});
        if (scale > 0) {
          const float x = card.left + (card.Width() - width * scale) / 2;
          const float top = card.top + 36 + (100 - height * scale) / 2;
          auto* target = canvas.target();
          D2D1::Matrix3x2F original;
          target->GetTransform(&original);
          canvas.PushRoundClip({x, top, x + width * scale, top + height * scale},
                              ui::kWidgetCornerRadius * scale);
          target->SetTransform(D2D1::Matrix3x2F::Scale(scale, scale) *
                               D2D1::Matrix3x2F::Translation(x, top) * original);
          gfx::ScenePainter painter(*render_device_, target, {},
                                    static_cast<float>(GetDpiForWindow(hwnd_)));
          painter.DrawCommands(preview.scene, nullptr);
          target->SetTransform(original);
          canvas.PopRoundClip();
        }
      }
    } else {
      canvas.DrawText(W(SizeListText(*definition)),
                      RectF{card.left + 12.0f, card.top + 54.0f, card.right - 12.0f,
                            card.top + 96.0f},
                      ui::CaptionStyle(tokens()), palette.secondary);
    }
    const std::wstring size_label =
        std::to_wstring(library_size_columns_) + L"×" + std::to_wstring(library_size_rows_);
    AddHit(kLibTypeBase + static_cast<int>(i), card,
           Utf8ToUtf16(i18n::T(definition->name)), L"button");
    DrawActionButton(canvas, kLibAdd + static_cast<int>(i),
                     RectF{card.left + 12.0f, card.bottom - 34.0f, card.right - 12.0f,
                           card.bottom - 8.0f},
                     (supported ? L"+ " + WF(i18n::S::kLibraryAddHere) + L"  " + size_label
                                : WF(i18n::S::kSizeNotSupported)),
                     supported ? ui::ButtonKind::kPrimary : ui::ButtonKind::kSecondary,
                     !supported);
  }
  const int rows = library_visible_.empty()
                       ? 0
                       : (static_cast<int>(library_visible_.size()) + columns - 1) / columns;
  y += static_cast<float>(rows) * (card_height + gap);
  if (library_visible_.empty()) {
    canvas.DrawText(WF(i18n::S::kCommonNoItems),
                    RectF{viewport.left, y, viewport.right, y + 60.0f},
                    ui::BodyStyle(tokens()), palette.secondary);
    y += 60.0f;
  }
  if (!page_status_.empty()) {
    canvas.DrawText(W(page_status_),
                    RectF{viewport.left, y, viewport.right, y + 24.0f},
                    ui::CaptionStyle(tokens()),
                    page_status_error_ ? palette.error : palette.success);
    y += 28.0f;
  }
  return y - viewport.top + scroll;
}

float ManagementWindow::RenderScreensPage(ui::Canvas& canvas, const RectF& viewport,
                                          float scroll) {
  if (!host_) return 0.0f;
  const ui::Palette& palette = theme().palette;
  const std::vector<ScreenView> screens = host_->Screens();
  if (screens.empty()) {
    canvas.DrawText(WF(i18n::S::kCommonUnavailable),
                    RectF{viewport.left, viewport.top, viewport.right, viewport.top + 40.0f},
                    ui::BodyStyle(tokens()), palette.secondary);
    return 40.0f;
  }
  selected_screen_ = std::clamp(selected_screen_, 0, static_cast<int>(screens.size()) - 1);
  if (!screens[static_cast<size_t>(selected_screen_)].connected) {
    for (size_t i = 0; i < screens.size(); ++i) {
      if (screens[i].connected) {
        selected_screen_ = static_cast<int>(i);
        break;
      }
    }
  }
  const ScreenView& selected = screens[static_cast<size_t>(selected_screen_)];
  if (screen_draft_id_ != selected.id) {
    screen_draft_id_ = selected.id;
    if (const config::ScreenLayout* layout = host_->Config().FindScreen(selected.id)) {
      screen_draft_ = layout->region;
    } else {
      screen_draft_ = host_->DefaultScreenRegion(selected.id);
    }
  }
  float y = viewport.top - scroll;
  const RectF list_card{viewport.left, y, viewport.right, y + 44.0f * screens.size() + 12.0f};
  DrawCard(canvas, list_card);
  for (size_t i = 0; i < screens.size(); ++i) {
    const RectF row{list_card.left + 8.0f, list_card.top + 6.0f + i * 44.0f,
                    list_card.right - 8.0f, list_card.top + 44.0f + i * 44.0f};
    ui::ControlState state;
    state.selected = static_cast<int>(i) == selected_screen_;
    state.hover = hover_id_ == kScreenSelectBase + static_cast<int>(i);
    ui::DrawButton(canvas, palette, row, W(screens[i].label), state,
                   ui::ButtonKind::kSecondary, tokens().radii.control);
    AddHit(kScreenSelectBase + static_cast<int>(i), row, W(screens[i].label), L"radio");
  }
  y += list_card.Height() + 12.0f;

  const RectF editor{viewport.left, y, viewport.right, y + 350.0f};
  DrawCard(canvas, editor);
  DrawSectionTitle(canvas,
                   RectF{editor.left + 16.0f, editor.top + 8.0f, editor.right - 16.0f,
                         editor.top + 30.0f},
                   WF(i18n::S::kLayoutRegion), L"");
  ui::TextStyle caption = ui::CaptionStyle(tokens());
  canvas.DrawText(W(selected.label),
                  RectF{editor.left + 16.0f, editor.top + 34.0f, editor.right - 16.0f,
                        editor.top + 54.0f},
                  caption, palette.secondary);
  canvas.DrawText(W(std::string(i18n::T(i18n::S::kLayoutCells)) + ": " +
                    std::to_string(selected.effective_columns) + " × " +
                    std::to_string(selected.effective_rows) + "   " +
                    std::to_string(static_cast<int>(std::lround(selected.pitch_dip))) +
                    " DIP"),
                  RectF{editor.left + 16.0f, editor.top + 54.0f, editor.right - 16.0f,
                        editor.top + 72.0f},
                  caption, palette.secondary);

  struct Stepper {
    int minus;
    int plus;
    const char* label;
    std::wstring value;
  };
  const std::vector<Stepper> steppers = {
      {kScreenColumnsMinus, kScreenColumnsPlus, "列数", std::to_wstring(screen_draft_.columns)},
      {kScreenRowsMinus, kScreenRowsPlus, "行数", std::to_wstring(screen_draft_.rows)},
      {kScreenPitchMinus, kScreenPitchPlus, "节距",
       std::to_wstring(static_cast<int>(std::lround(screen_draft_.pitch * 1000.0)))},
      {kScreenGapMinus, kScreenGapPlus, "间距",
       std::to_wstring(static_cast<int>(std::lround(screen_draft_.gap)))},
      {kScreenOriginXMinus, kScreenOriginXPlus, "水平起点",
       std::to_wstring(static_cast<int>(std::lround(screen_draft_.origin_x * 100.0)))},
      {kScreenOriginYMinus, kScreenOriginYPlus, "垂直起点",
       std::to_wstring(static_cast<int>(std::lround(screen_draft_.origin_y * 100.0)))},
  };
  float row_y = editor.top + 80.0f;
  for (const Stepper& stepper : steppers) {
    const RectF minus{editor.left + 16.0f, row_y, editor.left + 44.0f, row_y + 28.0f};
    const RectF plus{editor.left + 190.0f, row_y, editor.left + 218.0f, row_y + 28.0f};
    DrawActionButton(canvas, stepper.minus, minus, L"−", ui::ButtonKind::kSecondary);
    DrawActionButton(canvas, stepper.plus, plus, L"+", ui::ButtonKind::kSecondary);
    canvas.DrawText(W(stepper.label),
                    RectF{editor.left + 52.0f, row_y + 4.0f, editor.left + 130.0f,
                          row_y + 24.0f},
                    ui::BodyStyle(tokens()), palette.text);
    canvas.DrawText(stepper.value,
                    RectF{editor.left + 130.0f, row_y + 4.0f, editor.left + 186.0f,
                          row_y + 24.0f},
                    ui::BodyStyle(tokens()), palette.secondary);
    row_y += 34.0f;
  }
  DrawActionButton(canvas, kScreenApply,
                   RectF{editor.left + 16.0f, editor.bottom - 44.0f, editor.left + 150.0f,
                         editor.bottom - 14.0f},
                   WF(i18n::S::kLayoutApplyRegion), ui::ButtonKind::kPrimary);
  DrawActionButton(canvas, kScreenReset,
                   RectF{editor.left + 160.0f, editor.bottom - 44.0f, editor.left + 270.0f,
                         editor.bottom - 14.0f},
                   WF(i18n::S::kLayoutResetRegion), ui::ButtonKind::kSecondary);
  y += editor.Height() + 12.0f;

  int unplaced = 0;
  for (const config::Widget& widget : host_->Config().widgets) {
    if (widget.placement == "placed") continue;
    ++unplaced;
  }
  const RectF unplaced_card{viewport.left, y, viewport.right,
                            y + 40.0f + 32.0f * std::max(1, unplaced) + 10.0f};
  DrawCard(canvas, unplaced_card);
  DrawSectionTitle(canvas,
                   RectF{unplaced_card.left + 16.0f, unplaced_card.top + 8.0f,
                         unplaced_card.right - 16.0f, unplaced_card.top + 32.0f},
                   WF(i18n::S::kLayoutUnplaced), L"");
  if (unplaced == 0) {
    canvas.DrawText(WF(i18n::S::kCommonNoItems),
                    RectF{unplaced_card.left + 16.0f, unplaced_card.top + 36.0f,
                          unplaced_card.right - 16.0f, unplaced_card.top + 64.0f},
                    ui::CaptionStyle(tokens()), palette.secondary);
  } else {
    int index = 0;
    float row = unplaced_card.top + 36.0f;
    for (const config::Widget& widget : host_->Config().widgets) {
      if (widget.placement == "placed") continue;
      const std::wstring name = widget.display_name.empty()
                                    ? W(widget.type_name)
                                    : W(widget.display_name);
      canvas.DrawText(name,
                      RectF{unplaced_card.left + 16.0f, row, unplaced_card.right - 130.0f,
                            row + 26.0f},
                      ui::BodyStyle(tokens()), palette.text);
      DrawActionButton(canvas, kUnplacedPlaceBase + index,
                       RectF{unplaced_card.right - 118.0f, row, unplaced_card.right - 16.0f,
                             row + 26.0f},
                       WF(i18n::S::kLayoutPlaced), ui::ButtonKind::kSecondary);
      row += 32.0f;
      ++index;
    }
  }
  y += unplaced_card.Height();
  if (!page_status_.empty()) {
    canvas.DrawText(W(page_status_),
                    RectF{viewport.left, y, viewport.right, y + 24.0f},
                    ui::CaptionStyle(tokens()),
                    page_status_error_ ? palette.error : palette.success);
    y += 28.0f;
  }
  return y - viewport.top + scroll;
}

float ManagementWindow::RenderGeneralPage(ui::Canvas& canvas, const RectF& viewport,
                                          float scroll) {
  return RenderSettingsPage(canvas, viewport, scroll);
}

float ManagementWindow::RenderAdvancedPage(ui::Canvas& canvas, const RectF& viewport,
                                           float scroll) {
  return RenderExtensionsPage(canvas, viewport, scroll);
}

float ManagementWindow::RenderServicesPage(ui::Canvas& canvas, const RectF& viewport,
                                           float scroll) {
  if (!host_) return 0.0f;
  ai::Service* service = host_->Ai();
  if (!service) return 0.0f;
  const ui::Palette& palette = theme().palette;
  ai::Config& config = service->Config().mutable_config();
  if (ai_selected_id_.empty() && !config.connections.empty()) {
    ai_draft_ = config.connections.front();
    ai_selected_id_ = ai_draft_.id;
    ai_draft_new_ = false;
  }
  float y = viewport.top - scroll;
  const int connection_rows =
      std::max<int>(1, static_cast<int>(config.connections.size()));
  const RectF list_card{viewport.left, y, viewport.right,
                        y + 130.0f + 34.0f * connection_rows};
  DrawCard(canvas, list_card);
  DrawSectionTitle(canvas,
                   RectF{list_card.left + 16.0f, list_card.top + 8.0f,
                         list_card.right - 16.0f, list_card.top + 34.0f},
                   WF(i18n::S::kAiSectionConnections), L"");
  float row = list_card.top + 38.0f;
  if (config.connections.empty()) {
    canvas.DrawText(WF(i18n::S::kAiNotConfigured),
                    RectF{list_card.left + 16.0f, row, list_card.right - 16.0f, row + 24.0f},
                    ui::CaptionStyle(tokens()), palette.secondary);
    row += 26.0f;
  }
  for (size_t i = 0; i < config.connections.size() && i < 8; ++i) {
    const ai::Connection& connection = config.connections[i];
    const bool selected = connection.id == ai_selected_id_;
    const RectF item{list_card.left + 10.0f, row, list_card.right - 10.0f, row + 30.0f};
    ui::ControlState state;
    state.selected = selected;
    state.hover = hover_id_ == kAiRowBase + static_cast<int>(i);
    const std::wstring label =
        W(connection.name + (connection.is_default ? "  ·  默认" : "")) + L"   " +
        W(connection.model);
    ui::DrawButton(canvas, palette, item, label, state, ui::ButtonKind::kSecondary,
                   tokens().radii.control);
    AddHit(kAiRowBase + static_cast<int>(i), item, label, L"radio");
    row += 34.0f;
  }
  DrawActionButton(canvas, kAiAdd,
                   RectF{list_card.left + 16.0f, list_card.bottom - 40.0f,
                         list_card.left + 92.0f, list_card.bottom - 12.0f},
                   WF(i18n::S::kBtnNew), ui::ButtonKind::kSecondary);
  DrawActionButton(canvas, kAiDefault,
                   RectF{list_card.left + 102.0f, list_card.bottom - 40.0f,
                         list_card.left + 200.0f, list_card.bottom - 12.0f},
                   WF(i18n::S::kAiDefault), ui::ButtonKind::kSecondary);
  DrawActionButton(canvas, kAiDelete,
                   RectF{list_card.left + 210.0f, list_card.bottom - 40.0f,
                         list_card.left + 296.0f, list_card.bottom - 12.0f},
                   WF(i18n::S::kBtnDelete), ui::ButtonKind::kDanger);
  y += list_card.Height() + 12.0f;

  const RectF form{viewport.left, y, viewport.right, y + 520.0f};
  DrawCard(canvas, form);
  DrawSectionTitle(canvas,
                   RectF{form.left + 16.0f, form.top + 8.0f, form.right - 16.0f,
                         form.top + 34.0f},
                   WF(i18n::S::kAiConnectionForm), L"");
  float field = form.top + 40.0f;
  const float control_height = ui_standard::ControlHeight(tokens());
  // 设置行由 DirectWrite 真实测量文字高度后交给 ui_standard 布局；窄窗口自动
  // 改为标签在上、操作区在下，避免左标签压到右侧输入框。
  auto field_row = [&](const std::wstring& label) {
    const float available = std::max(1.0f, form.Width());
    const float measured =
        std::max(20.0f, canvas.MeasureText(label, ui::BodyStyle(tokens()), available * 0.45f)
                            .height);
    const ui_standard::RowLayout row = ui_standard::LayoutSettingRow(
        available, ui_standard::Metrics(tokens()), measured, control_height);
    const float top = field;
    canvas.DrawText(label,
                    RectF{form.left + row.text.left, top + row.text.top,
                          form.left + row.text.right, top + row.text.bottom},
                    ui::BodyStyle(tokens()), palette.text);
    const RectF input{form.left + row.action.left, top + row.action.top,
                      form.left + row.action.right,
                      top + row.action.top + std::max(control_height, row.action.Height())};
    field += std::max(row.height, control_height + 12.0f);
    return input;
  };
  DrawTextInput(canvas, kAiNameEdit, field_row(WF(i18n::S::kAiName)), ai_draft_.name);
  DrawTextInput(canvas, kAiBaseEdit, field_row(WF(i18n::S::kAiBaseUrl)),
                ai_draft_.base_url);
  DrawTextInput(canvas, kAiChatEdit, field_row(WF(i18n::S::kAiChatUrl)),
                ai_draft_.chat_url);
  DrawTextInput(canvas, kAiModelsEdit, field_row(WF(i18n::S::kAiModelsUrl)),
                ai_draft_.models_url);
  DrawTextInput(canvas, kAiModelEdit, field_row(WF(i18n::S::kAiModel)), ai_draft_.model);
  const std::wstring protocol_label =
      ai_draft_.protocol == "deepseek" ? L"DeepSeek Chat" : L"OpenAI 兼容 Chat";
  DrawSelector(canvas, kAiProtocol, field_row(WF(i18n::S::kAiProtocol)), protocol_label);
  DrawToggleRow(canvas, kAiThinking,
                RectF{form.left + 16.0f, field, form.right - 16.0f, field + 44.0f},
                WF(i18n::S::kAiThinking),
                WF(i18n::S::kAiThinkingOn) + L" / " + WF(i18n::S::kAiThinkingOff),
                ai_draft_.thinking);
  field += 50.0f;
  const bool has_key = service->Config().HasCredential(ai_draft_);
  const RectF key_input = field_row(WF(i18n::S::kAiKey));
  DrawTextInput(canvas, kAiKeyEdit, key_input, "");
  canvas.DrawText(has_key ? WF(i18n::S::kAiKeyConfigured) : WF(i18n::S::kAiKeyMissing),
                  RectF{form.left + 16.0f, field - 2.0f, form.right - 16.0f, field + 18.0f},
                  ui::CaptionStyle(tokens()),
                  has_key ? palette.success : palette.secondary);
  field += 24.0f;
  const ai::ProbeState probe = host_->Ai() ? host_->Ai()->probe() : ai::ProbeState{};
  if (probe.connection_id == ai_selected_id_ && (probe.running || !probe.message.empty())) {
    std::wstring text = probe.running
                            ? WF(i18n::S::kCommonWorking)
                            : (probe.kind == ai::ProbeState::Kind::kModels ? L"模型发现 · "
                                                                          : L"真实响应 · ") +
                                  W(probe.message);
    if (!probe.running && probe.kind == ai::ProbeState::Kind::kModels && !probe.models.empty()) {
      text += L"  ";
      for (size_t i = 0; i < probe.models.size() && i < 5; ++i) {
        if (i) text += L", ";
        text += W(probe.models[i]);
      }
      if (probe.models.size() > 5) text += L" …";
    }
    canvas.DrawText(text,
                    RectF{form.left + 16.0f, form.bottom - 78.0f, form.right - 16.0f,
                          form.bottom - 52.0f},
                    ui::CaptionStyle(tokens()),
                    probe.ok ? palette.success : (probe.running ? palette.secondary
                                                                 : palette.error));
  }
  DrawActionButton(canvas, kAiSave,
                   RectF{form.left + 16.0f, form.bottom - 44.0f, form.left + 150.0f,
                         form.bottom - 14.0f},
                   WF(i18n::S::kAiSave), ui::ButtonKind::kPrimary);
  DrawActionButton(canvas, kAiTest,
                   RectF{form.left + 160.0f, form.bottom - 44.0f, form.left + 280.0f,
                         form.bottom - 14.0f},
                   WF(i18n::S::kAiTest), ui::ButtonKind::kSecondary);
  DrawActionButton(canvas, kAiRespond,
                   RectF{form.left + 290.0f, form.bottom - 44.0f, form.left + 430.0f,
                         form.bottom - 14.0f},
                   L"真实响应测试", ui::ButtonKind::kSecondary);
  y += form.Height() + 12.0f;

  const RectF weather_card{viewport.left, y, viewport.right, y + 76.0f};
  DrawCard(canvas, weather_card);
  DrawSectionTitle(canvas,
                   RectF{weather_card.left + 16.0f, weather_card.top + 10.0f,
                         weather_card.right - 16.0f, weather_card.top + 36.0f},
                   WF(i18n::S::kTypeWeather), L"");
  int weather_count = 0;
  for (const config::Widget& widget : host_->Config().widgets) {
    if (widget.type == config::WidgetType::kWeather && widget.placement == "placed") {
      ++weather_count;
    }
  }
  canvas.DrawText(W(std::to_string(weather_count) + "  ·  " +
                    host_->WallpaperStatus()),
                  RectF{weather_card.left + 16.0f, weather_card.top + 38.0f,
                        weather_card.right - 16.0f, weather_card.top + 60.0f},
                  ui::CaptionStyle(tokens()), palette.secondary);
  y += weather_card.Height() + 12.0f;

  const RectF service_card{viewport.left, y, viewport.right, y + 100.0f};
  DrawCard(canvas, service_card);
  DrawSectionTitle(canvas,
                   RectF{service_card.left + 16.0f, service_card.top + 10.0f,
                         service_card.right - 16.0f, service_card.top + 36.0f},
                   WF(i18n::S::kCommonSettings), L"");
  canvas.DrawText(W(std::string(i18n::T(i18n::S::kCommonUnavailable)) + "  ·  " +
                    std::to_string(host_->Plugins().size()) + " plugins"),
                  RectF{service_card.left + 16.0f, service_card.top + 40.0f,
                        service_card.right - 16.0f, service_card.top + 64.0f},
                  ui::CaptionStyle(tokens()), palette.secondary);
  DrawActionButton(canvas, kServicesOpenAdvanced,
                   RectF{service_card.right - 150.0f, service_card.top + 42.0f,
                         service_card.right - 16.0f, service_card.top + 72.0f},
                   WF(i18n::S::kCommonSettings), ui::ButtonKind::kSecondary);
  y += service_card.Height();
  if (!page_status_.empty()) {
    canvas.DrawText(W(page_status_),
                    RectF{viewport.left, y, viewport.right, y + 24.0f},
                    ui::CaptionStyle(tokens()),
                    page_status_error_ ? palette.error : palette.success);
    y += 28.0f;
  }
  return y - viewport.top + scroll;
}

float ManagementWindow::RenderSchemesPage(ui::Canvas& canvas, const RectF& viewport,
                                          float scroll) {
  if (!host_) return 0.0f;
  const ui::Palette& palette = theme().palette;
  if (edits_.count(kSchemeNameEdit) != 0) {
    const std::string typed = TrimAscii(ReadEdit(kSchemeNameEdit));
    if (typed != scheme_name_) {
      scheme_name_ = typed;
      Invalidate();
    }
  }
  float y = viewport.top - scroll;
  const RectF editor{viewport.left, y, viewport.right, y + 92.0f};
  DrawCard(canvas, editor);
  DrawSectionTitle(canvas,
                   RectF{editor.left + 16.0f, editor.top + 8.0f, editor.right - 16.0f,
                         editor.top + 32.0f},
                   WF(i18n::S::kNavSchemes), L"");
  DrawTextInput(canvas, kSchemeNameEdit,
                RectF{editor.left + 16.0f, editor.top + 40.0f, editor.right - 170.0f,
                      editor.top + 72.0f},
                scheme_name_);
  DrawActionButton(canvas, kSchemeSave,
                   RectF{editor.right - 156.0f, editor.top + 40.0f, editor.right - 16.0f,
                         editor.top + 72.0f},
                   WF(i18n::S::kBtnSave), ui::ButtonKind::kPrimary);
  y += editor.Height() + 12.0f;

  const std::vector<SchemeSummary> schemes = host_->LayoutSchemes();
  const RectF list_card{viewport.left, y, viewport.right,
                        y + 48.0f + 40.0f * std::max<size_t>(1, schemes.size())};
  DrawCard(canvas, list_card);
  if (schemes.empty()) {
    canvas.DrawText(WF(i18n::S::kCommonNoItems),
                    RectF{list_card.left + 16.0f, list_card.top + 14.0f,
                          list_card.right - 16.0f, list_card.top + 40.0f},
                    ui::CaptionStyle(tokens()), palette.secondary);
  }
  for (size_t i = 0; i < schemes.size(); ++i) {
    const float row = list_card.top + 10.0f + i * 40.0f;
    canvas.DrawText(W(schemes[i].name),
                    RectF{list_card.left + 16.0f, row + 4.0f, list_card.left + 240.0f,
                          row + 28.0f},
                    ui::BodyStyle(tokens()), palette.text);
    canvas.DrawText(W(std::to_string(schemes[i].widget_count)),
                    RectF{list_card.left + 244.0f, row + 4.0f, list_card.left + 300.0f,
                          row + 28.0f},
                    ui::CaptionStyle(tokens()), palette.secondary);
    DrawActionButton(canvas, kSchemeApplyBase + static_cast<int>(i),
                     RectF{list_card.right - 320.0f, row, list_card.right - 240.0f,
                           row + 30.0f},
                     WF(i18n::S::kBtnApply), ui::ButtonKind::kSecondary);
    DrawActionButton(canvas, kSchemeExportBase + static_cast<int>(i),
                     RectF{list_card.right - 232.0f, row, list_card.right - 152.0f,
                           row + 30.0f},
                     WF(i18n::S::kBtnExport), ui::ButtonKind::kSecondary);
    DrawActionButton(canvas, kSchemeDeleteBase + static_cast<int>(i),
                     RectF{list_card.right - 144.0f, row, list_card.right - 16.0f,
                           row + 30.0f},
                     WF(i18n::S::kBtnDelete), ui::ButtonKind::kSecondary);
  }
  y += list_card.Height() + 12.0f;
  DrawActionButton(canvas, kSchemeImport,
                   RectF{viewport.left, y, viewport.left + 160.0f, y + 34.0f},
                   WF(i18n::S::kSchemeImport), ui::ButtonKind::kSecondary);
  y += 44.0f;
  if (!page_status_.empty()) {
    canvas.DrawText(W(page_status_),
                    RectF{viewport.left, y, viewport.right, y + 24.0f},
                    ui::CaptionStyle(tokens()),
                    page_status_error_ ? palette.error : palette.success);
    y += 28.0f;
  }
  return y - viewport.top + scroll;
}

bool ManagementWindow::HandlePageAction(int id) {
  if (!host_) return false;
  if (id >= kAiRowBase && id < kAiRowBase + 32) {
    ai::Service* service = host_->Ai();
    if (!service) return true;
    ai::Config& config = service->Config().mutable_config();
    const int index = id - kAiRowBase;
    if (index < static_cast<int>(config.connections.size())) {
      ai_draft_ = config.connections[static_cast<size_t>(index)];
      ai_selected_id_ = ai_draft_.id;
      ai_draft_new_ = false;
      page_status_.clear();
      Invalidate();
    }
    return true;
  }
  if (id == kAiAdd) {
    ai::Service* service = host_->Ai();
    if (!service) return true;
    ai_draft_ = ai::Connection{};
    ai_draft_.id = ai::NewConnectionId(service->Config().config());
    ai_draft_.name = "新连接";
    ai_draft_.protocol = "openai";
    ai_draft_.base_url = "https://api.openai.com/v1";
    ai_draft_.model = "gpt-4o-mini";
    ai_selected_id_ = ai_draft_.id;
    ai_draft_new_ = true;
    page_status_.clear();
    Invalidate();
    return true;
  }
  if (id == kAiProtocol) {
    OpenPopup(kAiProtocol, library_screen_anchor_,
              {{L"DeepSeek Chat", "deepseek", ai_draft_.protocol == "deepseek"},
               {L"OpenAI 兼容 Chat", "openai", ai_draft_.protocol == "openai"}},
              ai_draft_.protocol == "deepseek" ? 0 : 1,
              [this](const std::string& value) {
                ai_draft_.protocol = value;
                Invalidate();
              });
    return true;
  }
  if (id == kAiThinking) {
    ai_draft_.thinking = !ai_draft_.thinking;
    Invalidate();
    return true;
  }
  if (id == kAiSave) {
    ai::Service* service = host_->Ai();
    if (!service) return true;
    const auto value = [&](int edit_id, const std::string& fallback) {
      if (edits_.count(edit_id) == 0) return fallback;
      return ReadEdit(edit_id);
    };
    ai::Connection connection = ai_draft_;
    connection.name = TrimAscii(value(kAiNameEdit, connection.name));
    connection.base_url = TrimAscii(value(kAiBaseEdit, connection.base_url));
    connection.chat_url = TrimAscii(value(kAiChatEdit, connection.chat_url));
    connection.models_url = TrimAscii(value(kAiModelsEdit, connection.models_url));
    connection.model = TrimAscii(value(kAiModelEdit, connection.model));
    connection.protocol = ai_draft_.protocol;
    connection.thinking = ai_draft_.thinking;
    std::string validation;
    if (connection.name.empty()) {
      page_status_ = "连接名称不能为空";
      page_status_error_ = true;
      Invalidate();
      return true;
    }
    if (!ai::ValidateConnection(connection, &validation)) {
      page_status_ = validation;
      page_status_error_ = true;
      Invalidate();
      return true;
    }
    ai::Config& config = service->Config().mutable_config();
    const ai::Config previous_config = config;
    bool replaced = false;
    for (ai::Connection& item : config.connections) {
      if (item.id == connection.id) {
        item = connection;
        replaced = true;
      }
    }
    if (!replaced) {
      connection.revision = 1;
      config.connections.push_back(connection);
    }
    if (config.default_connection.empty()) {
      config.default_connection = connection.id;
      for (ai::Connection& item : config.connections) {
        item.is_default = item.id == connection.id;
      }
    }
    std::string save_error;
    if (!service->Config().Save(&save_error)) {
      // 保存失败不发布候选：恢复已保存的基线，草稿仍留在表单中。
      config = previous_config;
      page_status_ = "保存连接失败: " + save_error;
      page_status_error_ = true;
      Invalidate();
      return true;
    }
    ai_draft_ = connection;
    ai_selected_id_ = connection.id;
    ai_draft_new_ = false;
    page_status_ = i18n::T(i18n::S::kStatusSaved);
    page_status_error_ = false;
    const std::string key =
        edits_.count(kAiKeyEdit) != 0 ? TrimAscii(ReadEdit(kAiKeyEdit)) : std::string();
    if (!key.empty()) {
      std::string key_error;
      if (!service->Config().SetCredential(connection, key, &key_error)) {
        page_status_ = "密钥未保存: " + key_error;
        page_status_error_ = true;
      } else if (edits_.count(kAiKeyEdit) != 0) {
        SetWindowTextW(edits_[kAiKeyEdit], L"");
      }
    }
    Invalidate();
    return true;
  }
  if (id == kAiDefault) {
    ai::Service* service = host_->Ai();
    if (!service || ai_selected_id_.empty()) return true;
    ai::Config& config = service->Config().mutable_config();
    const ai::Config previous_config = config;
    config.default_connection = ai_selected_id_;
    for (ai::Connection& item : config.connections) {
      item.is_default = item.id == ai_selected_id_;
    }
    std::string save_error;
    if (!service->Config().Save(&save_error)) {
      config = previous_config;
      page_status_ = save_error;
      page_status_error_ = true;
    } else {
      page_status_ = i18n::T(i18n::S::kStatusSaved);
      page_status_error_ = false;
    }
    Invalidate();
    return true;
  }
  if (id == kAiDelete) {
    ai::Service* service = host_->Ai();
    if (!service || ai_selected_id_.empty()) return true;
    ai::Config& config = service->Config().mutable_config();
    const ai::Config previous_config = config;
    const std::string removed = ai_selected_id_;
    ai::Connection removed_connection;
    bool found_removed = false;
    for (const ai::Connection& connection : config.connections) {
      if (connection.id == removed) {
        removed_connection = connection;
        found_removed = true;
        break;
      }
    }
    config.connections.erase(
        std::remove_if(config.connections.begin(), config.connections.end(),
                       [&](const ai::Connection& connection) {
                         return connection.id == removed;
                       }),
        config.connections.end());
    if (config.default_connection == removed) config.default_connection.clear();
    std::string save_error;
    if (!service->Config().Save(&save_error)) {
      config = previous_config;
      page_status_ = save_error;
      page_status_error_ = true;
      Invalidate();
      return true;
    }
    if (found_removed) service->Config().DeleteCredential(removed_connection);
    page_status_ = "已删除连接；默认连接需要重新选择";
    page_status_error_ = false;
    ai_selected_id_.clear();
    ai_draft_ = ai::Connection{};
    ai_draft_new_ = false;
    Invalidate();
    return true;
  }
  if (id == kAiTest || id == kAiRespond) {
    if (ai_selected_id_.empty() || ai_draft_new_) {
      page_status_ = "请先保存连接再测试";
      page_status_error_ = true;
      Invalidate();
      return true;
    }
    const ai::ProbeState::Kind kind = id == kAiRespond ? ai::ProbeState::Kind::kResponse
                                                       : ai::ProbeState::Kind::kModels;
    std::string probe_error;
    if (!host_->Ai() || !host_->Ai()->StartProbe(ai_selected_id_, &probe_error, kind)) {
      page_status_ = probe_error.empty() ? "无法开始连接测试" : probe_error;
      page_status_error_ = true;
    } else {
      page_status_ = kind == ai::ProbeState::Kind::kModels ? "正在获取模型列表…"
                                                           : "正在发送真实响应测试…";
      page_status_error_ = false;
    }
    Invalidate();
    return true;
  }
  if (id == kServicesOpenAdvanced) {
    SetPage(7);
    return true;
  }
  const std::vector<widget::Category> categories = widget::Categories();
  if (id >= kLibCategoryBase && id < kLibCategoryBase +
                                        static_cast<int>(categories.size()) + 1) {
    library_category_ = id == kLibCategoryBase ? -1 : id - kLibCategoryBase - 1;
    scroll_[1] = 0.0f;
    Invalidate();
    return true;
  }
  if (id == kLibScreen) {
    const std::vector<ScreenView> screens = host_->Screens();
    std::vector<PopupEntry> entries;
    int selected = 0;
    for (size_t i = 0; i < screens.size(); ++i) {
      entries.push_back({W(screens[i].label), screens[i].id, screen_id_ == screens[i].id});
      if (screen_id_ == screens[i].id) selected = static_cast<int>(i);
    }
    if (entries.empty()) return true;
    OpenPopup(kLibScreen, library_screen_anchor_, std::move(entries), selected,
              [this](const std::string& value) {
                screen_id_ = value;
                Invalidate();
              });
    return true;
  }
  if (id >= kLibSizeBase && id < kLibSizeBase + 7) {
    const layout::Span spans[7] = {{1, 1}, {1, 2}, {2, 1}, {2, 2},
                                   {2, 4}, {4, 2}, {4, 4}};
    library_size_columns_ = spans[id - kLibSizeBase].columns;
    library_size_rows_ = spans[id - kLibSizeBase].rows;
    library_size_ = layout::SpanName(spans[id - kLibSizeBase]);
    Invalidate();
    return true;
  }
  if (id >= kLibTypeBase && id < kLibTypeBase + 64) {
    const int index = id - kLibTypeBase;
    if (index >= 0 && index < static_cast<int>(library_visible_.size())) {
      library_type_ = library_visible_[static_cast<size_t>(index)];
      const widget::WidgetDefinition* definition = widget::Find(library_type_);
      if (definition &&
          !SpanSupported(*definition, library_size_columns_, library_size_rows_)) {
        library_size_columns_ = definition->default_span.columns;
        library_size_rows_ = definition->default_span.rows;
        library_size_ = layout::SpanName(definition->default_span);
      }
      Invalidate();
      return true;
    }
    return false;
  }
  if (id >= kLibAdd && id < kLibAdd + 64) {
    const int add_index = id - kLibAdd;
    if (add_index >= 0 && add_index < static_cast<int>(library_visible_.size())) {
      library_type_ = library_visible_[static_cast<size_t>(add_index)];
    }
    const widget::WidgetDefinition* definition = widget::Find(library_type_);
    if (!definition) return false;
    if (!SpanSupported(*definition, library_size_columns_, library_size_rows_)) {
      page_status_ = i18n::T(i18n::S::kSizeNotSupported);
      page_status_error_ = true;
      Invalidate();
      return true;
    }
    std::string error;
    const std::vector<ScreenView> screens = host_->Screens();
    if (screens.empty()) {
      page_status_ = i18n::T(i18n::S::kCommonUnavailable);
      page_status_error_ = true;
      Invalidate();
      return true;
    }
    const std::string screen = screen_id_.empty() ? screens.front().id : screen_id_;
    const layout::Span span{library_size_columns_, library_size_rows_};
    if (!host_->AddWidgetOnScreen(definition->type, screen, span, &error)) {
      page_status_ = error;
      page_status_error_ = true;
    } else {
      page_status_ = std::string(i18n::T(i18n::S::kStatusSaved));
      page_status_error_ = false;
      host_->NotifyContentChanged();
    }
    Invalidate();
    return true;
  }
  if (id >= kScreenSelectBase && id < kScreenColumnsMinus) {
    selected_screen_ = id - kScreenSelectBase;
    Invalidate();
    return true;
  }
  if (id >= kScreenColumnsMinus && id <= kScreenOriginYPlus) {
    switch (id) {
      case kScreenColumnsMinus: screen_draft_.columns = std::max(1, screen_draft_.columns - 1); break;
      case kScreenColumnsPlus: screen_draft_.columns = std::min(16, screen_draft_.columns + 1); break;
      case kScreenRowsMinus: screen_draft_.rows = std::max(1, screen_draft_.rows - 1); break;
      case kScreenRowsPlus: screen_draft_.rows = std::min(16, screen_draft_.rows + 1); break;
      case kScreenPitchMinus: screen_draft_.pitch = std::max(0.03, screen_draft_.pitch - 0.005); break;
      case kScreenPitchPlus: screen_draft_.pitch = std::min(0.5, screen_draft_.pitch + 0.005); break;
      case kScreenGapMinus: screen_draft_.gap = std::max(0.0, screen_draft_.gap - 2.0); break;      case kScreenGapPlus: screen_draft_.gap = std::min(64.0, screen_draft_.gap + 2.0); break;
      case kScreenOriginXMinus: screen_draft_.origin_x = std::max(0.0, screen_draft_.origin_x - 0.01); break;
      case kScreenOriginXPlus: screen_draft_.origin_x = std::min(0.95, screen_draft_.origin_x + 0.01); break;
      case kScreenOriginYMinus: screen_draft_.origin_y = std::max(0.0, screen_draft_.origin_y - 0.01); break;
      case kScreenOriginYPlus: screen_draft_.origin_y = std::min(0.95, screen_draft_.origin_y + 0.01); break;
      default: break;
    }
    Invalidate();
    return true;
  }
  if (id == kScreenApply) {
    std::string error;
    if (!host_->SaveScreenRegion(screen_draft_id_, screen_draft_, &error)) {
      page_status_ = error;
      page_status_error_ = true;
    } else {
      page_status_ = i18n::T(i18n::S::kStatusSaved);
      page_status_error_ = false;
    }
    Invalidate();
    return true;
  }
  if (id == kScreenReset) {
    screen_draft_ = host_->DefaultScreenRegion(screen_draft_id_);
    Invalidate();
    return true;
  }
  if (id >= kUnplacedPlaceBase && id < kUnplacedPlaceBase + 64) {
    int index = id - kUnplacedPlaceBase;
    for (const config::Widget& widget : host_->Config().widgets) {
      if (widget.placement == "placed") continue;
      if (index-- == 0) {
        std::string error;
        if (!host_->PlaceWidget(widget.id, &error)) {
          page_status_ = error;
          page_status_error_ = true;
        }
        Invalidate();
        return true;
      }
    }
    return true;
  }
  if (id == kSchemeSave) {
    if (scheme_name_.empty()) {
      page_status_ = i18n::T(i18n::S::kCommonUnavailable);
      page_status_error_ = true;
    } else {
      std::string error;
      if (!host_->SaveLayoutScheme(scheme_name_, &error)) {
        page_status_ = error;
        page_status_error_ = true;
      } else {
        page_status_ = i18n::T(i18n::S::kStatusSaved);
        page_status_error_ = false;
      }
    }
    Invalidate();
    return true;
  }
  if (id >= kSchemeApplyBase && id < kSchemeApplyBase + 16) {
    const std::vector<SchemeSummary> schemes = host_->LayoutSchemes();
    const int index = id - kSchemeApplyBase;
    if (index < static_cast<int>(schemes.size())) {
      std::string error;
      if (!host_->ApplyLayoutScheme(schemes[static_cast<size_t>(index)].name, &error)) {
        page_status_ = error;
        page_status_error_ = true;
      } else {
        page_status_ = i18n::T(i18n::S::kStatusApplied);
        page_status_error_ = false;
      }
      Invalidate();
    }
    return true;
  }
  if (id >= kSchemeDeleteBase && id < kSchemeDeleteBase + 16) {
    const std::vector<SchemeSummary> schemes = host_->LayoutSchemes();
    const int index = id - kSchemeDeleteBase;
    if (index < static_cast<int>(schemes.size())) {
      std::string error;
      if (!host_->DeleteLayoutScheme(schemes[static_cast<size_t>(index)].name, &error)) {
        page_status_ = error;
        page_status_error_ = true;
      } else {
        page_status_ = i18n::T(i18n::S::kStatusSaved);
        page_status_error_ = false;
      }
      Invalidate();
    }
    return true;
  }
  if (id >= kSchemeExportBase && id < kSchemeExportBase + 8) {
    const std::vector<SchemeSummary> schemes = host_->LayoutSchemes();
    const int index = id - kSchemeExportBase;
    if (index < static_cast<int>(schemes.size())) {
      wchar_t file[MAX_PATH] = L"";
      OPENFILENAMEW dialog{};
      dialog.lStructSize = sizeof(dialog);
      dialog.hwndOwner = hwnd_;
      dialog.lpstrFilter = L"Layout scheme (*.json)\0*.json\0All files\0*.*\0";
      dialog.lpstrFile = file;
      dialog.nMaxFile = MAX_PATH;
      dialog.lpstrDefExt = L"json";
      dialog.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
      if (GetSaveFileNameW(&dialog)) {
        std::string error;
        if (!host_->ExportLayoutScheme(schemes[static_cast<size_t>(index)].name,
                                       std::filesystem::path(file), &error)) {
          page_status_ = error;
          page_status_error_ = true;
        } else {
          page_status_ = i18n::T(i18n::S::kStatusSaved);
          page_status_error_ = false;
        }
      }
      Invalidate();
    }
    return true;
  }
  if (id == kSchemeImport) {
    wchar_t file[MAX_PATH] = L"";
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = hwnd_;
    dialog.lpstrFilter = L"Layout scheme (*.json)\0*.json\0All files\0*.*\0";
    dialog.lpstrFile = file;
    dialog.nMaxFile = MAX_PATH;
    dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
    if (GetOpenFileNameW(&dialog)) {
      std::string error;
      if (!host_->ImportLayoutScheme(std::filesystem::path(file), &error)) {
        page_status_ = error;
        page_status_error_ = true;
      } else {
        page_status_ = i18n::T(i18n::S::kStatusSaved);
        page_status_error_ = false;
      }
    }
    Invalidate();
    return true;
  }
  return false;
}

}  // namespace dw::app
