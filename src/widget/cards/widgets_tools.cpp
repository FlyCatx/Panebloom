// 功能：工具类内置组件（常用链接、搜索、图片轮播、每日一句、计算器、单位换算、
// 取色器、翻译、AI 对话外壳、液态玻璃预览）的绘制、命中与状态转换。

#include "widget/offline_translation.h"
#include "widget/widget_ui.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <map>

#include "calendar/calendar_model.h"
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
  if (context.height < 90) {
    const std::string label = links.empty() ? i18n::T(i18n::S::kLinksAdd)
                                            : links.front().name;
    const double width = context.width - 2 * padding;
    const double icon_size = std::min(context.width, context.height) * 0.30;
    AddSvgIcon(&result.scene, (context.width - icon_size) / 2, context.height * 0.20,
               icon_size, icon_size, "launch", ThemeAccent(context));
    AddCardText(&result, context, padding, context.height * 0.55, width,
                context.height * 0.30, label, 11, 600, ThemeText(context), "center");
    AddHit(&result, 0, 0, context.width, context.height,
           links.empty() ? "links.manage" : "links.open:0", label);
    return result;
  }
  const double header = AddHeader(context, &result, i18n::T(i18n::S::kTypeLinks),
                                  std::to_string(links.size()));
  if (links.empty()) {
    const std::string label = i18n::T(i18n::S::kLinksAdd);
    AddCardText(&result, context, padding, header, context.width - 2 * padding,
                context.height - header - padding, label, 12, 500,
                ThemeText(context), "center");
    AddHit(&result, padding, header, context.width - 2 * padding,
           context.height - header - padding, "links.manage", label);
    return result;
  }
  if (context.columns >= 4) {
    const double w = (context.width - 2 * padding - 6) / 2,
                 h = (context.height - header - padding - 6) / 2;
    for (size_t i = 0; i < std::min<size_t>(4, links.size()); ++i) {
      const double x = padding + static_cast<double>(i % 2) * (w + 6),
                   y = header + static_cast<double>(i / 2) * (h + 6);
      AddRoundRect(&result.scene, x, y, w, h, 11, RGBA(0x77889940));
      AddSvgIcon(&result.scene, x + 6, y + h / 2 - 7, 14, 14, "globe", ThemeAccent(context));
      AddCardText(&result, context, x + 24, y, w - 28, h, links[i].name, 11, 550,
                  ThemeText(context));
      AddHit(&result, x, y, w, h, "links.open:" + std::to_string(i), links[i].name);
    }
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
  const double padding = context.rows == 1 ? std::clamp((context.height - 32) / 2, 4.0, 14.0) : 12.0;
  if (context.columns == 1 && context.rows == 1) {
    const double icon_size = std::min(context.width, context.height) * 0.36;
    AddSvgIcon(&result.scene, (context.width - icon_size) / 2, context.height * 0.29,
               icon_size, icon_size, "search", ThemeAccent(context));
    AddHit(&result, 0, 0, context.width, context.height, "search.open", i18n::T(i18n::S::kSearchHint));
    return result;
  }
  AddRoundRect(&result.scene, padding, padding, context.width - 2 * padding, 32, 16,
               RGBA(0x88888838));
  AddSvgIcon(&result.scene, padding + 8, padding + 8, 16, 16, "search", ThemeAccent(context));
  const auto hint = context.columns < 4 ? i18n::S::kTypeSearch : i18n::S::kSearchHint;
  AddCardText(&result, context, padding + 30, padding + 6, context.width - 2 * padding - 36, 20,
              query.empty() ? i18n::T(hint) : query, 11.5, 400,
              query.empty() ? ThemeMuted(context) : ThemeText(context));
  AddHit(&result, padding, padding, context.width - 2 * padding, 32, "search.open",
         i18n::T(i18n::S::kSearchHint));
  if (context.height < 76) return result;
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
      if (y + 22 > context.height - 4) break;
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
  const std::string fit = settings.GetString("fit", "cover", 12);
  const system::FolderSnapshot* folder = Folder(context);
  std::vector<std::string> images;
  if (folder && folder->path == directory) {
    for (const system::FolderEntry& entry : folder->entries) {
      if (entry.directory) continue;
      if (IsSlideImage(entry.name)) images.push_back(entry.path);
    }
  }
  if (images.empty()) {
    if (context.columns == 1) {
      AddSvgIcon(&result.scene, context.width * .29, context.height * .29, context.width * .42,
                 context.height * .42, "picture", ThemeMuted(context));
      AddHit(&result, 0, 0, context.width, context.height, "slideshow.choose",
             i18n::T(i18n::S::kSlideshowChoose));
      return result;
    }
    AddText(&result.scene, 12, 12, context.width - 24, context.height - 24,
            i18n::T(i18n::S::kSlideshowEmpty), 12, 400, ThemeMuted(context), "center");
    AddHit(&result, 12, context.height - 44, context.width - 24, 32, "slideshow.choose",
           i18n::T(i18n::S::kSlideshowChoose));
    return result;
  }
  const size_t selected =
      SlideIndex(settings, context.widget->alternate_style ? context.now_ms : 0, images.size());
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
  image.radius = std::min({26.0, context.width * .5, context.height * .5});
  if (image.image_data || !context.image_cache) result.scene.commands.push_back(std::move(image));
  const bool running =
      context.widget->alternate_style && settings.GetNumber("started", 0, 0, 4102444800000.0) > 0;
  if (context.widget->alternate_style && context.width >= 96) {
    const double h = context.height, w = context.width;
    const double d = std::min(38.0, w * .22);
    const double x = w - d - 12, y = h - d - 12;
    AddRoundRect(&result.scene, 0, h*.45, w, h*.55, .1, RGBA(0x00000000));
    result.scene.commands.back().gradient = true;
    result.scene.commands.back().gradient_end = RGBA(0x000000A0);
    const auto title = directory.substr(directory.find_last_of("/\\") + 1);
    AddCardText(&result, context, 11, h - 51, x - 14, 23, title, 17, 650, RGBA(0xFFFFFFFF));
    AddText(&result.scene, 11, h - 29, x - 14, 17,
            std::to_string(selected + 1) + " / " + std::to_string(images.size()), 11, 500,
            RGBA(0xFFFFFFFF));
    AddCircle(&result.scene, x + d / 2, y + d / 2, d / 2, RGBA(0xFFFFFF60));
    AddSvgIcon(&result.scene, x + d * .24, y + d * .24, d * .52, d * .52,
               running ? "pause" : "play", RGBA(0xFFFFFFFF));
  }
  AddHit(&result, 0, 0, context.width * 0.4, context.height, "slideshow.prev", i18n::T(i18n::S::kPreviousItem));
  AddHit(&result, context.width * 0.6, 0, context.width * 0.4, context.height, "slideshow.next",
         i18n::T(i18n::S::kNextItem));
  AddHit(&result, context.width * 0.4, 0, context.width * 0.2, context.height,
         "slideshow.choose", i18n::T(i18n::S::kSlideshowChoose));
  if (context.widget->alternate_style && context.width >= 96) {
    const double d = std::min(38.0, context.width * .22);
    AddHit(&result, context.width - d - 12, context.height - d - 12, d, d,
           "slideshow.toggle:" + std::to_string(selected),
           i18n::T(running ? i18n::S::kMediaPause : i18n::S::kMediaPlay));
  }
  result.next_update_ms = running ? 1000 : 0;
  return result;
}

