// 检查实际部署的双语资源、格式参数和切换语言后的组件显示。
#include "support/test_harness.h"

#include <algorithm>
#include <fstream>
#include <set>
#include <string>

#include "common/path.h"
#include "common/strings.h"
#include "i18n/localization.h"
#include "widget/widget_ui.h"

using namespace dw::i18n;
using namespace test;

namespace {
// 两种语言的词序可以不同，但参数的编号和出现次数必须相同。
std::string Parameters(const std::string& value) {
  std::string result;
  for (size_t i = 0; i + 2 < value.size(); ++i) {
    if (value[i] == '{' && value[i+1] >= '0' && value[i+1] <= '9' && value[i+2] == '}')
      result += value[i+1];
  }
  std::sort(result.begin(), result.end());
  return result;
}
}  // namespace

TEST_CASE(LocalizationHasBothLanguagesForEveryStableId) {
  // Raw 在缺少英文时回退到中文，必须独立核对安装目录中的两段键名。
  constexpr const char* keys[] = {
#define DW_STRING_ID(name) #name,
#include "i18n/string_ids.inc"
#undef DW_STRING_ID
  };
  std::ifstream input(dw::path::ExecutableDirectory() / "resources" / "language.ini");
  CHECK(input.is_open());
  std::set<std::string> chinese, english;
  std::set<std::string>* section = nullptr;
  for (std::string line; std::getline(input, line);) {
    if (line.starts_with("\xef\xbb\xbf")) line.erase(0, 3);
    if (line.empty() || line.front() == ';' || line.front() == '#') continue;
    if (line == "[zh-CN]") section = &chinese;
    else if (line == "[en-US]") section = &english;
    else {
      const auto pos = line.find('=');
      CHECK(section && pos != line.npos && pos > 0 && pos + 1 < line.size());
      if (!section->insert(line.substr(0, pos)).second)
        throw Failure("Duplicate translation: " + line);
    }
  }
  const size_t count = StringCount();
  CHECK(count > 100);
  CHECK_EQ(std::size(keys), count);
  for (size_t i = 0; i < count; ++i) {
    if (!chinese.contains(keys[i]) || !english.contains(keys[i]))
      throw Failure(std::string("Translation missing: ") + keys[i]);
    const S id = StringIdAt(i);
    CHECK(id != S::kCount);
    const std::string zh = Raw(id, Locale::kZhCN);
    const std::string en = Raw(id, Locale::kEnUS);
    CHECK(!zh.empty());
    CHECK(!en.empty());
    CHECK(zh != "missing-string");
    CHECK(en != "missing-string");
    CHECK(dw::IsValidUtf8(zh));
    CHECK(dw::IsValidUtf8(en));
    if (Parameters(zh) != Parameters(en))
      throw Failure(std::string("Different format parameters: ") + keys[i]);
  }
  CHECK_EQ(chinese.size(), count);
  CHECK_EQ(english.size(), count);
}

TEST_CASE(LocalizationSwitchesWidgetLabelsWithoutTranslatingContent) {
  dw::config::Theme theme;
  dw::config::Widget card;
  card.settings_json = "{}";
  dw::widget::UiContext context;
  context.widget = &card;
  context.theme = &theme;
  context.width = context.height = 264;
  context.columns = context.rows = 4;
  const auto shows = [&](const std::string& text) {
    const auto result = dw::widget::Build(context);
    return std::any_of(result.scene.commands.begin(), result.scene.commands.end(),
                       [&](const auto& cmd) { return cmd.text == text; });
  };
  const auto hasAction = [&](const std::string& action, const std::string& label) {
    const auto result = dw::widget::Build(context);
    return std::any_of(result.hits.begin(), result.hits.end(),
                       [&](const auto& hit) { return hit.action == action && hit.label == label; });
  };
  const auto previous = CurrentLocale();
  SetLocale(Locale::kEnUS);
  card.type = dw::config::WidgetType::kCalculator;
  CHECK(shows("Open"));
  CHECK(hasAction("calc.open", "Open calculator"));
  card.type = dw::config::WidgetType::kTimetable;
  CHECK(hasAction("timetable.open", "Timetable"));
  card.type = dw::config::WidgetType::kTranslate;
  card.settings_json = R"({"target":"中文","input":"test","output":"离线翻译中…"})";
  CHECK(shows("→ Chinese"));
  CHECK(shows("Translating offline…"));
  SetLocale(Locale::kZhCN);
  CHECK(shows("离线翻译中…"));
  SetLocale(Locale::kEnUS);
  card.settings_json = R"({"engine":"model","input":"test","output":"离线翻译中…"})";
  CHECK(shows("离线翻译中…"));
  SetLocale(previous);
}

TEST_CASE(LocalizationFormatsAndSwitchesLocale) {
  CHECK(ParseLocale("zh-CN", nullptr) == false);
  Locale locale = Locale::kEnUS;
  CHECK(ParseLocale("zh-CN", &locale));
  CHECK(locale == Locale::kZhCN);
  CHECK(ParseLocale("en-US", &locale));
  CHECK(locale == Locale::kEnUS);
  CHECK(!ParseLocale("fr-FR", &locale));
  SetLocale(Locale::kZhCN);
  CHECK_EQ(std::string(T(S::kTypeNote)), std::string("便签"));
  CHECK_EQ(F(S::kTodoItemCount, "3"), std::string("3 项"));
  SetLocale(Locale::kEnUS);
  CHECK_EQ(std::string(T(S::kTypeNote)), std::string("Note"));
  CHECK_EQ(F(S::kTodoItemCount, "3"), std::string("3 items"));
  CHECK_EQ(std::string(WeekdayShort(0)), std::string("Mon"));
  CHECK(std::wstring(TW(S::kTypeScreenTime))==dw::Utf8ToUtf16(T(S::kTypeScreenTime)));
  CHECK_EQ(std::string(WeekdayLong(6)), std::string("Sunday"));
  CHECK_EQ(MonthTitle(2026, 10), std::string("October 2026"));
  CHECK_EQ(LongDate(2026, 10, 21), std::string("October 21, 2026"));
  CHECK_EQ(F(S::kLunarEnglish, "1", "1"), std::string(T(S::kCalendarWindow11)));
  CHECK_EQ(F(S::kLunarEnglish, "1", "15"), std::string(T(S::kCalendarWindow115)));
  CHECK_EQ(F(S::kLunarEnglish, "5", "5"), std::string(T(S::kCalendarWindow55)));
  CHECK_EQ(F(S::kLunarEnglish, "8", "15"), std::string(T(S::kCalendarWindow815)));
  SetLocale(Locale::kZhCN);
  CHECK_EQ(std::string(WeekdayShort(0)), std::string("一"));
  CHECK_EQ(MonthTitle(2026, 10), std::string("2026年10月"));
  CHECK_EQ(LongDate(2026, 10, 21), std::string("2026年10月21日"));
  CHECK_EQ(F(S::kStatusSaveFailed, "disk"), std::string("保存失败：disk"));
  CHECK_EQ(F(S::kTrayTooltip, "0.0.1"), std::string("PaneBloom 0.0.1 · {1} 个组件 · {2} 个插件运行中"));
}
