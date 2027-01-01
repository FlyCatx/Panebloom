// 功能：堆叠与组合容器。子组件设置保存在父组件 settings_json 的 children 数组；
// 渲染时构造只读子上下文并合并命中区域，动作路由到对应子项的设置。
// 约束：容器内部禁止再次嵌套容器；组合内部网格不可越界或重叠。

#include "widget/widget_ui.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <ctime>

#include "widget/scene_builder.h"
#include "common/json.h"
#include "cJSON.h"
#include "i18n/localization.h"
#include "layout/grid.h"
#include "widget/registry.h"

namespace dw::widget {
namespace {

int64_t CurrentTimeMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
      std::chrono::system_clock::now().time_since_epoch()).count();
}

bool IsContainer(config::WidgetType type) {
  return config::IsStack(type) || type == config::WidgetType::kGroup;
}

std::string ChildTypeName(const cJSON* child) {
  const cJSON* type = child ? cJSON_GetObjectItemCaseSensitive(child, "type") : nullptr;
  return cJSON_IsString(type) && type->valuestring ? type->valuestring : "";
}

std::string ChildSettingsText(const cJSON* child) {
  const cJSON* settings = child ? cJSON_GetObjectItemCaseSensitive(child, "settings") : nullptr;
  return settings && cJSON_IsObject(settings) ? json::PrintUnformatted(settings) : "{}";
}