// ---- 每日一句 ----
struct Quote {
  const char* text;
  const char* source;
};

int QuoteIndexFor(int64_t now_ms, int offset) {
  const int64_t day = now_ms / 86400000;
  constexpr int count=8;
  return static_cast<int>(((day % count) + count + offset) % count);
}

// 功能：从快照时间生成本地日期，供每日一句和双语例句共用。
std::string CardDate(int64_t now_ms) {
  const auto stamp = FormatLocalDateTimeMs(now_ms, false);
  return stamp.size() >= 10 ? stamp.substr(0, 10) : std::string{};
}

BuildResult BuildQuote(const UiContext& context) {
  BuildResult result;
  AddPanel(context, &result);
  const Settings settings(*context.widget);
  const int offset = settings.GetInt("offset", 0, -1000, 1000);
  const int index = QuoteIndexFor(context.now_ms, offset);
  const Quote kQuotes[] = {
    {i18n::T(i18n::S::kWidgetsToolsALongJourneyTakesMany), i18n::T(i18n::S::kWidgetsToolsXunzi)},
    {i18n::T(i18n::S::kWidgetsToolsWisdomIsKnowingWhatYou), i18n::T(i18n::S::kWidgetsToolsAnalects)},
    {i18n::T(i18n::S::kWidgetsToolsAJourneyOfAThousand), i18n::T(i18n::S::kWidgetsToolsLaozi)},
    {i18n::T(i18n::S::kSampleQuoteJobs), "Steve Jobs"},
    {i18n::T(i18n::S::kSampleQuoteLeonardo), "Leonardo da Vinci"},
    {i18n::T(i18n::S::kWidgetsToolsHandleComplexitySoUsersEnjoy), i18n::T(i18n::S::kWidgetsToolsDesignNotes)},
    {i18n::T(i18n::S::kWidgetsToolsDoTodaySWorkToday), i18n::T(i18n::S::kWidgetsToolsProverb)},
    {i18n::T(i18n::S::kWidgetsToolsSlowIsFast), i18n::T(i18n::S::kWidgetsToolsProverb)},
};

  const Quote& quote = kQuotes[index];
  const double padding = 14.0;
  if (context.width >= 140 && context.height >= 108) {
    const auto date = CardDate(context.now_ms);
    const double width = context.width - 2 * padding;
    AddCardText(&result, context, padding, 9, width - 30, 22, date, 12, 500, ThemeText(context));
    AddCardText(&result, context, context.width - 46, 8, 32, 26, "”", 26, 700, ThemeAccent(context), "right");
    AddText(&result.scene, padding, 32, width, context.height - 68, quote.text,
            context.width > 260 ? 20 : 16, 600, ThemeText(context), "left", true);
    AddCardText(&result, context, padding, context.height - 31, width - 36, 20,
                std::string("— ") + quote.source, 11, 400, ThemeMuted(context));
    AddCircle(&result.scene, context.width-25,context.height-23,16,RGBA(0x93A9FF70));
    AddSvgIcon(&result.scene,context.width-33,context.height-31,16,16,"refresh",ThemeText(context));
    AddHit(&result, 0, 0, context.width, context.height, "quote.next", i18n::T(i18n::S::kQuoteNext));
    result.next_update_ms = 60000;
    return result;
  }
  const double text_height = context.height - padding * 2 - (context.rows == 1 ? 0 : 22);
  AddText(&result.scene, padding, padding, context.width - 2 * padding, text_height, quote.text,
          context.rows == 1 ? 12.0 : 16.0, 550, ThemeText(context),
          context.columns >= 4 ? "left" : "center");
  if (context.rows == 1) {
    AddHit(&result, 0, 0, context.width, context.height, "quote.next", quote.text);
    return result;
  }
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
  const double inset = CardInset(context);
  const double width = context.width - 2 * inset;
  const bool compact = context.height < 170;
  const double gap = compact ? 2.0 : 5.0;
  const double display_height = compact ? 30.0 : 56.0;
  const double grid_top = inset + display_height + gap;
  const double cell_width = (width - 3 * gap) / 4;
  const double cell_height = (context.height - grid_top - inset - 4 * gap) / 5;
  AddCardText(&result,context,inset,inset,34,display_height*.45,i18n::T(i18n::S::kUiOpen),11,600,ThemeAccent(context),"left");
  AddHit(&result,inset,inset,34,display_height*.5,"calc.open",i18n::T(i18n::S::kCalcOpen));
  AddCardText(&result, context, inset+34, inset, width-34, display_height * 0.42,
              expression.empty() ? "0" : expression, 12, 400, ThemeMuted(context), "right");
  char* end = nullptr;
  const double stored_number = std::strtod(stored.c_str(), &end);
  const bool can_copy = !stored.empty() && end && *end == 0 && std::isfinite(stored_number);
  const double copy_width = can_copy ? 36 : 0;
  const double result_top = inset + display_height * 0.42;
  const double result_height = display_height * 0.58;
  AddCardText(&result, context, inset, result_top, width - copy_width, result_height,
              stored.empty() ? "=" : stored, compact ? 16 : 24, 600, ThemeText(context), "right");
  if (can_copy) {
    const std::string label = i18n::T(i18n::S::kAiCopy);
    const double x = inset + width - copy_width;
    AddCardText(&result, context, x, result_top, copy_width, result_height, label,
                10, 500, ThemeAccent(context), "center");
    AddHit(&result, x, result_top, copy_width, result_height, "copy:" + stored, label);
  }
  const char* keys[5][4] = {{"C", "(", ")", "/"},
                            {"7", "8", "9", "*"},
                            {"4", "5", "6", "-"},
                            {"1", "2", "3", "+"},
                            {"0", ".", "=", "="}};
  for (int row = 0; row < 5; ++row) {
    for (int column = 0; column < 4; ++column) {
      const std::string key = keys[row][column];
      const double x = inset + column * (cell_width + gap);
      const double y = grid_top + row * (cell_height + gap);
      const double button_width = key == "=" ? cell_width * 2 + gap : cell_width;
      AddRoundRect(&result.scene, x, y, button_width, cell_height, cell_height * .48,
                   key == "=" || column == 3 ? RGBA(0xF7922780)
                   : row == 0                ? RGBA(0x99999965)
                                             : RGBA(0x88888830));
      AddCardText(&result, context, x, y, button_width, cell_height, key, 14, 600,
                  ThemeText(context), "center");
      const std::string action = key == "C" ? "calc.clear"
          : (key == "=" ? "calc.equals" : "calc.key:" + key);
      AddHit(&result, x, y, button_width, cell_height, action, key);
      if (key == "=") break;
    }
  }
  return result;
}

