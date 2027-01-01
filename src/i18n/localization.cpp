// 语言文件仅在首次访问时读取。UTF-8 与按需转换的宽字符表只读，允许后台查询。
#include "i18n/localization.h"

#include <windows.h>
#include <filesystem>
#include <fstream>
#include <array>
#include <atomic>
#include <unordered_map>
#include <string_view>
#include <cstdio>
#include <cstring>

namespace dw::i18n {
namespace {

struct Entry {
  S id;
  const char* key;
};
constexpr Entry kEntries[] = {
#define DW_STRING_ID(name) {S::k##name, #name},
#include "i18n/string_ids.inc"
#undef DW_STRING_ID
};

// 首次读取时解析，返回的字符串在进程生命周期内有效。
using Dictionary = std::vector<std::string>;
const auto& Languages() {
  static const auto tables = [] {
    std::array<Dictionary, 2> result;
    for (auto& entries : result) entries.resize(std::size(kEntries));
    // 解析时按名字定位，运行时只按枚举索引读取。名称索引随加载结束释放。
    std::unordered_map<std::string_view, size_t> index;
    index.reserve(std::size(kEntries));
    for (const auto& entry : kEntries) index.emplace(entry.key, static_cast<size_t>(entry.id));
    wchar_t exe[32768]{};
    GetModuleFileNameW(nullptr, exe, 32768);
    auto file = std::filesystem::path(exe).parent_path() / L"resources" / L"language.ini";
    std::ifstream input(file, std::ios::binary);
    std::string line;
    int section = -1;
    for (int n = 0; n < 8192 && std::getline(input, line); ++n) {
      if (!line.empty() && line.back() == '\r') line.pop_back();
      if (!n && line.starts_with("\xef\xbb\xbf")) line.erase(0, 3);
      if (line.starts_with("[")) {
        section = line == "[zh-CN]" ? 0 : line == "[en-US]" ? 1 : -1;
        continue;
      }
      auto pos = line.find('=');
      if (section < 0 || pos == line.npos || pos == 0 || line.size() > 16384) continue;
      auto value = line.substr(pos + 1);
      for (auto i = value.find("\\n"); i != value.npos; i = value.find("\\n", i + 1))
        value.replace(i, 2, "\n");
      for (auto i = value.find("\\s"); i != value.npos; i = value.find("\\s", i + 1))
        value.replace(i, 2, " ");
      const auto found = index.find(std::string_view(line).substr(0, pos));
      if (found != index.end() && !value.empty()) {
        auto& slot = result[section][found->second];
        if (slot.empty()) slot = std::move(value);
      }
    }
    return result;
  }();
  return tables;
}

std::atomic<Locale> g_locale{Locale::kZhCN};

}  // namespace

void SetLocale(Locale locale) { g_locale = locale; }

Locale CurrentLocale() { return g_locale; }

const char* LocaleCode(Locale locale) { return locale == Locale::kEnUS ? "en-US" : "zh-CN"; }

const char* LocaleNativeName(Locale locale) {
  return Raw(locale == Locale::kEnUS ? S::kLocaleEn : S::kLocaleZh, locale);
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
  const auto index = static_cast<size_t>(id);
  if (index >= std::size(kEntries)) return "missing-string";
  const auto& tables = Languages();
  if (locale == Locale::kEnUS && !tables[1][index].empty()) return tables[1][index].c_str();
  return tables[0][index].empty() ? "missing-string" : tables[0][index].c_str();
}

const char* T(S id) { return Raw(id, g_locale); }

size_t StringCount() { return sizeof(kEntries) / sizeof(kEntries[0]); }

S StringIdAt(size_t index) {
  if (index >= StringCount()) return S::kCount;
  return kEntries[index].id;
}

namespace {

std::string FormatEntry(S id, Locale locale, const std::vector<std::string>& arguments) {
  const std::string_view text = Raw(id, locale);
  if (text.find('{') == text.npos) return std::string(text);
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

std::string F(S id, const std::string& argument0) { return FormatEntry(id, g_locale, {argument0}); }

std::string F(S id, const std::string& argument0, const std::string& argument1) {
  return FormatEntry(id, g_locale, {argument0, argument1});
}

std::string F(S id, const std::string& argument0, const std::string& argument1,
              const std::string& argument2) {
  return FormatEntry(id, g_locale, {argument0, argument1, argument2});
}

const wchar_t* TW(S id) {
  // 指针由进程内只读词典持有，切换语言不会使旧指针失效。
  const auto index = static_cast<size_t>(id);
  if (index >= std::size(kEntries)) return L"missing-string";
  const auto convert = [](Locale locale) {
    std::vector<std::wstring> entries;
    entries.reserve(std::size(kEntries));
    for (const auto& e : kEntries) {
      const char* text = Raw(e.id, locale);
      const int size = MultiByteToWideChar(CP_UTF8, 0, text, -1, nullptr, 0);
      std::wstring value(size, 0);
      if (size > 0) {
        MultiByteToWideChar(CP_UTF8, 0, text, -1, value.data(), size);
        value.pop_back();
      }
      entries.push_back(std::move(value));
    }
    return entries;
  };
  if (CurrentLocale() == Locale::kEnUS) {
    static const auto english = convert(Locale::kEnUS);
    return english[index].c_str();
  }
  static const auto chinese = convert(Locale::kZhCN);
  return chinese[index].c_str();
}

const char* WeekdayShort(int monday_index) {
  return T(static_cast<S>(int(S::kDayShort0) + 2 * ((monday_index % 7 + 7) % 7)));
}

const char* WeekdayLong(int monday_index) {
  return T(static_cast<S>(int(S::kDayLong0) + 2 * ((monday_index % 7 + 7) % 7)));
}

static const char* MonthName(int month) {
  return T(static_cast<S>(int(S::kDateMonth0) + (month >= 1 && month <= 12 ? month - 1 : 0)));
}

std::string MonthTitle(int year, int month) {
  return F(S::kDateHeading, std::to_string(year), MonthName(month));
}

std::string LongDate(int year, int month, int day) {
  return F(S::kDateFull, std::to_string(year), MonthName(month), std::to_string(day));
}

std::string ShortDate(int year, int month, int day) {
  char buffer[32] = {};
  _snprintf_s(buffer, sizeof(buffer), _TRUNCATE, "%04d-%02d-%02d", year, month, day);
  return std::string(buffer);
}

}  // namespace dw::i18n
