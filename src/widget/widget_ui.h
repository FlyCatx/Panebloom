#pragma once

// 功能：内置组件的统一绘制/命中/状态接口。每个组件模块只依赖不可变
// 快照（配置、内容、系统数据、AI 会话状态）并返回场景命令与命中区域；不直接
// 写配置、不发起网络/磁盘请求。
// 所有权：值类型结果；UiContext 中的指针由宿主在调用期间保证有效。
// 线程：只在 UI 线程构建；逐帧绘制不调用本文件的构建入口。

#include <cstdint>
#include <functional>
#include <optional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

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

struct BuildResult;

struct UiContext {
  const config::Widget* widget = nullptr;
  const config::Theme* theme = nullptr;
  const data::Snapshot* data = nullptr;
  const data::WeatherSnapshot* weather = nullptr;
  const content::Store* content = nullptr;
  int64_t stopwatch_elapsed = -1;
  bool stopwatch_running = false;
  const config::UserSettings* settings = nullptr;
  int64_t now_ms = 0;
  double width = 0.0;
  double height = 0.0;
  int columns = 1;
  int rows = 1;
  bool wallpaper_backdrop = false;
  bool neutral_glass = false;  // 已在场景中确定中性底板，不叠加工具卡渐变。
  bool widget_light_mode = false;
  const ui::WidgetCardTokens* card_tokens = nullptr;
  // 宿主维护的共享快照（可为空）；组件不得在构建中触发刷新。
  const void* folder_snapshot = nullptr;
  const void* media_snapshot = nullptr;
  const std::vector<std::string>* recent_tracks = nullptr;
  const void* clipboard_snapshot = nullptr;
  const void* audio_snapshot = nullptr;
  const void* brightness_snapshot = nullptr;
  std::optional<bool> desktop_icons_visible;
  const void* ai_snapshot = nullptr;
  const void* image_cache = nullptr;
  // 容器嵌套深度；0 为桌面实例。容器内部禁止再次嵌套容器。
  int nesting = 0;
  // 功能：容器按子组件类型读取宿主快照；独立渲染可省略。
  std::function<BuildResult(const config::Widget&)> build_child;
  // 玻璃材质真实执行结果（来自窗口最后一次绘制），不由 mode 猜测。
  bool glass_material_ok = false;
  std::string glass_material_error;
};

struct HitRegion {
  double x = 0.0;
  double y = 0.0;
  double width = 0.0;
  double height = 0.0;
  std::string action;
  std::string label;
  std::optional<bool> checked;
};

struct BuildResult {
  scene::Scene scene;
  std::vector<HitRegion> hits;
  // 相对当前时间需要再次构建的毫秒数；0 表示无需定时刷新。
  int64_t next_update_ms = 0;
};

// 功能：按组件类型分派。未知/旧类型返回空结果，由 scene_builder 处理旧路径。
bool Handles(config::WidgetType type);
BuildResult Build(const UiContext& context);

// 功能：组件设置对象只读访问器。上下界过滤由各组件自行应用；读取不是逐帧，
// 仅在场景重建时执行。
class Settings {
 public:
  explicit Settings(const config::Widget& widget);
  bool valid() const { return valid_; }
  bool GetBool(const char* key, bool fallback) const;
  double GetNumber(const char* key, double fallback, double minimum, double maximum) const;
  int GetInt(const char* key, int fallback, int minimum, int maximum) const;
  std::string GetString(const char* key, const std::string& fallback, size_t maximum) const;
  bool Has(const char* key) const;

 private:
  class Impl;
  std::shared_ptr<const Impl> impl_;
  bool valid_ = false;
};

// 功能：把一次用户操作应用到组件持久化设置（进程内 JSON 修改，不写文件）。
// 返回 true 表示 settings_json 已变化，调用方负责提交配置事务。
bool ApplyStateAction(config::Widget* widget, const std::string& action, std::string* error);

// 功能：组件动作是否需要由宿主执行系统操作（打开路径/复制/媒体控制等）。
bool IsHostAction(const std::string& action);

// 功能：桌面和容器共用番茄钟状态转换；调用方持久化。
int64_t PomodoroDurationMs(const config::Widget& widget, const std::string& phase);
bool ChangePomodoro(config::Widget& widget, const std::string& action, int64_t now,
                    std::string* error);
bool AdvancePomodoro(config::Widget& widget, int64_t now);

// 目录订阅与实际绘制共用扩展名筛选。
bool IsSlideImage(const std::string& name);

// 轮播计时只改变显示索引，定时器与绘制使用相同的缓存键。
inline size_t SlideIndex(const Settings& settings, int64_t now, size_t count) {
  const auto start = static_cast<int64_t>(settings.GetNumber("started", 0, 0, 4102444800000.0));
  const auto interval = settings.GetInt("interval_seconds", 10, 5, 600) * 1000;
  const auto steps = start > 0 && now > start ? (now - start) / interval : 0;
  return count ? static_cast<size_t>(settings.GetInt("index", 0, 0, 100000) + steps) % count : 0;
}

