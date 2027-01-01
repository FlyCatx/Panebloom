// 组件排版与命中区域工具。Settings 按原文缓存小型配置，缓存归调用线程所有。
#include "widget/widget_ui.h"
#include "ui/tokens.h"

#include "widget/widget_metrics.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>

#include "common/json.h"
#include "cJSON.h"
#include "common/strings.h"
#include "i18n/localization.h"
#include "widget/registry.h"

namespace dw::widget {
namespace {

bool IsLegacy(config::WidgetType type) {
  switch (type) {
    case config::WidgetType::kRect:
    case config::WidgetType::kText:
    case config::WidgetType::kClock:
    case config::WidgetType::kImage:
    case config::WidgetType::kData:
    case config::WidgetType::kPlugin:
    case config::WidgetType::kNote:
    case config::WidgetType::kTodo:
    case config::WidgetType::kCalendar:
    case config::WidgetType::kCountdown:
    case config::WidgetType::kPomodoro:
    case config::WidgetType::kQuickLaunch:
    case config::WidgetType::kTemplate:
    case config::WidgetType::kMap:
    case config::WidgetType::kScreenTime:
    case config::WidgetType::kStocks:
    case config::WidgetType::kWeather:
    case config::WidgetType::kUnknown:
      return true;
    default:
      return false;
  }
}

}  // namespace

class Settings::Impl {
 public:
  explicit Impl(const std::string& text) {
    if (text.empty() || text == "{}") return;
    valid = json::Document::Parse(text, json::Limits{}, &document, nullptr) &&
            cJSON_IsObject(document.root());
  }

