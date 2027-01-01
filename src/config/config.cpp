// Load、Serialize 与 Save 读写组件配置，Watcher 持有文件变更监听线程。
#include "config/config.h"

#include <windows.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <set>
#include <sstream>

#include "common/json.h"
#include "common/log.h"
#include "common/path.h"
#include "common/schema.h"
#include "common/strings.h"
#include "cJSON.h"

namespace dw::config {
namespace {

const cJSON* Opt(const cJSON* object, const char* key) {
  return cJSON_GetObjectItemCaseSensitive(object, key);
}

LoadError MakeError(const std::string& file, const std::string& path,
                    const std::string& expected, const std::string& actual,
                    const std::string& message) {
  LoadError error;
  error.file = file;
  error.path = path;
  error.expected = expected;
  error.actual = actual;
  error.message = message;
  return error;
}

bool ReadOptionalString(const cJSON* object, const char* key, const std::string& path,
                        std::string* value, std::string* error) {
  const cJSON* item = Opt(object, key);
  if (!item) return true;
  if (!cJSON_IsString(item) || !item->valuestring) {
    if (error) *error = json::ChildPath(path, key) + ": expected string, got " + json::TypeName(item);
    return false;
  }
  if (!IsValidUtf8(item->valuestring, std::strlen(item->valuestring))) {
    if (error) *error = json::ChildPath(path, key) + ": invalid UTF-8";
    return false;
  }
  *value = item->valuestring;
  return true;
}

bool ReadOptionalBool(const cJSON* object, const char* key, const std::string& path,
                      bool* value, std::string* error) {
  const cJSON* item = Opt(object, key);
  if (!item) return true;
  if (!cJSON_IsBool(item)) {
    if (error) *error = json::ChildPath(path, key) + ": expected boolean, got " + json::TypeName(item);
    return false;
  }
  *value = cJSON_IsTrue(item) != 0;
  return true;
}

bool ReadOptionalNumber(const cJSON* object, const char* key, const std::string& path,
                        double* value, std::string* error) {
  const cJSON* item = Opt(object, key);
  if (!item) return true;
  if (!cJSON_IsNumber(item) || !std::isfinite(item->valuedouble)) {
    if (error) *error = json::ChildPath(path, key) + ": expected finite number, got " + json::TypeName(item);
    return false;
  }
  *value = item->valuedouble;
  return true;
}

bool ReadOptionalInt(const cJSON* object, const char* key, const std::string& path,
                     int* value, std::string* error) {
  double number = 0;
  const bool present = Opt(object, key) != nullptr;
  if (!ReadOptionalNumber(object, key, path, &number, error)) return false;
  if (!present) return true;
  if (std::floor(number) != number || number < -2147483648.0 || number > 2147483647.0) {
    if (error) *error = json::ChildPath(path, key) + ": expected a 32-bit integer";
    return false;
  }
  *value = static_cast<int>(number);
  return true;
}

bool CheckId(const std::string& id) {
  if (id.empty() || id.size() > 64) return false;
  for (char c : id) {
    const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                    (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
    if (!ok) return false;
  }
  return true;
}

}  // namespace

bool ParseWidgetType(const std::string& name, WidgetType* type) {
  if (!type) return false;
  static const std::map<std::string, WidgetType> kTypes = {
      {"rect", WidgetType::kRect},
      {"text", WidgetType::kText},
      {"clock", WidgetType::kClock},
      {"image", WidgetType::kImage},
      {"data", WidgetType::kData},
      {"plugin", WidgetType::kPlugin},
      {"note", WidgetType::kNote},
      {"todo", WidgetType::kTodo},
      {"calendar", WidgetType::kCalendar},
      {"countdown", WidgetType::kCountdown},
      {"pomodoro", WidgetType::kPomodoro},
      {"quick-launch", WidgetType::kQuickLaunch},
      {"quick_launch", WidgetType::kQuickLaunch},
      {"template", WidgetType::kTemplate},
      {"screen-time", WidgetType::kScreenTime}, {"stocks", WidgetType::kStocks}, {"map", WidgetType::kMap},
      {"weather", WidgetType::kWeather},
      {"analog-clock", WidgetType::kAnalogClock},
      {"date", WidgetType::kDate},
      {"schedule", WidgetType::kSchedule},
      {"stopwatch", WidgetType::kStopwatch},
      {"habit", WidgetType::kHabit},
      {"timetable", WidgetType::kTimetable},
      {"goal", WidgetType::kGoal},
      {"battery", WidgetType::kBattery},
      {"control-center", WidgetType::kControlCenter},
      {"toggle", WidgetType::kToggle},
      {"organizer", WidgetType::kOrganizer},
      {"folder", WidgetType::kFolder},
      {"links", WidgetType::kLinks},
      {"search", WidgetType::kSearch},
      {"media", WidgetType::kMedia},
      {"slideshow", WidgetType::kSlideshow},
      {"quote", WidgetType::kQuote},
      {"calculator", WidgetType::kCalculator},
      {"converter", WidgetType::kConverter},
      {"color-picker", WidgetType::kColorPicker},
      {"clipboard", WidgetType::kClipboard},
      {"translate", WidgetType::kTranslate},
      {"ai-chat", WidgetType::kAiChat},
      {"dice", WidgetType::kDice},
      {"game-2048", WidgetType::kGame2048},
      {"minesweeper", WidgetType::kMinesweeper},
      {"tic-tac-toe", WidgetType::kTicTacToe},
      {"smart-stack", WidgetType::kSmartStack},
      {"stack", WidgetType::kStack},
      {"group", WidgetType::kGroup},
      {"glass", WidgetType::kGlass},
  };
  const auto found = kTypes.find(name);
  if (found != kTypes.end()) {
    *type = found->second;
    return true;
  }
  // 未知类型保留名称并标记 kUnknown；宿主不创建窗口，但配置和内容不丢失。
  *type = WidgetType::kUnknown;
  return true;
}

const char* WidgetTypeName(WidgetType type) {
  switch (type) {
    case WidgetType::kRect: return "rect";
    case WidgetType::kText: return "text";
    case WidgetType::kClock: return "clock";
    case WidgetType::kImage: return "image";
    case WidgetType::kData: return "data";
    case WidgetType::kPlugin: return "plugin";
    case WidgetType::kNote: return "note";
    case WidgetType::kTodo: return "todo";
    case WidgetType::kCalendar: return "calendar";
    case WidgetType::kCountdown: return "countdown";
    case WidgetType::kPomodoro: return "pomodoro";
    case WidgetType::kQuickLaunch: return "quick-launch";
    case WidgetType::kTemplate: return "template";
    case WidgetType::kScreenTime: return "screen-time";
    case WidgetType::kStocks: return "stocks";
    case WidgetType::kMap: return "map";
    case WidgetType::kWeather: return "weather";
    case WidgetType::kAnalogClock: return "analog-clock";
    case WidgetType::kDate: return "date";
    case WidgetType::kSchedule: return "schedule";
    case WidgetType::kStopwatch: return "stopwatch";
    case WidgetType::kHabit: return "habit";
    case WidgetType::kTimetable: return "timetable";
    case WidgetType::kGoal: return "goal";
    case WidgetType::kBattery: return "battery";
    case WidgetType::kControlCenter: return "control-center";
    case WidgetType::kToggle: return "toggle";
    case WidgetType::kOrganizer: return "organizer";
    case WidgetType::kFolder: return "folder";
    case WidgetType::kLinks: return "links";
    case WidgetType::kSearch: return "search";
    case WidgetType::kMedia: return "media";
    case WidgetType::kSlideshow: return "slideshow";
    case WidgetType::kQuote: return "quote";
    case WidgetType::kCalculator: return "calculator";
    case WidgetType::kConverter: return "converter";
    case WidgetType::kColorPicker: return "color-picker";
    case WidgetType::kClipboard: return "clipboard";
    case WidgetType::kTranslate: return "translate";
    case WidgetType::kAiChat: return "ai-chat";
    case WidgetType::kDice: return "dice";
    case WidgetType::kGame2048: return "game-2048";
    case WidgetType::kMinesweeper: return "minesweeper";
    case WidgetType::kTicTacToe: return "tic-tac-toe";
    case WidgetType::kSmartStack: return "smart-stack";
    case WidgetType::kStack: return "stack";
    case WidgetType::kGroup: return "group";
    case WidgetType::kGlass: return "glass";
    case WidgetType::kUnknown: return "unknown";
  }
  return "unknown";
}

namespace {

bool IsAllowedDataKey(const std::string& key) {
  static const std::set<std::string> kKeys = {
      "cpu.usage",          "memory.usage",        "memory.used",
      "memory.total",       "process.count",       "process.working_set",
      "process.private_bytes", "process.io_read",  "process.io_write",
      "net.rx",             "net.tx",              "battery.percent",
      "battery.charging",   "uptime",              "system.commit",
      "gpu.usage", "gpu.dedicated", "disk.read", "disk.write",
  };
  return kKeys.count(key) != 0;
}

bool IsAllowedColorName(const std::string& name) {
  return name.empty() || name == "surface" || name == "text" || name == "accent" ||
         name == "muted";
}

bool ValidateClockFormat(const std::string& format, std::string* error) {
  if (format.empty() || format.size() > 64) {
    if (error) *error = "clock format must be 1..64 characters";
    return false;
  }
  const std::string allowed = "aAbBdHIjmMpSuyY%";
  for (size_t i = 0; i < format.size(); ++i) {
    if (format[i] != '%') continue;
    if (i + 1 >= format.size()) {
      if (error) *error = "clock format ends with a lone '%'";
      return false;
    }
    const char code = format[++i];
    if (allowed.find(code) == std::string::npos) {
      if (error) *error = std::string("unsupported clock format code %") + code;
      return false;
    }
  }
  return true;
}

bool ReadThemeFile(const std::filesystem::path& config_dir,
                   const std::filesystem::path& schema_dir, AppConfig* candidate,
                   const std::string& relative, std::vector<LoadError>* errors) {
  std::filesystem::path relative_path;
  std::string path_error;
  if (!path::SafeRelativePath(relative, &relative_path, &path_error)) {
    errors->push_back(MakeError("widget.json", "$.theme", "safe relative path", relative,
                                path_error));
    return false;
  }
  const std::filesystem::path theme_path = config_dir / relative_path;
  schema::Validator theme_schema;
  std::string error;
  if (!theme_schema.LoadFile(schema_dir / "theme.schema.json", &error)) {
    errors->push_back(MakeError("theme.schema.json", "$", "valid schema", "", error));
    return false;
  }
  json::Document document;
  json::Limits limits;
  limits.max_bytes = 256 * 1024;
  if (!json::Document::ParseFile(theme_path, limits, &document, &error)) {
    errors->push_back(MakeError(relative, "$", "valid strict JSON", "", error));
    return false;
  }
  std::vector<std::string> schema_errors;
  if (!theme_schema.Validate(document.root(), &schema_errors)) {
    for (const auto& message : schema_errors) {
      errors->push_back(MakeError(relative, "$", "schema-valid theme", "", message));
    }
    return false;
  }

  const cJSON* root = document.root();
  Theme theme;
  const cJSON* id = Opt(root, "id");
  if (id) theme.id = id->valuestring;

  const cJSON* colors = Opt(root, "colors");
  if (colors) {
    struct ColorEntry {
      const char* key;
      Color* target;
    } entries[] = {{"surface", &theme.surface},
                   {"text", &theme.text},
                   {"accent", &theme.accent},
                   {"muted", &theme.muted}};
    for (const auto& entry : entries) {
      const cJSON* value = Opt(colors, entry.key);
      if (!value) continue;
      if (!ParseColorHex(value->valuestring, entry.target)) {
        errors->push_back(MakeError(relative, json::ChildPath("$.colors", entry.key),
                                    "#RRGGBBAA", value->valuestring,
                                    "invalid theme color"));
      }
    }
  }
  const cJSON* typography = Opt(root, "typography");
  if (typography) {
    std::string family;
    if (ReadOptionalString(typography, "family", "$.typography", &family, &error)) {
      if (!family.empty()) theme.font_family = family;
    } else {
      errors->push_back(MakeError(relative, "$.typography", "valid typography", "", error));
    }
    double size = theme.font_size;
    if (ReadOptionalNumber(typography, "size", "$.typography", &size, &error)) {
      if (size < 6 || size > 256) {
        errors->push_back(MakeError(relative, "$.typography.size", "6..256",
                                    FormatDouble(size), "font size out of range"));
      } else {
        theme.font_size = size;
      }
    } else {
      errors->push_back(MakeError(relative, "$.typography", "valid typography", "", error));
    }
    int weight = theme.font_weight;
    if (ReadOptionalInt(typography, "weight", "$.typography", &weight, &error)) {
      if (weight < 100 || weight > 900 || weight % 100 != 0) {
        errors->push_back(MakeError(relative, "$.typography.weight", "100..900 step 100",
                                    std::to_string(weight), "font weight out of range"));
      } else {
        theme.font_weight = weight;
      }
    }
  }
  const cJSON* spacing = Opt(root, "spacing");
  if (spacing) {
    double padding = theme.padding;
    double gap = theme.gap;
    if (ReadOptionalNumber(spacing, "padding", "$.spacing", &padding, &error) && padding >= 0 &&
        padding <= 128) {
      theme.padding = padding;
    } else if (error.empty()) {
      errors->push_back(MakeError(relative, "$.spacing.padding", "0..128",
                                  FormatDouble(padding), "padding out of range"));
    } else {
      errors->push_back(MakeError(relative, "$.spacing", "valid spacing", "", error));
    }
    error.clear();
    if (ReadOptionalNumber(spacing, "gap", "$.spacing", &gap, &error) && gap >= 0 && gap <= 128) {
      theme.gap = gap;
    } else if (error.empty()) {
      errors->push_back(MakeError(relative, "$.spacing.gap", "0..128", FormatDouble(gap),
                                  "gap out of range"));
    } else {
      errors->push_back(MakeError(relative, "$.spacing", "valid spacing", "", error));
    }
  }
  const cJSON* shape = Opt(root, "shape");
  if (shape) {
    double radius = theme.corner_radius;
    if (ReadOptionalNumber(shape, "corner_radius", "$.shape", &radius, &error) &&
        radius >= 0 && radius <= 128) {
      theme.corner_radius = radius;
    } else if (error.empty()) {
      errors->push_back(MakeError(relative, "$.shape.corner_radius", "0..128",
                                  FormatDouble(radius), "corner radius out of range"));
    } else {
      errors->push_back(MakeError(relative, "$.shape", "valid shape", "", error));
    }
  }
  candidate->theme = theme;
  return true;
}

bool ReadSettings(const cJSON* widget, const cJSON* settings, Widget* out,
                  const std::string& path, std::vector<LoadError>* errors) {
  (void)widget;
  if (!settings) {
    settings = nullptr;
  }
  std::string error;
  const std::string settings_path = path + ".settings";
  std::set<std::string> seen;
  if (settings) {
    if (!cJSON_IsObject(settings)) {
      errors->push_back(MakeError("widget.json", settings_path, "object",
                                  json::TypeName(settings), "settings must be an object"));
      return false;
    }
    for (const cJSON* item = settings->child; item; item = item->next) {
      if (!item->string) continue;
      seen.insert(item->string);
    }
  }
  auto reject_unknown = [&](const std::vector<const char*>& allowed) {
    std::set<std::string> allowed_set;
    for (const char* key : allowed) allowed_set.insert(key);
    for (const std::string& key : seen) {
      if (!allowed_set.count(key)) {
        errors->push_back(MakeError("widget.json", settings_path + "." + key, "supported setting",
                                    key, "unknown setting for widget type"));
      }
    }
  };

  auto get_string = [&](const char* key, std::string* value) {
    if (!settings) return true;
    const bool present = Opt(settings, key) != nullptr;
    if (!ReadOptionalString(settings, key, settings_path, value, &error)) {
      errors->push_back(MakeError("widget.json", settings_path, "valid settings", "", error));
      return false;
    }
    return present;
  };
  auto get_number = [&](const char* key, double* value) {
    if (!settings) return false;
    const bool present = Opt(settings, key) != nullptr;
    if (!ReadOptionalNumber(settings, key, settings_path, value, &error)) {
      errors->push_back(MakeError("widget.json", settings_path, "valid settings", "", error));
      return false;
    }
    return present;
  };
  auto get_bool = [&](const char* key, bool* value) {
    if (!settings) return false;
    if (!ReadOptionalBool(settings, key, settings_path, value, &error)) {
      errors->push_back(MakeError("widget.json", settings_path, "valid settings", "", error));
      return false;
    }
    return Opt(settings, key) != nullptr;
  };

  if (out->type == WidgetType::kRect) {
    reject_unknown({"radius", "color", "opacity", "padding", "panel"});
    double radius = out->panel_radius;
    if (get_number("radius", &radius)) {
      if (radius < 0 || radius > 128) {
        errors->push_back(MakeError("widget.json", settings_path + ".radius", "0..128",
                                    FormatDouble(radius), "radius out of range"));
      } else {
        out->panel_radius = radius;
      }
    }
    double opacity = 1;
    if (get_number("opacity", &opacity)) {
      if (opacity < 0 || opacity > 1) {
        errors->push_back(MakeError("widget.json", settings_path + ".opacity", "0..1",
                                    FormatDouble(opacity), "opacity out of range"));
      } else {
        out->text_opacity = opacity;
      }
    }
    std::string color;
    get_string("color", &color);
    if (!color.empty()) out->color = color;
  } else if (out->type == WidgetType::kText) {
    reject_unknown({"text", "font_family", "font_size", "font_weight", "align", "color",
                    "opacity", "radius", "panel", "padding"});
    get_string("text", &out->text);
    get_string("font_family", &out->font_family);
    double font_size = out->font_size;
    if (get_number("font_size", &font_size)) {
      if (font_size < 6 || font_size > 256) {
        errors->push_back(MakeError("widget.json", settings_path + ".font_size", "6..256",
                                    FormatDouble(font_size), "font size out of range"));
      } else {
        out->font_size = font_size;
      }
    }
    int weight = out->font_weight;
    if (ReadOptionalInt(settings, "font_weight", settings_path, &weight, &error)) {
      if (weight < 100 || weight > 900 || weight % 100 != 0) {
        errors->push_back(MakeError("widget.json", settings_path + ".font_weight",
                                    "100..900 step 100", std::to_string(weight),
                                    "font weight out of range"));
      } else {
        out->font_weight = weight;
      }
    } else if (Opt(settings, "font_weight")) {
      errors->push_back(MakeError("widget.json", settings_path, "valid settings", "", error));
    }
    std::string align;
    if (get_string("align", &align) && !align.empty()) {
      if (!ParseTextAlign(align, &out->align)) {
        errors->push_back(MakeError("widget.json", settings_path + ".align",
                                    "left|center|right", align, "invalid alignment"));
      }
    }
    std::string color;
    if (get_string("color", &color) && !color.empty()) out->color = color;
    double opacity = 1;
    if (get_number("opacity", &opacity) && opacity >= 0 && opacity <= 1) out->text_opacity = opacity;
    double radius = out->panel_radius;
    if (get_number("radius", &radius) && radius >= 0 && radius <= 128) out->panel_radius = radius;
    bool panel = out->panel;
    if (get_bool("panel", &panel)) out->panel = panel;
    if (out->text.empty()) {
      errors->push_back(MakeError("widget.json", settings_path + ".text", "non-empty string", "",
                                  "text widget requires text"));
    }
    if (out->text.size() > 4096) {
      errors->push_back(MakeError("widget.json", settings_path + ".text", "at most 4096 bytes",
                                  std::to_string(out->text.size()), "text is too long"));
    }
  } else if (out->type == WidgetType::kClock) {
    reject_unknown({"format", "face", "show_date", "show_weekday", "hour24", "show_seconds",
                    "hide_numbers",
                    "font_family", "font_size", "font_weight", "align", "color",
                    "opacity", "radius", "panel", "padding"});
    get_string("format", &out->clock_format);
    get_string("face", &out->clock_face);
    if (out->clock_face != "auto" && out->clock_face != "digital" &&
        out->clock_face != "ticks" && out->clock_face != "split" &&
        out->clock_face != "analog") {
      errors->push_back(MakeError("widget.json", settings_path + ".face",
                                  "auto|digital|ticks|split|analog", out->clock_face,
                                  "invalid clock face"));
    }
    get_bool("show_date", &out->clock_show_date);
    get_bool("show_weekday", &out->clock_show_weekday);
    get_bool("hour24", &out->clock_24h);
    get_bool("show_seconds", &out->clock_show_seconds);
    get_bool("hide_numbers", &out->clock_hide_numbers);
    if (!ValidateClockFormat(out->clock_format, &error)) {
      errors->push_back(MakeError("widget.json", settings_path + ".format", "strftime subset",
                                  out->clock_format, error));
    }
    get_string("font_family", &out->font_family);
    double font_size = out->font_size;
    if (get_number("font_size", &font_size) && font_size >= 6 && font_size <= 256) {
      out->font_size = font_size;
    } else if (Opt(settings, "font_size")) {
      errors->push_back(MakeError("widget.json", settings_path + ".font_size", "6..256",
                                  FormatDouble(font_size), "font size out of range"));
    }
    int weight = out->font_weight;
    if (ReadOptionalInt(settings, "font_weight", settings_path, &weight, &error) &&
        weight >= 100 && weight <= 900 && weight % 100 == 0) {
      out->font_weight = weight;
    }
    std::string align;
    if (get_string("align", &align) && !align.empty() && ParseTextAlign(align, &out->align)) {
      // parsed
    } else if (!align.empty()) {
      errors->push_back(MakeError("widget.json", settings_path + ".align", "left|center|right",
                                  align, "invalid alignment"));
    }
    std::string color;
    if (get_string("color", &color) && !color.empty()) out->color = color;
    bool panel = out->panel;
    if (get_bool("panel", &panel)) out->panel = panel;
    double radius = out->panel_radius;
    if (get_number("radius", &radius) && radius >= 0 && radius <= 128) out->panel_radius = radius;
  } else if (out->type == WidgetType::kImage) {
    reject_unknown({"image", "fit", "opacity", "radius", "panel", "padding", "color"});
    get_string("image", &out->image);
    get_string("fit", &out->image_fit);
    if (out->image.empty()) {
      errors->push_back(MakeError("widget.json", settings_path + ".image", "safe relative path",
                                  "", "image widget requires an image"));
    } else {
      std::filesystem::path ignored;
      std::string image_error;
      if (!path::SafeRelativePath(out->image, &ignored, &image_error)) {
        errors->push_back(MakeError("widget.json", settings_path + ".image", "safe relative path",
                                    out->image, image_error));
      }
    }
    if (out->image_fit != "contain" && out->image_fit != "stretch" &&
        out->image_fit != "none") {
      errors->push_back(MakeError("widget.json", settings_path + ".fit",
                                  "contain|stretch|none", out->image_fit, "invalid fit"));
    }
    double opacity = 1;
    if (get_number("opacity", &opacity) && opacity >= 0 && opacity <= 1) out->image_opacity = opacity;
    bool panel = out->panel;
    if (get_bool("panel", &panel)) out->panel = panel;
    double radius = out->panel_radius;
    if (get_number("radius", &radius) && radius >= 0 && radius <= 128) out->panel_radius = radius;
  } else if (out->type == WidgetType::kData) {
    reject_unknown({"rows", "font_size", "font_family", "font_weight", "color", "radius",
                    "panel", "padding", "title", "layout", "ordered_metrics"});
    const cJSON* rows = settings ? Opt(settings, "rows") : nullptr;
    if (!rows || !cJSON_IsArray(rows)) {
      errors->push_back(MakeError("widget.json", settings_path + ".rows", "array of data keys",
                                  json::TypeName(rows), "data widget requires rows"));
    } else {
      const int count = cJSON_GetArraySize(rows);
      if (count < 1 || count > 12) {
        errors->push_back(MakeError("widget.json", settings_path + ".rows", "1..12 rows",
                                    std::to_string(count), "row count out of range"));
      }
      for (const cJSON* row = rows->child; row; row = row->next) {
        if (!cJSON_IsString(row) || !row->valuestring) {
          errors->push_back(MakeError("widget.json", settings_path + ".rows", "string data key",
                                      json::TypeName(row), "invalid row"));
          continue;
        }
        if (!IsAllowedDataKey(row->valuestring)) {
          errors->push_back(MakeError("widget.json", settings_path + ".rows", "known data key",
                                      row->valuestring, "unknown data key"));
        }
        out->rows.push_back(row->valuestring);
      }
    }
    double font_size = out->font_size;
    if (get_number("font_size", &font_size) && font_size >= 6 && font_size <= 256) {
      out->font_size = font_size;
    }
    std::string color;
    if (get_string("color", &color) && !color.empty()) out->color = color;
    bool panel = out->panel;
    if (get_bool("panel", &panel)) out->panel = panel;
    double radius = out->panel_radius;
    if (get_number("radius", &radius) && radius >= 0 && radius <= 128) out->panel_radius = radius;
    std::string title;
    if (get_string("title", &title)) {
      if (title.size() <= 128) {
        out->text = title;
      } else {
        errors->push_back(MakeError("widget.json", settings_path + ".title", "at most 128 bytes",
                                    std::to_string(title.size()), "title too long"));
      }
    }
    std::string layout;
    if (get_string("layout", &layout) && !layout.empty()) {
      if (layout != "compact" && layout != "detailed") {
        errors->push_back(MakeError("widget.json", settings_path + ".layout",
                                    "compact|detailed", layout, "invalid data layout"));
      } else {
        out->data_layout = layout;
      }
    }
  } else if (out->type == WidgetType::kNote || out->type == WidgetType::kTodo) {
    reject_unknown({"note_id", "list_id", "hide_done", "font_family", "font_size",
                    "font_weight", "align", "color", "opacity", "radius", "panel",
                    "padding"});
    if (out->type == WidgetType::kNote) {
      get_string("note_id", &out->note_id);
      if (!out->note_id.empty() && !CheckId(out->note_id)) {
        errors->push_back(MakeError("widget.json", settings_path + ".note_id",
                                    "stable content id", out->note_id,
                                    "invalid note_id"));
      }
    } else {
      get_string("list_id", &out->list_id);
      if (!out->list_id.empty() && !CheckId(out->list_id)) {
        errors->push_back(MakeError("widget.json", settings_path + ".list_id",
                                    "stable content id", out->list_id,
                                    "invalid list_id"));
      }
      get_bool("hide_done", &out->hide_done);
    }
    get_string("font_family", &out->font_family);
    double font_size = out->font_size;
    if (get_number("font_size", &font_size) && font_size >= 6 && font_size <= 256) {
      out->font_size = font_size;
    } else if (Opt(settings, "font_size")) {
      errors->push_back(MakeError("widget.json", settings_path + ".font_size", "6..256",
                                  FormatDouble(font_size), "font size out of range"));
    }
    std::string color;
    if (get_string("color", &color) && !color.empty()) out->color = color;
    bool panel = out->panel;
    if (get_bool("panel", &panel)) out->panel = panel;
    double radius = out->panel_radius;
    if (get_number("radius", &radius) && radius >= 0 && radius <= 128) out->panel_radius = radius;
  } else if (out->type == WidgetType::kScreenTime || out->type == WidgetType::kStocks || out->type == WidgetType::kMap) {
    reject_unknown({});
  } else if (out->type == WidgetType::kWeather) {
    reject_unknown({"view", "location", "latitude", "longitude", "unit", "refresh_minutes",
                    "font_family", "font_size", "font_weight", "align", "color",
                    "opacity", "radius", "panel", "padding"});
    if (get_string("view", &out->weather_view) && out->weather_view != "auto" &&
        out->weather_view != "current" && out->weather_view != "hourly" &&
        out->weather_view != "daily" && out->weather_view != "rain")
      errors->push_back(MakeError("widget.json", settings_path + ".view", "weather view",
                                  out->weather_view, "invalid weather view"));
    std::string location;
    if (get_string("location", &location)) {
      if (location.empty() || location.size() > 96) {
        errors->push_back(MakeError("widget.json", settings_path + ".location",
                                    "1..96 bytes", std::to_string(location.size()),
                                    "weather location is invalid"));
      } else {
        out->weather_location = location;
      }
    }
    double latitude = out->weather_latitude;
    if (get_number("latitude", &latitude)) {
      if (!std::isfinite(latitude) || latitude < -90.0 || latitude > 90.0) {
        errors->push_back(MakeError("widget.json", settings_path + ".latitude",
                                    "-90..90", FormatDouble(latitude),
                                    "weather latitude out of range"));
      } else {
        out->weather_latitude = latitude;
      }
    }
    double longitude = out->weather_longitude;
    if (get_number("longitude", &longitude)) {
      if (!std::isfinite(longitude) || longitude < -180.0 || longitude > 180.0) {
        errors->push_back(MakeError("widget.json", settings_path + ".longitude",
                                    "-180..180", FormatDouble(longitude),
                                    "weather longitude out of range"));
      } else {
        out->weather_longitude = longitude;
      }
    }
    std::string unit;
    if (get_string("unit", &unit)) {
      if (unit != "celsius" && unit != "fahrenheit") {
        errors->push_back(MakeError("widget.json", settings_path + ".unit",
                                    "celsius|fahrenheit", unit,
                                    "unsupported weather unit"));
      } else {
        out->weather_unit = unit;
      }
    }
    double refresh = out->weather_refresh_minutes;
    if (get_number("refresh_minutes", &refresh) && std::isfinite(refresh) &&
        refresh >= 5 && refresh <= 120 && std::floor(refresh) == refresh) {
      out->weather_refresh_minutes = static_cast<int>(refresh);
    } else if (Opt(settings, "refresh_minutes")) {
      errors->push_back(MakeError("widget.json", settings_path + ".refresh_minutes",
                                  "5..120 whole minutes", FormatDouble(refresh),
                                  "weather refresh interval out of range"));
    }
    get_string("font_family", &out->font_family);
    double font_size = out->font_size;
    if (get_number("font_size", &font_size) && font_size >= 6 && font_size <= 256) {
      out->font_size = font_size;
    }
    std::string color;
    if (get_string("color", &color) && !color.empty()) out->color = color;
    bool panel = out->panel;
    if (get_bool("panel", &panel)) out->panel = panel;
    double radius = out->panel_radius;
    if (get_number("radius", &radius) && radius >= 0 && radius <= 128) out->panel_radius = radius;
  } else if (out->type == WidgetType::kCalendar) {
    reject_unknown({"font_family", "font_size", "font_weight", "color", "opacity",
                    "radius", "panel", "padding"});
    get_string("font_family", &out->font_family);
    double font_size = out->font_size;
    if (get_number("font_size", &font_size) && font_size >= 6 && font_size <= 256) {
      out->font_size = font_size;
    } else if (Opt(settings, "font_size")) {
      errors->push_back(MakeError("widget.json", settings_path + ".font_size", "6..256",
                                  FormatDouble(font_size), "font size out of range"));
    }
    std::string color;
    if (get_string("color", &color) && !color.empty()) out->color = color;
    bool panel = out->panel;
    if (get_bool("panel", &panel)) out->panel = panel;
    double radius = out->panel_radius;
    if (get_number("radius", &radius) && radius >= 0 && radius <= 128) out->panel_radius = radius;
  } else if (out->type == WidgetType::kCountdown) {
    reject_unknown({"title", "target", "duration_ms", "remind", "reminded_target",
                    "font_family", "font_size", "font_weight", "align", "color",
                    "opacity", "radius", "panel", "padding"});
    std::string title;
    if (get_string("title", &title)) {
      if (title.size() > 128) {
        errors->push_back(MakeError("widget.json", settings_path + ".title",
                                    "at most 128 bytes", std::to_string(title.size()),
                                    "title too long"));
      } else {
        out->text = title;
      }
    }
    double target = 0;
    if (get_number("target", &target)) {
      if (!std::isfinite(target) || target < 0 || target > 4102444800000.0) {
        errors->push_back(MakeError("widget.json", settings_path + ".target",
                                    "0..4102444800000 UTC ms", FormatDouble(target),
                                    "countdown target out of range"));
      } else {
        out->countdown_target_unix_ms = static_cast<int64_t>(target);
      }
    }
    double duration = 0;
    if (get_number("duration_ms", &duration) && std::isfinite(duration) && duration >= 0 &&
        duration <= 315360000000.0) {
      out->countdown_duration_ms = static_cast<int64_t>(duration);
    } else if (Opt(settings, "duration_ms")) {
      errors->push_back(MakeError("widget.json", settings_path + ".duration_ms",
                                  "0..315360000000", FormatDouble(duration),
                                  "countdown duration out of range"));
    }
    get_bool("remind", &out->countdown_remind);
    double reminded = 0;
    if (get_number("reminded_target", &reminded) && std::isfinite(reminded) &&
        reminded >= 0 && reminded <= 4102444800000.0) {
      out->countdown_reminded_target = static_cast<int64_t>(reminded);
    } else if (Opt(settings, "reminded_target")) {
      errors->push_back(MakeError("widget.json", settings_path + ".reminded_target",
                                  "UTC ms", FormatDouble(reminded),
                                  "reminder marker out of range"));
    }
    get_string("font_family", &out->font_family);
    double font_size = out->font_size;
    if (get_number("font_size", &font_size) && font_size >= 6 && font_size <= 256) {
      out->font_size = font_size;
    }
    std::string color;
    if (get_string("color", &color) && !color.empty()) out->color = color;
    bool panel = out->panel;
    if (get_bool("panel", &panel)) out->panel = panel;
    double radius = out->panel_radius;
    if (get_number("radius", &radius) && radius >= 0 && radius <= 128) out->panel_radius = radius;
  } else if (out->type == WidgetType::kPomodoro) {
    reject_unknown({"focus_minutes", "short_minutes", "long_minutes", "rounds_before_long",
                    "auto_start", "phase", "completed_rounds", "running", "deadline",
                    "remaining_ms", "notified_phase", "font_family", "font_size",
                    "font_weight", "align", "color", "opacity", "radius", "panel",
                    "padding"});
    const auto read_minutes = [&](const char* key, int* target, int minimum, int maximum) {
      double value = *target;
      if (!get_number(key, &value)) return;
      if (!std::isfinite(value) || value < minimum || value > maximum ||
          std::floor(value) != value) {
        errors->push_back(MakeError("widget.json", settings_path + "." + key,
                                    Format("%d..%d whole minutes", minimum, maximum).c_str(),
                                    FormatDouble(value), "timer duration out of range"));
      } else {
        *target = static_cast<int>(value);
      }
    };
    read_minutes("focus_minutes", &out->pomodoro_focus_minutes, 1, 240);
    read_minutes("short_minutes", &out->pomodoro_short_minutes, 1, 120);
    read_minutes("long_minutes", &out->pomodoro_long_minutes, 1, 240);
    read_minutes("rounds_before_long", &out->pomodoro_rounds_before_long, 2, 12);
    get_bool("auto_start", &out->pomodoro_auto_start);
    std::string phase;
    if (get_string("phase", &phase) && !phase.empty()) {
      if (phase != "focus" && phase != "short" && phase != "long") {
        errors->push_back(MakeError("widget.json", settings_path + ".phase",
                                    "focus|short|long", phase, "invalid pomodoro phase"));
      } else {
        out->pomodoro_phase = phase;
      }
    }
    double completed = 0;
    if (get_number("completed_rounds", &completed) && std::isfinite(completed) &&
        completed >= 0 && completed <= 1000000 && std::floor(completed) == completed) {
      out->pomodoro_completed_rounds = static_cast<int>(completed);
    } else if (Opt(settings, "completed_rounds")) {
      errors->push_back(MakeError("widget.json", settings_path + ".completed_rounds",
                                  "0..1000000", FormatDouble(completed),
                                  "completed rounds out of range"));
    }
    get_bool("running", &out->pomodoro_running);
    double deadline = 0;
    if (get_number("deadline", &deadline) && std::isfinite(deadline) && deadline >= 0 &&
        deadline <= 4102444800000.0) {
      out->pomodoro_deadline_unix_ms = static_cast<int64_t>(deadline);
    } else if (Opt(settings, "deadline")) {
      errors->push_back(MakeError("widget.json", settings_path + ".deadline", "UTC ms",
                                  FormatDouble(deadline), "deadline out of range"));
    }
    double remaining = 0;
    if (get_number("remaining_ms", &remaining) && std::isfinite(remaining) && remaining >= 0 &&
        remaining <= 604800000.0) {
      out->pomodoro_remaining_ms = static_cast<int64_t>(remaining);
    } else if (Opt(settings, "remaining_ms")) {
      errors->push_back(MakeError("widget.json", settings_path + ".remaining_ms",
                                  "0..604800000", FormatDouble(remaining),
                                  "pomodoro remaining time out of range"));
    }
    std::string notified;
    if (get_string("notified_phase", &notified) && notified.size() > 64) {
      errors->push_back(MakeError("widget.json", settings_path + ".notified_phase",
                                  "at most 64 bytes", std::to_string(notified.size()),
                                  "notification marker too long"));
    } else {
      out->pomodoro_notified_phase = notified;
    }
    get_string("font_family", &out->font_family);
    double font_size = out->font_size;
    if (get_number("font_size", &font_size) && font_size >= 6 && font_size <= 256) {
      out->font_size = font_size;
    }
    std::string color;
    if (get_string("color", &color) && !color.empty()) out->color = color;
    bool panel = out->panel;
    if (get_bool("panel", &panel)) out->panel = panel;
    double radius = out->panel_radius;
    if (get_number("radius", &radius) && radius >= 0 && radius <= 128) out->panel_radius = radius;
  } else if (out->type == WidgetType::kTemplate) {
    reject_unknown({"panel", "radius", "padding"});
    bool panel = out->panel;
    if (get_bool("panel", &panel)) out->panel = panel;
    double radius = out->panel_radius;
    if (get_number("radius", &radius) && radius >= 0 && radius <= 128) out->panel_radius = radius;
    double padding = out->padding;
    if (get_number("padding", &padding) && padding >= 0 && padding <= 64) out->padding = padding;
  } else if (out->type == WidgetType::kQuickLaunch) {
    reject_unknown({"items", "font_family", "font_size", "font_weight", "align", "color",
                    "opacity", "radius", "panel", "padding"});
    const cJSON* items = settings ? Opt(settings, "items") : nullptr;
    if (items) {
      if (!cJSON_IsArray(items)) {
        errors->push_back(MakeError("widget.json", settings_path + ".items", "array",
                                    json::TypeName(items), "quick launch items must be an array"));
      } else {
        const int count = cJSON_GetArraySize(items);
        if (count > 18) {
          errors->push_back(MakeError("widget.json", settings_path + ".items", "0..18 items",
                                      std::to_string(count), "too many launch items"));
        }
        std::set<std::string> ids;
        for (const cJSON* item = items->child; item; item = item->next) {
          if (!cJSON_IsObject(item)) {
            errors->push_back(MakeError("widget.json", settings_path + ".items", "object",
                                        json::TypeName(item), "launch item must be an object"));
            continue;
          }
          LaunchItem launch;
          std::string value;
          if (!ReadOptionalString(item, "id", settings_path + ".items", &value, &error) ||
              !CheckId(value)) {
            errors->push_back(MakeError("widget.json", settings_path + ".items.id",
                                        "stable item id", value, "invalid launch item id"));
            continue;
          }
          launch.id = value;
          if (!ids.insert(launch.id).second) {
            errors->push_back(MakeError("widget.json", settings_path + ".items.id", "unique id",
                                        launch.id, "duplicate launch item id"));
            continue;
          }
          if (!ReadOptionalString(item, "name", settings_path + ".items", &launch.name, &error) ||
              launch.name.empty() || launch.name.size() > 128 || !IsValidUtf8(launch.name)) {
            errors->push_back(MakeError("widget.json", settings_path + ".items.name",
                                        "1..128 UTF-8 bytes", launch.name,
                                        "invalid launch item name"));
          }
          if (!ReadOptionalString(item, "target", settings_path + ".items", &launch.target,
                                  &error) ||
              launch.target.empty() || launch.target.size() > 2048) {
            errors->push_back(MakeError("widget.json", settings_path + ".items.target",
                                        "1..2048 bytes", launch.target,
                                        "invalid launch target"));
          }
          if (!ReadOptionalString(item, "args", settings_path + ".items", &launch.arguments,
                                  &error) ||
              launch.arguments.size() > 1024) {
            errors->push_back(MakeError("widget.json", settings_path + ".items.args",
                                        "at most 1024 bytes", "", "launch arguments too long"));
          }
          if (!ReadOptionalString(item, "kind", settings_path + ".items", &launch.kind,
                                  &error) ||
              (launch.kind != "app" && launch.kind != "file" && launch.kind != "folder" &&
               launch.kind != "url")) {
            errors->push_back(MakeError("widget.json", settings_path + ".items.kind",
                                        "app|file|folder|url", launch.kind,
                                        "invalid launch item kind"));
          }
          if (launch.kind == "url") {
            const std::string lowered = ToLowerAscii(launch.target);
            if (!StartsWith(lowered, "https://") && !StartsWith(lowered, "http://")) {
              errors->push_back(MakeError("widget.json", settings_path + ".items.target",
                                          "http(s) URL", launch.target,
                                          "unsupported URL scheme"));
            }
          }
          if (!ReadOptionalString(item, "icon", settings_path + ".items", &launch.icon,
                                  &error)) {
            launch.icon = "app";
          }
          if (launch.icon != "app" && launch.icon != "folder" && launch.icon != "file" &&
              launch.icon != "web" && launch.icon != "star" && launch.icon != "play") {
            errors->push_back(MakeError("widget.json", settings_path + ".items.icon",
                                        "app|folder|file|web|star|play", launch.icon,
                                        "invalid launch icon"));
          }
          out->launches.push_back(std::move(launch));
        }
      }
    }
    get_string("font_family", &out->font_family);
    double font_size = out->font_size;
    if (get_number("font_size", &font_size) && font_size >= 6 && font_size <= 256) {
      out->font_size = font_size;
    }
    std::string color;
    if (get_string("color", &color) && !color.empty()) out->color = color;
    bool panel = out->panel;
    if (get_bool("panel", &panel)) out->panel = panel;
    double radius = out->panel_radius;
    if (get_number("radius", &radius) && radius >= 0 && radius <= 128) out->panel_radius = radius;
  } else if (out->type == WidgetType::kPlugin) {
    // Plugin settings are opaque and validated by the plugin's own schema.
    reject_unknown({"plugin_id", "settings"});
    get_string("plugin_id", &out->plugin_id);
    if (out->plugin_id.empty()) {
      errors->push_back(MakeError("widget.json", settings_path + ".plugin_id", "plugin id", "",
                                  "plugin widget requires plugin_id"));
    }
    const cJSON* plugin_settings = settings ? Opt(settings, "settings") : nullptr;
    if (plugin_settings) {
      out->plugin_settings_json = json::PrintUnformatted(plugin_settings);
      if (out->plugin_settings_json.size() > 64 * 1024) {
        errors->push_back(MakeError("widget.json", settings_path + ".settings",
                                    "at most 64 KiB", std::to_string(out->plugin_settings_json.size()),
                                    "plugin settings are too large"));
      }
    }
  } else {
    // 0.2.0 新组件与未知类型：通用外观键在这里读取，类型专属参数保存在
    // settings 对象中，由组件模块按自己的上下界逐键校验。未知类型同样保留
    // 原始设置，升级/回退不会丢失用户配置。
    reject_unknown({"settings", "font_family", "font_size", "font_weight", "align",
                    "color", "opacity", "radius", "panel", "padding"});
    get_string("font_family", &out->font_family);
    double font_size = out->font_size;
    if (get_number("font_size", &font_size) && font_size >= 6 && font_size <= 256) {
      out->font_size = font_size;
    }
    int weight = out->font_weight;
    if (ReadOptionalInt(settings, "font_weight", settings_path, &weight, &error) &&
        weight >= 100 && weight <= 900 && weight % 100 == 0) {
      out->font_weight = weight;
    }
    std::string align;
    if (get_string("align", &align) && !align.empty() && ParseTextAlign(align, &out->align)) {
      // parsed
    } else if (!align.empty()) {
      errors->push_back(MakeError("widget.json", settings_path + ".align", "left|center|right",
                                  align, "invalid alignment"));
    }
    std::string color;
    if (get_string("color", &color) && !color.empty()) out->color = color;
    double opacity = 1.0;
    if (get_number("opacity", &opacity) && opacity >= 0 && opacity <= 1) {
      out->text_opacity = opacity;
    }
    bool panel = out->panel;
    if (get_bool("panel", &panel)) out->panel = panel;
    double radius = out->panel_radius;
    if (get_number("radius", &radius) && radius >= 0 && radius <= 128) {
      out->panel_radius = radius;
    }
    double padding = out->padding;
    if (get_number("padding", &padding) && padding >= 0 && padding <= 64) {
      out->padding = padding;
    }
    const cJSON* opaque = settings ? Opt(settings, "settings") : nullptr;
    if (opaque) {
      if (!cJSON_IsObject(opaque)) {
        errors->push_back(MakeError("widget.json", settings_path + ".settings", "object",
                                    json::TypeName(opaque), "component settings must be an object"));
      } else {
        out->settings_json = json::PrintUnformatted(opaque);
        if (out->settings_json.size() > 32 * 1024) {
          errors->push_back(MakeError("widget.json", settings_path + ".settings",
                                      "at most 32 KiB",
                                      std::to_string(out->settings_json.size()),
                                      "component settings are too large"));
        }
        if (!IsValidUtf8(out->settings_json)) {
          errors->push_back(MakeError("widget.json", settings_path + ".settings", "UTF-8", "",
                                      "component settings are not valid UTF-8"));
        }
      }
    }
  }
  if (!out->font_family.empty() && out->font_family.size() > 128) {
    errors->push_back(MakeError("widget.json", settings_path + ".font_family",
                                "at most 128 bytes", std::to_string(out->font_family.size()),
                                "font family is too long"));
  }
  if (!IsAllowedColorName(out->color)) {
    errors->push_back(MakeError("widget.json", settings_path + ".color", "theme color name",
                                out->color, "unknown theme color"));
  }
  if (!error.empty()) {
    // Type conversion helper errors are reported once above; avoid losing context.
  }
  return true;
}

bool CheckScreenId(const std::string& id) {
  return !id.empty() && id.size() <= 128 && IsValidUtf8(id);
}

bool ReadPlacementObject(const cJSON* object, const std::string& path, const std::string& file,
                         bool require_screen, Widget* out, std::vector<LoadError>* errors,
                         bool collapse) {
  if (!object || !cJSON_IsObject(object)) {
    errors->push_back(MakeError(file, path, "object", json::TypeName(object),
                                "placement must be an object"));
    return false;
  }
  std::string error;
  std::string screen;
  std::string region = "main";
  int column = 0;
  int row = 0;
  int columns = 2;
  int rows = 2;
  const bool ok =
      ReadOptionalString(object, "screen", path, &screen, &error) &&
      ReadOptionalString(object, "region", path, &region, &error) &&
      ReadOptionalInt(object, "column", path, &column, &error) &&
      ReadOptionalInt(object, "row", path, &row, &error) &&
      ReadOptionalInt(object, "columns", path, &columns, &error) &&
      ReadOptionalInt(object, "rows", path, &rows, &error);
  if (!ok) {
    errors->push_back(MakeError(file, path, "screen/region/column/row/columns/rows", "", error));
    return false;
  }
  if (require_screen && !CheckScreenId(screen)) {
    errors->push_back(MakeError(file, path + ".screen", "1..128 UTF-8 bytes", screen,
                                "grid placement requires a screen id"));
  }
  if (!CheckScreenId(region) || region.size() > 64) {
    errors->push_back(MakeError(file, path + ".region", "1..64 UTF-8 bytes", region,
                                "invalid region id"));
  }
  if (column < 0 || column > 63 || row < 0 || row > 63) {
    errors->push_back(MakeError(file, path, "0..63 column/row",
                                Format("%d/%d", column, row), "grid coordinate out of range"));
  }
  if (columns < 1 || columns > 16 || rows < 1 || rows > 16 ||
      (out->type!=WidgetType::kOrganizer && !layout::LegalSpan(layout::Span{columns, rows}))) {
    errors->push_back(MakeError(file, path, "legal span up to 16x16",
                                Format("%dx%d", columns, rows), "illegal grid span"));
  }
  if (!collapse) {
    out->screen_id = screen;
    out->region_id = region;
    out->grid_column = column;
    out->grid_row = row;
    out->span_columns = columns;
    out->span_rows = rows;
  } else {
    out->has_collapse_bookmark = true;
    out->collapse_screen_id = screen;
    out->collapse_region_id = region;
    out->collapse_column = column;
    out->collapse_row = row;
    out->collapse_span_columns = columns;
    out->collapse_span_rows = rows;
  }
  return true;
}

void ReadWidgetLayout(const cJSON* root, const std::string& path, const std::string& file,
                      Widget* out, std::vector<LoadError>* errors) {
  std::string error;
  std::string placement = "unplaced";
  if (!ReadOptionalString(root, "placement", path, &placement, &error)) {
    errors->push_back(MakeError(file, path + ".placement", "string", "", error));
  } else if (placement != "placed" && placement != "unplaced") {
    errors->push_back(MakeError(file, path + ".placement", "placed|unplaced", placement,
                                "invalid placement state"));
  }
  const cJSON* grid = Opt(root, "grid");
  if (grid) {
    ReadPlacementObject(grid, path + ".grid", file, true, out, errors, false);
    // grid 存在即表示已放置；placement 字段用于明确未放置。
    out->placement = placement == "unplaced" ? "unplaced" : "placed";
  } else {
    out->placement = "unplaced";
  }
  const cJSON* collapse = Opt(root, "collapse");
  if (collapse) {
    ReadPlacementObject(collapse, path + ".collapse", file, true, out, errors, true);
  }
}

bool ReadWidget(const cJSON* root, const std::string& path, const std::string& file,
                Widget* out, std::vector<LoadError>* errors) {
  std::string error;
  if (!json::GetString(root, "type", path, &out->type_name, &error)) {
    errors->push_back(MakeError(file, path, "string type", "", error));
    return false;
  }
  if (!ParseWidgetType(out->type_name, &out->type)) {
    errors->push_back(MakeError(file, path + ".type",
                                "rect|text|clock|image|data|plugin|note|todo|calendar|"
                                "countdown|pomodoro|quick-launch|template",
                                out->type_name, "unknown widget type"));
    return false;
  }
  if (!json::GetString(root, "id", path, &out->id, &error)) {
    errors->push_back(MakeError(file, path, "string id", "", error));
    return false;
  }
  if (!CheckId(out->id)) {
    errors->push_back(MakeError(file, path + ".id", "[A-Za-z0-9._-]{1,64}", out->id,
                                "invalid widget id"));
  }
  std::string template_id;
  if (!ReadOptionalString(root, "template_id", path, &template_id, &error)) {
    errors->push_back(MakeError(file, path + ".template_id", "string", "", error));
  } else if (!template_id.empty()) {
    if (!CheckId(template_id)) {
      errors->push_back(MakeError(file, path + ".template_id", "[A-Za-z0-9._-]{1,64}",
                                  template_id, "invalid template id"));
    } else {
      out->template_id = template_id;
    }
  }
  std::string display_name;
  if (!ReadOptionalString(root, "display_name", path, &display_name, &error)) {
    errors->push_back(MakeError(file, path + ".display_name", "string", "", error));
  } else if (!display_name.empty()) {
    if (!IsValidUtf8(display_name)) {
      errors->push_back(MakeError(file, path + ".display_name", "UTF-8", "",
                                  "display name is not valid UTF-8"));
    } else if (display_name.size() > 128) {
      errors->push_back(MakeError(file, path + ".display_name", "at most 128 bytes",
                                  std::to_string(display_name.size()),
                                  "display name is too long"));
    } else {
      out->display_name = display_name;
    }
  }
  // 旧版的整组件点击穿透字段仍可读取以兼容既有配置，但不再影响输入命中，
  // 也不会写回新配置。字段值本身不校验语义，只要求类型正确。
  bool ignored_click_through = false;
  if (!ReadOptionalBool(root, "click_through", path, &ignored_click_through, &error)) {
    errors->push_back(MakeError(file, path + ".click_through", "boolean", "", error));
  }
  if (!ReadOptionalBool(root, "content_readonly", path, &out->content_readonly, &error)) {
    errors->push_back(MakeError(file, path + ".content_readonly", "boolean", "", error));
  }
  if (!ReadOptionalBool(root, "enabled", path, &out->enabled, &error)) {
    errors->push_back(MakeError(file, path + ".enabled", "boolean", "", error));
  }
  if (!ReadOptionalString(root, "material", path, &out->material, &error) ||
      (out->material != "follow" && out->material != "auto" && out->material != "solid" &&
       out->material != "glass" && out->material != "plain" && out->material != "tinted")) {
    errors->push_back(MakeError(file, path + ".material", "material", out->material, "invalid material"));
  }
  if (!ReadOptionalBool(root, "alternate_style", path, &out->alternate_style, &error)) {
    errors->push_back(MakeError(file, path + ".alternate_style", "boolean", "", error));
  }
  if (!ReadOptionalString(root,"card_style",path,&out->card_style,&error) ||
      (out->card_style!="follow" && out->card_style!="auto" && out->card_style!="color" &&
       out->card_style!="mono" && out->card_style!="tint")) {
    errors->push_back(MakeError(file,path+".card_style","style",out->card_style,"invalid style"));
    return false;
  }
  if(out->card_style=="tint")out->card_style="follow";
  if (!ReadOptionalBool(root, "focus_glass", path, &out->focus_glass, &error)) {
    errors->push_back(MakeError(file, path + ".focus_glass", "boolean", "", error));
    return false;
  }
  if (!ReadOptionalBool(root, "recent_notes", path, &out->recent_notes, &error)) {
    errors->push_back(MakeError(file, path + ".recent_notes", "boolean", "", error));
  }
  std::string background_color;
  if (!ReadOptionalString(root, "background_color", path, &background_color, &error)) {
    errors->push_back(MakeError(file, path + ".background_color", "string", "", error));
  } else if (!background_color.empty()) {
    Color ignored;
    if (!ParseColorHex(background_color, &ignored)) {
      errors->push_back(MakeError(file, path + ".background_color", "#RRGGBBAA",
                                  background_color, "invalid background color"));
    } else {
      out->background_color = background_color;
    }
  }
  double background_opacity = out->background_opacity;
  if (!ReadOptionalNumber(root, "background_opacity", path, &background_opacity, &error)) {
    errors->push_back(MakeError(file, path + ".background_opacity", "number", "", error));
  } else if (background_opacity >= 0) {
    if (background_opacity > 1) {
      errors->push_back(MakeError(file, path + ".background_opacity", "0..1",
                                  FormatDouble(background_opacity),
                                  "background opacity out of range"));
    } else {
      out->background_opacity = background_opacity;
    }
  }
  std::string text_color;
  if (!ReadOptionalString(root, "text_color", path, &text_color, &error)) {
    errors->push_back(MakeError(file, path + ".text_color", "string", "", error));
  } else if (!text_color.empty()) {
    Color ignored;
    if (!ParseColorHex(text_color, &ignored)) {
      errors->push_back(MakeError(file, path + ".text_color", "#RRGGBBAA", text_color,
                                  "invalid text color"));
    } else {
      out->text_color = text_color;
    }
  }

  const cJSON* size = Opt(root, "size");
  if (!size || !cJSON_IsObject(size)) {
    errors->push_back(MakeError(file, path + ".size", "object",
                                json::TypeName(size), "widget requires size"));
    return false;
  }
  double width = 0;
  double height = 0;
  if (!json::GetNumber(size, "width", path + ".size", &width, &error) ||
      !json::GetNumber(size, "height", path + ".size", &height, &error)) {
    errors->push_back(MakeError(file, path + ".size", "width/height numbers", "", error));
  } else if (width < 16 || width > 4096 || height < 16 || height > 4096) {
    errors->push_back(MakeError(file, path + ".size", "16..4096 DIP",
                                Format("%sx%s", FormatDouble(width).c_str(),
                                       FormatDouble(height).c_str()),
                                "widget size out of range"));
  } else {
    out->width = width;
    out->height = height;
  }

  const cJSON* offset = Opt(root, "offset");
  if (offset) {
    if (!cJSON_IsObject(offset)) {
      errors->push_back(MakeError(file, path + ".offset", "object", json::TypeName(offset),
                                  "offset must be an object"));
    } else {
      if (!json::GetNumber(offset, "x", path + ".offset", &out->offset_x, &error) ||
          !json::GetNumber(offset, "y", path + ".offset", &out->offset_y, &error)) {
        errors->push_back(MakeError(file, path + ".offset", "x/y numbers", "", error));
      }
      if (std::fabs(out->offset_x) > 100000 || std::fabs(out->offset_y) > 100000) {
        errors->push_back(MakeError(file, path + ".offset", "-100000..100000", "", "offset too large"));
      }
    }
  }

  std::string anchor = "top-right";
  if (!ReadOptionalString(root, "anchor", path, &anchor, &error)) {
    errors->push_back(MakeError(file, path + ".anchor", "anchor string", "", error));
  } else if (!ParseAnchor(anchor, &out->anchor)) {
    errors->push_back(MakeError(file, path + ".anchor", "valid anchor", anchor, "invalid anchor"));
  }
  std::string monitor = "primary";
  if (!ReadOptionalString(root, "monitor", path, &monitor, &error)) {
    errors->push_back(MakeError(file, path + ".monitor", "string", "", error));
  } else if (monitor.size() > 128) {
    errors->push_back(MakeError(file, path + ".monitor", "at most 128 bytes", "", "monitor too long"));
  } else {
    out->monitor = monitor;
  }
  std::string layer = "overlay";
  if (!ReadOptionalString(root, "layer", path, &layer, &error) || !ParseLayerMode(layer, &out->layer)) {
    errors->push_back(MakeError(file, path + ".layer", "overlay|desktop", layer,
                                "invalid layer"));
  }
  std::string input = "interactive";
  if (!ReadOptionalString(root, "input", path, &input, &error) || !ParseInputMode(input, &out->input)) {
    errors->push_back(MakeError(file, path + ".input", "none|drag|interactive|local", input,
                                "invalid input mode"));
  }
  if (!ReadOptionalBool(root, "topmost", path, &out->topmost, &error)) {
    errors->push_back(MakeError(file, path + ".topmost", "boolean", "", error));
  }
  if (!ReadOptionalBool(root, "no_activate", path, &out->no_activate, &error)) {
    errors->push_back(MakeError(file, path + ".no_activate", "boolean", "", error));
  }
  if (!ReadOptionalBool(root, "draggable", path, &out->draggable, &error)) {
    errors->push_back(MakeError(file, path + ".draggable", "boolean", "", error));
  }
  if (!ReadOptionalBool(root, "panel", path, &out->panel, &error)) {
    errors->push_back(MakeError(file, path + ".panel", "boolean", "", error));
  }
  double max_fps = out->max_fps;
  if (ReadOptionalNumber(root, "max_fps", path, &max_fps, &error)) {
    if (max_fps < 0.1 || max_fps > 120) {
      errors->push_back(MakeError(file, path + ".max_fps", "0.1..120", FormatDouble(max_fps),
                                  "max_fps out of range"));
    } else {
      out->max_fps = max_fps;
    }
  } else {
    errors->push_back(MakeError(file, path + ".max_fps", "number", "", error));
  }
  std::string color = out->color;
  if (!ReadOptionalString(root, "color", path, &color, &error)) {
    errors->push_back(MakeError(file, path + ".color", "theme color", "", error));
  } else {
    out->color = color;
  }

  if (out->input == InputMode::kLocal) {
    const cJSON* regions = Opt(root, "hit_regions");
    if (!regions || !cJSON_IsArray(regions)) {
      errors->push_back(MakeError(file, path + ".hit_regions",
                                  "array (required for local input)",
                                  json::TypeName(regions), "local input needs hit regions"));
    } else {
      const int count = cJSON_GetArraySize(regions);
      if (count < 1 || count > 16) {
        errors->push_back(MakeError(file, path + ".hit_regions", "1..16 regions",
                                    std::to_string(count), "hit region count out of range"));
      }
      int index = 0;
      for (const cJSON* region = regions->child; region; region = region->next, ++index) {
        if (!cJSON_IsObject(region)) {
          errors->push_back(MakeError(file, path + ".hit_regions", "object",
                                      json::TypeName(region), "invalid hit region"));
          continue;
        }
        const std::string region_path = json::IndexPath(path + ".hit_regions",
                                                        static_cast<size_t>(index));
        HitRegion parsed;
        if (!json::GetNumber(region, "x", region_path, &parsed.x, &error) ||
            !json::GetNumber(region, "y", region_path, &parsed.y, &error) ||
            !json::GetNumber(region, "width", region_path, &parsed.width, &error) ||
            !json::GetNumber(region, "height", region_path, &parsed.height, &error) ||
            !json::GetString(region, "action", region_path, &parsed.action, &error)) {
          errors->push_back(MakeError(file, region_path, "x/y/width/height/action", "", error));
          continue;
        }
        if (parsed.x < 0 || parsed.y < 0 || parsed.width < 1 || parsed.height < 1 ||
            parsed.x + parsed.width > out->width + 0.5 ||
            parsed.y + parsed.height > out->height + 0.5) {
          errors->push_back(MakeError(file, region_path, "region inside widget bounds", "",
                                      "hit region outside widget"));
        }
        if (parsed.action != "toggle" && parsed.action != "menu" && parsed.action != "none") {
          errors->push_back(MakeError(file, region_path + ".action",
                                      "toggle|menu|none", parsed.action, "unknown action"));
        }
        out->hit_regions.push_back(parsed);
      }
    }
  }
  const cJSON* settings = Opt(root, "settings");
  ReadWidgetLayout(root, path, file, out, errors);
  ReadSettings(root, settings, out, path, errors);
  return true;
}

}  // namespace

std::string LoadError::ToString() const {
  std::string result = file;
  if (!path.empty()) result += " " + path;
  result += ": " + message;
  if (!expected.empty()) result += " (expected: " + expected + ")";
  if (!actual.empty()) result += " (actual: " + actual + ")";
  return result;
}

const Widget* AppConfig::FindWidget(const std::string& id) const {
  for (const auto& widget : widgets) {
    if (widget.id == id) return &widget;
  }
  return nullptr;
}

const ScreenLayout* AppConfig::FindScreen(const std::string& id) const {
  for (const auto& screen : screens) {
    if (screen.id == id) return &screen;
  }
  return nullptr;
}

ScreenLayout* AppConfig::FindScreen(const std::string& id) {
  for (auto& screen : screens) {
    if (screen.id == id) return &screen;
  }
  return nullptr;
}

bool ParseAnchor(const std::string& text, Anchor* anchor) {
  static const std::pair<const char*, Anchor> kValues[] = {
      {"top-left", Anchor::kTopLeft},       {"top", Anchor::kTopCenter},
      {"top-center", Anchor::kTopCenter},   {"top-right", Anchor::kTopRight},
      {"left", Anchor::kCenterLeft},        {"center-left", Anchor::kCenterLeft},
      {"center", Anchor::kCenter},          {"center-right", Anchor::kCenterRight},
      {"right", Anchor::kCenterRight},      {"bottom-left", Anchor::kBottomLeft},
      {"bottom", Anchor::kBottomCenter},    {"bottom-center", Anchor::kBottomCenter},
      {"bottom-right", Anchor::kBottomRight},
  };
  for (const auto& value : kValues) {
    if (text == value.first) {
      *anchor = value.second;
      return true;
    }
  }
  return false;
}

bool ParseInputMode(const std::string& text, InputMode* mode) {
  if (text == "none") {
    *mode = InputMode::kNone;
  } else if (text == "drag") {
    *mode = InputMode::kDrag;
  } else if (text == "interactive") {
    *mode = InputMode::kInteractive;
  } else if (text == "local") {
    *mode = InputMode::kLocal;
  } else {
    return false;
  }
  return true;
}

bool ParseLayerMode(const std::string& text, LayerMode* mode) {
  if (text == "overlay") {
    *mode = LayerMode::kOverlay;
  } else if (text == "desktop") {
    *mode = LayerMode::kDesktop;
  } else {
    return false;
  }
  return true;
}

bool ParseTextAlign(const std::string& text, TextAlign* align) {
  if (text == "left") {
    *align = TextAlign::kLeft;
  } else if (text == "center") {
    *align = TextAlign::kCenter;
  } else if (text == "right") {
    *align = TextAlign::kRight;
  } else {
    return false;
  }
  return true;
}

bool ParseColorHex(const std::string& text, Color* color) {
  if (!color || text.size() != 9 || text[0] != '#') return false;
  auto nibble = [](char c) -> int {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
  };
  int values[8];
  for (int i = 0; i < 8; ++i) {
    values[i] = nibble(text[static_cast<size_t>(i + 1)]);
    if (values[i] < 0) return false;
  }
  color->r = static_cast<float>((values[0] << 4 | values[1]) / 255.0);
  color->g = static_cast<float>((values[2] << 4 | values[3]) / 255.0);
  color->b = static_cast<float>((values[4] << 4 | values[5]) / 255.0);
  color->a = static_cast<float>((values[6] << 4 | values[7]) / 255.0);
  return true;
}

const char* AnchorName(Anchor anchor) {
  switch (anchor) {
    case Anchor::kTopLeft: return "top-left";
    case Anchor::kTopCenter: return "top";
    case Anchor::kTopRight: return "top-right";
    case Anchor::kCenterLeft: return "left";
    case Anchor::kCenter: return "center";
    case Anchor::kCenterRight: return "right";
    case Anchor::kBottomLeft: return "bottom-left";
    case Anchor::kBottomCenter: return "bottom";
    case Anchor::kBottomRight: return "bottom-right";
  }
  return "top-right";
}

const char* InputModeName(InputMode mode) {
  switch (mode) {
    case InputMode::kNone: return "none";
    case InputMode::kDrag: return "drag";
    case InputMode::kInteractive: return "interactive";
    case InputMode::kLocal: return "local";
  }
  return "none";
}

const char* LayerModeName(LayerMode mode) {
  return mode == LayerMode::kDesktop ? "desktop" : "overlay";
}

LoadResult Load(const std::filesystem::path& config_dir,
                const std::filesystem::path& schema_dir, AppConfig* output) {
  LoadResult result;
  if (!output) {
    result.errors.push_back(MakeError("", "$", "valid output", "", "null config output"));
    return result;
  }
  const std::string widget_file = "widget.json";
  schema::Validator widget_schema;
  std::string error;
  if (!widget_schema.LoadFile(schema_dir / "widget.schema.json", &error)) {
    result.errors.push_back(MakeError("widget.schema.json", "$", "valid schema", "", error));
    return result;
  }
  json::Document document;
  json::Limits limits;
  limits.max_bytes = 2 * 1024 * 1024;
  if (!json::Document::ParseFile(config_dir / widget_file, limits, &document, &error)) {
    result.errors.push_back(MakeError(widget_file, "$", "valid strict JSON", "", error));
    return result;
  }
  std::vector<std::string> schema_errors;
  if (!widget_schema.Validate(document.root(), &schema_errors)) {
    for (const auto& message : schema_errors) {
      result.errors.push_back(MakeError(widget_file, "$", "schema-valid widget.json", "", message));
    }
    return result;
  }

  AppConfig candidate;
  candidate.config_dir = config_dir;
  candidate.schema_dir = schema_dir;
  const cJSON* root = document.root();
  if (!json::GetInt(root, "schema_version", "$", &candidate.schema_version, &error)) {
    result.errors.push_back(MakeError(widget_file, "$.schema_version", "integer 1..3", "", error));
    return result;
  }
  if (candidate.schema_version < 1 || candidate.schema_version > 3) {
    result.errors.push_back(MakeError(widget_file, "$.schema_version", "1, 2 or 3",
                                      std::to_string(candidate.schema_version),
                                      "unsupported configuration schema version"));
    return result;
  }
  // schema 1 需要 anchor/offset 迁移；schema 2 需要把旧 0.2 固定 6x4 区域升级为
  // 自动工作区并保留用户自定义区域；schema 3 已带 mode，不再迁移。
  candidate.needs_layout_migration = candidate.schema_version < 3;
  if (!json::GetString(root, "theme", "$", &candidate.theme_file, &error)) {
    result.errors.push_back(MakeError(widget_file, "$.theme", "theme file name", "", error));
    return result;
  }
  ReadThemeFile(config_dir, schema_dir, &candidate, candidate.theme_file, &result.errors);

  double layout_revision = 0;
  if (ReadOptionalNumber(root, "layout_revision", "$", &layout_revision, &error)) {
    if (layout_revision < 0 || layout_revision > 9007199254740992.0 ||
        std::floor(layout_revision) != layout_revision) {
      result.errors.push_back(MakeError(widget_file, "$.layout_revision", "non-negative integer",
                                        FormatDouble(layout_revision), "invalid layout revision"));
    } else {
      candidate.layout_revision = static_cast<uint64_t>(layout_revision);
    }
  } else {
    result.errors.push_back(MakeError(widget_file, "$.layout_revision", "number", "", error));
  }

  // 屏幕区域：v2 必须提供；v1 由宿主在迁移时按真实显示器生成。
  const cJSON* screens = Opt(root, "screens");
  if (screens) {
    if (!cJSON_IsArray(screens)) {
      result.errors.push_back(MakeError(widget_file, "$.screens", "array",
                                        json::TypeName(screens), "screens must be an array"));
    } else {
      const int count = cJSON_GetArraySize(screens);
      if (count > 16) {
        result.errors.push_back(MakeError(widget_file, "$.screens", "at most 16 screens",
                                          std::to_string(count), "too many screens"));
      }
      std::set<std::string> screen_ids;
      int index = 0;
      for (const cJSON* screen = screens->child; screen; screen = screen->next, ++index) {
        const std::string screen_path = json::IndexPath("$.screens", static_cast<size_t>(index));
        if (!cJSON_IsObject(screen)) {
          result.errors.push_back(MakeError(widget_file, screen_path, "object",
                                            json::TypeName(screen), "screen must be an object"));
          continue;
        }
        ScreenLayout parsed;
        std::string id;
        std::string monitor;
        if (!ReadOptionalString(screen, "id", screen_path, &id, &error) ||
            !CheckScreenId(id)) {
          result.errors.push_back(MakeError(widget_file, screen_path + ".id",
                                            "1..128 UTF-8 bytes", id, "invalid screen id"));
          continue;
        }
        if (!screen_ids.insert(id).second) {
          result.errors.push_back(MakeError(widget_file, screen_path + ".id", "unique id", id,
                                            "duplicate screen id"));
        }
        parsed.id = id;
        if (!ReadOptionalString(screen, "monitor", screen_path, &monitor, &error) ||
            monitor.empty() || monitor.size() > 128) {
          result.errors.push_back(MakeError(widget_file, screen_path + ".monitor",
                                            "1..128 bytes", monitor, "invalid monitor id"));
          monitor = id;
        }
        parsed.monitor = monitor;
        // schema 3 明确保存 auto/custom；旧配置缺少该字段时先按 custom 读入，
        // 迁移阶段再依据旧默认算法识别并升级，绝不凭近似值覆盖用户自定义。
        std::string mode = "custom";
        if (const cJSON* mode_item = Opt(screen, "mode")) {
          if (!cJSON_IsString(mode_item) || !mode_item->valuestring) {
            result.errors.push_back(MakeError(widget_file, screen_path + ".mode",
                                              "auto or custom", json::TypeName(mode_item),
                                              "invalid region mode"));
          } else {
            mode = mode_item->valuestring;
          }
        }
        if (mode != "auto" && mode != "custom") {
          result.errors.push_back(MakeError(widget_file, screen_path + ".mode",
                                            "auto or custom", mode, "invalid region mode"));
          mode = "custom";
        }
        parsed.mode = mode;
        const cJSON* region = Opt(screen, "region");
        if (!region || !cJSON_IsObject(region)) {
          result.errors.push_back(MakeError(widget_file, screen_path + ".region", "object",
                                            json::TypeName(region), "region must be an object"));
          continue;
        }
        double origin_x = parsed.region.origin_x;
        double origin_y = parsed.region.origin_y;
        double pitch = parsed.region.pitch;
        double gap = parsed.region.gap;
        int columns = parsed.region.columns;
        int rows = parsed.region.rows;
        const bool ok =
            ReadOptionalNumber(region, "origin_x", screen_path + ".region", &origin_x, &error) &&
            ReadOptionalNumber(region, "origin_y", screen_path + ".region", &origin_y, &error) &&
            ReadOptionalNumber(region, "pitch", screen_path + ".region", &pitch, &error) &&
            ReadOptionalNumber(region, "gap", screen_path + ".region", &gap, &error) &&
            ReadOptionalInt(region, "columns", screen_path + ".region", &columns, &error) &&
            ReadOptionalInt(region, "rows", screen_path + ".region", &rows, &error);
        if (!ok) {
          result.errors.push_back(MakeError(widget_file, screen_path + ".region",
                                            "numeric region fields", "", error));
          continue;
        }
        parsed.region.origin_x = origin_x;
        parsed.region.origin_y = origin_y;
        parsed.region.pitch = pitch;
        parsed.region.gap = gap;
        parsed.region.columns = columns;
        parsed.region.rows = rows;
        std::string region_error;
        if (!layout::ValidateRegion(parsed.region, &region_error)) {
          result.errors.push_back(MakeError(widget_file, screen_path + ".region",
                                            "valid grid region", "", region_error));
        }
        candidate.screens.push_back(std::move(parsed));
      }
    }
  } else if (candidate.schema_version >= 2) {
    result.errors.push_back(MakeError(widget_file, "$.screens", "array (required for schema 2+)",
                                      json::TypeName(screens), "schema 2+ requires screens"));
  }

  const cJSON* widgets = Opt(root, "widgets");
  if (!widgets || !cJSON_IsArray(widgets)) {
    result.errors.push_back(MakeError(widget_file, "$.widgets", "array", json::TypeName(widgets),
                                      "widgets must be an array"));
  } else {
    const int count = cJSON_GetArraySize(widgets);
    if (count > 64) {
      result.errors.push_back(MakeError(widget_file, "$.widgets", "at most 64 widgets",
                                        std::to_string(count), "too many widgets"));
    }
    int index = 0;
    std::set<std::string> ids;
    for (const cJSON* widget = widgets->child; widget; widget = widget->next, ++index) {
      const std::string path = json::IndexPath("$.widgets", static_cast<size_t>(index));
      if (!cJSON_IsObject(widget)) {
        result.errors.push_back(MakeError(widget_file, path, "object", json::TypeName(widget),
                                          "widget must be an object"));
        continue;
      }
      Widget parsed;
      ReadWidget(widget, path, widget_file, &parsed, &result.errors);
      if (!parsed.id.empty()) {
        if (!ids.insert(parsed.id).second) {
          result.errors.push_back(MakeError(widget_file, path + ".id", "unique id", parsed.id,
                                            "duplicate widget id"));
        }
      }
      if (candidate.schema_version >= 2) {
        // 旧版会话卡片保留内容，按可用宽度迁移到两行。
        if(parsed.type==WidgetType::kData){
          parsed.span_columns=parsed.span_columns>=4 || parsed.span_rows>=4?4:2;
          parsed.span_rows=parsed.span_rows>=4?4:2;
          const auto settings=Opt(widget,"settings");
          if(!(settings && cJSON_IsTrue(Opt(settings,"ordered_metrics"))) &&
             (parsed.rows==std::vector<std::string>{"cpu.usage","memory.usage","net.rx"} ||
              parsed.rows==std::vector<std::string>{"cpu.usage","memory.usage","memory.used"}))
            parsed.rows=parsed.MonitorDefaults();
        }
        if (parsed.type==WidgetType::kAiChat) {
          parsed.span_columns=parsed.span_columns>=4?4:2;
          parsed.span_rows=2;
          parsed.has_collapse_bookmark=false;
        }
        if (parsed.type!=WidgetType::kOrganizer && !layout::LegalSpan(layout::Span{parsed.span_columns, parsed.span_rows})) {
          result.errors.push_back(MakeError(widget_file, path + ".grid",
                                            "legal grid span",
                                            Format("%dx%d", parsed.span_columns,
                                                   parsed.span_rows),
                                            "unsupported widget span"));
        }
        if (parsed.placement == "placed" &&
            !candidate.FindScreen(parsed.screen_id)) {
          result.errors.push_back(MakeError(widget_file, path + ".grid.screen",
                                            "existing screen id", parsed.screen_id,
                                            "placed widget references an unknown screen"));
        }
      }
      candidate.widgets.push_back(std::move(parsed));
    }
  }

  if (!result.errors.empty()) {
    result.ok = false;
    return result;
  }
  *output = std::move(candidate);
  result.ok = true;
  return result;
}

namespace {

std::string BoolText(bool value) { return value ? "true" : "false"; }

void AppendKey(std::string* out, const char* key) {
  *out += "\"";
  *out += key;
  *out += "\":";
}

void AppendStringSetting(std::string* settings, const char* key, const std::string& value,
                         bool* first) {
  if (!*first) *settings += ",";
  *first = false;
  settings->append("\n        \"");
  settings->append(key);
  settings->append("\": \"");
  settings->append(JsonEscape(value));
  settings->append("\"");
}

void AppendNumberSetting(std::string* settings, const char* key, double value, bool* first) {
  if (!*first) *settings += ",";
  *first = false;
  settings->append("\n        \"");
  settings->append(key);
  settings->append("\": ");
  settings->append(FormatDouble(value));
}

void AppendBoolSetting(std::string* settings, const char* key, bool value, bool* first) {
  if (!*first) *settings += ",";
  *first = false;
  settings->append("\n        \"");
  settings->append(key);
  settings->append("\": ");
  settings->append(BoolText(value));
}

std::string SerializeWidget(const Widget& widget, std::string* error) {
  std::string out = "    {\n";
  AppendKey(&out, "id");
  out += "\"" + JsonEscape(widget.id) + "\",\n      ";
  AppendKey(&out, "type");
  out += "\"" + JsonEscape(widget.type == WidgetType::kUnknown ? widget.type_name
                                                               : WidgetTypeName(widget.type)) +
         "\",\n      ";
  if (!widget.display_name.empty()) {
    AppendKey(&out, "display_name");
    out += "\"" + JsonEscape(widget.display_name) + "\",\n      ";
  }
  if (!widget.template_id.empty()) {
    AppendKey(&out, "template_id");
    out += "\"" + JsonEscape(widget.template_id) + "\",\n      ";
  }
  // 网格位置是唯一可写位置来源；size 只是派生结果，读回时会按网格重算。
  if (widget.placement == "placed" && !widget.screen_id.empty()) {
    AppendKey(&out, "grid");
    out += "{\"screen\": \"" + JsonEscape(widget.screen_id) + "\", \"region\": \"" +
           JsonEscape(widget.region_id) + "\", \"column\": " +
           std::to_string(widget.grid_column) + ", \"row\": " +
           std::to_string(widget.grid_row) + ", \"columns\": " +
           std::to_string(widget.span_columns) + ", \"rows\": " +
           std::to_string(widget.span_rows) + "},\n      ";
  }
  AppendKey(&out, "placement");
  out += "\"" + JsonEscape(widget.placement == "placed" && !widget.screen_id.empty()
                               ? std::string("placed")
                               : std::string("unplaced")) +
         "\",\n      ";
  if (widget.has_collapse_bookmark) {
    AppendKey(&out, "collapse");
    out += "{\"screen\": \"" + JsonEscape(widget.collapse_screen_id) + "\", \"region\": \"" +
           JsonEscape(widget.collapse_region_id) + "\", \"column\": " +
           std::to_string(widget.collapse_column) + ", \"row\": " +
           std::to_string(widget.collapse_row) + ", \"columns\": " +
           std::to_string(widget.collapse_span_columns) + ", \"rows\": " +
           std::to_string(widget.collapse_span_rows) + "},\n      ";
  }
  AppendKey(&out, "size");
  out += "{\"width\": " + FormatDouble(widget.width) + ", \"height\": " +
         FormatDouble(widget.height) + "},\n      ";
  AppendKey(&out, "layer");
  out += "\"" + std::string(LayerModeName(widget.layer)) + "\",\n      ";
  AppendKey(&out, "topmost");
  out += BoolText(widget.topmost) + ",\n      ";
  AppendKey(&out, "no_activate");
  out += BoolText(widget.no_activate) + ",\n      ";
  AppendKey(&out, "input");
  out += "\"" + std::string(InputModeName(widget.input)) + "\",\n      ";
  AppendKey(&out, "draggable");
  out += BoolText(widget.draggable) + ",\n      ";

  AppendKey(&out, "content_readonly");
  out += BoolText(widget.content_readonly) + ",\n      ";
  AppendKey(&out, "enabled");
  out += BoolText(widget.enabled) + ",\n      ";
  AppendKey(&out, "panel");
  out += BoolText(widget.panel) + ",\n      ";
  AppendKey(&out, "max_fps");
  out += FormatDouble(widget.max_fps) + ",\n      ";
  if (widget.material != "follow") {
    AppendKey(&out, "material");
    out += "\"" + JsonEscape(widget.material) + "\",\n      ";
  }
  if (widget.alternate_style) {
    AppendKey(&out, "alternate_style");
    out += "true,\n      ";
  }
  if (widget.card_style!="follow") {
    AppendKey(&out,"card_style");
    out += "\"" + JsonEscape(widget.card_style) + "\",\n      ";
  }
  if (!widget.focus_glass) {
    AppendKey(&out, "focus_glass");
    out += "false,\n      ";
  }
  if (widget.recent_notes) {
    AppendKey(&out, "recent_notes");
    out += "true,\n      ";
  }
  if (!widget.background_color.empty()) {
    AppendKey(&out, "background_color");
    out += "\"" + JsonEscape(widget.background_color) + "\",\n      ";
  }
  if (widget.background_opacity >= 0) {
    AppendKey(&out, "background_opacity");
    out += FormatDouble(widget.background_opacity) + ",\n      ";
  }
  if (!widget.text_color.empty()) {
    AppendKey(&out, "text_color");
    out += "\"" + JsonEscape(widget.text_color) + "\",\n      ";
  }
  out += "\"settings\": {";
  bool first = true;

  auto add_font = [&] {
    if (!widget.font_family.empty()) {
      AppendStringSetting(&out, "font_family", widget.font_family, &first);
    }
    if (widget.font_size > 0) {
      AppendNumberSetting(&out, "font_size", widget.font_size, &first);
    }
    if (widget.font_weight != 400) {
      AppendNumberSetting(&out, "font_weight", widget.font_weight, &first);
    }
  };
  auto add_color = [&] {
    if (!widget.color.empty()) AppendStringSetting(&out, "color", widget.color, &first);
    if (widget.text_opacity != 1.0) {
      AppendNumberSetting(&out, "opacity", widget.text_opacity, &first);
    }
    if (widget.panel_radius >= 0) {
      AppendNumberSetting(&out, "radius", widget.panel_radius, &first);
    }
    if (widget.padding >= 0) {
      AppendNumberSetting(&out, "padding", widget.padding, &first);
    }
  };

  switch (widget.type) {
    case WidgetType::kRect:
      add_color();
      break;
    case WidgetType::kText:
      AppendStringSetting(&out, "text", widget.text, &first);
      add_font();
      AppendStringSetting(&out, "align", widget.align == TextAlign::kCenter
                                               ? "center"
                                               : (widget.align == TextAlign::kRight ? "right"
                                                                                    : "left"),
                          &first);
      add_color();
      break;
    case WidgetType::kClock:
      AppendStringSetting(&out, "format", widget.clock_format, &first);
      AppendStringSetting(&out, "face", widget.clock_face, &first);
      if (widget.clock_hide_numbers) AppendBoolSetting(&out, "hide_numbers", true, &first);
      AppendBoolSetting(&out, "show_date", widget.clock_show_date, &first);
      AppendBoolSetting(&out, "show_weekday", widget.clock_show_weekday, &first);
      AppendBoolSetting(&out, "hour24", widget.clock_24h, &first);
      AppendBoolSetting(&out, "show_seconds", widget.clock_show_seconds, &first);
      add_font();
      AppendStringSetting(&out, "align", widget.align == TextAlign::kCenter
                                               ? "center"
                                               : (widget.align == TextAlign::kRight ? "right"
                                                                                    : "left"),
                          &first);
      add_color();
      break;
    case WidgetType::kImage:
      AppendStringSetting(&out, "image", widget.image, &first);
      AppendStringSetting(&out, "fit", widget.image_fit, &first);
      AppendNumberSetting(&out, "opacity", widget.image_opacity, &first);
      add_color();
      break;
    case WidgetType::kData:
      if (!widget.text.empty()) AppendStringSetting(&out, "title", widget.text, &first);
      AppendBoolSetting(&out, "ordered_metrics", true, &first);
      AppendStringSetting(&out, "layout", widget.data_layout, &first);
      add_font();
      add_color();
      if (!widget.rows.empty()) {
        if (!first) out += ",";
        first = false;
        out += "\n        \"rows\": [";
        for (size_t i = 0; i < widget.rows.size(); ++i) {
          if (i) out += ", ";
          out += "\"" + JsonEscape(widget.rows[i]) + "\"";
        }
        out += "]";
      }
      break;
    case WidgetType::kPlugin: {
      AppendStringSetting(&out, "plugin_id", widget.plugin_id, &first);
      if (!first) out += ",";
      first = false;
      const std::string& plugin_settings =
          widget.plugin_settings_json.empty() ? "{}" : widget.plugin_settings_json;
      json::Document plugin_document;
      std::string plugin_error;
      if (!json::Document::Parse(plugin_settings, json::Limits{}, &plugin_document,
                                 &plugin_error)) {
        if (error) *error = "plugin settings are not valid JSON: " + plugin_error;
        return out;
      }
      out += "\n        \"settings\": ";
      out += plugin_settings;
      break;
    }
    case WidgetType::kNote:
      if (!widget.note_id.empty()) {
        AppendStringSetting(&out, "note_id", widget.note_id, &first);
      }
      add_font();
      add_color();
      break;
    case WidgetType::kTodo:
      if (!widget.list_id.empty()) {
        AppendStringSetting(&out, "list_id", widget.list_id, &first);
      }
      AppendBoolSetting(&out, "hide_done", widget.hide_done, &first);
      add_font();
      add_color();
      break;
    case WidgetType::kCalendar:
      add_font();
      add_color();
      break;
    case WidgetType::kTemplate:
      add_color();
      break;
    case WidgetType::kScreenTime:
    case WidgetType::kStocks:
    case WidgetType::kMap:
      break;
    case WidgetType::kWeather:
      AppendStringSetting(&out, "view", widget.weather_view, &first);
      AppendStringSetting(&out, "location", widget.weather_location, &first);
      AppendNumberSetting(&out, "latitude", widget.weather_latitude, &first);
      AppendNumberSetting(&out, "longitude", widget.weather_longitude, &first);
      AppendStringSetting(&out, "unit", widget.weather_unit, &first);
      AppendNumberSetting(&out, "refresh_minutes",
                          static_cast<double>(widget.weather_refresh_minutes), &first);
      add_font();
      add_color();
      break;
    case WidgetType::kCountdown:
      if (!widget.text.empty()) AppendStringSetting(&out, "title", widget.text, &first);
      if (widget.countdown_target_unix_ms > 0) {
        AppendNumberSetting(&out, "target",
                            static_cast<double>(widget.countdown_target_unix_ms), &first);
      }
      if (widget.countdown_duration_ms > 0) {
        AppendNumberSetting(&out, "duration_ms",
                            static_cast<double>(widget.countdown_duration_ms), &first);
      }
      if (!widget.countdown_remind) AppendBoolSetting(&out, "remind", false, &first);
      if (widget.countdown_reminded_target > 0) {
        AppendNumberSetting(&out, "reminded_target",
                            static_cast<double>(widget.countdown_reminded_target), &first);
      }
      add_font();
      add_color();
      break;
    case WidgetType::kPomodoro:
      AppendNumberSetting(&out, "focus_minutes", widget.pomodoro_focus_minutes, &first);
      AppendNumberSetting(&out, "short_minutes", widget.pomodoro_short_minutes, &first);
      AppendNumberSetting(&out, "long_minutes", widget.pomodoro_long_minutes, &first);
      AppendNumberSetting(&out, "rounds_before_long", widget.pomodoro_rounds_before_long,
                          &first);
      if (widget.pomodoro_auto_start) AppendBoolSetting(&out, "auto_start", true, &first);
      AppendStringSetting(&out, "phase", widget.pomodoro_phase, &first);
      AppendNumberSetting(&out, "completed_rounds", widget.pomodoro_completed_rounds, &first);
      if (widget.pomodoro_running) AppendBoolSetting(&out, "running", true, &first);
      if (widget.pomodoro_deadline_unix_ms > 0) {
        AppendNumberSetting(&out, "deadline",
                            static_cast<double>(widget.pomodoro_deadline_unix_ms), &first);
      }
      if (widget.pomodoro_remaining_ms > 0) {
        AppendNumberSetting(&out, "remaining_ms",
                            static_cast<double>(widget.pomodoro_remaining_ms), &first);
      }
      if (!widget.pomodoro_notified_phase.empty()) {
        AppendStringSetting(&out, "notified_phase", widget.pomodoro_notified_phase, &first);
      }
      add_font();
      add_color();
      break;
    case WidgetType::kQuickLaunch:
      if (!widget.launches.empty()) {
        if (!first) out += ",";
        first = false;
        out += "\n        \"items\": [";
        for (size_t i = 0; i < widget.launches.size(); ++i) {
          if (i) out += ",";
          const LaunchItem& item = widget.launches[i];
          out += "\n          {\"id\": \"" + JsonEscape(item.id) + "\", \"name\": \"" +
                 JsonEscape(item.name) + "\", \"target\": \"" + JsonEscape(item.target) +
                 "\", \"args\": \"" + JsonEscape(item.arguments) + "\", \"kind\": \"" +
                 JsonEscape(item.kind) + "\", \"icon\": \"" + JsonEscape(item.icon) + "\"}";
        }
        out += "\n        ]";
      }
      add_font();
      add_color();
      break;
    default: {
      // 0.2.0 新组件与未知类型：通用外观字段 + 组件自己的设置对象。
      add_font();
      add_color();
      const std::string settings =
          widget.settings_json.empty() ? std::string("{}") : widget.settings_json;
      json::Document settings_document;
      std::string settings_error;
      if (!json::Document::Parse(settings, json::Limits{}, &settings_document,
                                 &settings_error) ||
          !cJSON_IsObject(settings_document.root())) {
        if (error) *error = "component settings are not a valid JSON object: " + settings_error;
        break;
      }
      if (!first) out += ",";
      first = false;
      out += "\n        \"settings\": ";
      out += json::PrintUnformatted(settings_document.root());
      break;
    }
  }
  if (first) {
    out += "}\n    }";
  } else {
    out += "\n      }\n    }";
  }
  if (error && !IsValidUtf8(out)) {
    *error = "serialized widget is not valid UTF-8";
  }
  return out;
}

}  // namespace

std::string Serialize(const AppConfig& config, std::string* error) {
  if (error) error->clear();
  std::string out = "{\n  \"schema_version\": 3,\n  \"layout_revision\": ";
  out += std::to_string(config.layout_revision);
  out += ",\n  \"theme\": \"";
  out += JsonEscape(config.theme_file);
  out += "\",\n  \"screens\": [";
  for (size_t i = 0; i < config.screens.size(); ++i) {
    const ScreenLayout& screen = config.screens[i];
    if (i) out += ",";
    out += "\n    {\"id\": \"" + JsonEscape(screen.id) + "\", \"monitor\": \"" +
           JsonEscape(screen.monitor) + "\", \"mode\": \"" +
           JsonEscape(screen.mode == "auto" ? "auto" : "custom") +
           "\", \"region\": {\"origin_x\": " +
           FormatDouble(screen.region.origin_x) + ", \"origin_y\": " +
           FormatDouble(screen.region.origin_y) + ", \"pitch\": " +
           FormatDouble(screen.region.pitch) + ", \"columns\": " +
           std::to_string(screen.region.columns) + ", \"rows\": " +
           std::to_string(screen.region.rows) + ", \"gap\": " +
           FormatDouble(screen.region.gap) + "}}";
  }
  out += "\n  ],\n  \"widgets\": [";
  for (size_t i = 0; i < config.widgets.size(); ++i) {
    if (i) out += ",";
    out += "\n";
    out += SerializeWidget(config.widgets[i], error);
  }
  out += "\n  ]\n}\n";
  return out;
}

bool Save(const AppConfig& config, std::string* error) {
  std::string serialize_error;
  const std::string text = Serialize(config, &serialize_error);
  if (!serialize_error.empty()) {
    if (error) *error = serialize_error;
    return false;
  }
  json::Document document;
  json::Limits limits;
  limits.max_bytes = 2 * 1024 * 1024;
  std::string parse_error;
  if (!json::Document::Parse(text, limits, &document, &parse_error)) {
    if (error) *error = "internal: serialized configuration is invalid JSON: " + parse_error;
    return false;
  }
  schema::Validator validator;
  std::string schema_error;
  if (!validator.LoadFile(config.schema_dir / "widget.schema.json", &schema_error)) {
    if (error) *error = "cannot load widget schema: " + schema_error;
    return false;
  }
  std::vector<std::string> schema_errors;
  if (!validator.Validate(document.root(), &schema_errors)) {
    if (error) {
      *error = "serialized configuration failed schema validation";
      for (const auto& message : schema_errors) *error += "; " + message;
    }
    return false;
  }
  std::string write_error;
  if (!path::WriteFileAtomic(config.config_dir / L"widget.json", text, &write_error)) {
    if (error) *error = "cannot write widget.json: " + write_error;
    return false;
  }
  return true;
}

// ---------------------------------------------------------------------------
// Watcher

Watcher::~Watcher() { Stop(); }

bool Watcher::Start(const std::filesystem::path& config_dir,
                    std::function<void()> on_change, std::string* error) {
  if (thread_.joinable()) {
    if (error) *error = "watcher is already running";
    return false;
  }
  config_dir_ = config_dir;
  on_change_ = std::move(on_change);
  stop_.store(false);
  widget_stamp_ = path::FileModifiedTime(config_dir / "widget.json") ^
                  (path::FileSize(config_dir / "widget.json") << 1);
  theme_stamp_ = path::FileModifiedTime(config_dir / "theme.json") ^
                 (path::FileSize(config_dir / "theme.json") << 1);
  thread_ = std::thread([this] { Run(); });
  return true;
}

void Watcher::Stop() {
  stop_.store(true);
  if (thread_.joinable()) thread_.join();
}

void Watcher::Run() {
  int stable = 0;
  bool dirty = false;
  while (!stop_.load()) {
    for (int i = 0; i < 10 && !stop_.load(); ++i) {
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    if (stop_.load()) break;
    const uint64_t widget = path::FileModifiedTime(config_dir_ / "widget.json") ^
                            (path::FileSize(config_dir_ / "widget.json") << 1);
    const uint64_t theme = path::FileModifiedTime(config_dir_ / "theme.json") ^
                           (path::FileSize(config_dir_ / "theme.json") << 1);
    if (widget != widget_stamp_ || theme != theme_stamp_) {
      widget_stamp_ = widget;
      theme_stamp_ = theme;
      stable = 0;
      dirty = true;
      continue;
    }
    if (!dirty) continue;
    ++stable;
    if (stable >= 2) {
      dirty = false;
      stable = 0;
      if (on_change_) on_change_();
    }
  }
}

// ---------------------------------------------------------------------------
// Runtime state

namespace {

class NamedMutex {
 public:
  explicit NamedMutex(const std::filesystem::path& path) {
    const std::wstring name =
        L"Local\\DesktopWidget.RuntimeState." +
        std::to_wstring(std::hash<std::wstring>()(path.wstring()));
    handle_ = CreateMutexW(nullptr, FALSE, name.c_str());
  }
  ~NamedMutex() {
    if (handle_) {
      ReleaseMutex(handle_);
      CloseHandle(handle_);
    }
  }
  bool valid() const { return handle_ != nullptr; }
  bool Acquire(DWORD timeout_ms) {
    if (!handle_) return false;
    return WaitForSingleObject(handle_, timeout_ms) == WAIT_OBJECT_0;
  }

 private:
  HANDLE handle_ = nullptr;
};

}  // namespace

bool RuntimeState::Load(const std::filesystem::path& path, std::string* error) {
  path_ = path;
  NamedMutex mutex(path_);
  if (!mutex.Acquire(2000)) {
    if (error) *error = "timed out acquiring runtime-state lock";
    return false;
  }
  return LoadLocked(error);
}

bool RuntimeState::LoadLocked(std::string* error) {
  positions_.clear();
  revision_ = 0;
  if (!path::PathExists(path_)) return true;
  json::Document document;
  json::Limits limits;
  limits.max_bytes = 1024 * 1024;
  std::string local_error;
  if (!json::Document::ParseFile(path_, limits, &document, &local_error)) {
    if (error) *error = "runtime-state.json: " + local_error;
    return false;
  }
  const cJSON* root = document.root();
  const cJSON* revision = cJSON_GetObjectItemCaseSensitive(root, "revision");
  if (revision && cJSON_IsNumber(revision) && revision->valuedouble >= 0) {
    revision_ = static_cast<uint64_t>(revision->valuedouble);
  }
  const cJSON* positions = cJSON_GetObjectItemCaseSensitive(root, "positions");
  if (positions && cJSON_IsObject(positions)) {
    for (const cJSON* entry = positions->child; entry; entry = entry->next) {
      if (!entry->string || !cJSON_IsObject(entry)) continue;
      RuntimePosition position;
      const cJSON* x = cJSON_GetObjectItemCaseSensitive(entry, "x");
      const cJSON* y = cJSON_GetObjectItemCaseSensitive(entry, "y");
      const cJSON* rev = cJSON_GetObjectItemCaseSensitive(entry, "revision");
      if (!cJSON_IsNumber(x) || !cJSON_IsNumber(y) || !std::isfinite(x->valuedouble) ||
          !std::isfinite(y->valuedouble) || std::fabs(x->valuedouble) > 1000000 ||
          std::fabs(y->valuedouble) > 1000000) {
        continue;
      }
      position.x = x->valuedouble;
      position.y = y->valuedouble;
      position.revision = cJSON_IsNumber(rev) && rev->valuedouble >= 0
                              ? static_cast<uint64_t>(rev->valuedouble)
                              : 0;
      position.present = true;
      positions_[entry->string] = position;
    }
  }
  return true;
}

bool RuntimeState::Save(std::string* error) const {
  if (path_.empty()) {
    if (error) *error = "runtime state has no path";
    return false;
  }
  NamedMutex mutex(path_);
  if (!mutex.Acquire(2000)) {
    if (error) *error = "timed out acquiring runtime-state lock";
    return false;
  }
  const std::string content = SerializeRuntimeState(revision_, positions_);
  return path::WriteFileAtomic(path_, content, error);
}

bool RuntimeState::SetPosition(const std::string& id, double x, double y,
                               uint64_t expected_revision, std::string* error) {
  if (id.empty() || !std::isfinite(x) || !std::isfinite(y) || std::fabs(x) > 1000000 ||
      std::fabs(y) > 1000000) {
    if (error) *error = "invalid runtime position";
    return false;
  }
  NamedMutex mutex(path_);
  if (!mutex.Acquire(2000)) {
    if (error) *error = "timed out acquiring runtime-state lock";
    return false;
  }
  if (!LoadLocked(error)) return false;
  auto it = positions_.find(id);
  const uint64_t current = it == positions_.end() ? 0 : it->second.revision;
  if (current != expected_revision) {
    if (error) {
      *error = "runtime-state revision conflict for widget \"" + id + "\" (expected " +
               std::to_string(expected_revision) + ", found " + std::to_string(current) + ")";
    }
    return false;
  }
  RuntimePosition& position = positions_[id];
  position.x = x;
  position.y = y;
  position.revision = current + 1;
  position.present = true;
  ++revision_;
  const std::string content = SerializeRuntimeState(revision_, positions_);
  if (!path::WriteFileAtomic(path_, content, error)) return false;
  return true;
}

bool RuntimeState::ClearPosition(const std::string& id, std::string* error) {
  NamedMutex mutex(path_);
  if (!mutex.Acquire(2000)) {
    if (error) *error = "timed out acquiring runtime-state lock";
    return false;
  }
  if (!LoadLocked(error)) return false;
  const auto it = positions_.find(id);
  if (it == positions_.end()) return true;
  positions_.erase(it);
  ++revision_;
  return path::WriteFileAtomic(path_, SerializeRuntimeState(revision_, positions_), error);
}

const RuntimePosition* RuntimeState::Find(const std::string& id) const {
  const auto it = positions_.find(id);
  return it == positions_.end() ? nullptr : &it->second;
}

std::string SerializeRuntimeState(
    uint64_t revision, const std::map<std::string, RuntimePosition>& positions) {
  std::string output = "{\n  \"schema_version\": 1,\n  \"revision\": ";
  output += std::to_string(revision);
  output += ",\n  \"positions\": {";
  bool first = true;
  for (const auto& entry : positions) {
    if (!entry.second.present) continue;
    if (!first) output += ",";
    first = false;
    output += "\n    \"";
    output += JsonEscape(entry.first);
    output += "\": {\"x\": ";
    output += FormatDouble(entry.second.x);
    output += ", \"y\": ";
    output += FormatDouble(entry.second.y);
    output += ", \"revision\": ";
    output += std::to_string(entry.second.revision);
    output += "}";
  }
  if (!first) output += "\n  ";
  output += "}\n}\n";
  return output;
}

}  // namespace dw::config