// ---- 单位换算 ----
enum class UnitKind { kLength, kWeight, kTemperature, kVolume };

struct Unit {
  const char* id;
  i18n::S label;
  double factor;  // 到基准单位
  double offset;
};

const Unit kLengthUnits[] = {{"m", i18n::S::kWidgetsToolsMetersM, 1, 0},       {"km", i18n::S::kWidgetsToolsKilometersKm, 1000, 0},
                             {"cm", i18n::S::kWidgetsToolsCentimetersCm, 0.01, 0}, {"mm", i18n::S::kWidgetsToolsMillimetersMm, 0.001, 0},
                             {"mi", i18n::S::kWidgetsToolsMilesMi, 1609.344, 0},
                             {"ft", i18n::S::kWidgetsToolsFeetFt, 0.3048, 0}};
const Unit kWeightUnits[] = {{"kg", i18n::S::kWidgetsToolsKilogramsKg, 1, 0},       {"g", i18n::S::kWidgetsToolsGramsG, 0.001, 0},
                             {"lb", i18n::S::kWidgetsToolsPoundsLb, 0.45359237, 0},
                             {"oz", i18n::S::kWidgetsToolsOuncesOz, 0.028349523125, 0}};
const Unit kTemperatureUnits[] = {{"c", i18n::S::kWidgetsToolsCelsiusC, 1, 0},
                                  {"f", i18n::S::kWidgetsToolsFahrenheitF, 5.0 / 9.0, -32.0 * 5.0 / 9.0},
                                  {"k", i18n::S::kWidgetsToolsKelvinK, 1, -273.15}};
