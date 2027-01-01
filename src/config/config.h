// 组件配置的解析、校验和持久化。主要接口为 IsStack、UsesNativeSurface、ResolveMaterial。
#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "layout/grid.h"

namespace dw::config {

enum class Anchor {
  kTopLeft,
  kTopCenter,
  kTopRight,
  kCenterLeft,
  kCenter,
  kCenterRight,
  kBottomLeft,
  kBottomCenter,
  kBottomRight,
};

enum class LayerMode { kOverlay, kDesktop };
enum class InputMode { kNone, kDrag, kInteractive, kLocal };
enum class TextAlign { kLeft, kCenter, kRight };
// 功能：稳定组件类型。新增类型只追加，不复用旧名称；序列化使用名称而不是
// 枚举数值。kUnknown 保留无法识别的类型名，避免加载时丢失用户配置。
enum class WidgetType {
  kRect,
  kText,
  kClock,
  kImage,
  kData,
  kPlugin,
  kNote,
  kTodo,
  kCalendar,
  kCountdown,
  kPomodoro,
  kQuickLaunch,
  kTemplate,
  kStocks,
  kScreenTime,
  kMap,
  kWeather,
  kAnalogClock,
  kDate,
  kSchedule,
  kStopwatch,
  kHabit,
  kTimetable,
  kGoal,
  kBattery,
  kControlCenter,
  kToggle,
  kFolder,
  kLinks,
  kSearch,
  kMedia,
  kSlideshow,
  kQuote,
  kCalculator,
  kConverter,
  kColorPicker,
  kClipboard,
  kTranslate,
  kAiChat,
  kDice,
  kGame2048,
  kMinesweeper,
  kTicTacToe,
  kStack,
  kGroup,
  kGlass,
  kSmartStack,
  kOrganizer,
  kUnknown,
};

inline bool IsStack(WidgetType t) {
  return t == WidgetType::kStack || t == WidgetType::kSmartStack;
}

// 功能：快捷启动项的持久化数据。目标、参数与类型分开保存，启动时使用
// ShellExecuteEx 而不是拼接命令行；icon 是内置符号名，不保存可执行文件图标路径。
struct LaunchItem {
  std::string id;
  std::string name;
  std::string target;
  std::string arguments;
  std::string kind = "file";  // app | file | folder | url
  std::string icon = "app";   // app | folder | file | web | star | play
};

struct Color {
  float r = 0;
  float g = 0;
  float b = 0;
  float a = 1;
};

struct HitRegion {
  double x = 0;
  double y = 0;
  double width = 0;
  double height = 0;
  std::string action;
};

struct Widget {
  std::string id;
  WidgetType type = WidgetType::kText;
  std::string type_name = "text";
  // Empty display_name means the localized default name for the type is used.
  std::string display_name;
  std::string monitor = "primary";
  Anchor anchor = Anchor::kTopRight;
  double offset_x = 0;
  double offset_y = 0;
  double width = 240;
  double height = 120;
  LayerMode layer = LayerMode::kOverlay;
  bool topmost = true;
  bool no_activate = true;
  InputMode input = InputMode::kInteractive;
  bool draggable = true;
  bool content_readonly = false;
  bool enabled = true;
  double max_fps = 10;
  bool panel = true;
  double panel_radius = -1;  // negative: inherit theme
  double padding = -1;       // negative: inherit theme
  std::string color;  // empty: type-specific theme default
  // Optional #RRGGBBAA overrides. Empty/inherit means the theme color is used.
  std::string material = "follow";
  bool alternate_style = false;
  bool focus_glass = true;
  std::string card_style = "follow";
  bool stack_media_playing = false;  // 仅内存状态，不写入配置。
  bool recent_notes = false;
  std::string background_color;
  double background_opacity = -1;  // negative: inherit
  std::string text_color;
  std::string font_family;  // empty: inherit theme
  double font_size = 0;     // 0: inherit theme
  int font_weight = 400;
  TextAlign align = TextAlign::kLeft;
  double text_opacity = 1.0;
  std::string text;
  std::string image;
  std::string image_fit = "contain";
  double image_opacity = 1.0;
  std::string clock_format = "%H:%M:%S";
  std::string clock_face = "auto";
  bool clock_show_date = false;
  bool clock_show_weekday = false;
  bool clock_24h = true;
  bool clock_show_seconds = true;
  bool clock_hide_numbers = false;
  std::string data_layout = "compact";
  std::vector<std::string> rows;
  // 监控默认顺序由尺寸决定，用户重新排序后保留其配置。
  std::vector<std::string> MonitorDefaults() const {
    std::vector<std::string> result{"cpu.usage","gpu.usage","memory.usage","net.rx"};
    if(span_rows==4 || span_columns==2)result.push_back("disk.read");
    return result;
  }
  size_t monitor_page=0;
  std::string note_id;
  std::string list_id;
  bool hide_done = false;
  // 倒计时：绝对 UTC 毫秒目标与一次性提醒标记。duration_ms 用于“重新计时”。
  int64_t countdown_target_unix_ms = 0;
  int64_t countdown_duration_ms = 0;
  int64_t countdown_reminded_target = 0;
  bool countdown_remind = true;
  // 番茄钟：阶段、UTC 截止时刻、暂停剩余时间和通知标记均持久化。
  int pomodoro_focus_minutes = 25;
  int pomodoro_short_minutes = 5;
  int pomodoro_long_minutes = 15;
  int pomodoro_rounds_before_long = 4;
  bool pomodoro_auto_start = false;
  std::string pomodoro_phase = "focus";  // focus | short | long
  int pomodoro_completed_rounds = 0;
  bool pomodoro_running = false;
  int64_t pomodoro_deadline_unix_ms = 0;
  int64_t pomodoro_remaining_ms = 0;
  std::string pomodoro_notified_phase;
  // 快捷启动项；绘制时只读内存，路径校验与图标解析不进入逐帧路径。
  std::vector<LaunchItem> launches;
  std::string plugin_id;
  std::string plugin_settings_json = "{}";
  // 天气：地点坐标、显示名、单位和刷新分钟数。缓存键只用这些值，不含窗口尺寸。
  double weather_latitude = 31.2304;
  double weather_longitude = 121.4737;
  std::string weather_location = "上海";
  std::string weather_unit = "celsius";  // celsius | fahrenheit
  std::string weather_view = "auto";
  int weather_refresh_minutes = 10;
  // 编辑器模板实例：引用用户数据目录中的模板文档，不复制用户内容。
  std::string template_id;
  std::vector<HitRegion> hit_regions;
  // ---- 0.2.0 网格布局（权威位置）----
  // 行列整数是唯一可写位置来源；width/height 与窗口矩形都是派生结果。
  std::string screen_id;
  std::string region_id = "main";
  int grid_column = 0;
  int grid_row = 0;
  int span_columns = 2;
  int span_rows = 2;
  std::string placement = "unplaced";  // placed | unplaced
  // AI 展开书签：仅在从图标尺寸展开为 4x2 时存在，常规尺寸切换会清除。
  bool has_collapse_bookmark = false;
  std::string collapse_screen_id;
  std::string collapse_region_id = "main";
  int collapse_column = 0;
  int collapse_row = 0;
  int collapse_span_columns = 0;
  int collapse_span_rows = 0;
  // 0.2.0 新组件的类型化设置 JSON：有界、逐键校验；旧组件继续使用强类型字段。
  std::string settings_json = "{}";
};

// 窗口、预览和场景使用同一策略。专用玻璃卡的模式由自身设置控制。
inline bool UsesNativeSurface(WidgetType type) {
  using T = WidgetType;
  switch (type) {
    case T::kMap:
    case T::kScreenTime:
    case T::kStocks:
    case T::kWeather:
    case T::kDate:
    case T::kCalendar:
    case T::kSchedule:
    case T::kNote:
    case T::kTodo:
    case T::kTimetable:
    case T::kImage:
    case T::kSlideshow:
    case T::kMedia:
    case T::kTranslate:
    case T::kColorPicker:
    case T::kDice:
    case T::kGame2048:
    case T::kMinesweeper:
    case T::kTicTacToe:
      return true;
    default:
      return false;
  }
}

// 专属底板忽略旧材质覆盖，但不丢弃用户保存值。
inline std::string_view ResolveMaterial(const Widget& widget, std::string_view global) {
  using T = WidgetType;
  if (UsesNativeSurface(widget.type)) return "solid";
  if (widget.type == T::kGlass || widget.type==T::kData) return "glass";
  if (widget.material != "follow" && widget.material != "auto") return widget.material;
  if (widget.material == "follow" && global != "auto") return global;
  switch (widget.type) {
    case T::kCountdown:
    case T::kPomodoro:
    case T::kGoal:
    case T::kHabit:
    case T::kClock:
    case T::kAnalogClock:
    case T::kStopwatch:
    case T::kClipboard:
    case T::kQuote:
    case T::kCalculator:
    case T::kConverter:
    case T::kAiChat:
      return "solid";
    default: return "glass";
  }
}

struct Theme {
  std::string id = "dark";
  Color surface{0.09f, 0.106f, 0.133f, 0.85f};
  Color text{0.95f, 0.96f, 0.98f, 1.0f};
  Color accent{0.30f, 0.64f, 1.0f, 1.0f};
  Color muted{0.55f, 0.59f, 0.66f, 1.0f};
  std::string font_family = "Microsoft YaHei";
  double font_size = 14;
  int font_weight = 400;
  double padding = 12;
  double gap = 8;
  double corner_radius = 22;
};

// 功能：一个显示器上的网格区域。screen id 使用稳定的显示器设备名，不使用
// 易变的数组索引；monitor 字段保留同一设备名用于解析。
// mode=auto 表示区域随有效工作区与 DPI 动态铺满，保存的数值只是最近一次
// 解析结果；mode=custom 表示用户明确编辑过的局部区域，运行期不得覆盖。
struct ScreenLayout {
  std::string id;
  std::string monitor;
  std::string mode = "custom";
  layout::Region region;
};

struct AppConfig {
  int schema_version = 2;
  std::string theme_file = "theme.json";
  Theme theme;
  std::vector<Widget> widgets;
  // 每屏一个默认区域；region_id 为后续多区域扩展保留稳定标识。
  std::vector<ScreenLayout> screens;
  uint64_t layout_revision = 0;
  // 旧版 anchor/offset/size 配置读入后置位，由宿主用真实显示器完成迁移。
  bool needs_layout_migration = false;
  std::filesystem::path config_dir;
  std::filesystem::path schema_dir;

