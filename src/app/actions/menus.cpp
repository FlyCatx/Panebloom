// 托盘和组件菜单的命令装配与分发。在宿主 UI 线程执行，状态归 App 所有。
#include "app/app.h"
#include "common/strings.h"
#include "common/json.h"
#include "common/path.h"
#include "common/time_util.h"
#include "widget/widget_settings.h"
#include "widget/registry.h"
#include "widget/widget_ui.h"
#include "workspace/shared/input_dialog.h"
#include "cJSON.h"
#include "workspace/weather/weather_panel.h"
#include "ui/menu.h"
#include "app/organizer/organizer_ui.h"
#include "app/desktop/tray.h"
#include <shellapi.h>

namespace dw::app {
namespace {
constexpr int kMenuAddWidgetBase = 5000;
constexpr int kMenuWidgetEditContent = 6000;
constexpr int kMenuWidgetSettings = 6003;
constexpr int kMenuWidgetExit = 6004;
constexpr int kRefreshForecast = 6005;
constexpr int kMenuWidgetLock = 6001;
constexpr int kMenuWidgetMonitorBase = 6020;
constexpr int kMenuWidgetDuplicate = 6040;
constexpr int kMenuWidgetVisibility = 6041;
constexpr int kMenuWidgetRemove = 6042;
constexpr int kMenuWidgetSizeBase = 6050;
}  // namespace

void App::ShowTrayMenu(POINT point) {
  using i18n::S;
  const auto L = [](S id) { return Utf8ToUtf16(std::string(i18n::T(id))); };
  std::vector<ui::MenuItem> add_items;
  const struct {
    S label;
    config::WidgetType type;
  } types[] = {
      {S::kTypeNote, config::WidgetType::kNote},
      {S::kTypeTodo, config::WidgetType::kTodo},
      {S::kTypeCalendar, config::WidgetType::kCalendar},
      {S::kTypeClock, config::WidgetType::kClock},
      {S::kTypeData, config::WidgetType::kData},
      {S::kTypeCountdown, config::WidgetType::kCountdown},
      {S::kTypePomodoro, config::WidgetType::kPomodoro},
      {S::kTypeMap, config::WidgetType::kMap},
      {S::kTypeScreenTime, config::WidgetType::kScreenTime},
      {S::kTypeStocks, config::WidgetType::kStocks},
  };
  for (size_t i = 0; i < sizeof(types) / sizeof(types[0]); ++i) {
    ui::MenuItem item;
    item.label = L(types[i].label);
    item.command = kMenuAddWidgetBase + static_cast<int>(i);
    add_items.push_back(std::move(item));
  }
  std::vector<ui::MenuItem> items;
  items.push_back({L(S::kTrayOpenManager), L"", static_cast<int>(TrayCommand::kOpenManager)});
  items.push_back({L(S::kCalWindowTitle), L"", 5101});
  items.push_back({L(S::kTodoWindowTitle), L"", 5102});
  items.push_back({L(S::kNotesWindowTitle), L"", 5103});
  items.push_back({i18n::TW(i18n::S::kUiQuickNote), L"", 5105});
  items.push_back({L(S::kClockWindowTitle), L"", 5104});
  items.push_back({i18n::TW(i18n::S::kTypeData), L"", 5106});
  items.push_back({L(S::kTypeMap), L"", 5107});
  items.push_back({L(S::kTypeStocks), L"", 5108});
  ui::MenuItem add;
  add.label = L(S::kMenuAddWidget);
  add.submenu = std::move(add_items);
  items.push_back(std::move(add));
  items.push_back({edit_mode_ ? L(S::kTrayExitEditMode) : L(S::kTrayEditMode), L"",
                   static_cast<int>(TrayCommand::kToggleEditMode)});
  items.push_back({L(S::kMenuGlobalVisibility), L"", 0, false, false, false,
                   {{L(S::kMenuShowAllWidgets), L"",
                     static_cast<int>(TrayCommand::kShowAll)},
                    {L(S::kMenuHideAllWidgets), L"",
                     static_cast<int>(TrayCommand::kHideAll)}}});
  items.push_back({L(S::kTrayFindOffscreen), L"",
                   static_cast<int>(TrayCommand::kFindOffscreen)});
  items.push_back({L"", L"", 0, false, false, true, {}});
  items.push_back({L(S::kMenuReloadConfig), L"",
                   static_cast<int>(TrayCommand::kReloadConfig)});
  items.push_back({L(S::kMenuResetPlugins), L"",
                   static_cast<int>(TrayCommand::kResetPlugins)});
  items.push_back({L(S::kMenuDiagnostics), L"", 0, false, false, false,
                   {{L(S::kTrayOpenConfig), L"",
                     static_cast<int>(TrayCommand::kOpenConfig)},
                    {L(S::kTrayCopyDiagnostics), L"",
                     static_cast<int>(TrayCommand::kCopyDiagnostics)},
                    {L(S::kMenuAboutDiagnostics), L"",
                     static_cast<int>(TrayCommand::kAbout)}}});
  items.push_back({L"", L"", 0, false, false, true, {}});
  items.push_back({L(S::kTrayExit), L"", static_cast<int>(TrayCommand::kExit)});
  ui::PopupMenu menu;
  const int command = menu.ShowContext(message_window_, point, std::move(items));
  if (command == 0) return;
  if(command==5106) return OpenMonitor();
  if(command==5107 || command==5108) return OpenAtlas(command==5107,"");
  if (command == 5105) {
    OpenWorkspace(3);
    if (notes_window_ && notes_window_->hwnd()) notes_window_->NewNote();
    return;
  }
  if (command >= 5101 && command <= 5104) return OpenWorkspace(command - 5100);
  if (command >= kMenuAddWidgetBase &&
      command < kMenuAddWidgetBase + static_cast<int>(sizeof(types) / sizeof(types[0]))) {
    std::string error;
    if (!AddWidget(types[command - kMenuAddWidgetBase].type, &error)) {
      ShowAlert(nullptr, Utf8ToUtf16(error.c_str()).c_str(),
                  Utf8ToUtf16(i18n::T(i18n::S::kDlgErrorTitle)).c_str(), MB_OK | MB_ICONWARNING);
    }
    return;
  }
  OnTrayCommand(command);
}

void App::OpenManagerForWidget(const std::string& widget_id) {
  OpenManagerWindow(0);
  if (management_) management_->FocusWidget(widget_id);
}

void App::ShowWidgetContextMenu(HWND owner, const std::string widget_id, POINT point) {
  using i18n::S;
  const auto L = [](S id) { return Utf8ToUtf16(std::string(i18n::T(id))); };
  const config::Widget* widget = config_.FindWidget(widget_id);
  if (!widget) return;
  std::vector<ui::MenuItem> items;
  // 能力决定菜单：便签和待办有“编辑内容”，所有组件都有“组件设置”，
  // 两者使用独立 command ID，绝不共用或跳到无关页面。
  if (widget->type == config::WidgetType::kNote ||
      widget->type == config::WidgetType::kTodo) {
    items.push_back({L(S::kMenuEditContent), L"", kMenuWidgetEditContent});
  }
  using Type = config::WidgetType;
  if (widget->type==Type::kMap) items.push_back({L(S::kTypeMap), L"", 5107});
  if (widget->type==Type::kStocks) {
    items.push_back({L(S::kTypeStocks), L"", 5108});
    items.push_back({i18n::TW(i18n::S::kUiWatchlist),
                     L"", 5109, false, widget->alternate_style});
  }
  if (widget->type == Type::kCalendar || widget->type == Type::kSchedule || widget->type == Type::kDate)
    items.push_back({L(S::kCalWindowTitle), L"", 5101});
  if (widget->type == Type::kClock || widget->type == Type::kStopwatch || widget->type == Type::kPomodoro)
    items.push_back({L(S::kClockWindowTitle), L"", 5104});
  if(widget->type==Type::kBattery || widget->type==Type::kData || widget->type==Type::kControlCenter)
    items.push_back({i18n::TW(i18n::S::kTypeData), L"", 5106});
  std::vector<data::WeatherRequest> locations;
  constexpr const char* views[] = {"auto", "current", "hourly", "daily", "rain"};
  if (widget->type == config::WidgetType::kWeather) {
    [[maybe_unused]] const bool en = i18n::CurrentLocale() == i18n::Locale::kEnUS;
    data::WeatherRequest current_city;
    current_city.unit=widget->weather_unit;
    current_city.latitude=widget->weather_latitude;
    current_city.longitude=widget->weather_longitude;
    current_city.location=widget->weather_location;
    locations=WeatherPanel::Saved(options_.data_dir/L"weather-cities.json",current_city);
    std::vector<ui::MenuItem> choices_city;
    bool matched=false;
    for (int i=0;i<int(locations.size());++i) {
      const auto& city=locations[i];
      bool same=std::abs(city.latitude-current_city.latitude)<.00001 &&
                std::abs(city.longitude-current_city.longitude)<.00001;
      matched|=same;
      choices_city.push_back({Utf8ToUtf16(city.location),L"",7200+i,false,same});
    }
    if (!matched) choices_city.push_back({Utf8ToUtf16(current_city.location),L"",0,true,true});
    choices_city.push_back({i18n::TW(i18n::S::kUiManageLocations),L"",6145});
    items.push_back({i18n::TW(i18n::S::kUiLocation),L"",0,false,false,false,std::move(choices_city)});
    std::vector<ui::MenuItem> summary;
    const auto current=weather_provider_?weather_provider_->Get(data::WeatherProvider::MakeKey(
        widget->weather_latitude,widget->weather_longitude,widget->weather_unit)):nullptr;
    if (current && (current->status==data::WeatherStatus::kReady || current->status==data::WeatherStatus::kStale)) {
      std::wstring line=Utf8ToUtf16(widget->weather_location)+L"  "+
          std::to_wstring(std::lround(current->temperature))+L"°  "+
          Utf8ToUtf16(data::WeatherProvider::CodeText(current->code,!en));
      if (current->status==data::WeatherStatus::kStale) line+=i18n::TW(i18n::S::kUiCached);
      summary.push_back({line,L"",0,true});
      if (!current->daily.empty() && current->daily.front().slot==0)
        summary.push_back({(i18n::TW(i18n::S::kUiHigh))+std::to_wstring(std::lround(current->daily_maximum))+
            (i18n::TW(i18n::S::kUiLow))+std::to_wstring(std::lround(current->daily_minimum))+L"°",L"",0,true});
    } else summary.push_back({i18n::TW(i18n::S::kUiNoForecast),L"",0,true});
    summary.push_back({i18n::TW(i18n::S::kUiOpenWeather),L"",6145});
    items.push_back({i18n::TW(i18n::S::kUiWeatherSummary),L"",0,false,false,false,std::move(summary)});
    const wchar_t* zh_names[] = {i18n::TW(i18n::S::kUiAuto), i18n::TW(i18n::S::kAppCurrent), i18n::TW(i18n::S::kAppHourly), i18n::TW(i18n::S::kAppForecast), i18n::TW(i18n::S::kAppRainAndWind)};

    std::vector<ui::MenuItem> choices;
    for (int i = 0; i < 5; ++i)
      choices.push_back({zh_names[i], L"", 6140 + i, false, widget->weather_view == views[i]});
    items.push_back({i18n::TW(i18n::S::kUiWeatherView), L"", 0, false, false, false, std::move(choices)});
    items.push_back({L(S::kWeatherRefresh), L"", kRefreshForecast});
  }
  items.push_back({L(S::kMenuEditSettings), L"", kMenuWidgetSettings});
  constexpr const char* modes[] = {"follow", "auto", "glass", "tinted", "solid", "plain"};

  const wchar_t* zh_labels[] = {i18n::TW(i18n::S::kAppUseGlobalSetting), i18n::TW(i18n::S::kUiAuto), i18n::TW(i18n::S::kGlassMaterial), i18n::TW(i18n::S::kAppThemeGlass), i18n::TW(i18n::S::kSheetSolid), i18n::TW(i18n::S::kSheetBlur)};
  constexpr const char* styles[]={"follow","auto","color","mono"};
  if (widget->panel) {
    const wchar_t* labels[]={i18n::TW(i18n::S::kAppUseGlobalSetting),i18n::TW(i18n::S::kUiAuto),i18n::TW(i18n::S::kUiColor),i18n::TW(i18n::S::kUiMono)};

    std::vector<ui::MenuItem> options;
    for (int i=0;i<4;++i) options.push_back({labels[i],L"",6170+i,false,
        (widget->focus_glass?widget->card_style:"color")==styles[i]});
    items.push_back({i18n::TW(i18n::S::kUiWidgetStyle),L"",0,false,false,false,std::move(options)});
  }
  std::vector<ui::MenuItem> materials;
  for (int i = 0; i < 6; ++i)
    materials.push_back({zh_labels[i], L"", 6090 + i, false, widget->material == modes[i]});
  if (widget->panel && !config::UsesNativeSurface(widget->type) &&
      widget->type != config::WidgetType::kGlass)
    items.push_back({i18n::TW(i18n::S::kAppBackground), L"", 0, false, false, false, std::move(materials)});
  if (widget->type == config::WidgetType::kNote)
    items.push_back({i18n::TW(i18n::S::kAppRecentNotes), L"", 6096, false, widget->recent_notes});
  std::vector<ui::MenuItem> sizes;
  if(widget->type==config::WidgetType::kOrganizer)
    items.push_back({i18n::TW(S::kBoxRename),L"",8150});
  for (size_t index = 0; index < layout::kSpans.size(); ++index) {
    const layout::Span& span = layout::kSpans[index];
    if (!widget::Preset(widget->type, span)) continue;
    sizes.push_back({std::to_wstring(span.columns) + L" × " +
                         std::to_wstring(span.rows),
                     L"", kMenuWidgetSizeBase + static_cast<int>(index), false,
                     widget->span_columns == span.columns &&
                         widget->span_rows == span.rows});
  }
  if (!sizes.empty()) {
    items.push_back({i18n::TW(i18n::S::kUiSize), L"", 0, false, false, false, std::move(sizes)});
  }
  items.push_back({L"", L"", 0, false, false, true, {}});
  items.push_back({L(S::kMenuLockPosition), L"", kMenuWidgetLock, false,
                   !widget->draggable});
  std::vector<ui::MenuItem> monitors;
  monitors.push_back({L(S::kCommonPrimaryMonitor), L"", kMenuWidgetMonitorBase, false,
                      widget->monitor.empty() || widget->monitor == "primary"});
  const auto monitor_list = window::LayoutMonitors();
  for (size_t i = 0; i < monitor_list.size(); ++i) {
    if (monitor_list[i].primary) {
      monitors.front() = {window::DisplayLabel(monitor_list[i]), L"", kMenuWidgetMonitorBase, false,
                          widget->monitor.empty() || widget->monitor=="primary" ||
                          widget->monitor==Utf16ToUtf8(monitor_list[i].device_name)};
      continue;
    }
    monitors.push_back({window::DisplayLabel(monitor_list[i]), L"",
                        kMenuWidgetMonitorBase + static_cast<int>(i) + 1, false,
                        widget->monitor == Utf16ToUtf8(monitor_list[i].device_name)});
  }
  if (monitor_list.size() < 2) monitors.clear();
  items.push_back(
      {L(S::kMenuMoveMonitor), L"", 0, monitors.empty(), false, false, std::move(monitors)});
  items.push_back({L(S::kMenuDuplicate), L"", kMenuWidgetDuplicate});
  items.push_back({IsWidgetVisible(widget_id) ? L(S::kMenuHide) : L(S::kMenuShow), L"",
                   kMenuWidgetVisibility});
  items.push_back({widget->type==config::WidgetType::kOrganizer?i18n::TW(i18n::S::kBoxRelease):L(S::kMenuRemove), L"", kMenuWidgetRemove});

  constexpr int restart=6999;
  items.push_back({L"",L"",0,false,false,true});
  items.push_back({i18n::TW(i18n::S::kUiRestartBloom),L"",restart});
  items.push_back({i18n::TW(i18n::S::kUiQuitBloom),L"",kMenuWidgetExit});
  ui::PopupMenu menu;
  const int command = menu.ShowContext(nullptr, point, std::move(items), true);
  if (command == 0) return;
  if (command == kMenuWidgetExit || command==restart) {
    if(!ConfirmDiscardOrSaveDrafts()) return;
    restart_requested_=command==restart;
    PostQuitMessage(0);
    return;
  }
  widget = config_.FindWidget(widget_id);
  if (!widget) return;
  if(widget->type==config::WidgetType::kOrganizer&&command==8150)return organizer::Rename(*this,*widget);
  if (command==5107 || command==5108) return OpenAtlas(command==5107,widget_id);
  if (command==5109 && widget->type==Type::kStocks) {
    auto updated=*widget;
    updated.alternate_style=!updated.alternate_style;
    std::string err;
    if (!ApplyWidget(updated,&err)) LogWarn("stocks.style.failed",{{"error",err}});
    return;
  }
  if (command>=6170 && command<=6173) {
    auto copy=*widget;
    copy.focus_glass=true;
    copy.card_style=styles[command-6170];
    std::string error;
    if (!ApplyWidget(copy,&error)) LogWarn("widget.style.failed",{{"error",error}});
    return;
  }
  if (command >= 6090 && command <= 6096) {
    config::Widget copy = *widget;
    if (command == 6096) copy.recent_notes = !copy.recent_notes;
    else copy.material = modes[command - 6090];
    std::string error;
    if (!ApplyWidget(copy, &error)) LogWarn("widget.style.failed", {{"error", error}});
    return;
  }
  if (command >= 6140 && command <= 6144 && widget->type == config::WidgetType::kWeather) {
    auto updated = *widget;
    updated.weather_view = views[command - 6140];
    std::string failure;
    if (!ApplyWidget(updated, &failure)) LogWarn("weather.view.failed", {{"error",failure}});
    return;
  }
  if (command>=7200 && command<7200+int(locations.size()) && widget->type==Type::kWeather) {
    auto copy=*widget;
    const auto& city=locations[command-7200];
    copy.weather_location=city.location;
    copy.weather_latitude=city.latitude;
    copy.weather_longitude=city.longitude;
    std::string error;
    if (ApplyWidget(copy,&error)) RequestWeatherFor(copy,false);
    else LogWarn("weather.location.failed",{{"error",error}});
    return;
  }
  if (command==6145 && widget->type==config::WidgetType::kWeather) { ToggleWeatherPanel(widget_id); return; }
  if (command == kRefreshForecast) { RequestWeatherFor(*widget, true); return; }
  if (command == 5106) return OpenMonitor();
  if (command == 5101) return OpenWorkspace(1);
  if (command == 5104) return OpenWorkspace(4, widget->type == Type::kPomodoro ? "focus" :
      widget->type == Type::kStopwatch ? "stopwatch" : "");
  if (command == kMenuWidgetEditContent) {
    if (widget->type == config::WidgetType::kNote) {
      OpenNote(widget->note_id, widget->content_readonly);
    } else if (widget->type == config::WidgetType::kTodo) {
      OpenWorkspace(2, widget->list_id);
    }
    return;
  }
  if (command == kMenuWidgetSettings) {
    const bool has_preview = widget::HasSettingsPreview(widget->type);
    OpenManagerForWidget(widget_id);
    if (management_ && has_preview) management_->FocusContentTab();
    return;
  }
  if (command == kMenuWidgetDuplicate) {
    std::string error;
    if (!DuplicateWidget(widget_id, &error)) {
      ShowAlert(owner, Utf8ToUtf16(error.c_str()).c_str(),
                  Utf8ToUtf16(i18n::T(i18n::S::kDlgErrorTitle)).c_str(), MB_OK | MB_ICONWARNING);
    }
    return;
  }
  if (command == kMenuWidgetVisibility) {
    std::string error;
    if (!SetWidgetVisible(widget_id, !IsWidgetVisible(widget_id), &error)) {
      ShowAlert(owner, Utf8ToUtf16(error.c_str()).c_str(),
                  Utf8ToUtf16(i18n::T(i18n::S::kDlgErrorTitle)).c_str(), MB_OK | MB_ICONWARNING);
    }
    return;
  }
  if (command == kMenuWidgetRemove) {
    const std::wstring message =
        Utf8ToUtf16(i18n::F(i18n::S::kDeskRemoveConfirm,
                            DefaultWidgetName(*widget)));
    if (ShowAlert(owner, message.c_str(), Utf8ToUtf16(i18n::T(i18n::S::kDlgDeleteTitle)).c_str(),
                    MB_YESNO | MB_ICONQUESTION) != IDYES) {
      return;
    }
    std::string error;
    if (!RemoveWidget(widget_id, &error)) {
      ShowAlert(owner, Utf8ToUtf16(error.c_str()).c_str(),
                  Utf8ToUtf16(i18n::T(i18n::S::kDlgErrorTitle)).c_str(), MB_OK | MB_ICONWARNING);
    }
    return;
  }
  std::string error;
  config::Widget updated = *widget;
  if (command >= kMenuWidgetSizeBase &&
      command < kMenuWidgetSizeBase + static_cast<int>(layout::kSpans.size())) {
    const layout::Span span = layout::kSpans[static_cast<size_t>(command - kMenuWidgetSizeBase)];
    if (!widget::Supports(widget->type, span)) return;
    if (!SetWidgetSpan(widget_id, span, &error)) {
      ShowAlert(owner, Utf8ToUtf16(error.c_str()).c_str(),
                  Utf8ToUtf16(i18n::T(i18n::S::kDlgErrorTitle)).c_str(),
                  MB_OK | MB_ICONWARNING);
    }
    return;
  } else if (command == kMenuWidgetLock) {
    updated.draggable = !updated.draggable;
  } else if (command >= kMenuWidgetMonitorBase &&
             command < kMenuWidgetMonitorBase + 64) {
    const int index = command - kMenuWidgetMonitorBase;
    if (index == 0) {
      updated.monitor = "primary";
    } else if (index <= static_cast<int>(monitor_list.size())) {
      updated.monitor = Utf16ToUtf8(monitor_list[static_cast<size_t>(index - 1)].device_name);
    }
  } else {
    return;
  }
  if (!ApplyWidget(updated, &error)) {
    ShowAlert(owner, Utf8ToUtf16(error.c_str()).c_str(),
                Utf8ToUtf16(i18n::T(i18n::S::kDlgErrorTitle)).c_str(), MB_OK | MB_ICONWARNING);
  }
}

}  // namespace dw::app
