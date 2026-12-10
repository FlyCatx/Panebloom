// 功能：工具类内置组件（常用链接、搜索、图片轮播、每日一句、计算器、单位换算、
// 取色器、翻译、AI 对话外壳、液态玻璃预览）的绘制、命中与状态转换。

#include "widget/widget_ui.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <map>

#include "common/json.h"
#include "cJSON.h"
#include "ai/ai_service.h"
#include "common/strings.h"
#include "common/time_util.h"
#include "i18n/localization.h"
#include "gfx/host_image_cache.h"
#include "system/system_snapshots.h"

namespace dw::widget {
namespace {

const system::FolderSnapshot* Folder(const UiContext& context) {
  return static_cast<const system::FolderSnapshot*>(context.folder_snapshot);
}

std::string TwoDigits(int value) {
  char buffer[8] = {};
  std::snprintf(buffer, sizeof(buffer), "%02d", value);
  return buffer;
}

std::string Trim(const std::string& text, size_t maximum) {
  std::string result = text;
  if (result.size() > maximum) result.resize(maximum);
  return result;
}

std::string FirstLine(const std::string& text) {
  const size_t newline = text.find('\n');
  return newline == std::string::npos ? text : text.substr(0, newline);
}

// ---- 常用链接 ----
struct Link {
  std::string name;
  std::string url;
};

std::vector<Link> ParseLinks(const std::string& settings_json) {
  std::vector<Link> links;
  json::Document document;
  std::string error;
  if (!json::Document::Parse(settings_json, json::Limits{}, &document, &error)) return links;
  const cJSON* items = cJSON_GetObjectItemCaseSensitive(document.root(), "items");
  if (!items || !cJSON_IsArray(items)) return links;
  const int count = std::min(cJSON_GetArraySize(items), 32);
  for (int i = 0; i < count; ++i) {
    const cJSON* item = cJSON_GetArrayItem(items, i);
    const cJSON* name = item ? cJSON_GetObjectItemCaseSensitive(item, "name") : nullptr;
    const cJSON* url = item ? cJSON_GetObjectItemCaseSensitive(item, "url") : nullptr;
    if (!cJSON_IsString(url) || !url->valuestring) continue;
    Link link;
    link.name = cJSON_IsString(name) && name->valuestring ? name->valuestring : url->valuestring;
    link.url = url->valuestring;
    links.push_back(std::move(link));
  }
  return links;
}

BuildResult BuildLinks(const UiContext& context) {
  BuildResult result;
  AddPanel(context, &result);
  const std::vector<Link> links = ParseLinks(context.widget->settings_json);
  const double padding = 12.0;
  const double header = AddHeader(context, &result, i18n::T(i18n::S::kTypeLinks),
                                  std::to_string(links.size()));
  if (links.empty()) {
    AddText(&result.scene, padding, header, context.width - 2 * padding,
            context.height - header - padding, i18n::T(i18n::S::kLinksEmpty), 12, 400,
            ThemeMuted(context), "center");
    AddHit(&result, padding, header, context.width - 2 * padding, 32, "links.manage",
           i18n::T(i18n::S::kLinksAdd));
    return result;
  }
  if (context.columns == 1 && context.rows == 1) {
    const double icon_size = std::min(context.width, context.height) * 0.32;
    AddSvgIcon(&result.scene, (context.width - icon_size) / 2, context.height * 0.23,
               icon_size, icon_size, "launch", ThemeAccent(context));
    AddText(&result.scene, 0, context.height * 0.62, context.width, context.height * 0.24,
            std::to_string(links.size()), context.height * 0.14, 600, ThemeText(context),
            "center");
    AddHit(&result, 0, 0, context.width, context.height, "links.open:0", links.front().name);
    return result;
  }
  const bool list = context.columns == 2 && context.rows >= 4;
  const int count = std::min<int>(static_cast<int>(links.size()), list ? 8 : 6);
  const double row_height = list ? 28.0
                                 : std::max(28.0, (context.height - header - padding) /
                                                      std::max(1, count));
  for (int i = 0; i < count; ++i) {
    const double y = header + i * row_height;
    if (y + row_height > context.height - 4) break;
    AddText(&result.scene, padding, y, context.width - 2 * padding, row_height,
            links[static_cast<size_t>(i)].name, 11.5, 400, ThemeText(context), "left", false);
    AddHit(&result, padding, y, context.width - 2 * padding, row_height,
           "links.open:" + std::to_string(i), links[static_cast<size_t>(i)].name);
  }
  return result;
}

// ---- 搜索入口 ----
BuildResult BuildSearch(const UiContext& context) {
  BuildResult result;
  AddPanel(context, &result);
  const Settings settings(*context.widget);
  const std::string query = settings.GetString("query", "", 64);
  const std::string folded_query = ToLowerAscii(query);
  const double padding = 12.0;
  if (context.columns == 1 && context.rows == 1) {
    const double icon_size = std::min(context.width, context.height) * 0.36;
    AddSvgIcon(&result.scene, (context.width - icon_size) / 2, context.height * 0.29,
               icon_size, icon_size, "search", ThemeAccent(context));
    AddHit(&result, 0, 0, context.width, context.height, "search.open", i18n::T(i18n::S::kSearchHint));
    return result;
  }
  AddRoundRect(&result.scene, padding, padding, context.width - 2 * padding, 32, 9,
               RGBA(0xFFFFFF14));
  AddText(&result.scene, padding + 10, padding + 6, context.width - 2 * padding - 20, 20,
          query.empty() ? i18n::T(i18n::S::kSearchHint) : query, 11.5, 400,
          query.empty() ? ThemeMuted(context) : ThemeText(context));
  AddHit(&result, padding, padding, context.width - 2 * padding, 32, "search.open",
         i18n::T(i18n::S::kSearchHint));
  json::Document document;
  std::string error;
  std::vector<std::pair<std::string, std::string>> matches;
  if (json::Document::Parse(context.widget->settings_json, json::Limits{}, &document, &error)) {
    const cJSON* items = cJSON_GetObjectItemCaseSensitive(document.root(), "items");
    if (items && cJSON_IsArray(items)) {
      for (int i = 0; i < std::min(cJSON_GetArraySize(items), 64); ++i) {
        const cJSON* item = cJSON_GetArrayItem(items, i);
        const cJSON* label = item ? cJSON_GetObjectItemCaseSensitive(item, "label") : nullptr;
        const cJSON* target = item ? cJSON_GetObjectItemCaseSensitive(item, "target") : nullptr;
        if (!cJSON_IsString(label) || !label->valuestring) continue;
        if (!folded_query.empty() &&
            ToLowerAscii(label->valuestring).find(folded_query) == std::string::npos) {
          continue;
        }
        const std::string resolved_target =
            cJSON_IsString(target) && target->valuestring ? target->valuestring
                                                         : label->valuestring;
        matches.emplace_back(label->valuestring, resolved_target);
      }
    }
  }
  if (matches.empty()) {
    AddText(&result.scene, padding, padding + 40, context.width - 2 * padding,
            context.height - padding * 2 - 40, i18n::T(i18n::S::kSearchEmpty), 11, 400,
            ThemeMuted(context), "center");
  } else {
    for (size_t i = 0; i < matches.size() && i < 8; ++i) {
      const double y = padding + 40 + static_cast<double>(i) * 24.0;
      AddText(&result.scene, padding + 8, y, context.width - 2 * padding - 16, 22,
              matches[i].first, 11, 400, ThemeText(context), "left", false);
      AddHit(&result, padding, y, context.width - 2 * padding, 22,
             "open:" + matches[i].second, matches[i].first);
    }
  }
  return result;
}

// ---- 图片轮播 ----
BuildResult BuildSlideshow(const UiContext& context) {
  BuildResult result;
  AddPanel(context, &result);
  const Settings settings(*context.widget);
  const std::string directory = settings.GetString("directory", "", 1024);
  const std::string fit = settings.GetString("fit", "contain", 12);
  const int index = settings.GetInt("index", 0, 0, 100000);
  const system::FolderSnapshot* folder = Folder(context);
  std::vector<std::string> images;
  if (folder && folder->path == directory) {
    for (const system::FolderEntry& entry : folder->entries) {
      if (entry.directory) continue;
      const std::string name = ToLowerAscii(entry.name);
      if (name.size() < 4) continue;
      const std::string extension = name.substr(name.size() - 4);
      if (extension == ".png" || extension == ".jpg" || extension == "jpeg" ||
          extension == ".bmp" || extension == ".gif" || extension == ".webp") {
        images.push_back(entry.path);
      }
    }
  }
  if (images.empty()) {
    AddText(&result.scene, 12, 12, context.width - 24, context.height - 24,
            i18n::T(i18n::S::kSlideshowEmpty), 12, 400, ThemeMuted(context), "center");
    AddHit(&result, 12, context.height - 44, context.width - 24, 32, "slideshow.choose",
           i18n::T(i18n::S::kSlideshowChoose));
    return result;
  }
  const size_t selected = static_cast<size_t>(index) % images.size();
  scene::Command image;
  image.op = scene::Op::kImage;
  image.x = 0;
  image.y = 0;
  image.width = context.width;
  image.height = context.height;
  image.image = images[selected];
  image.system_path = true;
  if (context.image_cache) {
    const auto* cache = static_cast<const gfx::HostImageCache*>(context.image_cache);
    if (const auto bitmap = cache->Get(images[selected])) {
      image.image_data = bitmap;
      image.system_path = false;
    }
  }
  image.fit = fit;
  result.scene.commands.push_back(std::move(image));
  AddRoundRect(&result.scene, 8, context.height - 34, context.width - 16, 26, 8,
               RGBA(0x00000066));
  AddText(&result.scene, 14, context.height - 30, context.width - 28, 18,
          std::to_string(selected + 1) + " / " + std::to_string(images.size()), 10, 400,
          RGBA(0xFFFFFFFF), "center");
  AddHit(&result, 0, 0, context.width * 0.4, context.height, "slideshow.prev", "prev");
  AddHit(&result, context.width * 0.6, 0, context.width * 0.4, context.height, "slideshow.next",
         "next");
  AddHit(&result, context.width * 0.4, 0, context.width * 0.2, context.height,
         "slideshow.choose", i18n::T(i18n::S::kSlideshowChoose));
  result.next_update_ms = 1000;
  return result;
}

// ---- 每日一句 ----
struct Quote {
  const char* text;
  const char* source;
};

const Quote kQuotes[] = {
    {"不积跬步，无以至千里。", "荀子"},
    {"知之为知之，不知为不知，是知也。", "论语"},
    {"千里之行，始于足下。", "老子"},
    {"Stay hungry, stay foolish.", "Steve Jobs"},
    {"Simplicity is the ultimate sophistication.", "Leonardo da Vinci"},
    {"把复杂留给自己，把简单留给用户。", "设计笔记"},
    {"今日事，今日毕。", "格言"},
    {"慢慢来，比较快。", "格言"},
};

int QuoteIndexFor(int64_t now_ms, int offset) {
  const int64_t day = now_ms / 86400000;
  const int count = static_cast<int>(sizeof(kQuotes) / sizeof(kQuotes[0]));
  return static_cast<int>(((day % count) + count + offset) % count);
}

BuildResult BuildQuote(const UiContext& context) {
  BuildResult result;
  AddPanel(context, &result);
  const Settings settings(*context.widget);
  const int offset = settings.GetInt("offset", 0, -1000, 1000);
  const int index = QuoteIndexFor(context.now_ms, offset);
  const Quote& quote = kQuotes[index];
  const double padding = 14.0;
  const double text_height = context.height * (context.rows == 1 ? 0.56 : 0.62);
  AddText(&result.scene, padding, padding, context.width - 2 * padding, text_height,
          quote.text, context.rows == 1 ? 15.0 : 17.0, 600, ThemeText(context), "center");
  AddText(&result.scene, padding, context.height - padding - 20, context.width - 2 * padding,
          20, std::string("— ") + quote.source, 10.5, 400, ThemeMuted(context), "center");
  AddHit(&result, 0, 0, context.width, context.height, "quote.next",
         i18n::T(i18n::S::kQuoteNext));
  result.next_update_ms = 60000;
  return result;
}

// ---- 计算器 ----
class ExpressionParser {
 public:
  explicit ExpressionParser(const std::string& text) : text_(text) {}
  bool Evaluate(double* value) {
    value_ = 0;
    ok_ = true;
    position_ = 0;
    const double parsed = ParseExpression();
    SkipSpaces();
    if (!ok_ || position_ != text_.size() || !std::isfinite(parsed) ||
        std::fabs(parsed) > 1e15) {
      return false;
    }
    *value = parsed;
    return true;
  }

