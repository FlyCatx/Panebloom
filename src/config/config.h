#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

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
};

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
  bool clock_show_date = false;
  bool clock_show_weekday = false;
  bool clock_24h = true;
  bool clock_show_seconds = true;
  std::string data_layout = "compact";
  std::vector<std::string> rows;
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
  // 编辑器模板实例：引用用户数据目录中的模板文档，不复制用户内容。
  std::string template_id;
  std::vector<HitRegion> hit_regions;
};

struct Theme {
  std::string id = "dark";
  Color surface{0.09f, 0.106f, 0.133f, 0.85f};
  Color text{0.95f, 0.96f, 0.98f, 1.0f};
  Color accent{0.30f, 0.64f, 1.0f, 1.0f};
  Color muted{0.55f, 0.59f, 0.66f, 1.0f};
  std::string font_family = "Segoe UI";
  double font_size = 14;
  int font_weight = 400;
  double padding = 12;
  double gap = 8;
  double corner_radius = 10;
};

struct AppConfig {
  int schema_version = 1;
  std::string theme_file = "theme.json";
  Theme theme;
  std::vector<Widget> widgets;
  std::filesystem::path config_dir;
  std::filesystem::path schema_dir;

  const Widget* FindWidget(const std::string& id) const;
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