const Unit kVolumeUnits[] = {{"l", i18n::S::kWidgetsToolsLitersL, 1, 0},       {"ml", i18n::S::kWidgetsToolsMillilitersMl, 0.001, 0},
                             {"gal", i18n::S::kWidgetsToolsGallonsGal, 3.785411784, 0},
                             {"cup", i18n::S::kWidgetsToolsCups, 0.2365882365, 0}};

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
  const double inset = CardInset(context);
  const double width = context.width - 2 * inset;
  const double gap = 4;
  const double row_height = std::min(28.0, (context.height - 2 * inset - 3 * gap) / 4);
  const double top = (context.height - 4 * row_height - 3 * gap) / 2;
  const double copy_width = 38;
  const std::string result_text = FormatNumber(converted) + " " + to->id;
  const std::string source_text = FormatNumber(value) + " " + from->id;
  AddRoundRect(&result.scene, inset - 3, top, width + 6, row_height, 7, RGBA(0x87878728));
  AddRoundRect(&result.scene, inset - 3, top + row_height + gap, width + 6, row_height, 7,
               RGBA(0x4488EE22));
  AddCardText(&result, context, inset, top, width, row_height, source_text,
              13, 500, ThemeText(context));
  AddHit(&result, inset, top, width, row_height, "conv.edit.from", source_text);
  const double result_top = top + row_height + gap;
  AddCardText(&result, context, inset, result_top, width - copy_width, row_height,
              result_text, 15, 650, ThemeAccent(context));
  AddHit(&result, inset, result_top, width - copy_width, row_height, "conv.edit.to", result_text);
  const std::string copy_label = i18n::T(i18n::S::kAiCopy);
  AddCardText(&result, context, inset + width - copy_width, result_top, copy_width,
              row_height, copy_label, 10, 500, ThemeText(context), "center");
  AddHit(&result, inset + width - copy_width, result_top, copy_width, row_height,
         "copy:" + result_text, copy_label);
  const double button_width = (width - 2 * gap) / 3;
  const double button_y = top + 2 * (row_height + gap);
  const std::string labels[] = {from->id, i18n::T(i18n::S::kConverterSwap), to->id};
  const char* actions[] = {"conv.from", "conv.swap", "conv.to"};
  for (int index = 0; index < 3; ++index) {
    const double x = inset + index * (button_width + gap);
    AddRoundRect(&result.scene, x, button_y, button_width, row_height, 5, RGBA(0x3B82F62D));
    AddCardText(&result, context, x, button_y, button_width, row_height,
                labels[index], 11, 500, ThemeText(context), "center");
    AddHit(&result, x, button_y, button_width, row_height, actions[index], labels[index]);
  }
  AddCardText(&result, context, inset, button_y + row_height + gap, width, row_height,
              std::string(i18n::T(from->label)) + " / " + i18n::T(to->label), 10, 400, ThemeMuted(context));
  return result;
}