 private:
  void SkipSpaces() {
    while (position_ < text_.size() && text_[position_] == ' ') ++position_;
  }
  double ParseExpression() {
    double value = ParseTerm();
    for (;;) {
      SkipSpaces();
      if (position_ >= text_.size()) return value;
      const char op = text_[position_];
      if (op != '+' && op != '-') return value;
      ++position_;
      const double right = ParseTerm();
      value = op == '+' ? value + right : value - right;
      if (!std::isfinite(value)) ok_ = false;
    }
  }
  double ParseTerm() {
    double value = ParseFactor();
    for (;;) {
      SkipSpaces();
      if (position_ >= text_.size()) return value;
      const char op = text_[position_];
      if (op != '*' && op != '/') return value;
      ++position_;
      const double right = ParseFactor();
      if (op == '/' && std::fabs(right) < 1e-12) {
        ok_ = false;
        return 0;
      }
      value = op == '*' ? value * right : value / right;
      if (!std::isfinite(value)) ok_ = false;
    }
  }
  double ParseFactor() {
    SkipSpaces();
    if (position_ >= text_.size()) {
      ok_ = false;
      return 0;
    }
    if (text_[position_] == '-') {
      ++position_;
      return -ParseFactor();
    }
    if (text_[position_] == '+') {
      ++position_;
      return ParseFactor();
    }
    if (text_[position_] == '(') {
      ++position_;
      const double value = ParseExpression();
      SkipSpaces();
      if (position_ >= text_.size() || text_[position_] != ')') {
        ok_ = false;
        return 0;
      }
      ++position_;
      return value;
    }
    const size_t start = position_;
    bool dot = false;
    while (position_ < text_.size()) {
      const char c = text_[position_];
      if (c >= '0' && c <= '9') {
        ++position_;
      } else if (c == '.' && !dot) {
        dot = true;
        ++position_;
      } else {
        break;
      }
    }
    if (start == position_) {
      ok_ = false;
      return 0;
    }
    return std::atof(text_.substr(start, position_ - start).c_str());
  }

