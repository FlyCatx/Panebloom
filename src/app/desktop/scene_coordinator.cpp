// 在界面线程组装组件场景，持有各服务快照直至本次递归构建结束。
#include "app/app.h"
#include "app/manager/management_window.h"
#include "common/strings.h"
#include "widget/widget_ui.h"
#include "widget/registry.h"
#include "editor/editor_document.h"
namespace dw::app {
// 每个嵌套场景单独持有快照，父卡片的借用指针不会被子卡片替换。
struct App::SceneCoordinator {
  std::shared_ptr<const system::AudioSnapshot> audio_snapshot;
  std::shared_ptr<const system::BrightnessSnapshot> brightness_snapshot;
  std::shared_ptr<const system::MediaSnapshot> media_snapshot;
  std::shared_ptr<const system::ClipboardSnapshot> clipboard_snapshot;
  std::shared_ptr<const system::FolderSnapshot> folder_snapshot;
  std::shared_ptr<const data::WeatherSnapshot> weather_snapshot;

  void Attach(App& host, SceneContext& context) {
    const auto* widget = context.widget;
    if (widget->type == config::WidgetType::kControlCenter ||
        widget->type == config::WidgetType::kToggle) {
      if (host.audio_service_) audio_snapshot = host.audio_service_->Snapshot();
    }
    if (widget->type == config::WidgetType::kControlCenter ||
        (widget->type == config::WidgetType::kToggle &&
         widget::Settings(*widget).GetString("kind", "", 24) == "brightness")) {
      if (host.brightness_service_) brightness_snapshot = host.brightness_service_->Snapshot();
    }
    if (widget->type == config::WidgetType::kMedia ||
        widget->type == config::WidgetType::kControlCenter) {
      if (host.media_service_) media_snapshot = host.media_service_->Snapshot();
    }
    if (widget->type == config::WidgetType::kClipboard && host.clipboard_service_) {
      clipboard_snapshot = host.clipboard_service_->Snapshot();
    }
    if (widget->type == config::WidgetType::kFolder && host.folder_service_) {
      folder_snapshot =
          host.folder_service_->Snapshot(widget::Settings(*widget).GetString("path", "", 1024));
    } else if (widget->type == config::WidgetType::kSlideshow && host.folder_service_) {
      folder_snapshot =
          host.folder_service_->Snapshot(widget::Settings(*widget).GetString("directory", "", 1024));
    }
    context.audio_snapshot = audio_snapshot.get();
    context.brightness_snapshot = brightness_snapshot.get();
    context.media_snapshot = media_snapshot.get();
    context.clipboard_snapshot = clipboard_snapshot.get();
    context.folder_snapshot = folder_snapshot.get();
    if (widget->type == config::WidgetType::kWeather && host.weather_provider_) {
      weather_snapshot = host.weather_provider_->Get(data::WeatherProvider::MakeKey(
          widget->weather_latitude, widget->weather_longitude, widget->weather_unit));
      context.weather = weather_snapshot.get();
    }
  }
};


scene::Scene App::BuildSceneForWidget(const std::string& id,
                                     std::vector<widget::HitRegion>* hits,
                                     int64_t* next_update_ms) {
  const config::Widget* widget = config_.FindWidget(id);
  // Runtime translations belong to the visible window and never enter layout persistence.
  if(widget&&(widget->type==config::WidgetType::kData||widget->type==config::WidgetType::kTranslate||config::IsStack(widget->type)||widget->type==config::WidgetType::kGroup)){
    if(auto* visible=FindWindowById(id))widget=&visible->config();
  }
  if(widget && widget->type==config::WidgetType::kData && management_){
    if(auto* draft=management_->MonitorDraft(id)){
      auto preview=*widget;
      preview.rows=draft->rows;
      preview.text=draft->text;
      return BuildSceneForConfig(preview,hits,next_update_ms);
    }
  }
  return widget ? BuildSceneForConfig(*widget, hits, next_update_ms) : scene::Scene{};
}

scene::Scene App::BuildSceneForConfig(const config::Widget& value,
                                     std::vector<widget::HitRegion>* hits,
                                     int64_t* next_update_ms) {
  scene::Scene output;
  const config::Widget* widget = &value;
  const std::string& id = value.id;
  SceneContext context;
  context.widget = widget;
  const config::Theme theme = WidgetSceneTheme();
  context.theme = &theme;
  context.high_contrast = widget_high_contrast_;
  context.widget_light_mode = WidgetUsesLightTheme();
  context.card_tokens = widget_card_tokens_;
  context.desktop_icons_visible = desktop_icons_visible_;
  context.data_snapshot = data_snapshot_.get();
  context.content = &content_;
  context.settings = &settings_;
  context.now_unix_ms = NowUnixMs();
  std::optional<config::Widget> focus_view;
  if (clock_loaded_ && !id.empty() && id == shared_stopwatch_) {
    if (const auto* sw = time_session_.FindSession("stopwatch")) {
      context.stopwatch_elapsed = time_session_.ElapsedMs(*sw, context.now_unix_ms);
      context.stopwatch_running = sw->state == runtime::SessionState::kRunning;
    }
  }
  if (clock_loaded_ && !id.empty() && id == shared_focus_) {
    if (const auto* focus = time_session_.FindSession("focus")) {
      focus_view = value;
      focus_view->pomodoro_running = focus->state == runtime::SessionState::kRunning;
      focus_view->pomodoro_phase = focus->phase;
      focus_view->pomodoro_deadline_unix_ms = focus->deadline_unix_ms;
      focus_view->pomodoro_remaining_ms = time_session_.RemainingMs(*focus, context.now_unix_ms);
      focus_view->pomodoro_completed_rounds = focus->round;
      context.widget = widget = &*focus_view;
    }
  }
  if (config::IsStack(widget->type) || widget->type == config::WidgetType::kGroup) {
    context.build_child = [this](const config::Widget& child) {
      widget::BuildResult result;
      result.scene = BuildSceneForConfig(child, &result.hits, &result.next_update_ms);
      return result;
    };
  }
  context.read_usage = [] { return ReadUsage(); };
  context.ai_view = &ai_view_;
  context.image_cache = image_cache_.get();
  SceneCoordinator coordinator;
  coordinator.Attach(*this, context);
  context.recent_tracks = &recent_tracks_;
  if (widget->type == config::WidgetType::kCalendar) {
    context.calendar = CalendarViewFor(id);
  }
  if (widget->type == config::WidgetType::kTemplate) {
    const auto found = templates_.find(widget->template_id);
    if (found != templates_.end()) {
      editor::BuildTemplateScene(found->second, data_snapshot_.get(), context.now_unix_ms,
                                 config_.theme, &output);
    } else {
      scene::Command text;
      text.op = scene::Op::kText;
      text.x = 12;
      text.y = 12;
      text.width = std::max(20.0, widget->width - 24);
      text.height = std::max(20.0, widget->height - 24);
      text.text = i18n::T(i18n::S::kAppMissingTemplate);
      text.color = scene::Color{1.0f, 0.5f, 0.5f, 1.0f};
      text.font_size = 14;
      output.commands.push_back(std::move(text));
    }
    return output;
  }
  context.wallpaper_backdrop = wallpaper_.available();
  if (widget->type == config::WidgetType::kGlass) {
    if (window::WidgetWindow* window = FindWindowById(id)) {
      context.glass_material_ok = window->glass_material_ok();
      context.glass_material_error = window->glass_material_error();
    }
  }
  return BuildWidgetScene(context, hits, next_update_ms);
}

}
