#include "i18n/localization.h"

#include <cstdio>
#include <cstring>

namespace dw::i18n {
namespace {

struct Entry {
  S id;
  const char* zh_cn;
  const char* en_us;
};

const Entry kEntries[] = {
#define DW_STRING_ENTRY(name, zh, en) {S::k##name, zh, en},
#include "i18n/strings.inc"
#undef DW_STRING_ENTRY
};

Locale g_locale = Locale::kZhCN;

constexpr int kLocaleCount = 2;

const char* EntryText(const Entry& entry, Locale locale) {
  return locale == Locale::kEnUS ? entry.en_us : entry.zh_cn;
}

}  // namespace

void SetLocale(Locale locale) { g_locale = locale; }

Locale CurrentLocale() { return g_locale; }

const char* LocaleCode(Locale locale) {
  return locale == Locale::kEnUS ? "en-US" : "zh-CN";
}

const char* LocaleNativeName(Locale locale) {
  return locale == Locale::kEnUS ? "English" : "简体中文";
}

bool ParseLocale(const std::string& text, Locale* locale) {
  if (!locale) return false;
  if (text == "zh-CN" || text == "zh" || text == "zh-Hans" || text == "zh_CN") {
    *locale = Locale::kZhCN;
    return true;
  }
  if (text == "en-US" || text == "en" || text == "en_US") {
    *locale = Locale::kEnUS;
    return true;
  }
  return false;
}

const char* Raw(S id, Locale locale) {
  for (const auto& entry : kEntries) {
    if (entry.id == id) return EntryText(entry, locale);
  }
  return "missing-string";
}

const char* T(S id) { return Raw(id, g_locale); }

size_t StringCount() { return sizeof(kEntries) / sizeof(kEntries[0]); }

S StringIdAt(size_t index) {
  if (index >= StringCount()) return S::kCount;
  return kEntries[index].id;
}

namespace {

const Entry* Find(S id) {
  for (const auto& entry : kEntries) {
    if (entry.id == id) return &entry;
  }
  return nullptr;
}

std::string FormatEntry(S id, Locale locale, const std::vector<std::string>& arguments) {
  const Entry* entry = Find(id);
  std::string text = entry ? EntryText(*entry, locale) : std::string("missing-string");
  std::string output;
  output.reserve(text.size());
  for (size_t i = 0; i < text.size(); ++i) {
    if (text[i] == '{' && i + 2 < text.size()) {
      const char index = text[i + 1];
      if (index >= '0' && index <= '9' && text[i + 2] == '}') {
        const size_t slot = static_cast<size_t>(index - '0');
        if (slot < arguments.size()) {
          output += arguments[slot];
        } else {
          output.append(text, i, 3);
        }
        i += 2;
        continue;
      }
    }
    output.push_back(text[i]);
  }
  return output;
}

}  // namespace

std::string F(S id, const std::vector<std::string>& arguments) {
  return FormatEntry(id, g_locale, arguments);
}

std::string F(S id, const std::string& argument0) {
  return FormatEntry(id, g_locale, {argument0});
}

std::string F(S id, const std::string& argument0, const std::string& argument1) {
  return FormatEntry(id, g_locale, {argument0, argument1});
}

std::string F(S id, const std::string& argument0, const std::string& argument1,
              const std::string& argument2) {
  return FormatEntry(id, g_locale, {argument0, argument1, argument2});
}

const char* WeekdayShort(int monday_index) {
  static const char* kZh[] = {"一", "二", "三", "四", "五", "六", "日"};
  static const char* kEn[] = {"Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun"};
  const int index = ((monday_index % 7) + 7) % 7;
  return g_locale == Locale::kEnUS ? kEn[index] : kZh[index];
}

const char* WeekdayLong(int monday_index) {
  static const char* kZh[] = {"星期一", "星期二", "星期三", "星期四", "星期五", "星期六", "星期日"};
  static const char* kEn[] = {"Monday", "Tuesday", "Wednesday", "Thursday", "Friday",
                              "Saturday", "Sunday"};
  const int index = ((monday_index % 7) + 7) % 7;
  return g_locale == Locale::kEnUS ? kEn[index] : kZh[index];
}

std::string MonthTitle(int year, int month) {
  static const char* kEn[] = {"January", "February", "March", "April", "May", "June",
                              "July", "August", "September", "October", "November",
                              "December"};
  const int index = month >= 1 && month <= 12 ? month - 1 : 0;
  if (g_locale == Locale::kEnUS) {
    return std::string(kEn[index]) + " " + std::to_string(year);
  }
  return std::to_string(year) + "年" + std::to_string(month) + "月";
}

std::string LongDate(int year, int month, int day) {
  static const char* kEn[] = {"January", "February", "March", "April", "May", "June",
                              "July", "August", "September", "October", "November",
                              "December"};
  const int index = month >= 1 && month <= 12 ? month - 1 : 0;
  if (g_locale == Locale::kEnUS) {
    return std::string(kEn[index]) + " " + std::to_string(day) + ", " +
           std::to_string(year);
  }
  return std::to_string(year) + "年" + std::to_string(month) + "月" +
         std::to_string(day) + "日";
}

std::string ShortDate(int year, int month, int day) {
  char buffer[32] = {};
  _snprintf_s(buffer, sizeof(buffer), _TRUNCATE, "%04d-%02d-%02d", year, month, day);
  return std::string(buffer);
}

}  // namespace dw::i18n
