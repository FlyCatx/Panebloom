// 由配置和只读快照生成组件场景与命中区域。主要接口为 BuildWidgetScene、NextWidgetDeadlineMs、UsesDirectWidgetControls。
#pragma once

#include <cstdint>
#include <functional>
#include "widget/usage.h"
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "calendar/calendar_model.h"
#include "config/config.h"
#include "config/settings.h"
#include "content/content_store.h"
#include "data/data.h"
#include "data/weather.h"
#include "scene/scene.h"

namespace dw::ui {
struct WidgetCardTokens;
}

namespace dw::widget {
struct HitRegion;
struct BuildResult;
}

namespace dw::app {

// Per-instance calendar navigation state. It belongs to the UI layer, not to the
// task store, so changing months never touches task data.
struct CalendarView {
  int year = 0;
  int month = 0;
  calendar::Date selected;
  bool follow_today = true;
};

struct SceneContext {
  std::function<UsageSummary()> read_usage;
  const config::Widget* widget = nullptr;
  const config::Theme* theme = nullptr;
  const data::Snapshot* data_snapshot = nullptr;
  // 天气快照只在 UI 线程从共享服务取一次，场景构建不发起网络请求。
  const data::WeatherSnapshot* weather = nullptr;
  const content::Store* content = nullptr;
  int64_t stopwatch_elapsed = -1;
  bool stopwatch_running = false;
  const config::UserSettings* settings = nullptr;
  const scene::Scene* plugin_scene = nullptr;
  std::string plugin_status;
  int64_t now_unix_ms = 0;
  CalendarView calendar;
  // 壁纸模糊作为组件背景时使用半透明深蓝黑底色和浅色文字。
  bool wallpaper_backdrop = false;
  // 组件配色跟随 UI 的 system/dark/light 偏好；浅色模式使用浅蓝玻璃底和深色字。
  bool widget_light_mode = false;
  bool high_contrast = false;
  std::function<widget::BuildResult(const config::Widget&)> build_child;
  const ui::WidgetCardTokens* card_tokens = nullptr;
  // AI 会话只读视图（ai::ChatView）；为空时组件显示未配置状态。
  const void* ai_view = nullptr;
  const void* image_cache = nullptr;
  const void* audio_snapshot = nullptr;
  const void* brightness_snapshot = nullptr;
  std::optional<bool> desktop_icons_visible;
  const void* folder_snapshot = nullptr;
  const void* media_snapshot = nullptr;
  const std::vector<std::string>* recent_tracks = nullptr;
  const void* clipboard_snapshot = nullptr;
  // 玻璃材质的真实执行结果；仅 kGlass 组件读取。
  bool glass_material_ok = false;
  std::string glass_material_error;
};

// Builds the host-side scene for one widget. Runs only on the UI thread when the
// window is dirty; reads immutable in-memory content and never touches files,
// PDH or IPC.
scene::Scene BuildWidgetScene(const SceneContext& context,
                              std::vector<widget::HitRegion>* hits = nullptr,
                              int64_t* next_update_ms = nullptr);

// Milliseconds until this widget needs another frame. 0 means no timed update.
int64_t NextWidgetDeadlineMs(const config::Widget& widget, int64_t now_unix_ms);

bool UsesDirectWidgetControls(config::WidgetType type);

// 仅提取待办卡片的手势语义。保留原始动作供宿主核对子项索引和清单身份。
inline std::string_view TodoCardAction(std::string_view action) {
  if (action.starts_with("group.child:") || action.starts_with("stack.child:")) {
    for (int i = 0; i < 3; ++i) {
      const auto separator = action.find(':');
      if (separator == action.npos) return {};
      action.remove_prefix(separator + 1);
    }
  }
  return action.starts_with("todo.") ? action : std::string_view{};
}

// Resolves a pointer click in DIP coordinates to a stable action string. The
// caller applies the action through the shared content/config services.
bool HitTestWidget(const config::Widget& widget, const config::Theme& theme,
                   const content::Store& content, const config::UserSettings& settings,
                   const CalendarView& view, double x, double y, std::string* action);

// Localized default display name for a widget that has no user-given name.
std::string DefaultWidgetName(const config::Widget& widget);

std::string FormatDataValue(const data::Value& value, data::Key key);
std::string HumanBytes(double bytes);
std::string HumanRate(double bytes_per_second);
std::string DataLabel(data::Key key);

}  // namespace dw::app