  std::string text_;
  size_t position_ = 0;
  double value_ = 0;
  bool ok_ = true;
};

std::string FormatNumber(double value) {
  char buffer[64] = {};
  if (std::fabs(value - std::round(value)) < 1e-9 && std::fabs(value) < 1e15) {
    std::snprintf(buffer, sizeof(buffer), "%.0f", value);
  } else {
    std::snprintf(buffer, sizeof(buffer), "%.10g", value);
  }
  return buffer;
}

BuildResult BuildCalculator(const UiContext& context) {
  BuildResult result;
  AddPanel(context, &result);
  const Settings settings(*context.widget);
  const std::string expression = settings.GetString("expression", "", 64);
  const std::string stored = settings.GetString("result", "", 32);
  const double padding = 10.0;
  const double display_height = context.rows == 2 ? 52.0 : 64.0;
  AddText(&result.scene, padding, padding, context.width - 2 * padding, 24,
          expression.empty() ? "0" : expression, 13, 400, ThemeMuted(context), "right",
          false);
  AddText(&result.scene, padding, padding + 22, context.width - 2 * padding,
          display_height - 22, stored.empty() ? "=" : stored, 22, 600, ThemeText(context),
          "right", false);
  const char* keys[4][4] = {{"C", "(", ")", "/"},
                            {"7", "8", "9", "*"},
                            {"4", "5", "6", "-"},
                            {"1", "2", "3", "+"}};
  const double grid_top = padding + display_height + 6;
  const double grid_height = context.height - grid_top - padding;
  const double cell_width = (context.width - 2 * padding - 3 * 6) / 4.0;
  const double cell_height = (grid_height - 4 * 6) / 5.0;
  if (cell_height < 22) {
    return result;
  }
  for (int row = 0; row < 4; ++row) {
    for (int column = 0; column < 4; ++column) {
      const double x = padding + column * (cell_width + 6);
      const double y = grid_top + row * (cell_height + 6);
      AddRoundRect(&result.scene, x, y, cell_width, cell_height, 8, RGBA(0xFFFFFF12));
      AddText(&result.scene, x, y + cell_height * 0.24, cell_width, cell_height * 0.5,
              keys[row][column], 14, 600, ThemeText(context), "center");
      const std::string key = keys[row][column];
      AddHit(&result, x, y, cell_width, cell_height,
             key == "C" ? "calc.clear" : "calc.key:" + key, key);
    }
  }
  const double y = grid_top + 4 * (cell_height + 6);
  AddRoundRect(&result.scene, padding, y, cell_width * 2 + 6, cell_height, 8,
               RGBA(0x3B82F63A));
  AddText(&result.scene, padding, y + cell_height * 0.24, cell_width * 2 + 6,
          cell_height * 0.5, "0", 14, 600, ThemeText(context), "center");
  AddHit(&result, padding, y, cell_width * 2 + 6, cell_height, "calc.key:0", "0");
  AddRoundRect(&result.scene, padding + 2 * (cell_width + 6), y,
               cell_width * 2 + 6, cell_height, 8, ThemeAccent(context));
  AddText(&result.scene, padding + 2 * (cell_width + 6), y + cell_height * 0.24,
          cell_width * 2 + 6, cell_height * 0.5, "=", 16, 600, RGBA(0xFFFFFFFF), "center");
  AddHit(&result, padding + 2 * (cell_width + 6), y, cell_width * 2 + 6, cell_height,
         "calc.equals", i18n::T(i18n::S::kCalcEquals));
  return result;
}

// ---- 单位换算 ----
enum class UnitKind { kLength, kWeight, kTemperature, kVolume };

struct Unit {
  const char* id;
  const char* label;
  double factor;  // 到基准单位
  double offset;
};

const Unit kLengthUnits[] = {{"m", "米 m", 1, 0},       {"km", "千米 km", 1000, 0},
                             {"cm", "厘米 cm", 0.01, 0}, {"mm", "毫米 mm", 0.001, 0},
                             {"mi", "英里 mi", 1609.344, 0},
                             {"ft", "英尺 ft", 0.3048, 0}};
const Unit kWeightUnits[] = {{"kg", "千克 kg", 1, 0},       {"g", "克 g", 0.001, 0},
                             {"lb", "磅 lb", 0.45359237, 0},
                             {"oz", "盎司 oz", 0.028349523125, 0}};
const Unit kTemperatureUnits[] = {{"c", "摄氏 °C", 1, 0},
                                  {"f", "华氏 °F", 5.0 / 9.0, -32.0 * 5.0 / 9.0},
                                  {"k", "开尔文 K", 1, -273.15}};
const Unit kVolumeUnits[] = {{"l", "升 L", 1, 0},       {"ml", "毫升 mL", 0.001, 0},
                             {"gal", "加仑 gal", 3.785411784, 0},
                             {"cup", "杯 cup", 0.2365882365, 0}};

struct UnitTable {
  UnitKind kind;
  const Unit* units;
  int count;
};

const UnitTable kTables[] = {
    {UnitKind::kLength, kLengthUnits, static_cast<int>(sizeof(kLengthUnits) / sizeof(Unit))},
    {UnitKind::kWeight, kWeightUnits, static_cast<int>(sizeof(kWeightUnits) / sizeof(Unit))},
    {UnitKind::kTemperature, kTemperatureUnits,
     static_cast<int>(sizeof(kTemperatureUnits) / sizeof(Unit))},
    {UnitKind::kVolume, kVolumeUnits, static_cast<int>(sizeof(kVolumeUnits) / sizeof(Unit))},
};

const UnitTable* TableFor(const std::string& id) {
  if (id == "weight") return &kTables[1];
  if (id == "temperature") return &kTables[2];
  if (id == "volume") return &kTables[3];
  return &kTables[0];
}

const Unit* FindUnit(const UnitTable& table, const std::string& id) {
  for (int i = 0; i < table.count; ++i) {
    if (id == table.units[i].id) return &table.units[i];
  }
  return nullptr;
}

double ConvertUnit(double value, const Unit& from, const Unit& to) {
  const double base = (value + from.offset) * from.factor;
  return base / to.factor - to.offset;
}

BuildResult BuildConverter(const UiContext& context) {
  BuildResult result;
  AddPanel(context, &result);
  const Settings settings(*context.widget);
  const std::string category = settings.GetString("category", "length", 16);
  const UnitTable* table = TableFor(category);
  const Unit* from = FindUnit(*table, settings.GetString("from", table->units[0].id, 8));
  const Unit* to = FindUnit(*table, settings.GetString("to", table->units[1].id, 8));
  if (!from) from = &table->units[0];
  if (!to) to = &table->units[1];
  const double value = settings.GetNumber("value", 1.0, -1e9, 1e9);
  const double converted = ConvertUnit(value, *from, *to);
  const double padding = 12.0;
  const char* category_label = i18n::T(i18n::S::kConverterLength);
  if (table->kind == UnitKind::kWeight) category_label = i18n::T(i18n::S::kConverterWeight);
  if (table->kind == UnitKind::kTemperature) {
    category_label = i18n::T(i18n::S::kConverterTemperature);
  }
  if (table->kind == UnitKind::kVolume) category_label = i18n::T(i18n::S::kConverterVolume);
  AddHeader(context, &result, i18n::T(i18n::S::kTypeConverter), category_label);
  AddText(&result.scene, padding, padding + 30, context.width - 2 * padding, 26,
          FormatNumber(value) + " " + from->label, 14, 600, ThemeText(context));
  AddSvgIcon(&result.scene, (context.width - 18) / 2, padding + 58, 18, 18, "swap",
             ThemeMuted(context));
  AddText(&result.scene, padding, padding + 76, context.width - 2 * padding, 30,
          FormatNumber(converted) + " " + to->label, 18, 600, ThemeAccent(context));
  const double button_y = context.height - padding - 30;
  const double width = (context.width - 2 * padding - 8) / 2.0;
  AddRoundRect(&result.scene, padding, button_y, width, 28, 8, RGBA(0xFFFFFF14));
  AddText(&result.scene, padding, button_y + 5, width, 18,
          std::string("< ") + from->id, 11, 400, ThemeText(context), "center");
  AddHit(&result, padding, button_y, width, 28, "conv.from", from->id);
  AddRoundRect(&result.scene, padding + width + 8, button_y, width, 28, 8,
               RGBA(0xFFFFFF14));
  AddText(&result.scene, padding + width + 8, button_y + 5, width, 18,
          std::string(to->id) + " >", 11, 400, ThemeText(context), "center");
  AddHit(&result, padding + width + 8, button_y, width, 28, "conv.to", to->id);
  AddHit(&result, padding, padding + 30, context.width - 2 * padding, 26,
         "conv.edit.from", "输入换算的源数值");
  AddHit(&result, padding, padding + 76, context.width - 2 * padding, 30,
         "conv.edit.to", "按目标单位输入数值");
  AddHit(&result, context.width * 0.5 - 20, padding + 58, 40, 18, "conv.swap",
         i18n::T(i18n::S::kConverterSwap));
  return result;
}

// ---- 取色器 ----
BuildResult BuildColorPicker(const UiContext& context) {
  BuildResult result;
  AddPanel(context, &result);
  const Settings settings(*context.widget);
  const std::string hex = settings.GetString("last_hex", "#3B82F6", 16);
  config::Color color{0.23f, 0.51f, 0.96f, 1.0f};
  config::ParseColorHex(hex, &color);
  const scene::Color swatch = ToSceneColor(color);
  const double padding = 12.0;
  if (context.columns == 1 && context.rows == 1) {
    AddRoundRect(&result.scene, padding, padding, context.width - 2 * padding,
                 context.height - 2 * padding, 10, swatch);
    AddHit(&result, 0, 0, context.width, context.height, "color.pick", hex);
    return result;
  }
  AddRoundRect(&result.scene, padding, padding, context.width - 2 * padding, 58, 10,
               swatch);
  AddText(&result.scene, padding, padding + 64, context.width - 2 * padding, 24, hex, 16,
          600, ThemeText(context), "center");
  const int r = static_cast<int>(std::lround(color.r * 255));
  const int g = static_cast<int>(std::lround(color.g * 255));
  const int b = static_cast<int>(std::lround(color.b * 255));
  char rgb[64] = {};
  std::snprintf(rgb, sizeof(rgb), "RGB %d, %d, %d", r, g, b);
  AddText(&result.scene, padding, padding + 88, context.width - 2 * padding, 20, rgb, 11,
          400, ThemeMuted(context), "center");
  const double button_y = padding + 116;
  AddRoundRect(&result.scene, padding, button_y, (context.width - 2 * padding - 8) / 2, 28,
               8, RGBA(0x3B82F63A));
  AddText(&result.scene, padding, button_y + 5, (context.width - 2 * padding - 8) / 2, 18,
          "取色", 11, 600, ThemeText(context), "center");
  AddHit(&result, padding, button_y, (context.width - 2 * padding - 8) / 2, 28, "color.pick",
         "取色");
  AddRoundRect(&result.scene, padding + (context.width - 2 * padding - 8) / 2 + 8, button_y,
               (context.width - 2 * padding - 8) / 2, 28, 8, RGBA(0xFFFFFF14));
  AddText(&result.scene, padding + (context.width - 2 * padding - 8) / 2 + 8, button_y + 5,
          (context.width - 2 * padding - 8) / 2, 18, i18n::T(i18n::S::kAiCopy), 11, 400,
          ThemeText(context), "center");
  AddHit(&result, padding + (context.width - 2 * padding - 8) / 2 + 8, button_y,
         (context.width - 2 * padding - 8) / 2, 28, "color.copy",
         i18n::T(i18n::S::kAiCopy));
  return result;
}

// ---- 翻译 ----
BuildResult BuildTranslate(const UiContext& context) {
  BuildResult result;
  AddPanel(context, &result);
  const Settings settings(*context.widget);
  const std::string input = settings.GetString("input", "", 2048);
  const std::string language = settings.GetString("target", "中文", 24);
  const std::string conversation = settings.GetString("conversation", "", 64);
  const ai::ChatView* view = static_cast<const ai::ChatView*>(context.ai_snapshot);
  const bool busy = view && view->conversation_id == conversation &&
                    (view->status == ai::ChatStatus::kConnecting ||
                     view->status == ai::ChatStatus::kStreaming);
  std::string output = settings.GetString("output", "", 4096);
  if (view && view->conversation_id == conversation && !view->messages.empty() &&
      (busy || view->status == ai::ChatStatus::kCompleted)) {
    const auto& last = view->messages.back();
    if (last.first == "assistant") output = last.second;
  }
  const bool configured = view && view->configured;
  const double padding = 12.0;
  AddHeader(context, &result, i18n::T(i18n::S::kTypeTranslate), language);
  AddRoundRect(&result.scene, padding, padding + 30, context.width - 2 * padding, 58, 9,
               RGBA(0xFFFFFF12));
  AddText(&result.scene, padding + 8, padding + 36, context.width - 2 * padding - 16, 46,
          input.empty() ? i18n::T(i18n::S::kTranslateInput) : input, 11.5, 400,
          input.empty() ? ThemeMuted(context) : ThemeText(context));
  AddHit(&result, padding, padding + 30, context.width - 2 * padding, 58, "translate.open",
         i18n::T(i18n::S::kTranslateInput));
  const double output_top = padding + 96;
  std::string shown_output = output;
  scene::Color output_color = output.empty() ? ThemeMuted(context) : ThemeText(context);
  if (!configured) {
    shown_output = i18n::T(i18n::S::kAiNotConfigured);
    output_color = ThemeMuted(context);
  } else if (busy && shown_output.empty()) {
    shown_output = i18n::T(i18n::S::kAiStateStreaming);
    output_color = ThemeMuted(context);
  } else if (view && view->conversation_id == conversation &&
             view->status == ai::ChatStatus::kFailed) {
    shown_output = view->error.empty() ? i18n::T(i18n::S::kAiStateFailed) : view->error;
    output_color = RGBA(0xE05A5AFF);
  }
  AddText(&result.scene, padding, output_top, context.width - 2 * padding,
          context.height - output_top - 48,
          shown_output.empty() ? i18n::T(i18n::S::kTranslateResult) : shown_output, 12, 400,
          output_color);
  const double button_y = context.height - padding - 28;
  AddRoundRect(&result.scene, padding, button_y, context.width - 2 * padding, 26, 8,
               busy ? RGBA(0xE0555530) : RGBA(0x3B82F63A));
  AddText(&result.scene, padding, button_y + 4, context.width - 2 * padding, 18,
          !configured ? i18n::T(i18n::S::kCommonSettings)
                      : (busy ? i18n::T(i18n::S::kAiStop) : i18n::T(i18n::S::kAiSend)),
          11, 600, ThemeText(context), "center");
  AddHit(&result, padding, button_y, context.width - 2 * padding, 26,
         !configured ? "translate.settings" : (busy ? "translate.stop" : "translate.send"),
         i18n::T(i18n::S::kAiSend));
  if (!busy && configured) {
    result.next_update_ms = 1000;
  }
  return result;
}

// ---- AI 对话（会话/流式由 AI 模块提供快照） ----
BuildResult BuildAiChat(const UiContext& context) {
  BuildResult result;
  AddPanel(context, &result);
  const bool chat = (context.columns == 4) && (context.rows == 2 || context.rows == 4);
  if (!chat) {
    AddGlyph(context, &result, "AI", "AI");
    return result;
  }
  const ai::ChatView* view = static_cast<const ai::ChatView*>(context.ai_snapshot);
  const double padding = 12.0;
  const double header = AddHeader(context, &result, "AI",
                                  view && !view->model.empty() ? view->model : "");
  if (!view || !view->configured) {
    AddText(&result.scene, padding, context.height * 0.42, context.width - 2 * padding,
            context.height * 0.2, i18n::T(i18n::S::kAiNotConfigured), 12, 400,
            ThemeMuted(context), "center");
    AddRoundRect(&result.scene, padding, context.height - 46, context.width - 2 * padding, 34,
                 9, RGBA(0x3B82F63A));
    AddText(&result.scene, padding, context.height - 41, context.width - 2 * padding, 24,
            i18n::T(i18n::S::kAiConnectFirst), 10.5, 400, RGBA(0xFFFFFFFF), "center");
    AddHit(&result, padding, context.height - 46, context.width - 2 * padding, 34, "ai.open",
           i18n::T(i18n::S::kAiOpenWindow));
    AddHit(&result, padding, padding, 60, 28, "ai.new", i18n::T(i18n::S::kAiNewChat));
    return result;
  }
  const double input_height = 46.0;
  const double body_bottom = context.height - input_height - 8;
  double y = header;
  const int max_messages = context.rows >= 4 ? 12 : 4;
  const int total = static_cast<int>(view->messages.size());
  const int first = std::max(0, total - max_messages);
  for (int i = first; i < total; ++i) {
    const bool user = view->messages[static_cast<size_t>(i)].first == "user";
    const std::string& text = view->messages[static_cast<size_t>(i)].second;
    const double line_height = 18.0;
    const int lines = std::clamp(static_cast<int>(text.size() / 42) + 1, 1, 4);
    const double block = std::min(body_bottom - y, lines * line_height + 10.0);
    if (block < 20.0) break;
    AddRoundRect(&result.scene, padding, y, context.width - 2 * padding, block, 10,
                 user ? RGBA(0x3B82F626) : RGBA(0xFFFFFF10));
    AddText(&result.scene, padding + 8, y + 4, context.width - 2 * padding - 16, block - 8,
            text, 10.5, 400, ThemeText(context), "left", true);
    y += block + 6.0;
  }
  if (y < body_bottom - 20) {
    std::string status;
    switch (view->status) {
      case ai::ChatStatus::kConnecting: status = i18n::T(i18n::S::kAiStateConnecting); break;
      case ai::ChatStatus::kStreaming: status = i18n::T(i18n::S::kAiStateStreaming); break;
      case ai::ChatStatus::kFailed: status = i18n::T(i18n::S::kAiStateFailed); break;
      case ai::ChatStatus::kCancelled: status = i18n::T(i18n::S::kAiStateCancelled); break;
      default: break;
    }
    if (!status.empty()) {
      AddText(&result.scene, padding, body_bottom - 18, context.width - 2 * padding, 18,
              status + (view->error.empty() ? std::string() : "  " + view->error), 9.5, 400,
              view->status == ai::ChatStatus::kFailed ? RGBA(0xE05A5AFF) : ThemeMuted(context));
    }
  }
  const double input_y = context.height - input_height - 4;
  AddRoundRect(&result.scene, padding, input_y, context.width - 2 * padding, input_height, 10,
               RGBA(0xFFFFFF12));
  AddText(&result.scene, padding + 10, input_y + 6, context.width - 2 * padding - 90,
          input_height - 12, i18n::T(i18n::S::kAiPlaceholder), 10, 400, ThemeMuted(context));
  AddHit(&result, padding, input_y, context.width - 2 * padding, input_height, "ai.input",
         i18n::T(i18n::S::kAiPlaceholder));
  const bool busy = view->status == ai::ChatStatus::kConnecting ||
                    view->status == ai::ChatStatus::kStreaming;
  AddRoundRect(&result.scene, context.width - padding - 66, input_y + 8, 58, input_height - 16,
               8, busy ? RGBA(0xE0555530) : RGBA(0x3B82F650));
  AddText(&result.scene, context.width - padding - 66, input_y + 13, 58, 20,
          busy ? i18n::T(i18n::S::kAiStop) : i18n::T(i18n::S::kAiSend), 11, 600,
          RGBA(0xFFFFFFFF), "center");
  AddHit(&result, context.width - padding - 72, input_y + 4, 64, input_height - 8,
         busy ? "ai.stop" : "ai.send_inline",
         busy ? i18n::T(i18n::S::kAiStop) : i18n::T(i18n::S::kAiSend));
  AddHit(&result, context.width - 58, padding, 46, 24, "ai.window",
         i18n::T(i18n::S::kAiOpenWindow));
  AddText(&result.scene, context.width - 58, padding + 3, 46, 18, "⤢", 12, 600,
          ThemeMuted(context), "center");
  return result;
}

// ---- 液态玻璃预览 ----
BuildResult BuildGlass(const UiContext& context) {
  BuildResult result;
  AddPanel(context, &result);
  if (context.wallpaper_backdrop && context.theme && !result.scene.commands.empty()) {
    auto& tint = result.scene.commands.front().color;
    tint.a = std::min(tint.a, context.theme->surface.a);
  }
  const Settings settings(*context.widget);
  const bool glass = settings.GetString("mode", "glass", 12) != "plain";
  const bool small = context.columns == 1 || context.rows == 1;
  if (small) {
    const double side = std::min(context.width, context.height);
    const double icon = side * 0.48;
    AddSvgIcon(&result.scene, (context.width - icon) / 2, (context.height - icon) / 2,
               icon, icon, glass ? "glass" : "plain", ThemeAccent(context));
    AddHit(&result, 0, 0, context.width, context.height, "glass.mode",
           i18n::T(i18n::S::kGlassMode));
    return result;
  }
  // 顶部显示当前材质，中间留出背景样本，底部切换到另一条同强度路径。
  const double pad = std::clamp(context.width * 0.09, 9.0, 18.0);
  const double width = context.width - 2 * pad;
  const double button_height = std::clamp(context.height * 0.17, 17.0, 28.0);
  const double y = context.height - pad - button_height;
  const double mode_width = (width - 6.0) * 0.52;
  const auto fill = ToSceneColor(context.theme->surface, 0.62);
  AddText(&result.scene, pad, pad, width, button_height,
          i18n::T(glass ? i18n::S::kGlassMaterial : i18n::S::kGlassPlain),
          13, 650, ThemeText(context), "center", false);
  AddRoundRect(&result.scene, pad, y, mode_width, button_height, 8, fill);
  AddRoundRect(&result.scene, pad + mode_width + 6, y, width - mode_width - 6,
               button_height, 8, fill);
  const auto next_mode = glass ? i18n::S::kGlassPlain : i18n::S::kGlassMaterial;
  AddText(&result.scene, pad, y, mode_width, button_height, i18n::T(next_mode),
          9, 600, ThemeAccent(context), "center", false);
  AddText(&result.scene, pad + mode_width + 6, y, width - mode_width - 6, button_height,
          i18n::T(i18n::S::kGlassReset), 9, 600, ThemeText(context), "center", false);
  AddHit(&result, pad, y, mode_width, button_height, "glass.mode", i18n::T(next_mode));
  AddHit(&result, pad + mode_width + 6, y, width - mode_width - 6, button_height,
         "glass.reset", i18n::T(i18n::S::kGlassReset));
  return result;
}

}  // namespace

BuildResult BuildToolWidgets(const UiContext& context) {
  if (!context.widget) return BuildResult{};
  switch (context.widget->type) {
    case config::WidgetType::kLinks: return BuildLinks(context);
    case config::WidgetType::kSearch: return BuildSearch(context);
    case config::WidgetType::kSlideshow: return BuildSlideshow(context);
    case config::WidgetType::kQuote: return BuildQuote(context);
    case config::WidgetType::kCalculator: return BuildCalculator(context);
    case config::WidgetType::kConverter: return BuildConverter(context);
    case config::WidgetType::kColorPicker: return BuildColorPicker(context);
    case config::WidgetType::kTranslate: return BuildTranslate(context);
    case config::WidgetType::kAiChat: return BuildAiChat(context);
    case config::WidgetType::kGlass: return BuildGlass(context);
    default: return BuildResult{};
  }
}

bool ApplyToolAction(config::Widget* widget, const std::string& action, std::string* error) {
  if (!widget) return false;
  const bool calculator = widget->type == config::WidgetType::kCalculator;
  const bool converter = widget->type == config::WidgetType::kConverter;
  const bool quote = widget->type == config::WidgetType::kQuote;
  const bool slideshow = widget->type == config::WidgetType::kSlideshow;
  if (!calculator && !converter && !quote && !slideshow) return false;
  json::Document document;
  std::string parse_error;
  const std::string input = widget->settings_json.empty() ? "{}" : widget->settings_json;
  if (!json::Document::Parse(input, json::Limits{}, &document, &parse_error) ||
      !document.root() || !cJSON_IsObject(document.root())) {
    if (error) *error = parse_error;
    return false;
  }
  cJSON* root = document.root();
  auto set_string = [&](const char* key, const std::string& value) {
    cJSON_DeleteItemFromObjectCaseSensitive(root, key);
    cJSON_AddStringToObject(root, key, value.c_str());
  };
  if (calculator) {
    std::string expression;
    const cJSON* current = cJSON_GetObjectItemCaseSensitive(root, "expression");
    if (current && cJSON_IsString(current) && current->valuestring) {
      expression = current->valuestring;
    }
    if (action == "calc.clear") {
      expression.clear();
      set_string("expression", "");
      set_string("result", "");
    } else if (action.rfind("calc.key:", 0) == 0) {
      if (expression.size() < 60) expression += action.substr(9);
      set_string("expression", expression);
    } else if (action == "calc.equals") {
      ExpressionParser parser(expression);
      double value = 0;
      if (!parser.Evaluate(&value)) {
        set_string("result", i18n::T(i18n::S::kCalcError));
      } else {
        set_string("result", FormatNumber(value));
        set_string("expression", FormatNumber(value));
      }
    } else {
      return false;
    }
    widget->settings_json = json::PrintUnformatted(root);
    return true;
  }
  if (converter) {
    const std::string category = action.rfind("conv.category:", 0) == 0
                                     ? action.substr(14)
                                     : std::string();
    auto get_string = [&](const char* key) -> std::string {
      const cJSON* item = cJSON_GetObjectItemCaseSensitive(root, key);
      return item && cJSON_IsString(item) && item->valuestring ? item->valuestring : "";
    };
    auto get_number = [&](const char* key, double fallback) {
      const cJSON* item = cJSON_GetObjectItemCaseSensitive(root, key);
      return item && cJSON_IsNumber(item) ? item->valuedouble : fallback;
    };
    auto set_number = [&](const char* key, double value) {
      cJSON_DeleteItemFromObjectCaseSensitive(root, key);
      cJSON_AddNumberToObject(root, key, value);
    };
    if (action.rfind("conv.set-input:", 0) == 0 ||
        action.rfind("conv.set-output:", 0) == 0) {
      const bool output = action.rfind("conv.set-output:", 0) == 0;
      const size_t prefix = output ? std::string("conv.set-output:").size()
                                   : std::string("conv.set-input:").size();
      const std::string raw = action.substr(prefix);
      char* end = nullptr;
      const double requested = std::strtod(raw.c_str(), &end);
      if (!end || end == raw.c_str() || *end != '\0' || !std::isfinite(requested) ||
          std::fabs(requested) > 1e9) {
        if (error) *error = "换算数值无效";
        return false;
      }
      double converter_input_value = requested;
      if (output) {
        const std::string current_category = get_string("category").empty()
                                                  ? "length"
                                                  : get_string("category");
        const UnitTable* table = TableFor(current_category);
        const Unit* from = FindUnit(*table, get_string("from"));
        const Unit* to = FindUnit(*table, get_string("to"));
        if (!from) from = &table->units[0];
        if (!to) to = &table->units[1];
        converter_input_value =
            ((requested + to->offset) * to->factor / from->factor) - from->offset;
      }
      if (!std::isfinite(converter_input_value) || std::fabs(converter_input_value) > 1e9) {
        if (error) *error = "换算结果超出允许范围";
        return false;
      }
      set_number("value", converter_input_value);
      widget->settings_json = json::PrintUnformatted(root);
      return true;
    }
    if (action == "conv.from" || action == "conv.to") {
      const std::string current_category = get_string("category").empty()
                                                ? "length"
                                                : get_string("category");
      const UnitTable* table = TableFor(current_category);
      const bool from_button = action == "conv.from";
      const std::string from_id = get_string("from").empty() ? table->units[0].id
                                                             : get_string("from");
      const std::string to_id = get_string("to").empty() ? table->units[1].id
                                                         : get_string("to");
      const Unit* from = FindUnit(*table, from_id);
      const Unit* to = FindUnit(*table, to_id);
      if (!from) from = &table->units[0];
      if (!to) to = &table->units[1];
      int index = 0;
      const Unit* current = from_button ? from : to;
      for (int i = 0; i < table->count; ++i) {
        if (&table->units[i] == current) index = i;
      }
      index = (index + 1) % table->count;
      // 选择与另一侧相同的单位时再前进一格，保证两侧始终不同。
      const Unit* other = from_button ? to : from;
      if (&table->units[index] == other) index = (index + 1) % table->count;
      set_string(from_button ? "from" : "to", table->units[index].id);
      widget->settings_json = json::PrintUnformatted(root);
      return true;
    }
    if (action == "conv.swap") {
      const std::string current_category = get_string("category").empty()
                                                ? "length"
                                                : get_string("category");
      const UnitTable* table = TableFor(current_category);
      const Unit* from = FindUnit(*table, get_string("from").empty() ? table->units[0].id
                                                                     : get_string("from"));
      const Unit* to = FindUnit(*table, get_string("to").empty() ? table->units[1].id
                                                                 : get_string("to"));
      if (!from) from = &table->units[0];
      if (!to) to = &table->units[1];
      const double value = get_number("value", 1.0);
      const double converted = ConvertUnit(value, *from, *to);
      set_string("from", to->id);
      set_string("to", from->id);
      // 交换后把原输出值作为新输入，保持物理量不变。
      set_number("value", converted);
      widget->settings_json = json::PrintUnformatted(root);
      return true;
    }
    if (!category.empty()) {
      set_string("category", category);
      set_string("from", "");
      set_string("to", "");
      widget->settings_json = json::PrintUnformatted(root);
      return true;
    }
    return false;
  }
  if (quote && action == "quote.next") {
    const cJSON* offset = cJSON_GetObjectItemCaseSensitive(root, "offset");
    int value = offset && cJSON_IsNumber(offset) ? static_cast<int>(offset->valuedouble) : 0;
    ++value;
    cJSON_DeleteItemFromObjectCaseSensitive(root, "offset");
    cJSON_AddNumberToObject(root, "offset", value);
    widget->settings_json = json::PrintUnformatted(root);
    return true;
  }
  if (slideshow && (action == "slideshow.next" || action == "slideshow.prev")) {
    const cJSON* index = cJSON_GetObjectItemCaseSensitive(root, "index");
    int value = index && cJSON_IsNumber(index) ? static_cast<int>(index->valuedouble) : 0;
    value = action == "slideshow.next" ? value + 1 : std::max(0, value - 1);
    cJSON_DeleteItemFromObjectCaseSensitive(root, "index");
    cJSON_AddNumberToObject(root, "index", value);
    widget->settings_json = json::PrintUnformatted(root);
    return true;
  }
  return false;
}

}  // namespace dw::widget