  const cJSON* Find(const char* key) const {
    return valid && document.root() ? cJSON_GetObjectItemCaseSensitive(document.root(), key) : nullptr;
  }
  json::Document document;
  bool valid = true;
};

// 小配置按原文匹配，切换布局或撤销后不会复用旧值。每线程最多保留 32 份小文档。
Settings::Settings(const config::Widget& widget) {
  const auto& text = widget.settings_json;
  if (text.empty() || text == "{}") {
    static const auto empty = std::make_shared<const Impl>("{}");
    impl_ = empty;
  } else if (text.size() <= 2048) {
    struct Slot {
      std::string key;
      std::shared_ptr<const Impl> value;
    };
    thread_local std::array<Slot, 32> slots;
    auto& entry = slots[std::hash<std::string>{}(text) % slots.size()];
    if (entry.key != text) entry = {text, std::make_shared<const Impl>(text)};
    impl_ = entry.value;
  } else {
    impl_ = std::make_shared<const Impl>(text);
  }
  valid_ = impl_->valid;
}

bool Settings::GetBool(const char* key, bool fallback) const {
  const cJSON* item = impl_->Find(key);
  if (!item || !cJSON_IsBool(item)) return fallback;
  return cJSON_IsTrue(item) != 0;
}

double Settings::GetNumber(const char* key, double fallback, double minimum,
                           double maximum) const {
  const cJSON* item = impl_->Find(key);
  if (!item || !cJSON_IsNumber(item) || !std::isfinite(item->valuedouble)) return fallback;
  return std::clamp(item->valuedouble, minimum, maximum);
}

int Settings::GetInt(const char* key, int fallback, int minimum, int maximum) const {
  const double value = GetNumber(key, fallback, minimum, maximum);
  return std::clamp(static_cast<int>(std::lround(value)), minimum, maximum);
}

std::string Settings::GetString(const char* key, const std::string& fallback,
                                size_t maximum) const {
  const cJSON* item = impl_->Find(key);
  if (!item || !cJSON_IsString(item) || !item->valuestring) return fallback;
  std::string value = item->valuestring;
  if (value.size() > maximum) value.resize(maximum);
  if (!IsValidUtf8(value)) return fallback;
  return value;
}

bool IsSlideImage(const std::string& name) {
  const auto dot = name.rfind('.');
  if (dot == name.npos || name.size() - dot > 5) return false;
  const auto extension = ToLowerAscii(name.substr(dot));
  return extension == ".png" || extension == ".jpg" || extension == ".jpeg" ||
         extension == ".bmp" || extension == ".gif" || extension == ".webp";
}

bool Settings::Has(const char* key) const { return impl_->Find(key) != nullptr; }

bool Handles(config::WidgetType type) { return !IsLegacy(type); }

BuildResult Build(const UiContext& context) {
  BuildResult result;
  if (!context.widget) return result;
  switch (context.widget->type) {
    case config::WidgetType::kAnalogClock:
    case config::WidgetType::kDate:
    case config::WidgetType::kSchedule:
    case config::WidgetType::kStopwatch:
      return BuildTimeWidgets(context);
    case config::WidgetType::kHabit:
    case config::WidgetType::kTimetable:
    case config::WidgetType::kGoal:
      return BuildProductivityWidgets(context);
    case config::WidgetType::kBattery:
    case config::WidgetType::kControlCenter:
    case config::WidgetType::kToggle:
    case config::WidgetType::kFolder:
    case config::WidgetType::kMedia:
    case config::WidgetType::kClipboard:
      return BuildSystemWidgets(context);
    case config::WidgetType::kLinks:
    case config::WidgetType::kSearch:
    case config::WidgetType::kSlideshow:
    case config::WidgetType::kQuote:
    case config::WidgetType::kCalculator:
    case config::WidgetType::kConverter:
    case config::WidgetType::kColorPicker:
    case config::WidgetType::kTranslate:
    case config::WidgetType::kAiChat:
    case config::WidgetType::kGlass:
      return BuildToolWidgets(context);
    case config::WidgetType::kDice:
    case config::WidgetType::kGame2048:
    case config::WidgetType::kMinesweeper:
    case config::WidgetType::kTicTacToe:
      return BuildGameWidgets(context);
    case config::WidgetType::kSmartStack: case config::WidgetType::kStack:
    case config::WidgetType::kGroup:
      return BuildContainerWidgets(context);
    default:
      return result;
  }
}

bool ApplyStateAction(config::Widget* widget, const std::string& action, std::string* error) {
  if (!widget) return false;
  switch (widget->type) {
    case config::WidgetType::kStopwatch:
      return ApplyTimeAction(widget, action, error);
    case config::WidgetType::kHabit:
    case config::WidgetType::kGoal:
    case config::WidgetType::kTimetable:
      return ApplyProductivityAction(widget, action, error);
    case config::WidgetType::kBattery:
    case config::WidgetType::kControlCenter:
    case config::WidgetType::kToggle:
    case config::WidgetType::kFolder:
    case config::WidgetType::kMedia:
    case config::WidgetType::kClipboard:
      return ApplySystemAction(widget, action, error);
    case config::WidgetType::kLinks:
    case config::WidgetType::kSearch:
    case config::WidgetType::kSlideshow:
    case config::WidgetType::kQuote:
    case config::WidgetType::kCalculator:
    case config::WidgetType::kConverter:
    case config::WidgetType::kColorPicker:
    case config::WidgetType::kTranslate:
    case config::WidgetType::kGlass:
      return ApplyToolAction(widget, action, error);
    case config::WidgetType::kDice:
    case config::WidgetType::kGame2048:
    case config::WidgetType::kMinesweeper:
    case config::WidgetType::kTicTacToe:
      return ApplyGameAction(widget, action, error);
    case config::WidgetType::kSmartStack: case config::WidgetType::kStack:
    case config::WidgetType::kGroup:
      return ApplyContainerAction(widget, action, error);
    default:
      return false;
  }
}

bool IsHostAction(const std::string& action) {
  static const char* kPrefixes[] = {
      "game.expand", "open:", "copy:", "media.", "control.", "clipboard.", "color.", "folder.",
      "search.open:", "search.open", "launch:", "translate.", "ai.", "glass.",
      "slideshow.", "links.", "toggle.", "brightness.", "conv.edit.",
  };
  for (const char* prefix : kPrefixes) {
    if (action.rfind(prefix, 0) == 0) return true;
  }
  return action == "open" || action == "copy";
}

std::string Label(const config::Widget& widget) {
  if (!widget.display_name.empty()) return widget.display_name;
  if (const WidgetDefinition* definition = Find(widget.type)) {
    return i18n::T(definition->name);
  }
  return widget.type_name.empty() ? std::string("widget") : widget.type_name;
}

scene::Color ToSceneColor(const config::Color& color, double alpha) {
  scene::Color result;
  result.r = static_cast<float>(std::clamp<double>(color.r, 0.0, 1.0));
  result.g = static_cast<float>(std::clamp<double>(color.g, 0.0, 1.0));
  result.b = static_cast<float>(std::clamp<double>(color.b, 0.0, 1.0));
  result.a = static_cast<float>(std::clamp<double>(color.a * alpha, 0.0, 1.0));
  return result;
}

scene::Color ThemeText(const UiContext& context) {
  return ToSceneColor(context.theme ? context.theme->text : config::Color{0.95f, 0.96f, 0.98f, 1.0f},
                      context.widget ? context.widget->text_opacity : 1.0);
}

scene::Color ThemeMuted(const UiContext& context) {
  return ToSceneColor(context.theme ? context.theme->muted : config::Color{0.55f, 0.59f, 0.66f, 1.0f},
                      0.9);
}

scene::Color ThemeAccent(const UiContext& context) {
  return ToSceneColor(context.theme ? context.theme->accent : config::Color{0.30f, 0.64f, 1.0f, 1.0f});
}

scene::Color RGBA(uint32_t rgba) {
  scene::Color color;
  color.r = ((rgba >> 24) & 0xFF) / 255.0f;
  color.g = ((rgba >> 16) & 0xFF) / 255.0f;
  color.b = ((rgba >> 8) & 0xFF) / 255.0f;
  color.a = (rgba & 0xFF) / 255.0f;
  return color;
}

scene::Color Mix(const scene::Color& a, const scene::Color& b, double t) {
  const double clamped = std::clamp(t, 0.0, 1.0);
  scene::Color result;
  result.r = static_cast<float>(a.r + (b.r - a.r) * clamped);
  result.g = static_cast<float>(a.g + (b.g - a.g) * clamped);
  result.b = static_cast<float>(a.b + (b.b - a.b) * clamped);
  result.a = static_cast<float>(a.a + (b.a - a.a) * clamped);
  return result;
}

const ui::WidgetCardTokens& CardTokens(const UiContext& context) {
  static const ui::WidgetCardTokens defaults;
  return context.card_tokens ? *context.card_tokens : defaults;
}

double CardInset(const UiContext& context) {
  const auto& style = CardTokens(context);
  const double side = std::min(context.width, context.height);
  return std::clamp(side * 0.10, static_cast<double>(style.compact_inset),
                    static_cast<double>(style.inset));
}

void AddCardText(BuildResult* result, const UiContext&, double x, double y,
                 double width, double height, const std::string& text, double size,
                 int weight, scene::Color color, const char* align) {
  if (width <= 0.0 || height <= 0.0 || text.empty()) return;
  // 使用统一的中文字体和字号，再按小组件实际宽度收缩。
  static const ui::Typography typography;
  size = typography.Size(static_cast<float>(size));
  const double maximum = std::max(8.0, std::min(size, height * 0.92));
  const double font = app::widget_layout::FitFontSizeDip(text, width, maximum, 8.0);
  const auto line = app::widget_layout::TruncateTextToWidth(text, width, font);
  AddText(&result->scene, x, y, width, height, line, font, weight, color, align, false,
          "Microsoft YaHei");
}

void AddSvgIcon(scene::Scene* scene_value, double x, double y, double width, double height,
                std::string_view icon, scene::Color color) {
  if (width <= 0 || height <= 0 || icon.empty()) return;
  scene::Command command;
  command.op = scene::Op::kSvgIcon;
  command.x = x;
  command.y = y;
  command.width = width;
  command.height = height;
  command.image = icon;
  command.color = color;
  scene_value->commands.push_back(std::move(command));
}

void AddText(scene::Scene* scene_value, double x, double y, double width, double height,
             const std::string& text, double font_size, int weight,
             const scene::Color& color, const char* align, bool wrap,
             const std::string& family) {
  if (!scene_value || width <= 0 || height <= 0 || text.empty()) return;
  scene::Command command;
  command.op = scene::Op::kText;
  command.x = x;
  command.y = y;
  command.width = width;
  command.height = height;
  command.text = text;
  command.font_size = std::max(6.0, font_size);
  command.font_weight = weight;
  command.color = color;
  command.align = align ? align : "left";
  command.wrap = wrap;
  command.font_family = family;
  scene_value->commands.push_back(std::move(command));
}

void AddRoundRect(scene::Scene* scene_value, double x, double y, double width, double height,
                  double radius, const scene::Color& color) {
  if (!scene_value || width <= 0 || height <= 0) return;
  scene::Command command;
  command.op = scene::Op::kRoundRect;
  command.x = x;
  command.y = y;
  command.width = width;
  command.height = height;
  command.radius = radius;
  command.color = color;
  scene_value->commands.push_back(std::move(command));
}

void AddRect(scene::Scene* scene_value, double x, double y, double width, double height,
             const scene::Color& color) {
  if (!scene_value || width <= 0 || height <= 0) return;
  scene::Command command;
  command.op = scene::Op::kRect;
  command.x = x;
  command.y = y;
  command.width = width;
  command.height = height;
  command.color = color;
  scene_value->commands.push_back(std::move(command));
}

void AddProgressRing(scene::Scene* scene, double cx, double cy, double radius, double stroke,
                     double fraction, scene::Color track, scene::Color ink) {
  if (!scene || radius <= stroke || stroke <= 0) return;
  auto ring = [&](double progress, scene::Color color) {
    if (progress <= 0) return;
    AddCircle(scene, cx, cy, radius, color);
    auto& command = scene->commands.back();
    command.ring_fraction = std::min(1.0, progress);
    command.line_width = stroke;
  };
  ring(1.0, track);
  ring(fraction, ink);
}

void AddCircle(scene::Scene* scene_value, double center_x, double center_y, double radius,
               const scene::Color& color) {
  if (!scene_value || radius <= 0) return;
  scene::Command command;
  command.op = scene::Op::kCircle;
  command.center_x = center_x;
  command.center_y = center_y;
  command.radius = radius;
  command.color = color;
  scene_value->commands.push_back(std::move(command));
}

void AddLine(scene::Scene* scene_value, double x1, double y1, double x2, double y2,
             double width, const scene::Color& color) {
  if (!scene_value) return;
  scene::Command command;
  command.op = scene::Op::kLine;
  command.x = x1;
  command.y = y1;
  // 场景协议与渲染器共同使用 center_x/center_y 表示线段终点。
  command.center_x = x2;
  command.center_y = y2;
  command.line_width = std::max(0.5, width);
  command.color = color;
  scene_value->commands.push_back(std::move(command));
}

void AddHit(BuildResult* result, double x, double y, double width, double height,
            const std::string& action, const std::string& label) {
  if (!result || width <= 0 || height <= 0 || action.empty()) return;
  HitRegion hit;
  hit.x = x;
  hit.y = y;
  hit.width = width;
  hit.height = height;
  hit.action = action;
  hit.label = label;
  result->hits.push_back(std::move(hit));
}

void AddPanel(const UiContext& context, BuildResult* result) {
  if (!result || !context.widget) return;
  const config::Widget& widget = *context.widget;
  if (!widget.panel) return;
  double radius = widget.panel_radius >= 0 ? widget.panel_radius
                                           : (context.theme ? context.theme->corner_radius : 10.0);
  if (widget.panel_radius < 0) radius = CardTokens(context).radius;
  scene::Color color{0.0f, 0.0f, 0.0f, 0.0f};
  if (!config::UsesNativeSurface(widget.type) && !widget.background_color.empty()) {
    config::Color parsed;
    if (config::ParseColorHex(widget.background_color, &parsed)) {
      color = ToSceneColor(parsed, widget.background_opacity >= 0 ? widget.background_opacity : 1.0);
    }
  }
  if (color.a <= 0.0f) {
    config::Color base = context.theme ? context.theme->surface
                                       : config::Color{0.09f, 0.106f, 0.133f, 0.85f};
    const double opacity = !config::UsesNativeSurface(widget.type) && widget.background_opacity >= 0
                               ? widget.background_opacity
                               : 1.0;
    const bool paper = widget.type == config::WidgetType::kSchedule || widget.type == config::WidgetType::kDate;
    color = ToSceneColor(base, context.wallpaper_backdrop && !paper && !context.neutral_glass ? opacity * 0.72 : opacity);
  }
  AddRoundRect(&result->scene, 0, 0, context.width, context.height, radius, color);
  using Type = config::WidgetType;
  // 中性玻璃只画一层底色，跳过工具卡的纸面渐变。
  if (context.neutral_glass) return;
  // 工具卡使用与日历相同的圆角纸面和柔和明暗过渡，保留自定义背景。
  const bool utility=widget.type==Type::kQuickLaunch || widget.type==Type::kFolder ||
      widget.type==Type::kLinks || widget.type==Type::kSearch || widget.type==Type::kBattery ||
      widget.type==Type::kStopwatch || widget.type==Type::kCalculator || widget.type==Type::kConverter ||
      widget.type==Type::kClipboard || widget.type==Type::kControlCenter || widget.type==Type::kToggle;
  if (utility && widget.background_color.empty()) {
    auto& panel=result->scene.commands.back();
    panel.gradient=true;
    panel.color=Mix(color,context.widget_light_mode?scene::Color{1,1,1,color.a}:
                    scene::Color{.28f,.28f,.29f,color.a},.62);
    panel.gradient_end=Mix(color,context.widget_light_mode?scene::Color{.93f,.94f,.96f,color.a}:
                    scene::Color{.14f,.14f,.15f,color.a},.58);
  }
  if ((widget.type == Type::kDate || widget.type == Type::kSchedule) &&
      !context.widget_light_mode && widget.background_color.empty()) {
    auto& panel = result->scene.commands.back();
    panel.gradient = true;
    panel.gradient_end = {.18f,.18f,.18f,color.a};
  }
  if ((widget.type == Type::kHabit || widget.type == Type::kGoal || widget.type == Type::kQuote) &&
      widget.background_color.empty() && !result->scene.commands.empty()) {
    const auto& colors = CardTokens(context).surfaces;
    const auto tone = widget.type == Type::kHabit   ? colors.mint
                      : widget.type == Type::kQuote ? colors.ice
                                                    : colors.sky;
    auto& panel = result->scene.commands.back();
    panel.gradient = true;
    panel.gradient_end = Mix(color, {tone.r, tone.g, tone.b, color.a}, .26);
    if (widget.type==Type::kQuote && !context.widget_light_mode) {
      panel.color = {.27f,.29f,.40f,color.a};
      panel.gradient_end = {.12f,.13f,.22f,color.a};
    }
  }
}

double AddHeader(const UiContext& context, BuildResult* result, const std::string& title,
                 const std::string& trailing) {
  const double padding = 12.0;
  const double size = context.width < 220 ? 12.0 : 14.0;
  const double width = context.width - 2 * padding;
  const double trailing_width = trailing.empty() ? 0 : width * .37;
  AddCardText(result, context, padding, padding - 2, width - trailing_width, 24, title, size, 600,
              ThemeText(context));
  if (!trailing.empty()) {
    AddCardText(result, context, padding + width - trailing_width, padding - 2, trailing_width, 24,
                trailing, 11, 400, ThemeMuted(context), "right");
  }
  return padding + 24 + 4;
}

void AddGlyph(const UiContext& context, BuildResult* result, const std::string& glyph,
              const std::string& label) {
  const double cx = context.width / 2.0;
  const double cy = context.height / 2.0;
  const double radius = std::max(10.0, std::min(context.width, context.height) * 0.24);
  AddCircle(&result->scene, cx, cy, radius, Mix(ThemeAccent(context), RGBA(0x00000000), 0.72));
  AddText(&result->scene, cx - radius, cy - radius * 0.62, radius * 2, radius * 1.2, glyph,
          radius * 0.72, 600, ThemeText(context), "center");
  AddHit(result, 0, 0, context.width, context.height, "ai.click", label);
}

}  // namespace dw::widget
