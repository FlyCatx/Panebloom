// 批量创建桌面窗口时共享一份显示器快照，成功后所有权交给宿主。
#include "app/app.h"
#include "app/organizer/organizer_ui.h"
#include "common/log.h"
#include "common/strings.h"
#include "app/desktop/layout_service.h"
#include "widget/widget_ui.h"
#include "editor/editor_document.h"
namespace dw::app {
namespace {
// 仅借用本次创建的配置与屏幕列表。窗口和回调的生命周期由 App 管理。
struct WindowFactory {
  const config::AppConfig& model;
  const std::vector<window::MonitorInfo>& monitors;
  RECT rect{};
  UINT dpi = 96;

  bool Resolve(const config::Widget& widget) {
    if (widget.type == config::WidgetType::kUnknown || widget.placement != "placed") {
      LogInfo("window.skipped", {{"widget", widget.id},
                                 {"type", widget.type_name},
                                 {"placement", widget.placement}});
      return false;
    }
    if (!layout_service::WidgetWindowRect(model, widget, monitors, &rect)) {
      LogWarn("window.grid.missing", {{"widget", widget.id},
                                      {"screen", widget.screen_id}});
      return false;
    }
    const window::MonitorInfo* monitor =
        layout_service::MonitorForScreen(model, widget.screen_id, monitors);
    dpi = monitor ? monitor->dpi : 96;
    return true;
  }

