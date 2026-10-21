#include "support/test_harness.h"

#include <string>

#include "common/strings.h"
#include "i18n/localization.h"

using namespace dw::i18n;
using namespace test;

TEST_CASE(LocalizationHasBothLanguagesForEveryStableId) {
  const size_t count = StringCount();
  CHECK(count > 100);
  for (size_t i = 0; i < count; ++i) {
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
  }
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
  CHECK_EQ(std::string(WeekdayLong(6)), std::string("Sunday"));
  CHECK_EQ(MonthTitle(2026, 10), std::string("October 2026"));
  CHECK_EQ(LongDate(2026, 10, 21), std::string("October 21, 2026"));
  SetLocale(Locale::kZhCN);
  CHECK_EQ(std::string(WeekdayShort(0)), std::string("一"));
  CHECK_EQ(MonthTitle(2026, 10), std::string("2026年10月"));
  CHECK_EQ(LongDate(2026, 10, 21), std::string("2026年10月21日"));
  CHECK_EQ(F(S::kStatusSaveFailed, "disk"), std::string("保存失败：disk"));
  CHECK_EQ(F(S::kTrayTooltip, "0.0.1"), std::string("0.0.1 · {1} 个组件 · {2} 个插件运行中"));
}
