// 功能：堆叠与组合容器。子组件设置保存在父组件 settings_json 的 children 数组；
// 渲染时构造只读子上下文并合并命中区域，动作路由到对应子项的设置。
// 约束：容器内部禁止再次嵌套容器；组合内部网格不可越界或重叠。

#include "widget/widget_ui.h"

#include <algorithm>
#include <chrono>
#include <cmath>

#include "common/json.h"
#include "cJSON.h"
#include "i18n/localization.h"
#include "layout/grid.h"
#include "widget/registry.h"

namespace dw::widget {
namespace {

bool IsContainer(config::WidgetType type) {
  return type == config::WidgetType::kStack || type == config::WidgetType::kGroup;
}

std::string ChildTypeName(const cJSON* child) {
  const cJSON* type = child ? cJSON_GetObjectItemCaseSensitive(child, "type") : nullptr;
  return cJSON_IsString(type) && type->valuestring ? type->valuestring : "";
}

std::string ChildSettingsText(const cJSON* child) {
  const cJSON* settings = child ? cJSON_GetObjectItemCaseSensitive(child, "settings") : nullptr;
  return settings && cJSON_IsObject(settings) ? json::PrintUnformatted(settings) : "{}";
}

config::Widget MakeChild(const config::Widget& parent, const cJSON* child, double width,
                         double height) {
  config::Widget widget;
  widget.id = parent.id + ".child";
  widget.type = config::WidgetType::kUnknown;
  const std::string type_name = ChildTypeName(child);
  if (const WidgetDefinition* definition = FindByName(type_name)) {
    widget.type = definition->type;
    widget.type_name = definition->type_name;
  }
  widget.settings_json = ChildSettingsText(child);
  widget.width = width;
  widget.height = height;
  widget.span_columns = 2;
  widget.span_rows = 2;
  widget.panel = false;
  widget.font_family = parent.font_family;
  widget.text_color = parent.text_color;
  widget.background_opacity = parent.background_opacity;
  widget.display_name = parent.display_name;
  return widget;
}

void OffsetScene(scene::Scene* scene_value, double dx, double dy) {
  for (scene::Command& command : scene_value->commands) {
    command.x += dx;
    command.y += dy;
    command.center_x += dx;
    command.center_y += dy;
  }
}

BuildResult BuildChild(const UiContext& context, const cJSON* child, double width,
                       double height, double x, double y, const std::string& prefix) {
  BuildResult merged;
  if (!child || width <= 1 || height <= 1 || context.nesting >= 2) return merged;
  const std::string type_name = ChildTypeName(child);
  if (type_name.empty()) return merged;
  const WidgetDefinition* definition = FindByName(type_name);
  if (!definition || IsContainer(definition->type)) return merged;
  config::Widget widget = MakeChild(*context.widget, child, width, height);
  if (!Handles(widget.type)) {
    // 旧组件也可作为容器子项：通过 scene_builder 的公共入口构建。
    return merged;
  }
  UiContext nested = context;
  nested.widget = &widget;
  nested.width = width;
  nested.height = height;
  nested.nesting = context.nesting + 1;
  BuildResult child_result = Build(nested);
  OffsetScene(&child_result.scene, x, y);
  for (scene::Command& command : child_result.scene.commands) {
    merged.scene.commands.push_back(std::move(command));
  }
  for (HitRegion& hit : child_result.hits) {
    hit.x += x;
    hit.y += y;
    hit.action = prefix + hit.action;
    merged.hits.push_back(std::move(hit));
  }
  merged.next_update_ms = child_result.next_update_ms;
  return merged;
}

BuildResult BuildStack(const UiContext& context) {
  BuildResult result;
  AddPanel(context, &result);
  json::Document document;
  std::string error;
  if (!json::Document::Parse(context.widget->settings_json, json::Limits{}, &document,
                             &error) ||
      !document.root() || !cJSON_IsObject(document.root())) {
    AddText(&result.scene, 12, 12, context.width - 24, context.height - 24,
            i18n::T(i18n::S::kCommonNoItems), 12, 400, ThemeMuted(context), "center");
    return result;
  }
  cJSON* root = document.root();
  const cJSON* children = cJSON_GetObjectItemCaseSensitive(root, "children");
  const int count = children && cJSON_IsArray(children) ? cJSON_GetArraySize(children) : 0;
  if (count == 0) {
    AddText(&result.scene, 12, 12, context.width - 24, context.height - 24,
            i18n::T(i18n::S::kCommonNoItems), 12, 400, ThemeMuted(context), "center");
    return result;
  }
  const cJSON* index_item = cJSON_GetObjectItemCaseSensitive(root, "index");
  int index = index_item && cJSON_IsNumber(index_item)
                  ? static_cast<int>(index_item->valuedouble)
                  : 0;
  index = ((index % count) + count) % count;
  const double chrome = 24.0;
  const double body_height = std::max(20.0, context.height - chrome);
  BuildResult child = BuildChild(context, cJSON_GetArrayItem(children, index),
                                 context.width, body_height, 0, chrome,
                                 "stack.child:");
  for (scene::Command& command : child.scene.commands) {
    result.scene.commands.push_back(std::move(command));
  }
  result.hits = std::move(child.hits);
  // 顶部轮换条：上一项 / 序号 / 下一项。
  AddRoundRect(&result.scene, 0, 0, context.width, chrome, 8, RGBA(0x00000055));
  AddText(&result.scene, 4, 4, 22, 18, "‹", 12, 600, ThemeText(context), "center");
  AddText(&result.scene, context.width / 2 - 40, 4, 80, 18,
          std::to_string(index + 1) + " / " + std::to_string(count), 9.5, 400,
          ThemeMuted(context), "center");
  AddText(&result.scene, context.width - 26, 4, 22, 18, "›", 12, 600, ThemeText(context),
          "center");
  AddHit(&result, 0, 0, 26, chrome, "stack.prev", "prev");
  AddHit(&result, context.width - 28, 0, 28, chrome, "stack.next", "next");
  const cJSON* rotate = cJSON_GetObjectItemCaseSensitive(root, "rotate_seconds");
  if (rotate && cJSON_IsNumber(rotate) && rotate->valuedouble > 0) {
    result.next_update_ms = 1000;
  }
  return result;
}

BuildResult BuildGroup(const UiContext& context) {
  BuildResult result;
  AddPanel(context, &result);
  json::Document document;
  std::string error;
  if (!json::Document::Parse(context.widget->settings_json, json::Limits{}, &document,
                             &error) ||
      !document.root() || !cJSON_IsObject(document.root())) {
    return result;
  }
  cJSON* root = document.root();
  const cJSON* children = cJSON_GetObjectItemCaseSensitive(root, "children");
  if (!children || !cJSON_IsArray(children) || cJSON_GetArraySize(children) == 0) {
    AddText(&result.scene, 12, 12, context.width - 24, context.height - 24,
            i18n::T(i18n::S::kCommonNoItems), 12, 400, ThemeMuted(context), "center");
    return result;
  }
  const int count = std::min(cJSON_GetArraySize(children), 8);
  const int columns = 4;
  const int rows = context.rows >= 4 ? 4 : 2;
  const double gap = 8.0;
  const double cell_width = (context.width - gap * (columns + 1)) / columns;
  const double cell_height = (context.height - gap * (rows + 1)) / rows;
  // 收集占用以拒绝重叠渲染。
  std::vector<layout::Placement> used;
  for (int i = 0; i < count; ++i) {
    const cJSON* child = cJSON_GetArrayItem(children, i);
    const cJSON* column = child ? cJSON_GetObjectItemCaseSensitive(child, "column") : nullptr;
    const cJSON* row = child ? cJSON_GetObjectItemCaseSensitive(child, "row") : nullptr;
    const cJSON* span_columns =
        child ? cJSON_GetObjectItemCaseSensitive(child, "columns") : nullptr;
    const cJSON* span_rows = child ? cJSON_GetObjectItemCaseSensitive(child, "rows") : nullptr;
    layout::Placement placement;
    placement.column = cJSON_IsNumber(column) ? static_cast<int>(column->valuedouble) : i % 2;
    placement.row = cJSON_IsNumber(row) ? static_cast<int>(row->valuedouble) : i / 2;
    placement.span.columns =
        cJSON_IsNumber(span_columns) ? static_cast<int>(span_columns->valuedouble) : 2;
    placement.span.rows =
        cJSON_IsNumber(span_rows) ? static_cast<int>(span_rows->valuedouble) : 2;
    if (placement.column < 0 || placement.row < 0 ||
        placement.span.columns < 1 || placement.span.rows < 1 ||
        placement.column + placement.span.columns > columns ||
        placement.row + placement.span.rows > rows) {
      continue;
    }
    bool overlap = false;
    for (const layout::Placement& other : used) {
      if (placement.column < other.column + other.span.columns &&
          other.column < placement.column + placement.span.columns &&
          placement.row < other.row + other.span.rows &&
          other.row < placement.row + placement.span.rows) {
        overlap = true;
        break;
      }
    }
    if (overlap) continue;
    used.push_back(placement);
    const double x = gap + placement.column * (cell_width + gap);
    const double y = gap + placement.row * (cell_height + gap);
    const double width = placement.span.columns * cell_width +
                         (placement.span.columns - 1) * gap;
    const double height = placement.span.rows * cell_height +
                          (placement.span.rows - 1) * gap;
    AddRoundRect(&result.scene, x, y, width, height, 8, RGBA(0xFFFFFF08));
    BuildResult child_result = BuildChild(context, child, width - 4, height - 4, x + 2, y + 2,
                                          "group.child:" + std::to_string(i) + ":");
    for (scene::Command& command : child_result.scene.commands) {
      result.scene.commands.push_back(std::move(command));
    }
    for (HitRegion& hit : child_result.hits) result.hits.push_back(std::move(hit));
    if (child_result.next_update_ms > 0) {
      result.next_update_ms = result.next_update_ms == 0
                                  ? child_result.next_update_ms
                                  : std::min(result.next_update_ms,
                                             child_result.next_update_ms);
    }
  }
  return result;
}

bool ApplyChildAction(cJSON* child, const std::string& action, std::string* error) {
  if (!child) return false;
  const std::string type_name = ChildTypeName(child);
  const WidgetDefinition* definition = FindByName(type_name);
  if (!definition || IsContainer(definition->type)) return false;
  config::Widget widget;
  widget.id = "child";
  widget.type = definition->type;
  widget.type_name = definition->type_name;
  widget.settings_json = ChildSettingsText(child);
  std::string state_error;
  if (!ApplyStateAction(&widget, action, &state_error)) return false;
  json::Document parsed;
  if (!json::Document::Parse(widget.settings_json, json::Limits{}, &parsed, &state_error)) {
    if (error) *error = state_error;
    return false;
  }
  const cJSON* settings = parsed.root();
  if (!settings || !cJSON_IsObject(settings)) return false;
  cJSON* copy = cJSON_Duplicate(settings, 1);
  if (!copy) return false;
  cJSON_DeleteItemFromObjectCaseSensitive(child, "settings");
  cJSON_AddItemToObject(child, "settings", copy);
  return true;
}

}  // namespace

BuildResult BuildContainerWidgets(const UiContext& context) {
  if (!context.widget) return BuildResult{};
  if (context.nesting >= 2) return BuildResult{};
  switch (context.widget->type) {
    case config::WidgetType::kStack: return BuildStack(context);
    case config::WidgetType::kGroup: return BuildGroup(context);
    default: return BuildResult{};
  }
}

bool ApplyContainerAction(config::Widget* widget, const std::string& action,
                          std::string* error) {
  if (!widget) return false;
  json::Document document;
  std::string parse_error;
  const std::string input = widget->settings_json.empty() ? "{}" : widget->settings_json;
  if (!json::Document::Parse(input, json::Limits{}, &document, &parse_error) ||
      !document.root() || !cJSON_IsObject(document.root())) {
    if (error) *error = parse_error;
    return false;
  }
  cJSON* root = document.root();
  cJSON* children = cJSON_GetObjectItemCaseSensitive(root, "children");
  const int count = children && cJSON_IsArray(children) ? cJSON_GetArraySize(children) : 0;
  if (widget->type == config::WidgetType::kStack) {
    if (count == 0) return false;
    if (action == "stack.next" || action == "stack.prev") {
      const cJSON* index_item = cJSON_GetObjectItemCaseSensitive(root, "index");
      int index = index_item && cJSON_IsNumber(index_item)
                      ? static_cast<int>(index_item->valuedouble)
                      : 0;
      index = action == "stack.next" ? (index + 1) % count : (index - 1 + count) % count;
      cJSON_DeleteItemFromObjectCaseSensitive(root, "index");
      cJSON_AddNumberToObject(root, "index", index);
      cJSON_DeleteItemFromObjectCaseSensitive(root, "last_rotate_ms");
      cJSON_AddNumberToObject(
          root, "last_rotate_ms",
          static_cast<double>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                  std::chrono::system_clock::now().time_since_epoch())
                                  .count()));
      widget->settings_json = json::PrintUnformatted(root);
      return true;
    }
    if (action.rfind("stack.child:", 0) == 0) {
      const cJSON* index_item = cJSON_GetObjectItemCaseSensitive(root, "index");
      int index = index_item && cJSON_IsNumber(index_item)
                      ? static_cast<int>(index_item->valuedouble)
                      : 0;
      index = ((index % count) + count) % count;
      if (ApplyChildAction(cJSON_GetArrayItem(children, index), action.substr(12), error)) {
        widget->settings_json = json::PrintUnformatted(root);
        return true;
      }
    }
    return false;
  }
  if (widget->type == config::WidgetType::kGroup &&
      action.rfind("group.child:", 0) == 0) {
    const size_t colon = action.find(':', 12);
    if (colon == std::string::npos) return false;
    const int index = std::atoi(action.substr(12, colon - 12).c_str());
    if (index < 0 || index >= count) return false;
    if (ApplyChildAction(cJSON_GetArrayItem(children, index), action.substr(colon + 1),
                         error)) {
      widget->settings_json = json::PrintUnformatted(root);
      return true;
    }
  }
  return false;
}

}  // namespace dw::widget