// 功能：稳定子项 ID。优先使用保存的 childId；缺失时按父实例+索引生成，
// 不再让所有子项共用同一个 "<parent>.child"。
std::string ChildId(const cJSON* child, const config::Widget& parent, int index) {
  const cJSON* id = child ? cJSON_GetObjectItemCaseSensitive(child, "id") : nullptr;
  if (cJSON_IsString(id) && id->valuestring) {
    std::string value = id->valuestring;
    bool valid = !value.empty() && value.size() <= 64;
    for (char c : value) {
      const bool allowed = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                           (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
      if (!allowed) valid = false;
    }
    if (valid) return value;
  }
  return parent.id + ".child" + std::to_string(index);
}

layout::Span ChildSpan(const cJSON* child) {
  layout::Span span{2, 2};
  const cJSON* columns =
      child ? cJSON_GetObjectItemCaseSensitive(child, "columns") : nullptr;
  const cJSON* rows = child ? cJSON_GetObjectItemCaseSensitive(child, "rows") : nullptr;
  if (cJSON_IsNumber(columns) && cJSON_IsNumber(rows)) {
    layout::Span candidate{static_cast<int>(columns->valuedouble),
                           static_cast<int>(rows->valuedouble)};
    if (layout::LegalSpan(candidate)) span = candidate;
  }
  return span;
}

config::Widget MakeChild(const config::Widget& parent, const cJSON* child, int index,
                         double width, double height, const layout::Span& span) {
  config::Widget widget;
  widget.id = ChildId(child, parent, index);
  widget.type = config::WidgetType::kUnknown;
  const std::string type_name = ChildTypeName(child);
  if (const WidgetDefinition* definition = FindByName(type_name)) {
    widget.type = definition->type;
    widget.type_name = definition->type_name;
  }
  widget.settings_json = ChildSettingsText(child);
  widget.width = width;
  widget.height = height;
  widget.span_columns = span.columns;
  widget.span_rows = span.rows;
  widget.panel = config::UsesNativeSurface(widget.type);
  widget.font_family = parent.font_family;
  widget.text_color = parent.text_color;
  widget.background_opacity = parent.background_opacity;
  widget.display_name = parent.display_name;
  widget.placement = "placed";
  // 旧组件读取强类型字段而不是 settings JSON；容器子项需要把内容引用和
  // 常用显示选项映射回实例，才能显示真实时钟/天气/便签/待办而非默认占位。
  const Settings settings(widget);
  widget.alternate_style = settings.GetBool("alternate_style",false);
  switch (widget.type) {
    case config::WidgetType::kClock:
      widget.clock_face = settings.GetString("face","auto",16);
      widget.clock_hide_numbers = settings.GetBool("hide_numbers",false);
      widget.clock_format = settings.GetString("format", widget.clock_format, 32);
      widget.clock_show_date = settings.GetBool("show_date", false);
      widget.clock_show_weekday = settings.GetBool("show_weekday", false);
      widget.clock_24h = settings.GetBool("hour24", true);
      widget.clock_show_seconds = settings.GetBool("show_seconds", true);
      break;
    case config::WidgetType::kWeather:
      widget.weather_view = settings.GetString("view","auto",16);
      widget.weather_location = settings.GetString("location", widget.weather_location, 64);
      widget.weather_unit = settings.GetString("unit", widget.weather_unit, 16);
      widget.weather_refresh_minutes = settings.GetInt("refresh_minutes", 10, 5, 120);
      widget.weather_latitude =
          settings.GetNumber("latitude", widget.weather_latitude, -90.0, 90.0);
      widget.weather_longitude =
          settings.GetNumber("longitude", widget.weather_longitude, -180.0, 180.0);
      break;
    case config::WidgetType::kNote:
      widget.recent_notes = settings.GetBool("recent_notes",false);
      widget.note_id = settings.GetString("note_id", "", 64);
      widget.content_readonly = settings.GetBool("readonly", false);
      break;
    case config::WidgetType::kTodo:
      widget.list_id = settings.GetString("list_id", "", 64);
      widget.hide_done = settings.GetBool("hide_done", false);
      break;
    case config::WidgetType::kCountdown:
      widget.countdown_target_unix_ms = static_cast<int64_t>(
          settings.GetNumber("target", 0, 0, 1e15));
      widget.countdown_duration_ms = static_cast<int64_t>(
          settings.GetNumber("duration_ms", 0, 0, 1e12));
      widget.countdown_remind = settings.GetBool("remind", true);
      break;
    case config::WidgetType::kPomodoro:
      widget.pomodoro_focus_minutes = settings.GetInt("focus_minutes", 25, 1, 180);
      widget.pomodoro_short_minutes = settings.GetInt("short_minutes", 5, 1, 60);
      widget.pomodoro_long_minutes = settings.GetInt("long_minutes", 15, 1, 120);
      widget.pomodoro_rounds_before_long = settings.GetInt("rounds_before_long", 4, 2, 12);
      widget.pomodoro_completed_rounds = settings.GetInt("completed_rounds", 0, 0, 1000000);
      widget.pomodoro_auto_start = settings.GetBool("auto_start", false);
      widget.pomodoro_notified_phase = settings.GetString("notified_phase", "", 64);
      widget.pomodoro_phase = settings.GetString("phase", "focus", 8);
      widget.pomodoro_running = settings.GetBool("running", false);
      widget.pomodoro_deadline_unix_ms = static_cast<int64_t>(
          settings.GetNumber("deadline", 0, 0, 1e15));
      widget.pomodoro_remaining_ms = static_cast<int64_t>(
          settings.GetNumber("remaining_ms", 0, 0, 1e12));
      break;
    default:
      break;
  }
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

BuildResult BuildChild(const UiContext& context, const cJSON* child, int index, double width,
                       double height, double x, double y, const std::string& prefix,
                       const layout::Span& span) {
  BuildResult merged;
  if (!child || width <= 1 || height <= 1 || context.nesting >= 2) return merged;
  const std::string type_name = ChildTypeName(child);
  if (type_name.empty()) return merged;
  const WidgetDefinition* definition = FindByName(type_name);
  if (!definition || IsContainer(definition->type)) return merged;
  config::Widget widget = MakeChild(*context.widget, child, index, width, height, span);
  BuildResult child_result;
  if (context.build_child && (Handles(widget.type) || widget.type == config::WidgetType::kWeather ||
                              widget.type == config::WidgetType::kNote || widget.type == config::WidgetType::kTodo)) {
    child_result = context.build_child(widget);
  } else if (!Handles(widget.type)) {
    // 旧组件走同一个场景入口，保持桌面和容器的按钮与文字位置一致。
    app::SceneContext scene_context;
    scene_context.widget = &widget;
    scene_context.theme = context.theme;
    scene_context.data_snapshot = context.data;
    scene_context.weather = context.weather;
    scene_context.content = context.content;
    scene_context.settings = context.settings;
    scene_context.now_unix_ms = context.now_ms;
    scene_context.wallpaper_backdrop = context.wallpaper_backdrop;
    scene_context.widget_light_mode = context.widget_light_mode;
    scene_context.card_tokens = context.card_tokens;
    const bool supports_child_actions = widget.type == config::WidgetType::kNote || widget.type == config::WidgetType::kTodo ||
                                       widget.type == config::WidgetType::kPomodoro;
    child_result.scene = app::BuildWidgetScene(scene_context,
        supports_child_actions ? &child_result.hits : nullptr);
    child_result.next_update_ms = app::NextWidgetDeadlineMs(widget, context.now_ms);
  } else {
    UiContext nested = context;
    nested.widget = &widget;
    nested.width = width;
    nested.height = height;
    nested.columns = span.columns;
    nested.rows = span.rows;
    nested.nesting = context.nesting + 1;
    child_result = Build(nested);
  }
  if(context.widget->type==config::WidgetType::kGroup){
    const double radius=std::min({20.,width*.22,height*.22});
    constexpr double scale=.94;
    const double dx=width*(1-scale)/2,dy=height*(1-scale)/2;
    for(auto& cmd:child_result.scene.commands){
      cmd.tile={x,y,width,height,radius};
      if((cmd.op==scene::Op::kRect || cmd.op==scene::Op::kRoundRect) &&
         cmd.x==0 && cmd.y==0 && cmd.width>=width-1 && cmd.height>=height-1){
        cmd.op=scene::Op::kRoundRect;
        cmd.radius=radius;
        cmd.color.a=std::min(cmd.color.a,.42f);
        continue;
      }
      cmd.x=cmd.x*scale+dx;cmd.y=cmd.y*scale+dy;
      cmd.center_x=cmd.center_x*scale+dx;cmd.center_y=cmd.center_y*scale+dy;
      cmd.width*=scale;cmd.height*=scale;cmd.radius*=scale;
      cmd.font_size*=scale;cmd.line_width*=scale;
    }
    for(auto& hit:child_result.hits){
      hit.x=hit.x*scale+dx;hit.y=hit.y*scale+dy;
      hit.width*=scale;hit.height*=scale;
    }
  }
  OffsetScene(&child_result.scene, x, y);
  for (scene::Command& command : child_result.scene.commands) {
    merged.scene.commands.push_back(std::move(command));
  }
  for (HitRegion& hit : child_result.hits) {
    const double right = std::min(width, hit.x + hit.width);
    const double bottom = std::min(height, hit.y + hit.height);
    hit.x = std::max(0.0, hit.x);
    hit.y = std::max(0.0, hit.y);
    hit.width = right - hit.x;
    hit.height = bottom - hit.y;
    if (hit.width <= 0 || hit.height <= 0) continue;
    hit.x += x;
    hit.y += y;
    hit.action = prefix + hit.action;
    merged.hits.push_back(std::move(hit));
  }
  merged.next_update_ms = child_result.next_update_ms;
  return merged;
}

int StackPage(const cJSON* root, int count, int64_t now, int64_t* next) {
  const cJSON* index_item = cJSON_GetObjectItemCaseSensitive(root, "index");
  int index = index_item && cJSON_IsNumber(index_item)
                  ? static_cast<int>(index_item->valuedouble)
                  : 0;
  index = ((index % count) + count) % count;
  const cJSON* rotate = cJSON_GetObjectItemCaseSensitive(root, "rotate_seconds");
  int64_t rotate_ms = 0;
  if (rotate && cJSON_IsNumber(rotate) && rotate->valuedouble > 0) {
    rotate_ms = static_cast<int64_t>(std::clamp(rotate->valuedouble, 1.0, 86400.0) * 1000.0);
  }
  int64_t next_rotation_ms = 0;
  if (rotate_ms > 0) {
    const cJSON* last = cJSON_GetObjectItemCaseSensitive(root, "last_rotate_ms");
    const int64_t last_ms = last && cJSON_IsNumber(last)
                                ? static_cast<int64_t>(last->valuedouble)
                                : 0;
    // 新容器 last_rotate_ms 可能为 0；不能把 Unix 纪元当起点导致首次打开就
    // 跳到任意索引。无效/未来时间视为“现在”，从保存的 index 开始计时。
    const int64_t effective_last =
        (last_ms <= 0 || last_ms > now) ? now : last_ms;
    const int64_t elapsed = std::max<int64_t>(0, now - effective_last);
    const int64_t steps = elapsed / rotate_ms;
    // 先按真实时间推进可见索引；到截止时间再请求重建，不靠 1 秒重绘伪装轮换。
    index = static_cast<int>((index + steps) % count);
    next_rotation_ms = rotate_ms - (elapsed % rotate_ms);
    if (next_rotation_ms <= 0) next_rotation_ms = rotate_ms;
  }
  if (next) *next = next_rotation_ms;
  return index;
}

int CurrentPage(const config::Widget& parent, const cJSON* root, int count, int64_t now,
                int64_t* next) {
  if (parent.type != config::WidgetType::kSmartStack)
    return StackPage(root, count, now, next);
  const Settings settings(parent);
  const int64_t manual = static_cast<int64_t>(settings.GetNumber("last_rotate_ms", 0, 0, 1e15));
  const int chosen = settings.GetInt("index", 0, 0, count - 1);
  if (settings.GetBool("pinned", false)) return chosen;
  if (manual > 0 && now >= manual && now - manual < 900000) {
    if (next) *next = 900000 - (now - manual);
    return chosen;
  }
  const time_t timestamp = static_cast<time_t>(now / 1000);
  std::tm local{};
  if (localtime_s(&local, &timestamp)) return chosen;
  if (next) *next = 60000 - now % 60000;
  const int hour = local.tm_hour;
  const char* preferred = hour < 6 ? "clock" : hour < 9 ? "weather" :
                          hour < 12 ? "schedule" : hour < 18 ? "todo" :
                          hour < 22 ? "habit" : "clock";
  const auto* children = cJSON_GetObjectItemCaseSensitive(root, "children");
  int media_page = -1;
  int page = (hour / 3) % count;
  for (int i = 0; i < count; ++i) {
    const auto* child = cJSON_GetArrayItem(children, i);
    const auto type = ChildTypeName(child);
    if (type == preferred) page = i;
    if (type == "media" && parent.stack_media_playing) media_page = i;
    if (type == "pomodoro" && MakeChild(parent, child, i, 0, 0, ChildSpan(child)).pomodoro_running)
      return i;
  }
  return media_page >= 0 ? media_page : page;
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
  int64_t next_rotation_ms = 0;
  const int index = CurrentPage(*context.widget, root, count, context.now_ms, &next_rotation_ms);
  const double chrome = 24.0;
  const double body_height = std::max(20.0, context.height - chrome);
  const layout::Span child_span = context.widget->type == config::WidgetType::kSmartStack
      ? layout::Span{context.widget->span_columns, context.widget->span_rows}
      : ChildSpan(cJSON_GetArrayItem(children, index));
  BuildResult child =
      BuildChild(context, cJSON_GetArrayItem(children, index), index, context.width,
                 body_height, 0, chrome,
                 "stack.child:" + std::to_string(index) + ":" +
                     ChildId(cJSON_GetArrayItem(children, index), *context.widget, index) + ":",
                 child_span);
  // 堆叠只使用当前页的底板，轮换条和内容共用同一外轮廓。
  if (!child.scene.commands.empty() && !result.scene.commands.empty()) {
    auto& first_card = child.scene.commands.front();
    if (first_card.op==scene::Op::kRoundRect && first_card.width==context.width &&
        first_card.height==body_height && first_card.y==chrome) {
      first_card.y=0;
      first_card.height=context.height;
      first_card.radius=result.scene.commands.front().radius;
      result.scene.commands.clear();
    }
  }
  for (scene::Command& command : child.scene.commands) {
    result.scene.commands.push_back(std::move(command));
  }
  result.hits = std::move(child.hits);
  // 顶部轮换条：上一项 / 序号 / 下一项。
  AddText(&result.scene, 4, 4, 22, 18, "‹", 13, 600, ThemeText(context), "center");
  const int dots = std::min(count, 7);
  const int first = std::clamp(index - 3, 0, count - dots);
  for (int i = 0; i < dots; ++i)
    AddCircle(&result.scene, context.width / 2 + (i - (dots - 1) * .5) * 8, chrome / 2,
              i + first == index ? 2.7 : 1.8,
              i + first == index ? ThemeText(context) : ThemeMuted(context));
  AddText(&result.scene, context.width - 26, 4, 22, 18, "›", 12, 600, ThemeText(context),
          "center");
  AddHit(&result, 0, 0, 26, chrome, "stack.prev", i18n::T(i18n::S::kPreviousItem));
  AddHit(&result, context.width - 28, 0, 28, chrome, "stack.next", i18n::T(i18n::S::kNextItem));
  if (context.widget->type == config::WidgetType::kSmartStack) {
    const bool pinned = Settings(*context.widget).GetBool("pinned", false);
    AddHit(&result, 28, 0, context.width - 56, chrome, "stack.pin", i18n::T(i18n::S::kAtlasPanelPin));
    if (pinned) AddText(&result.scene, 26, 4, 20, 18, "◆", 10, 600, ThemeText(context), "center");
  }
  if (next_rotation_ms > 0) {
    result.next_update_ms = child.next_update_ms > 0
                                ? std::min(child.next_update_ms, next_rotation_ms)
                                : next_rotation_ms;
  } else {
    result.next_update_ms = child.next_update_ms;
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
    // 直接使用子卡自己的底板，避免叠加第二层边框。
    BuildResult child_result = BuildChild(context, child, i, width - 4, height - 4, x + 2,
                                          y + 2,
                                          "group.child:" + std::to_string(i) + ":" +
                                              ChildId(child, *context.widget, i) + ":",
                                          placement.span);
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

void WriteChildPomodoro(cJSON* root, const config::Widget& widget) {
  const auto replace_number = [root](const char* key, int64_t value) {
    cJSON_DeleteItemFromObjectCaseSensitive(root, key);
    cJSON_AddNumberToObject(root, key, static_cast<double>(value));
  };
  replace_number("deadline", widget.pomodoro_deadline_unix_ms);
  replace_number("remaining_ms", widget.pomodoro_remaining_ms);
  replace_number("completed_rounds", widget.pomodoro_completed_rounds);
  cJSON_DeleteItemFromObjectCaseSensitive(root, "running");
  cJSON_AddBoolToObject(root, "running", widget.pomodoro_running);
  cJSON_DeleteItemFromObjectCaseSensitive(root, "phase");
  cJSON_AddStringToObject(root, "phase", widget.pomodoro_phase.c_str());
  cJSON_DeleteItemFromObjectCaseSensitive(root, "notified_phase");
  if (!widget.pomodoro_notified_phase.empty()) {
    cJSON_AddStringToObject(root, "notified_phase", widget.pomodoro_notified_phase.c_str());
  }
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
  if (widget.type == config::WidgetType::kPomodoro && action.rfind("pomodoro.", 0) == 0) {
    widget = MakeChild(widget, child, 0, 0, 0, ChildSpan(child));
    json::Document document;
    if (!json::Document::Parse(widget.settings_json, json::Limits{}, &document, error) ||
        !ChangePomodoro(widget, action.substr(9), CurrentTimeMs(), error)) return false;
    WriteChildPomodoro(document.root(), widget);
    widget.settings_json = json::PrintUnformatted(document.root());
  } else if (widget.type == config::WidgetType::kTodo && action == "todo.toggle_hide") {
    json::Document document;
    if (!json::Document::Parse(widget.settings_json, json::Limits{}, &document, error)) {
      return false;
    }
    const bool hide_done = Settings(widget).GetBool("hide_done", false);
    cJSON_DeleteItemFromObjectCaseSensitive(document.root(), "hide_done");
    cJSON_AddBoolToObject(document.root(), "hide_done", !hide_done);
    widget.settings_json = json::PrintUnformatted(document.root());
  } else if (!ApplyStateAction(&widget, action, error)) {
    return false;
  }
  json::Document parsed;
  if (!json::Document::Parse(widget.settings_json, json::Limits{}, &parsed, error)) {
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

std::vector<config::Widget> VisibleContainerChildren(const config::Widget& widget, int64_t now) {
  std::vector<config::Widget> result;
  if (!IsContainer(widget.type)) return result;
  json::Document document;
  if (!json::Document::Parse(widget.settings_json, json::Limits{}, &document, nullptr)) return result;
  const cJSON* children = cJSON_GetObjectItemCaseSensitive(document.root(), "children");
  if (!cJSON_IsArray(children)) return result;
  const int count = cJSON_GetArraySize(children);
  if (count <= 0) return result;
  const int first = config::IsStack(widget.type)
      ? CurrentPage(widget, document.root(), count, now, nullptr) : 0;
  const int end = config::IsStack(widget.type) ? first + 1 : count;
  for (int index = first; index < end; ++index) {
    const cJSON* item = cJSON_GetArrayItem(children, index);
    result.push_back(MakeChild(widget, item, index, 0, 0, ChildSpan(item)));
  }
  return result;
}

bool AdvanceContainerTimers(config::Widget& widget, int64_t now) {
  json::Document document;
  if (!json::Document::Parse(widget.settings_json, json::Limits{}, &document, nullptr) ||
      !cJSON_IsObject(document.root())) return false;
  cJSON* root = document.root();
  bool changed = false;
  if (widget.type == config::WidgetType::kStack) {
    const Settings settings(widget);
    if (settings.GetNumber("rotate_seconds", 0, 0, 86400) > 0 &&
        settings.GetNumber("last_rotate_ms", 0, 0, 1e15) <= 0) {
      cJSON_DeleteItemFromObjectCaseSensitive(root, "last_rotate_ms");
      cJSON_AddNumberToObject(root, "last_rotate_ms", static_cast<double>(now));
      changed = true;
    }
  }
  cJSON* children = cJSON_GetObjectItemCaseSensitive(root, "children");
  cJSON* item = nullptr;
  cJSON_ArrayForEach(item, children) {
    if (ChildTypeName(item) != "pomodoro") continue;
    config::Widget child = MakeChild(widget, item, 0, 0, 0, ChildSpan(item));
    if (!AdvancePomodoro(child, now)) continue;
    cJSON* settings = cJSON_GetObjectItemCaseSensitive(item, "settings");
    if (!cJSON_IsObject(settings)) continue;
    WriteChildPomodoro(settings, child);
    changed = true;
  }
  if (changed) widget.settings_json = json::PrintUnformatted(root);
  return changed;
}

BuildResult BuildContainerWidgets(const UiContext& context) {
  if (!context.widget) return BuildResult{};
  if (context.nesting >= 2) return BuildResult{};
  switch (context.widget->type) {
    case config::WidgetType::kSmartStack: case config::WidgetType::kStack: return BuildStack(context);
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
  if (config::IsStack(widget->type)) {
    if (count == 0) return false;
    if (action == "stack.pin" && widget->type == config::WidgetType::kSmartStack) {
      const int current = CurrentPage(*widget, root, count, CurrentTimeMs(), nullptr);
      const bool pinned = Settings(*widget).GetBool("pinned", false);
      cJSON_DeleteItemFromObjectCaseSensitive(root, "index");
      cJSON_AddNumberToObject(root, "index", current);
      cJSON_DeleteItemFromObjectCaseSensitive(root, "pinned");
      cJSON_AddBoolToObject(root, "pinned", !pinned);
      cJSON_DeleteItemFromObjectCaseSensitive(root, "last_rotate_ms");
      widget->settings_json = json::PrintUnformatted(root);
      return true;
    }
    if (action == "stack.next" || action == "stack.prev") {
      const cJSON* index_item = cJSON_GetObjectItemCaseSensitive(root, "index");
      int index = index_item && cJSON_IsNumber(index_item)
                      ? static_cast<int>(index_item->valuedouble)
                      : 0;
      // 自动轮换后可见索引可能已推进；手动切换从当前可见项继续，避免跳回。
      const cJSON* rotate = cJSON_GetObjectItemCaseSensitive(root, "rotate_seconds");
      if (rotate && cJSON_IsNumber(rotate) && rotate->valuedouble > 0) {
        const cJSON* last = cJSON_GetObjectItemCaseSensitive(root, "last_rotate_ms");
        const int64_t last_ms = last && cJSON_IsNumber(last)
                                    ? static_cast<int64_t>(last->valuedouble)
                                    : 0;
        if (last_ms > 0) {
          const int64_t period =
              static_cast<int64_t>(std::clamp(rotate->valuedouble, 1.0, 86400.0) * 1000.0);
          const int64_t now = static_cast<int64_t>(
              std::chrono::duration_cast<std::chrono::milliseconds>(
                  std::chrono::system_clock::now().time_since_epoch())
                  .count());
          index = static_cast<int>((index + std::max<int64_t>(0, now - last_ms) / period) %
                                   count);
        }
      }
      if (widget->type == config::WidgetType::kSmartStack)
        index = CurrentPage(*widget, root, count, CurrentTimeMs(), nullptr);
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
  }
  if ((config::IsStack(widget->type) && action.rfind("stack.child:", 0) == 0) ||
      (widget->type == config::WidgetType::kGroup && action.rfind("group.child:", 0) == 0)) {
    const size_t first = action.find(':', 12);
    if (first == std::string::npos) return false;
    const size_t second = action.find(':', first + 1);
    if (second == std::string::npos) return false;
    const int index = std::atoi(action.substr(12, first - 12).c_str());
    if (index < 0 || index >= count) return false;
    const cJSON* item = cJSON_GetArrayItem(children, index);
    if (ChildId(item, *widget, index) != action.substr(first + 1, second - first - 1)) return false;
    if (ApplyChildAction(cJSON_GetArrayItem(children, index), action.substr(second + 1),
                         error)) {
      widget->settings_json = json::PrintUnformatted(root);
      return true;
    }
  }
  return false;
}

bool ResolveContainerChild(const config::Widget& parent, const std::string& action,
                           config::Widget* child, std::string* child_action,
                           std::string* error) {
  if (!child || !child_action) return false;
  json::Document document;
  if (!json::Document::Parse(parent.settings_json.empty() ? "{}" : parent.settings_json,
                             json::Limits{}, &document, error) ||
      !document.root() || !cJSON_IsObject(document.root())) {
    return false;
  }
  const cJSON* children = cJSON_GetObjectItemCaseSensitive(document.root(), "children");
  const int count = children && cJSON_IsArray(children) ? cJSON_GetArraySize(children) : 0;
  if (count == 0) return false;
  int index = -1;
  std::string tail;
  std::string expected_id;
  if ((config::IsStack(parent.type) && action.rfind("stack.child:", 0) == 0) ||
      (parent.type == config::WidgetType::kGroup && action.rfind("group.child:", 0) == 0)) {
    const size_t first = action.find(':', 12);
    const size_t second = first == std::string::npos ? std::string::npos
                                                     : action.find(':', first + 1);
    if (second == std::string::npos) return false;
    index = std::atoi(action.substr(12, first - 12).c_str());
    expected_id = action.substr(first + 1, second - first - 1);
    if (expected_id.empty()) return false;
    tail = action.substr(second + 1);
  } else {
    return false;
  }
  if (index < 0 || index >= count) return false;
  const cJSON* item = cJSON_GetArrayItem(children, index);
  if (!expected_id.empty() && ChildId(item, parent, index) != expected_id) return false;
  const WidgetDefinition* definition = FindByName(ChildTypeName(item));
  if (!definition || IsContainer(definition->type)) return false;
  *child = MakeChild(parent, item, index, 160.0, 120.0, ChildSpan(item));
  *child_action = tail;
  return true;
}

// 异步回执须从最新运行时快照取子项，避免覆盖其余子项或已切换的模式。
bool RuntimeChild(const config::Widget& parent,const std::string& id,config::Widget* child) {
  json::Document document;
  if(!child||!json::Document::Parse(parent.settings_json,json::Limits{},&document,nullptr))return false;
  const auto* list=cJSON_GetObjectItemCaseSensitive(document.root(),"children");
  for(int i=0;i<cJSON_GetArraySize(list);++i){
    auto* item=cJSON_GetArrayItem(list,i);
    if(ChildId(item,parent,i)!=id)continue;
    *child=MakeChild(parent,item,i,160.,120.,ChildSpan(item));
    return true;
  }
  return false;
}

bool PersistContainerChild(config::Widget* parent, const config::Widget& child,
                           std::string* error) {
  if (!parent) return false;
  json::Document parent_document;
  if (!json::Document::Parse(parent->settings_json.empty() ? "{}" : parent->settings_json,
                             json::Limits{}, &parent_document, error) ||
      !parent_document.root() || !cJSON_IsObject(parent_document.root())) {
    return false;
  }
  cJSON* children = cJSON_GetObjectItemCaseSensitive(parent_document.root(), "children");
  if (!children || !cJSON_IsArray(children)) return false;
  json::Document child_document;
  if (!json::Document::Parse(child.settings_json.empty() ? "{}" : child.settings_json,
                             json::Limits{}, &child_document, error) ||
      !child_document.root() || !cJSON_IsObject(child_document.root())) {
    return false;
  }
  const int count = cJSON_GetArraySize(children);
  for (int i = 0; i < count; ++i) {
    cJSON* item = cJSON_GetArrayItem(children, i);
    if (ChildId(item, *parent, i) != child.id) continue;
    cJSON_DeleteItemFromObjectCaseSensitive(item, "settings");
    cJSON_AddItemToObject(item, "settings", cJSON_Duplicate(child_document.root(), 1));
    parent->settings_json = json::PrintUnformatted(parent_document.root());
    return true;
  }
  return false;
}

}  // namespace dw::widget