  const Widget* FindWidget(const std::string& id) const;
  const ScreenLayout* FindScreen(const std::string& id) const;
  ScreenLayout* FindScreen(const std::string& id);
};

struct LoadError {
  std::string file;
  std::string path;
  std::string expected;
  std::string actual;
  std::string message;

  std::string ToString() const;
};

struct LoadResult {
  bool ok = false;
  std::vector<LoadError> errors;
};

// Loads widget.json + theme.json, validating both against schemas in
// schema_dir. On failure `config` is left unchanged.
LoadResult Load(const std::filesystem::path& config_dir,
                const std::filesystem::path& schema_dir, AppConfig* config);

// Serializes the current widget/theme configuration and atomically replaces
// widget.json after validating the candidate against the schema. The previous
// file bytes remain recoverable through the caller's backup policy.
bool Save(const AppConfig& config, std::string* error);
std::string Serialize(const AppConfig& config, std::string* error);

// Strict value parsers exposed for tests.
bool ParseWidgetType(const std::string& text, WidgetType* type);
const char* WidgetTypeName(WidgetType type);
bool ParseAnchor(const std::string& text, Anchor* anchor);
bool ParseInputMode(const std::string& text, InputMode* mode);
bool ParseLayerMode(const std::string& text, LayerMode* mode);
bool ParseTextAlign(const std::string& text, TextAlign* align);
bool ParseColorHex(const std::string& text, Color* color);
const char* AnchorName(Anchor anchor);
const char* InputModeName(InputMode mode);
const char* LayerModeName(LayerMode mode);

// Watches widget.json/theme.json for content changes (mtime + size polling with
// debounce) and invokes the callback from a dedicated thread.
class Watcher {
 public:
  Watcher() = default;
  ~Watcher();
  Watcher(const Watcher&) = delete;
  Watcher& operator=(const Watcher&) = delete;

