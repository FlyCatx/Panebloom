#pragma once

#include <cstdint>
#include <string>

#include "calendar/calendar_model.h"
#include "config/config.h"
#include "config/settings.h"
#include "content/content_store.h"
#include "data/data.h"
#include "data/weather.h"
#include "scene/scene.h"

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
  const config::Widget* widget = nullptr;
  const config::Theme* theme = nullptr;
  const data::Snapshot* data_snapshot = nullptr;
  // 天气快照只在 UI 线程从共享服务取一次，场景构建不发起网络请求。
  const data::WeatherSnapshot* weather = nullptr;
  const content::Store* content = nullptr;
  const config::UserSettings* settings = nullptr;
  const scene::Scene* plugin_scene = nullptr;
  std::string plugin_status;
  int64_t now_unix_ms = 0;
  CalendarView calendar;
  // 壁纸模糊作为组件背景时使用半透明深蓝黑底色和浅色文字。
  bool wallpaper_backdrop = false;
  // AI 会话只读视图（ai::ChatView）；为空时组件显示未配置状态。
  const void* ai_view = nullptr;
  const void* image_cache = nullptr;
  const void* audio_snapshot = nullptr;
  const void* brightness_snapshot = nullptr;
  const void* folder_snapshot = nullptr;
  const void* media_snapshot = nullptr;
  const void* clipboard_snapshot = nullptr;
};

// Builds the host-side scene for one widget. Runs only on the UI thread when the
// window is dirty; reads immutable in-memory content and never touches files,
// PDH or IPC.
scene::Scene BuildWidgetScene(const SceneContext& context);

// Milliseconds until this widget needs another frame. 0 means no timed update.
int64_t NextWidgetDeadlineMs(const config::Widget& widget, int64_t now_unix_ms);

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