// 功能：显示名称（本地化），用于命中区域与无障碍标签。
std::string Label(const config::Widget& widget);

// ---- 绘制辅助：所有坐标 DIP，颜色为预乘前场景颜色 ----
scene::Color ToSceneColor(const config::Color& color, double alpha = 1.0);
scene::Color ThemeText(const UiContext& context);
scene::Color ThemeMuted(const UiContext& context);
scene::Color ThemeAccent(const UiContext& context);
scene::Color RGBA(uint32_t rgba);
scene::Color Mix(const scene::Color& a, const scene::Color& b, double t);

// 功能：从只读场景上下文读取桌面样式，独立预览使用相同的编译期默认值。
const ui::WidgetCardTokens& CardTokens(const UiContext& context);
double CardInset(const UiContext& context);
// 功能：按实际边界绘制单行卡片文字，先在可读范围内拟合，再缩短长文本。
void AddCardText(BuildResult* result, const UiContext& context, double x, double y,
                 double width, double height, const std::string& text, double size,
                 int weight, scene::Color color, const char* align = "left");

void AddSvgIcon(scene::Scene* scene, double x, double y, double width, double height,
                std::string_view icon, scene::Color color);
void AddText(scene::Scene* scene, double x, double y, double width, double height,
             const std::string& text, double font_size, int weight,
             const scene::Color& color, const char* align = "left", bool wrap = true,
             const std::string& family = std::string());
void AddRoundRect(scene::Scene* scene, double x, double y, double width, double height,
                  double radius, const scene::Color& color);
void AddRect(scene::Scene* scene, double x, double y, double width, double height,
             const scene::Color& color);
void AddProgressRing(scene::Scene* scene, double cx, double cy, double radius, double stroke,
                     double fraction, scene::Color track, scene::Color ink);
void AddCircle(scene::Scene* scene, double center_x, double center_y, double radius,
               const scene::Color& color);
void AddLine(scene::Scene* scene, double x1, double y1, double x2, double y2,
             double width, const scene::Color& color);
void AddHit(BuildResult* result, double x, double y, double width, double height,
            const std::string& action, const std::string& label);
// 功能：组件卡片背景；壁纸模式下用半透明深色底保证文字对比度。
void AddPanel(const UiContext& context, BuildResult* result);
// 功能：统一的标题行，返回正文起始 y。
double AddHeader(const UiContext& context, BuildResult* result, const std::string& title,
                 const std::string& trailing = std::string());
// 功能：小尺寸提示图标（无文字），用于 AI 等仅图标视图。
void AddGlyph(const UiContext& context, BuildResult* result, const std::string& glyph,
              const std::string& label);

// 分类构建入口（实现在对应 widgets_*.cpp）。
BuildResult BuildTimeWidgets(const UiContext& context);
BuildResult BuildProductivityWidgets(const UiContext& context);
BuildResult BuildSystemWidgets(const UiContext& context);
BuildResult BuildToolWidgets(const UiContext& context);
BuildResult BuildGameWidgets(const UiContext& context);
BuildResult BuildContainerWidgets(const UiContext& context);

// 各动作的可选状态更新分派（实现在对应 widgets_*.cpp）。
bool ApplyTimeAction(config::Widget* widget, const std::string& action, std::string* error);
bool ApplyProductivityAction(config::Widget* widget, const std::string& action,
                             std::string* error);
bool ApplySystemAction(config::Widget* widget, const std::string& action, std::string* error);
bool ApplyToolAction(config::Widget* widget, const std::string& action, std::string* error);
bool ApplyGameAction(config::Widget* widget, const std::string& action, std::string* error);
// 功能：堆叠/组合容器的子项动作路由。子项设置保存在父组件 settings_json 中。
// 功能：推进容器内计时状态，包括隐藏页；仅当配置变化时返回 true。
bool AdvanceContainerTimers(config::Widget& widget, int64_t now);
std::vector<config::Widget> VisibleContainerChildren(const config::Widget& widget, int64_t now);
bool ApplyContainerAction(config::Widget* widget, const std::string& action,
                          std::string* error);
// 功能：把 "stack.child:<index>:<action>" / "group.child:<index>:<id>:<action>"
// 解析为独立子实例与真实动作，供宿主执行系统/媒体/打开等服务动作。
bool ResolveContainerChild(const config::Widget& parent, const std::string& action,
                           config::Widget* child, std::string* child_action,
                           std::string* error);
// 功能：把宿主执行后的子实例设置写回父容器 settings_json。
bool RuntimeChild(const config::Widget& parent,const std::string& id,config::Widget* child);
bool PersistContainerChild(config::Widget* parent, const config::Widget& child,
                           std::string* error);

}  // namespace dw::widget