  bool Create(window::WidgetWindow& target, gfx::RenderDevice& device,
              const config::Widget& widget, const window::WindowCallbacks& callbacks) const {
    std::string error;
    config::Widget desktop_widget = widget;
    desktop_widget.layer = config::LayerMode::kDesktop;
    desktop_widget.topmost = false;
    if (!target.Create(&device, desktop_widget, model.theme, rect, dpi, callbacks,
                        &error, false)) {
      LogError("window.create_failed", {{"widget", widget.id}, {"error", error}});
      return false;
    }
    return true;
  }
};
}  // namespace


bool App::CreateWindows() {
  const auto monitors = window::EnumerateMonitors();
  for (const auto& widget : config_.widgets) CreateWindowForWidget(widget, monitors);
  UpdateTrayTooltip();
  return !windows_.empty() || config_.widgets.empty();
}

bool App::CreateWindowForWidget(const config::Widget& widget) {
  return CreateWindowForWidget(widget, window::EnumerateMonitors());
}

bool App::CreateWindowForWidget(const config::Widget& widget,
                                const std::vector<window::MonitorInfo>& monitors) {
  WindowFactory factory{config_, monitors};
  if (!factory.Resolve(widget)) return false;
  auto window = std::make_unique<window::WidgetWindow>();
  window::WindowCallbacks callbacks;
  // 每次手势只建立一次显示器及占位快照，使用与松开提交相同的最近空位算法。
  callbacks.preview=[this,id=widget.id,screens=std::vector<window::MonitorInfo>{},
      occupied=std::vector<layout::Occupant>{},metrics=layout::Metrics{},current=HMONITOR{}]
      (const RECT& r,bool start)mutable->RECT{
    const auto* card=config_.FindWidget(id);
    if(!card)return {};
    if(start){screens=window::EnumerateMonitors();current=nullptr;}
    POINT center{r.left+(r.right-r.left)/2,r.top+(r.bottom-r.top)/2};
    auto handle=MonitorFromPoint(center,MONITOR_DEFAULTTONEAREST);
    for(auto& m:screens)if(handle==m.handle){
      if(current!=handle){
        auto screen=layout_service::ScreenIdFor(m);
        if(!layout_service::MetricsForScreen(config_,screen,screens,&metrics))return {};
        occupied=layout_service::OccupantsFor(config_,screen,"main");
        current=handle;
      }
      double scale=std::max(.5,double(m.dpi)/96);
      auto fit=layout::NearestFitToCenter(metrics,occupied,{card->span_columns,card->span_rows},
          (double(r.left)+r.right)/(2*scale),(double(r.top)+r.bottom)/(2*scale),id);
      if(!fit)return {};
      auto dip=layout::CellRect(metrics,*fit);
      return window::DipToPhysicalRect(dip.x,dip.y,dip.width,dip.height,m);
    }
    return {};
  };
  callbacks.on_moved = [this](window::WidgetWindow* w, const RECT& r) {
    OnWidgetMoved(w, r);
  };
  callbacks.on_action = [this](window::WidgetWindow* w, const std::string& action) {
    if (action == "menu") {
      POINT point{};
      GetCursorPos(&point);
      ShowWidgetContextMenu(w->hwnd(), w->config().id, point);
    } else if (action == "toggle") {
      ToggleEditMode();
    } else {
      HandleWidgetAction(w, action);
    }
  };
  callbacks.on_surface_error = [this](window::WidgetWindow* w, long hr) {
    OnSurfaceError(w, hr);
  };
  callbacks.on_context_menu = [this](window::WidgetWindow* w, POINT point) {
    ShowWidgetContextMenu(w->hwnd(), w->config().id, point);
  };
  callbacks.on_pointer_event = [this](window::WidgetWindow* w, uint32_t type, double x,
                                      double y) {
    if (supervisor_) supervisor_->SendEvent(w->config().id, type, 0, x, y);
  };
  callbacks.on_hit_test = [this](window::WidgetWindow* w, double x, double y) {
    return OnWidgetHit(w, x, y);
  };
  callbacks.on_nudge = [this](window::WidgetWindow* w, int dx, int dy) {
    OnWidgetNudge(w, dx, dy);
  };
  if (!factory.Create(*window, render_device_, widget, callbacks)) return false;
  window->SetWallpaper(&wallpaper_);
  window->SetLightMode(WidgetUsesLightTheme());
  window->SetGlobalGlass(settings_.glass);
  if (widget.type != config::WidgetType::kPlugin) {
    const std::string id = widget.id;
    auto provider=[this,id](std::vector<widget::HitRegion>* hits,int64_t* refresh){
      return BuildSceneForWidget(id,hits,refresh);
    };
    if(widget.type==config::WidgetType::kOrganizer)organizer::Attach(*this,*window,provider);
    else window->SetSceneProvider(provider);
  }
  if (widget.type == config::WidgetType::kTemplate) {
    const auto found = templates_.find(widget.template_id);
    if (found != templates_.end() && editor::NeedsClockRefresh(found->second)) {
      window->SetSceneRefreshInterval(1000);
    }
  }
  if (!desktop_layer_.Bind(window->hwnd())) {
    window->SetVisible(false);
    LogWarn("window.desktop.hidden",
            {{"widget", widget.id},
             {"reason", Utf16ToUtf8(desktop_layer_.last_error())}});
  } else {
    window->MarkDesktopAttached(desktop_layer_.parent());
    desktop_mode_ = "desktop";
    window->SetVisible(IsWidgetVisible(widget.id));
  }
  if (widget.type == config::WidgetType::kPlugin && supervisor_) {
    plugin::InstanceRequest request;
    request.widget_id = widget.id;
    request.plugin_id = widget.plugin_id;
    request.settings_json = widget.plugin_settings_json;
    request.width = widget.width;
    request.height = widget.height;
    request.dpi = static_cast<double>(GetDpiForWindow(window->hwnd()));
    std::string plugin_error;
    if (!supervisor_->CreateInstance(request, &plugin_error)) {
      LogWarn("window.plugin.instance_failed",
              {{"widget", widget.id}, {"error", plugin_error}});
      window->SetPluginStatus("error: " + plugin_error);
    }
  }
  if (edit_mode_) window->SetEditMode(true);
  if (!IsWidgetVisible(widget.id)) window->SetVisible(false);
  SyncAiChatInput(window.get(), widget);
  windows_.push_back(std::move(window));
  SyncDataSubscription(widget.id);
  if (widget.type == config::WidgetType::kWeather) RequestWeatherFor(widget, false);
  LogInfo("window.created", {{"widget", widget.id},
                             {"type", widget.type_name},
                             {"panel", widget.panel ? "true" : "false"},
                             {"span", std::to_string(widget.span_columns) + "x" +
                                          std::to_string(widget.span_rows)}});
  return true;
}

}
