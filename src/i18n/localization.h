#pragma once

#include <string>
#include <vector>

namespace dw::i18n {

enum class Locale { kZhCN, kEnUS };

// Stable message IDs. The translatable text lives in one table in
// resources/language.ini; JSON protocol keys, widget IDs and user content never use
// these strings.
enum class S {
#define DW_STRING_ID(name) k##name,
#include "i18n/string_ids.inc"
#undef DW_STRING_ID
  kCount
};

void SetLocale(Locale locale);
Locale CurrentLocale();
const char* LocaleCode(Locale locale);
const char* LocaleNativeName(Locale locale);
bool ParseLocale(const std::string& text, Locale* locale);

// Localized text for the current locale; falls back to Simplified Chinese and
// finally to the stable ID itself if a translation is missing.
const char* T(S id);
const wchar_t* TW(S id);
std::string F(S id, const std::vector<std::string>& arguments);
std::string F(S id, const std::string& argument0);
std::string F(S id, const std::string& argument0, const std::string& argument1);
std::string F(S id, const std::string& argument0, const std::string& argument1,
              const std::string& argument2);

// Text in an explicit locale (used by tests and language-preview code).
const char* Raw(S id, Locale locale);
size_t StringCount();
S StringIdAt(size_t index);

// Localized weekday names, Monday first (index 0 = Monday).
const char* WeekdayShort(int monday_index);
const char* WeekdayLong(int monday_index);
std::string MonthTitle(int year, int month);
std::string LongDate(int year, int month, int day);
std::string ShortDate(int year, int month, int day);

}  // namespace dw::i18n