  bool Start(const std::filesystem::path& config_dir, std::function<void()> on_change,
             std::string* error);
  void Stop();

 private:
  void Run();
  std::filesystem::path config_dir_;
  std::function<void()> on_change_;
  std::thread thread_;
  std::atomic<bool> stop_{false};
  uint64_t widget_stamp_ = 0;
  uint64_t theme_stamp_ = 0;
};

struct RuntimePosition {
  double x = 0;
  double y = 0;
  uint64_t revision = 0;
  bool present = false;
};

// runtime-state.json is written by both the host (drag) and the editor. Updates
// are revision-checked and serialized with a named mutex, so concurrent writers
// do not silently overwrite each other.
class RuntimeState {
 public:
  bool Load(const std::filesystem::path& path, std::string* error);
  bool Save(std::string* error) const;
  const RuntimePosition* Find(const std::string& id) const;
  // expected_revision is the value the caller last observed (0 for a new
  // entry). Returns false with a conflict message if the on-disk revision moved.
  bool SetPosition(const std::string& id, double x, double y, uint64_t expected_revision,
                   std::string* error);
  // Removes a runtime placement so the explicit anchor/offset in widget.json is
  // used again (for example after the user edits position properties).
  bool ClearPosition(const std::string& id, std::string* error);
  uint64_t revision() const { return revision_; }
  const std::filesystem::path& path() const { return path_; }

 private:
  bool LoadLocked(std::string* error);
  std::filesystem::path path_;
  uint64_t revision_ = 0;
  std::map<std::string, RuntimePosition> positions_;
};

std::string SerializeRuntimeState(uint64_t revision,
                                  const std::map<std::string, RuntimePosition>& positions);

}  // namespace dw::config