// ---- 取色器 ----
BuildResult BuildColorPicker(const UiContext& context) {
  BuildResult result;
  AddPanel(context, &result);
  const Settings settings(*context.widget);
  const std::string hex = settings.GetString("last_hex", "#3B82F6", 16);
  config::Color color{0.23f, 0.51f, 0.96f, 1.0f};
  config::ParseColorHex(hex.size()==7 ? hex+"FF" : hex, &color);
  const scene::Color swatch = ToSceneColor(color);
  const double padding = 12.0;
  if (context.columns == 1 && context.rows == 1) {
    AddRoundRect(&result.scene, 0, 0, context.width, context.height, context.width * .4, swatch);
    result.scene.commands.back().color_sample=true;
    AddHit(&result, 0, 0, context.width, context.height, "color.pick", hex);
    return result;
  }
  const double button_y = context.height - padding - 28;
  const double swatch_height = std::max(12.0, (button_y - padding - 26) * 0.85);
  AddRoundRect(&result.scene, padding, padding, context.width - 2 * padding, swatch_height,
               10, swatch);
  result.scene.commands.back().color_sample=true;
  AddCardText(&result, context, padding, padding + swatch_height + 2,
              context.width - 2 * padding, 20, hex, 16, 600, ThemeText(context), "center");
  AddRoundRect(&result.scene, padding, button_y, (context.width - 2 * padding - 8) / 2, 28,
               8, RGBA(0x3B82F63A));
  AddText(&result.scene, padding, button_y + 5, (context.width - 2 * padding - 8) / 2, 18,
          i18n::T(i18n::S::kWidgetsToolsPickColor), 11, 600, ThemeText(context), "center");
  AddHit(&result, padding, button_y, (context.width - 2 * padding - 8) / 2, 28, "color.pick",
         i18n::T(i18n::S::kWidgetsToolsPickColor));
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

// 功能：无输入时使用本地词例，离线可读，不写入用户翻译记录。
struct WordCard {
  const char* word;
  const char* pronunciation;
  const char* meaning;
  const char* sentence;
  const char* translation;
};
// 功能：按尺寸展示词例或真实会话，底部操作只绑定宿主支持的命令。
BuildResult BuildTranslate(const UiContext& context) {
  BuildResult result;
  AddPanel(context, &result);
  const Settings settings(*context.widget);
  const std::string input = settings.GetString("input", "", 2048);
  const auto target = settings.GetString("target", "", 24);
  const auto language = i18n::T(target == "Français" ? i18n::S::kTranslateFrench
      : target == "Deutsch" ? i18n::S::kTranslateGerman
      : target == "English" || target == "英文" || target == "en" || target == "english" ||
        target == "Français → English" || target == "Deutsch → English" ? i18n::S::kTranslateEnglish
      : i18n::S::kAppChinese);
  const bool model=settings.GetString("engine","offline",16)=="model";
  const std::string conversation = model?settings.GetString("conversation", "", 64):"";
  const ai::ChatView* view = static_cast<const ai::ChatView*>(context.ai_snapshot);
  const bool busy = view && !conversation.empty() && view->conversation_id == conversation &&
                    (view->status == ai::ChatStatus::kConnecting ||
                     view->status == ai::ChatStatus::kStreaming);
  std::string output = busy ? "" : settings.GetString("output", "", 8192);
  if (view && !conversation.empty() && view->conversation_id == conversation && !view->messages.empty() &&
      (busy || view->status == ai::ChatStatus::kCompleted)) {
    const auto& last = view->messages.back();
    if (last.first == "assistant") output = last.second;
  }
  const bool configured = !model || (view && view->configured);
  const bool failed = view && !conversation.empty() && view->conversation_id == conversation &&
                      view->status == ai::ChatStatus::kFailed;
  if (!model && !input.empty() && output.empty())
    output = OfflineTranslation(input,settings.GetString("engine","offline",16)=="dictionary");
  // 旧版离线状态以固定文本保存在 output 中。只在展示时匹配完整状态，保留原始内容和模型回复。
  if (!model && !output.empty()) {
    for (auto id : {i18n::S::kTranslateWorking, i18n::S::kTranslateWordMissing,
                    i18n::S::kTranslatePhraseMissing, i18n::S::kTranslatePackRequired}) {
      if (output == i18n::Raw(id, i18n::Locale::kZhCN)) {
        output = i18n::T(id);
        break;
      }
    }
  }
  const bool sample = input.empty() && output.empty() && !busy && !failed;
  const auto date = CardDate(context.now_ms);
  const int day = date.empty() ? 0 : std::atoi(date.c_str() + 8);
  const WordCard kWords[] = {
    {"mineral", "/ˈmɪnərəl/", i18n::T(i18n::S::kWidgetsToolsNMineral), "Salt is a common mineral.", i18n::T(i18n::S::kWidgetsToolsSaltIsACommonMineral)},
    {"feasible", "/ˈfiːzəbl/", i18n::T(i18n::S::kWidgetsToolsAdjFeasible), "Is the plan feasible?", i18n::T(i18n::S::kWidgetsToolsIsThisPlanFeasible)},
    {"luxury", "/ˈlʌkʃəri/", i18n::T(i18n::S::kWidgetsToolsNLuxury), "Quiet is a luxury here.", i18n::T(i18n::S::kWidgetsToolsQuietIsALuxuryHere)},
    {"breeze", "/briːz/", i18n::T(i18n::S::kWidgetsToolsNBreeze), "A breeze lifted the curtain.", i18n::T(i18n::S::kWidgetsToolsABreezeLiftedTheCurtains)},
    {"wander", "/ˈwɒndə/", i18n::T(i18n::S::kWidgetsToolsVStroll), "We wander along the river.", i18n::T(i18n::S::kWidgetsToolsWeStrolledAlongTheRiver)},
    {"glow", "/ɡləʊ/", i18n::T(i18n::S::kWidgetsToolsVGlow), "The windows glow at dusk.", i18n::T(i18n::S::kWidgetsToolsTheWindowsGlowedAtDusk)},
    {"harbor", "/ˈhɑːrbər/", i18n::T(i18n::S::kWidgetsToolsNHarbor), "Boats fill the harbor.", i18n::T(i18n::S::kWidgetsToolsTheHarborWasFullOf)},
};

  const auto& entry = kWords[day % std::size(kWords)];
  const bool compact = context.columns <= 2;
  const bool large = context.rows >= 4 && context.height >= 220;
  const double pad = compact ? 10 : 14;
  const double width = context.width - 2 * pad;
  const double bar = compact ? 24 : 28;
  const double bottom = context.height - pad - bar;
  const auto ink = ThemeText(context);
  const auto muted = ThemeMuted(context);
  const auto blue = context.widget_light_mode ? RGBA(0x09688AFF) : RGBA(0x65CAF3FF);
  const double title = large ? 36 : compact ? 22 : 28;
  const double meta = pad + title;
  const double body = meta + 17;
  const double end = large && sample ? bottom - 94 : bottom - 4;
  AddCardText(&result, context, pad, pad, width, title, sample ? entry.word : FirstLine(input),
              title * .86, 700, ink);
  AddCardText(&result, context, pad, meta, width, 16,
              sample ? entry.pronunciation : std::string("→ ") + language, 12, 450, muted);
  if (failed) output = view->error.empty() ? i18n::T(i18n::S::kAiStateFailed) : view->error;
  else if (busy && output.empty()) output = i18n::T(i18n::S::kAiStateStreaming);
  else if (output.empty()) output = i18n::T(configured ? i18n::S::kTranslateResult : i18n::S::kAiNotConfigured);
  if (sample || end - body < 34)
    AddCardText(&result, context, pad, body, width, end - body,
                sample ? entry.meaning : FirstLine(output), compact ? 12 : 15, 550, failed ? RGBA(0xEB6868FF) : ink);
  else
    AddText(&result.scene, pad, body, width, end - body, output, 13, 450,
            failed ? RGBA(0xEB6868FF) : ink, "left", true);
  if (large && sample) {
    AddRoundRect(&result.scene, pad, end + 5, width, 81, 12, RGBA(0x49BBED13));
    if (!date.empty()) {
      AddCardText(&result, context, pad + 10, end + 8, 32, 25, date.substr(8), 22, 700, blue);
      AddLine(&result.scene, pad + 43, end + 13, pad + 43, end + 29, 1, blue);
      AddCardText(&result, context, pad + 50, end + 10, width - 60, 20, date.substr(0, 7), 11, 500, blue);
    }
    AddCardText(&result, context, pad + width - 36, end + 9, 26, 24, "”", 24, 700, blue, "right");
    AddCardText(&result, context, pad + 10, end + 30, width - 20, 25, entry.sentence, 15, 600, ink);
    AddCardText(&result, context, pad + 10, end + 55, width - 20, 20, entry.translation, 12, 400, muted);
  }
  AddHit(&result, pad, pad, width, bottom - pad - 2, "translate.open", i18n::T(i18n::S::kTranslateInput));
  const double action_width = compact ? 34 : 54;
  const double field = width - action_width - 6;
  AddRoundRect(&result.scene, pad, bottom, field, bar, 9, RGBA(0x39ACD421));
  if(!settings.GetBool("editing",false)){
  AddSvgIcon(&result.scene, pad + 6, bottom + (bar - 13) / 2, 13, 13, "search", blue);
  AddCardText(&result, context, pad + 22, bottom, field - 25, bar,
              i18n::T(compact ? i18n::S::kTypeTranslate : i18n::S::kTranslateOpen), 11, 500, blue);
  }
  AddHit(&result, pad, bottom, field, bar, "translate.open", i18n::T(i18n::S::kTranslateInput));
  const auto label = i18n::T(busy ? i18n::S::kAiStop : !configured ? i18n::S::kCommonSettings :
                             i18n::S::kAiSend);
  const double button = pad + field + 6;
  AddRoundRect(&result.scene, button, bottom, action_width, bar, 9, RGBA(0xF2796528));
  AddCardText(&result, context, button + 2, bottom, action_width - 4, bar, label, 11, 600, ink, "center");
  AddHit(&result, button, bottom, action_width, bar,
         busy ? "translate.stop" : !configured ? "translate.settings" :
         "translate.send", label);
  result.next_update_ms = sample ? calendar::MillisecondsUntilNextLocalMidnight(context.now_ms) : 0;
  return result;
}

// ---- AI 对话（会话/流式由 AI 模块提供快照） ----
BuildResult BuildAiChat(const UiContext& context) {
  BuildResult result;
  AddPanel(context, &result);
  if ((context.columns==2 || context.columns==4) && context.rows==2 &&
      !context.widget->has_collapse_bookmark) {
    const double w=context.width,h=context.height;
    const bool small=context.columns==2;
    const auto ink=ThemeText(context);
    const auto tint=ThemeAccent(context);
    const i18n::S prompts[]={i18n::S::kPromptOne,i18n::S::kPromptTwo,i18n::S::kPromptThree};
    const auto prompt=i18n::T(prompts[Settings(*context.widget).GetInt("offset",0,0,2)]);

    AddCardText(&result,context,14,9,w-48,20,CardDate(context.now_ms),11,600,ink);
    for(int j=0;j<32;++j){
      auto a=j*0.19634954085,b=a+0.19634954085;
      AddLine(&result.scene,w-23+7.5*cos(a),21+7.5*sin(a),w-23+7.5*cos(b),21+7.5*sin(b),2,ink);
    }
    AddText(&result.scene,14,34,w-28,h-78,prompt,small?18:23,700,tint,"left",true);
    AddHit(&result,0,0,w,h-43,"ai.click",prompt);
    for(int i=0;i<2;++i) {
      const double x=i?w-41:10;

      AddText(&result.scene,x,h-41,30,30,i?"↻":"＋",18,600,ink,"center");
      AddHit(&result,x-4,h-44,38,38,i?"ai.rotate":"ai.fresh",i?prompt:i18n::T(i18n::S::kNewAi));
    }
    result.next_update_ms=calendar::MillisecondsUntilNextLocalMidnight(context.now_ms);
    return result;
  }
  if (context.columns == 4 && context.rows == 2) {
    const auto* chat = static_cast<const ai::ChatView*>(context.ai_snapshot);
    const bool ready = chat && chat->configured;
    const bool busy = ready && (chat->status == ai::ChatStatus::kConnecting ||
                                chat->status == ai::ChatStatus::kStreaming);
    [[maybe_unused]] const bool en = i18n::CurrentLocale() == i18n::Locale::kEnUS;
    const double w = context.width - 24;
    AddRoundRect(&result.scene, 10, 9, w + 4, 44, 17, RGBA(0x88888832));
    if(!ready)AddCardText(&result, context, 18, 10, w - 16, 42,
                i18n::T(ready ? i18n::S::kAiPlaceholder : i18n::S::kAiConnectFirst), 13, 500,
                ThemeMuted(context));
    AddHit(&result, 12, 10, w, 42, ready ? "ai.input" : "ai.open",
           i18n::T(i18n::S::kAiPlaceholder));
    const char* actions[] = {ready ? "ai.new" : "ai.open", "ai.window", "ai.settings",
                             !ready ? "ai.open"
                             : busy ? "ai.stop"
                                    : "ai.send_inline"};
    const char* labels[] = {i18n::T(i18n::S::kUiNew), i18n::T(i18n::S::kUiOpen), i18n::T(i18n::S::kUiSettings),
                            !ready ? (i18n::T(i18n::S::kUiConnect))
                            : busy ? (i18n::T(i18n::S::kUiStop))
                                   : (i18n::T(i18n::S::kUiSend))};
    const char* icons[] = {"+", "↗", "⚙", busy ? "■" : "➤"};
    for (int i = 0; i < 4; ++i) {
      const double x = 12 + i * w / 4, h = context.height - 60;
      AddText(&result.scene, x, 54, w / 4, h * .58, icons[i], 20, 550, ThemeText(context),
              "center");
      AddCardText(&result, context, x, 54 + h * .58, w / 4, h * .42, labels[i], 11, 500,
                  ThemeText(context), "center");
      AddHit(&result, x, 54, w / 4, h, actions[i], labels[i]);
    }
    return result;
  }
  const bool chat = (context.columns == 4) && (context.rows == 2 || context.rows == 4);
  if (!chat) {
    if (context.columns == 1 && context.rows == 1) {
      AddGlyph(context, &result, "AI", "AI");
      return result;
    }
    const double w = context.width, h = context.height;
    const bool tall = context.rows > 1;
    const double y = tall ? h * .28 : h * .5;
    [[maybe_unused]] const bool en = i18n::CurrentLocale() == i18n::Locale::kEnUS;
    AddCardText(&result, context, 4, y - 17, w - 8, 34,
                tall ? "AI" : i18n::T(i18n::S::kAiPlaceholder), tall ? 22 : 12, 650,
                ThemeText(context), "center");
    AddHit(&result, 0, 0, w, tall ? h * .58 : h, "ai.click", "AI");
    if (tall) {
      const auto* view = static_cast<const ai::ChatView*>(context.ai_snapshot);
      if (context.rows >= 4 && view && !view->messages.empty()) {
        AddCardText(&result, context, 8, h * .4, w - 16, h * .17, view->messages.back().second, 11,
                    450, ThemeMuted(context));
      }
      AddRoundRect(&result.scene, 6, h * .62, w - 12, h * .23, h * .115, RGBA(0x5482F64A));
      AddCardText(&result, context, 6, h * .62, w - 12, h * .23, i18n::T(i18n::S::kUiAsk), 12, 600,
                  ThemeText(context), "center");
      AddHit(&result, 0, h * .58, w, h * .42, "ai.open", i18n::T(i18n::S::kAiOpenWindow));
    }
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
  const bool compact = context.columns == 1 || context.rows == 1;
  const double title_size = std::clamp(std::min(context.width, context.height) * 0.14,
                                       11.0, 26.0);
  const std::string title = i18n::T(i18n::S::kGlassMaterial);
  if (compact) {
    // 所有紧凑尺寸只保留正中字样；切换仍由整张卡片承担，不新增按钮。
    AddText(&result.scene, 0, (context.height - title_size * 1.35) / 2, context.width,
            title_size * 1.35, title, title_size, 650, ThemeText(context), "center", false);
    AddHit(&result, 0, 0, context.width, context.height, "glass.mode",
           i18n::T(i18n::S::kGlassMode));
    return result;
  }
  // 2×2 及以上：正中只保留“液态玻璃”，底部切换/重置保持原逻辑。
  const double pad = std::clamp(context.width * 0.09, 9.0, 18.0);
  const double width = context.width - 2 * pad;
  const double button_height = std::clamp(context.height * 0.17, 17.0, 28.0);
  const double y = context.height - pad - button_height;
  const double mode_width = (width - 6.0) * 0.52;
  const double title_top = std::max(0.0, (context.height - title_size * 1.35) / 2);
  const auto fill = ToSceneColor(context.theme->surface, 0.62);
  AddText(&result.scene, 0, title_top, context.width, title_size * 1.35, title,
          title_size, 650, ThemeText(context), "center", false);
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
        if (error) *error = i18n::T(i18n::S::kWidgetsToolsInvalidValue);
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
        if (error) *error = i18n::T(i18n::S::kWidgetsToolsResultOutOfRange);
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
  if (slideshow && action.starts_with("slideshow.toggle:")) {
    const auto n = action.substr(17);
    if (n.empty() || n.size() > 5 || n.find_first_not_of("0123456789") != std::string::npos)
      return false;
    const bool playing = Settings(*widget).GetNumber("started", 0, 0, 4102444800000.0) > 0;
    cJSON_DeleteItemFromObjectCaseSensitive(root, "started");
    cJSON_DeleteItemFromObjectCaseSensitive(root, "index");
    cJSON_AddNumberToObject(root, "index", std::stoi(n));
    if (!playing) cJSON_AddNumberToObject(root, "started", static_cast<double>(NowUnixMs()));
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
