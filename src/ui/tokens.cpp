/*
 * 功能：解析并校验设计 token，提供进程内只加载一次的类型化参数。
 * 主要函数：Tokens::LoadFromFile、ParseTokens、LoadTokensOnce。
 * 生命周期：全局 token 只读；单例首次加载失败时使用编译期默认值。
 */
#include "i18n/localization.h"
#include "ui/tokens.h"

#include <algorithm>
#include <cmath>
#include <mutex>
#include <string>

#include "common/json.h"
#include "common/path.h"
#include "cJSON.h"

namespace dw::ui {
namespace {

bool ReadNumber(const cJSON* object, const char* key, float minimum, float maximum,
                float* value) {
  const cJSON* item = cJSON_GetObjectItemCaseSensitive(object, key);
  if (!item || !cJSON_IsNumber(item) || !std::isfinite(item->valuedouble)) return false;
  const double number = item->valuedouble;
  if (number < minimum || number > maximum) return false;
  *value = static_cast<float>(number);
  return true;
}

bool ReadString(const cJSON* object, const char* key, std::string* value) {
  const cJSON* item = cJSON_GetObjectItemCaseSensitive(object, key);
  if (!item || !cJSON_IsString(item) || !item->valuestring) return false;
  *value = item->valuestring;
  return true;
}

bool ReadColorObject(const cJSON* object, const char* key, Color* color, std::string* error) {
  std::string text;
  if (!ReadString(object, key, &text)) {
    if (error) *error = std::string(i18n::T(i18n::S::kTokensMissingColor)) + key;
    return false;
  }
  if (!ParseColor(text, color)) {
    if (error) *error = std::string(i18n::T(i18n::S::kTokensInvalidColor)) + key;
    return false;
  }
  return true;
}

bool ReadPalette(const cJSON* object, Palette* palette, std::string* error) {
  const struct {
    const char* key;
    Color Palette::*member;
  } required[] = {{"window", &Palette::window},       {"card", &Palette::card},
                  {"control", &Palette::control},     {"hover", &Palette::hover},
                  {"pressed", &Palette::pressed},     {"text", &Palette::text},
                  {"secondary", &Palette::secondary}, {"disabled", &Palette::disabled},
                  {"border", &Palette::border},       {"accent", &Palette::accent},
                  {"focus", &Palette::focus},         {"error", &Palette::error}};
  for (const auto& item : required) {
    if (!ReadColorObject(object, item.key, &(palette->*item.member), error)) return false;
  }
  // 可选派生色：缺省时按首版规则推导，不引入第二套散落常量。
  palette->sidebar = Mix(palette->window, palette->card, 0.35f);
  palette->card_hover = Mix(palette->card, palette->hover, 0.55f);
  palette->selected = WithAlpha(palette->accent, 0.16f);
  palette->divider = WithAlpha(palette->border, 0.45f);
  palette->shadow = Color{0.0f, 0.0f, 0.0f, 0.28f};
  palette->white = Color{1.0f, 1.0f, 1.0f, 1.0f};
  palette->success = Color{0.18f, 0.74f, 0.36f, 1.0f};
  palette->warning = Color{0.95f, 0.63f, 0.11f, 1.0f};
  if (cJSON_IsObject(object)) {
    ReadColorObject(object, "sidebar", &palette->sidebar, nullptr);
    ReadColorObject(object, "card_hover", &palette->card_hover, nullptr);
    ReadColorObject(object, "selected", &palette->selected, nullptr);
    ReadColorObject(object, "divider", &palette->divider, nullptr);
    ReadColorObject(object, "success", &palette->success, nullptr);
    ReadColorObject(object, "warning", &palette->warning, nullptr);
  }
  return true;
}

bool ParseDocument(const cJSON* root, Tokens* tokens, std::string* error) {
  if (!cJSON_IsObject(root)) {
    if (error) *error = i18n::T(i18n::S::kTokensInvalidDesignTokensJsonRoot);
    return false;
  }
  const cJSON* version = cJSON_GetObjectItemCaseSensitive(root, "schema_version");
  if (!cJSON_IsNumber(version) || version->valuedouble != 1) {
    if (error) *error = i18n::T(i18n::S::kTokensDesignTokensJsonSchemaVersion);
    return false;
  }
  const cJSON* curve = cJSON_GetObjectItemCaseSensitive(root, "curve");
  float handle = 0.0f;
  float epsilon = 0.0f;
  if (!cJSON_IsObject(curve) || !ReadNumber(curve, "handle_factor", 0.0f, 2.0f, &handle) ||
      !ReadNumber(curve, "epsilon_factor", 0.0f, 1.0f, &epsilon)) {
    if (error) *error = i18n::T(i18n::S::kTokensMissingCurveParameters);
    return false;
  }
  // 用户给定的两个系数是视觉契约，不在运行期允许“自动优化”。
  if (std::fabs(handle - 0.675f) > 1e-7f || std::fabs(epsilon - 0.000155f) > 1e-9f) {
    if (error) *error = i18n::T(i18n::S::kTokensCurveCoefficientsMustBe0);
    return false;
  }
  tokens->curve_handle = handle;
  tokens->curve_epsilon = epsilon;

  const cJSON* spacing = cJSON_GetObjectItemCaseSensitive(root, "spacing");
  if (cJSON_IsArray(spacing) && cJSON_GetArraySize(spacing) == 6) {
    for (int i = 0; i < 6; ++i) {
      const cJSON* item = cJSON_GetArrayItem(spacing, i);
      if (!cJSON_IsNumber(item) || item->valuedouble <= 0 || item->valuedouble > 128) {
        if (error) *error = i18n::T(i18n::S::kTokensInvalidSpacing);
        return false;
      }
      tokens->spacing[i] = static_cast<float>(item->valuedouble);
    }
  }

  const cJSON* radii = cJSON_GetObjectItemCaseSensitive(root, "radii");
  if (cJSON_IsObject(radii)) {
    ReadNumber(radii, "window", 0.0f, 64.0f, &tokens->radii.window);
    ReadNumber(radii, "card", 0.0f, 64.0f, &tokens->radii.card);
    ReadNumber(radii, "control", 0.0f, 64.0f, &tokens->radii.control);
    ReadNumber(radii, "menu", 0.0f, 64.0f, &tokens->radii.menu);
  }
  if (const auto* menu = cJSON_GetObjectItemCaseSensitive(root, "context_menu")) {
    auto& style = tokens->context_menu;
    ReadNumber(menu, "radius", 8, 32, &style.radius);
    ReadNumber(menu, "row", 24, 48, &style.row);
    ReadNumber(menu, "padding", 4, 16, &style.padding);
    ReadNumber(menu, "side", 8, 24, &style.side);
    ReadNumber(menu, "check", 14, 24, &style.check);
    ReadNumber(menu, "separator", 8, 32, &style.separator);
    ReadNumber(menu, "hover_inset", 2, 10, &style.hover_inset);
    ReadNumber(menu, "min_width", 160, 320, &style.min_width);
    ReadString(menu, "family", &style.family);
    ReadNumber(menu, "size", 12, 20, &style.body.size);
    float weight = static_cast<float>(style.body.weight);
    if (ReadNumber(menu, "weight", 400, 800, &weight))
      style.body.weight = static_cast<int>(std::lround(weight));
    const auto read_colors = [&](const char* key, ContextMenuStyle::Colors& colors) {
      const auto* values = cJSON_GetObjectItemCaseSensitive(menu, key);
      if (!cJSON_IsObject(values)) return;
      ReadColorObject(values, "fill", &colors.fill, nullptr);
      ReadColorObject(values, "text", &colors.text, nullptr);
      ReadColorObject(values, "hover", &colors.hover, nullptr);
      ReadColorObject(values, "divider", &colors.divider, nullptr);
    };
    read_colors("dark", style.dark);
    read_colors("light", style.light);
    ReadNumber(menu, "glass_blur_dip", 0, 48, &style.glass_blur_dip);
  }
  if (const auto* edge = cJSON_GetObjectItemCaseSensitive(root, "popup_edge")) {
    auto& style = tokens->popup_edge;
    ReadNumber(edge, "gaussian_blur_dip", 0, 48, &style.gaussian_blur_dip);
    ReadNumber(edge, "highlight", 0, .5f, &style.highlight);
    ReadNumber(edge, "side", 0, .3f, &style.side);
    ReadNumber(edge, "picker_edge", 0, .3f, &style.picker_edge);
    ReadNumber(edge, "glow", 0, .2f, &style.glow);
    ReadNumber(edge, "depth", 3, 6, &style.depth);
  }
  const cJSON* sizes = cJSON_GetObjectItemCaseSensitive(root, "sizes");
  if (cJSON_IsObject(sizes)) {
    ReadNumber(sizes, "titlebar", 24.0f, 96.0f, &tokens->sizes.titlebar);
    ReadNumber(sizes, "sidebar", 120.0f, 320.0f, &tokens->sizes.sidebar);
    ReadNumber(sizes, "sidebar_compact", 100.0f, 320.0f, &tokens->sizes.sidebar_compact);
    ReadNumber(sizes, "control", 20.0f, 64.0f, &tokens->sizes.control);
    ReadNumber(sizes, "setting_row_min", 32.0f, 120.0f, &tokens->sizes.setting_row_min);
    ReadNumber(sizes, "traffic_dot", 6.0f, 24.0f, &tokens->sizes.traffic_dot);
    ReadNumber(sizes, "traffic_center_step", 10.0f, 40.0f, &tokens->sizes.traffic_step);
    ReadNumber(sizes, "traffic_hit_width", 10.0f, 40.0f, &tokens->sizes.traffic_hit_width);
    ReadNumber(sizes, "traffic_hit_height", 10.0f, 40.0f, &tokens->sizes.traffic_hit_height);
  }

  if (const auto* e=cJSON_GetObjectItemCaseSensitive(root, "glass_edge"); cJSON_IsObject(e)) {
    ReadNumber(e, "rim", 0.f, 1.f, &tokens->glass_edge.rim);
    ReadNumber(e, "inner", 0.f, .4f, &tokens->glass_edge.inner);
    ReadNumber(e, "width_dip", 3.f, 6.f, &tokens->glass_edge.width_dip);
    ReadNumber(e, "side", 0.f, .5f, &tokens->glass_edge.side);
  }
  const cJSON* typography = cJSON_GetObjectItemCaseSensitive(root, "typography");
  if (cJSON_IsObject(typography)) {
    ReadString(typography, "cjk", &tokens->typography.cjk_family);
    ReadString(typography, "latin", &tokens->typography.latin_family);
    const struct {
      const char* key;
      TypeStyle* style;
    } styles[] = {{"body", &tokens->typography.body},
                  {"caption", &tokens->typography.caption},
                  {"section", &tokens->typography.section},
                  {"title", &tokens->typography.title}, {"micro", &tokens->typography.micro},
                  {"heading", &tokens->typography.heading}};
    for (const auto& item : styles) {
      const cJSON* style = cJSON_GetObjectItemCaseSensitive(typography, item.key);
      if (!cJSON_IsObject(style)) continue;
      float size = item.style->size;
      float weight = static_cast<float>(item.style->weight);
      if (ReadNumber(style, "size", 8.0f, 72.0f, &size)) item.style->size = size;
      if (ReadNumber(style, "weight", 100.0f, 900.0f, &weight)) {
        item.style->weight = static_cast<int>(std::lround(weight));
      }
    }
  }

  if (const auto* weather = cJSON_GetObjectItemCaseSensitive(root,"weather_panel")) {
    auto& style=tokens->weather;
    ReadNumber(weather,"city",18,26,&style.city);
    ReadNumber(weather,"temperature",42,58,&style.temperature);
    ReadNumber(weather,"extremes",24,36,&style.extremes);
    ReadNumber(weather,"radius",8,24,&style.radius);
    ReadColorObject(weather,"panel",&style.panel,nullptr);
    ReadColorObject(weather,"accent",&style.accent,nullptr);
  }
  const cJSON* card = cJSON_GetObjectItemCaseSensitive(root, "widget_card");
  if (cJSON_IsObject(card)) {
    auto& style = tokens->widget_card;
    style.typography = tokens->typography;
    ReadNumber(card, "glass_dark", 0.0f, 1.0f, &style.glass_dark);
    ReadNumber(card, "glass_light", 0.0f, 1.0f, &style.glass_light);
    ReadNumber(card, "glass_tinted", 0.0f, 1.0f, &style.glass_tinted);
    ReadNumber(card, "glass_weather", 0.0f, 1.0f, &style.glass_weather);
    ReadNumber(card, "glass_plain", 0.0f, 1.0f, &style.glass_plain);
    ReadNumber(card, "phase_tint", 0.0f, 1.0f, &style.phase_tint);
    ReadNumber(card, "date_size", 32, 120, &style.date_size);
    ReadNumber(card, "temperature_size", 24, 96, &style.temperature_size);
    const auto* surfaces = cJSON_GetObjectItemCaseSensitive(card, "surfaces");
    if (cJSON_IsObject(surfaces)) {
      ReadColorObject(surfaces, "paper", &style.surfaces.paper, nullptr);
      ReadColorObject(surfaces, "charcoal", &style.surfaces.charcoal, nullptr);
      ReadColorObject(surfaces, "red", &style.surfaces.red, nullptr);
      ReadColorObject(surfaces, "night", &style.surfaces.night, nullptr);
      ReadColorObject(surfaces, "blue", &style.surfaces.blue, nullptr);
      ReadColorObject(surfaces, "sky", &style.surfaces.sky, nullptr);
      ReadColorObject(surfaces, "rain", &style.surfaces.rain, nullptr);
      ReadColorObject(surfaces, "storm", &style.surfaces.storm, nullptr);
      ReadColorObject(surfaces, "orange", &style.surfaces.orange, nullptr);
      ReadColorObject(surfaces, "sun", &style.surfaces.sun, nullptr);
      ReadColorObject(surfaces, "ice", &style.surfaces.ice, nullptr);
      ReadColorObject(surfaces, "mint", &style.surfaces.mint, nullptr);
      ReadColorObject(surfaces, "up", &style.surfaces.up, nullptr);
      ReadColorObject(surfaces, "down", &style.surfaces.down, nullptr);
      ReadColorObject(surfaces, "white", &style.surfaces.white, nullptr);
      ReadColorObject(surfaces, "mist", &style.surfaces.mist, nullptr);
      ReadColorObject(surfaces, "graph", &style.surfaces.graph, nullptr);
      ReadColorObject(surfaces, "ink", &style.surfaces.ink, nullptr);
      ReadColorObject(surfaces, "gray", &style.surfaces.gray, nullptr);
    }
    ReadNumber(card, "radius", 0.0f, 64.0f, &style.radius);
    ReadNumber(card, "inset", 4.0f, 24.0f, &style.inset);
    ReadNumber(card, "compact_inset", 2.0f, style.inset, &style.compact_inset);
    ReadNumber(card, "gap", 2.0f, 16.0f, &style.gap);
    ReadNumber(card, "primary_text", 24.0f, 64.0f, &style.primary_text);
    ReadNumber(card, "title_text", 12.0f, 24.0f, &style.title_text);
    ReadNumber(card, "detail_text", 9.0f, 16.0f, &style.detail_text);
    ReadNumber(card, "control", 20.0f, 40.0f, &style.control);
    ReadNumber(card, "cover_radius", 0.0f, 20.0f, &style.cover_radius);
    style.compact_inset = std::min(style.compact_inset, style.inset);
  }

  const cJSON* dark = cJSON_GetObjectItemCaseSensitive(root, "dark");
  const cJSON* light = cJSON_GetObjectItemCaseSensitive(root, "light");
  if (!cJSON_IsObject(dark) || !cJSON_IsObject(light)) {
    if (error) *error = i18n::T(i18n::S::kTokensMissingDarkLightPalettes);
    return false;
  }
  if (!ReadPalette(dark, &tokens->dark, error) || !ReadPalette(light, &tokens->light, error)) {
    return false;
  }

  tokens->widget_card.dark = {tokens->dark.text, tokens->dark.secondary, tokens->dark.focus};
  tokens->widget_card.light = {tokens->light.text, tokens->light.secondary, tokens->light.accent};
  const cJSON* traffic = cJSON_GetObjectItemCaseSensitive(root, "traffic");
  if (cJSON_IsObject(traffic)) {
    ReadColorObject(traffic, "close", &tokens->traffic.close, nullptr);
    ReadColorObject(traffic, "minimize", &tokens->traffic.minimize, nullptr);
    ReadColorObject(traffic, "maximize", &tokens->traffic.maximize, nullptr);
    ReadColorObject(traffic, "inactive", &tokens->traffic.inactive, nullptr);
  }
  const cJSON* motion = cJSON_GetObjectItemCaseSensitive(root, "motion_ms");
  if (cJSON_IsObject(motion)) {
    float hover = 100.0f;
    float toggle = 140.0f;
    if (ReadNumber(motion, "hover", 0.0f, 1000.0f, &hover)) {
      tokens->motion.hover_ms = static_cast<int>(hover);
    }
    if (ReadNumber(motion, "toggle", 0.0f, 1000.0f, &toggle)) {
      tokens->motion.toggle_ms = static_cast<int>(toggle);
    }
  }
  return true;
}

}  // namespace

Tokens Tokens::Defaults() {
  Tokens tokens;
  tokens.dark.window = Color{30 / 255.0f, 30 / 255.0f, 30 / 255.0f, 1.0f};
  tokens.dark.card = Color{40 / 255.0f, 40 / 255.0f, 40 / 255.0f, 1.0f};
  tokens.dark.control = Color{53 / 255.0f, 53 / 255.0f, 53 / 255.0f, 1.0f};
  tokens.dark.hover = Color{65 / 255.0f, 65 / 255.0f, 65 / 255.0f, 1.0f};
  tokens.dark.pressed = Color{32 / 255.0f, 32 / 255.0f, 32 / 255.0f, 1.0f};
  tokens.dark.text = Color{242 / 255.0f, 242 / 255.0f, 242 / 255.0f, 1.0f};
  tokens.dark.secondary = Color{184 / 255.0f, 184 / 255.0f, 184 / 255.0f, 1.0f};
  tokens.dark.disabled = Color{128 / 255.0f, 128 / 255.0f, 128 / 255.0f, 1.0f};
  tokens.dark.border = Color{122 / 255.0f, 122 / 255.0f, 122 / 255.0f, 1.0f};
  tokens.dark.accent = Color{10 / 255.0f, 132 / 255.0f, 255 / 255.0f, 1.0f};
  tokens.dark.focus = Color{101 / 255.0f, 181 / 255.0f, 255 / 255.0f, 1.0f};
  tokens.dark.error = Color{255 / 255.0f, 133 / 255.0f, 133 / 255.0f, 1.0f};
  tokens.dark.sidebar = Color{35 / 255.0f, 35 / 255.0f, 35 / 255.0f, 1.0f};
  tokens.dark.card_hover = Color{49 / 255.0f, 49 / 255.0f, 49 / 255.0f, 1.0f};
  tokens.dark.selected = Color{10 / 255.0f, 132 / 255.0f, 255 / 255.0f, 0.16f};
  tokens.dark.divider = Color{103 / 255.0f, 103 / 255.0f, 103 / 255.0f, 0.45f};
  tokens.dark.shadow = Color{0.0f, 0.0f, 0.0f, 0.28f};
  tokens.dark.white = Color{1.0f, 1.0f, 1.0f, 1.0f};
  tokens.dark.success = Color{46 / 255.0f, 189 / 255.0f, 92 / 255.0f, 1.0f};
  tokens.dark.warning = Color{242 / 255.0f, 161 / 255.0f, 28 / 255.0f, 1.0f};

  tokens.light.window = Color{243 / 255.0f, 243 / 255.0f, 245 / 255.0f, 1.0f};
  tokens.light.card = Color{1.0f, 1.0f, 1.0f, 1.0f};
  tokens.light.control = Color{233 / 255.0f, 233 / 255.0f, 237 / 255.0f, 1.0f};
  tokens.light.hover = Color{221 / 255.0f, 222 / 255.0f, 228 / 255.0f, 1.0f};
  tokens.light.pressed = Color{207 / 255.0f, 209 / 255.0f, 217 / 255.0f, 1.0f};
  tokens.light.text = Color{32 / 255.0f, 33 / 255.0f, 36 / 255.0f, 1.0f};
  tokens.light.secondary = Color{89 / 255.0f, 91 / 255.0f, 99 / 255.0f, 1.0f};
  tokens.light.disabled = Color{119 / 255.0f, 121 / 255.0f, 130 / 255.0f, 1.0f};
  tokens.light.border = Color{133 / 255.0f, 135 / 255.0f, 145 / 255.0f, 1.0f};
  tokens.light.accent = Color{0 / 255.0f, 102 / 255.0f, 204 / 255.0f, 1.0f};
  tokens.light.focus = Color{0 / 255.0f, 95 / 255.0f, 204 / 255.0f, 1.0f};
  tokens.light.error = Color{180 / 255.0f, 35 / 255.0f, 24 / 255.0f, 1.0f};
  tokens.light.sidebar = Color{234 / 255.0f, 234 / 255.0f, 239 / 255.0f, 1.0f};
  tokens.light.card_hover = Color{247 / 255.0f, 247 / 255.0f, 249 / 255.0f, 1.0f};
  tokens.light.selected = Color{0 / 255.0f, 102 / 255.0f, 204 / 255.0f, 0.13f};
  tokens.light.divider = Color{133 / 255.0f, 135 / 255.0f, 145 / 255.0f, 0.38f};
  tokens.light.shadow = Color{0.0f, 0.0f, 0.0f, 0.14f};
  tokens.light.white = Color{1.0f, 1.0f, 1.0f, 1.0f};
  tokens.light.success = Color{20 / 255.0f, 130 / 255.0f, 64 / 255.0f, 1.0f};
  tokens.light.warning = Color{160 / 255.0f, 91 / 255.0f, 0 / 255.0f, 1.0f};

  tokens.traffic.close = Color{1.0f, 95 / 255.0f, 87 / 255.0f, 1.0f};
  tokens.traffic.minimize = Color{254 / 255.0f, 188 / 255.0f, 46 / 255.0f, 1.0f};
  tokens.traffic.maximize = Color{40 / 255.0f, 200 / 255.0f, 64 / 255.0f, 1.0f};
  tokens.traffic.inactive = Color{102 / 255.0f, 102 / 255.0f, 102 / 255.0f, 1.0f};
  tokens.widget_card.dark = {tokens.dark.text, tokens.dark.secondary, tokens.dark.focus};
  tokens.widget_card.light = {tokens.light.text, tokens.light.secondary, tokens.light.accent};
  return tokens;
}

bool Tokens::LoadFromFile(const std::filesystem::path& path, std::string* error) {
  std::string content;
  std::string read_error;
  if (!path::ReadFileToString(path, 1024 * 1024, &content, &read_error)) {
    if (error) *error = i18n::T(i18n::S::kTokensCannotReadDesignTokensJson) + read_error;
    return false;
  }
  Tokens parsed = Defaults();
  if (!ParseTokens(content, &parsed, error)) return false;
  *this = parsed;
  return true;
}

bool ParseTokens(const std::string& json, Tokens* tokens, std::string* error) {
  if (!tokens) {
    if (error) *error = i18n::T(i18n::S::kTokensMissingTokenOutput);
    return false;
  }
  json::Document document;
  json::Limits limits;
  limits.max_bytes = 1024 * 1024;
  std::string parse_error;
  if (!json::Document::Parse(json, limits, &document, &parse_error)) {
    if (error) *error = i18n::T(i18n::S::kTokensCannotParseDesignTokensJson) + parse_error;
    return false;
  }
  Tokens parsed = Tokens::Defaults();
  if (!ParseDocument(document.root(), &parsed, error)) return false;
  *tokens = parsed;
  return true;
}

const Tokens& LoadTokensOnce(const std::filesystem::path& path, std::string* warning) {
  static Tokens tokens;
  static std::once_flag once;
  static std::string load_warning;
  std::call_once(once, [&]() {
    std::string error;
    tokens = Tokens::Defaults();
    if (!path.empty() && path::PathExists(path)) {
      if (!tokens.LoadFromFile(path, &error)) load_warning = error;
    } else {
      load_warning = i18n::T(i18n::S::kTokensUsingBuiltInDefaultTokens);
    }
  });
  if (warning) *warning = load_warning;
  return tokens;
}

}  // namespace dw::ui
