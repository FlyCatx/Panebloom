// 备忘录、待办、天气面板的打开与内容绑定。在宿主 UI 线程执行，状态归 App 所有。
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
#include "workspace/schedule/todo_panel.h"
#include "workspace/weather/weather_panel.h"
#include "widget/content_labels.h"

namespace dw::app {
void App::OpenNote(const std::string& note_id, bool read_only) {
  if (!content_.FindNote(note_id)) {
    const content::TrashEntry* trashed = content_.FindTrashEntity("note", note_id);
    const std::wstring question =
        Utf8ToUtf16(i18n::T(trashed ? i18n::S::kNoteInTrash : i18n::S::kNoteMissingBody));
    if (ShowAlert(nullptr, question.c_str(),
                    Utf8ToUtf16(i18n::T(i18n::S::kNoteMissingTitle)).c_str(),
                    MB_YESNO | MB_ICONQUESTION) != IDYES) {
      return;
    }
    std::string replacement;
    if (trashed) {
      const content::Result restored = content_.RestoreTrash(trashed->id, &replacement);
      if (!restored.ok()) {
        ShowAlert(nullptr, Utf8ToUtf16(restored.message.c_str()).c_str(),
                    Utf8ToUtf16(i18n::T(i18n::S::kDlgErrorTitle)).c_str(), MB_OK | MB_ICONERROR);
        return;
      }
    } else {
      const content::Result created = content_.CreateNote("", "", &replacement);
      if (!created.ok() && !created.save_failed()) {
        ShowAlert(nullptr, Utf8ToUtf16(created.message.c_str()).c_str(),
                    Utf8ToUtf16(i18n::T(i18n::S::kDlgErrorTitle)).c_str(), MB_OK | MB_ICONERROR);
        return;
      }
    }
    config::AppConfig candidate = config_;
    bool changed = false;
    for (auto& widget : candidate.widgets) {
      if (widget.type == config::WidgetType::kNote && widget.note_id == note_id) {
        widget.note_id = replacement;
        changed = true;
      }
    }
    if (changed) {
      std::string error;
      if (!CommitConfig(candidate, &error)) {
        LogWarn("note.relink.commit_failed", {{"error", error}});
        ShowAlert(nullptr, Utf8ToUtf16(error.c_str()).c_str(),
                    Utf8ToUtf16(i18n::T(i18n::S::kDlgErrorTitle)).c_str(), MB_OK | MB_ICONERROR);
      } else {
        ApplyConfigDiff(config_);
      }
    }
    if (management_) management_->OnContentChanged();
    OpenNote(replacement, read_only);
    return;
  }
  if (!read_only) return OpenWorkspace(3, note_id);
  if (!note_editor_) note_editor_ = std::make_unique<NoteEditor>();
  std::string error;
  if (!note_editor_->Show(
          message_window_, &content_, note_id, read_only,
          [this](const std::string&) {
            RefreshScenes(false);
            if (management_) management_->OnContentChanged();
          },
          [](const std::string&) {}, &error)) {
    LogError("note.editor.failed", {{"note", note_id}, {"error", error}});
    ShowAlert(nullptr, Utf8ToUtf16(error.c_str()).c_str(),
                Utf8ToUtf16(i18n::T(i18n::S::kDlgErrorTitle)).c_str(), MB_OK | MB_ICONERROR);
  }
}

bool App::CreateNoteForWidget(const std::string& widget_id, std::string* error) {
  const config::Widget* existing = config_.FindWidget(widget_id);
  if (!existing || existing->type != config::WidgetType::kNote) {
    if (error) *error = i18n::F(i18n::S::kErrWidgetMissing, widget_id);
    return false;
  }
  std::string note_id;
  const content::Result created = content_.CreateNote("", "", &note_id);
  if (!created.ok() && !created.save_failed()) {
    if (error) *error = created.message;
    return false;
  }
  config::Widget widget = *existing;
  widget.note_id = note_id;
  if (!ApplyWidget(widget, error)) return false;
  NotifyContentChanged();
  return true;
}

bool App::RestoreNoteForWidget(const std::string& widget_id, std::string* error) {
  const config::Widget* existing = config_.FindWidget(widget_id);
  if (!existing || existing->type != config::WidgetType::kNote) {
    if (error) *error = i18n::F(i18n::S::kErrWidgetMissing, widget_id);
    return false;
  }
  const content::TrashEntry* trashed =
      content_.FindTrashEntity("note", existing->note_id);
  if (!trashed) {
    if (error) *error = i18n::T(i18n::S::kNoteMissingBody);
    return false;
  }
  std::string restored_id;
  const content::Result restored = content_.RestoreTrash(trashed->id, &restored_id);
  if (!restored.ok()) {
    if (error) *error = restored.message;
    return false;
  }
  config::AppConfig candidate = config_;
  for (auto& widget : candidate.widgets) {
    if (widget.type == config::WidgetType::kNote &&
        widget.note_id == existing->note_id) {
      widget.note_id = restored_id;
    }
  }
  if (!CommitConfig(candidate, error)) return false;
  ApplyConfigDiff(config_);
  NotifyContentChanged();
  return true;
}

bool App::RelinkNoteForWidget(const std::string& widget_id, const std::string& note_id,
                              std::string* error) {
  const config::Widget* existing = config_.FindWidget(widget_id);
  if (!existing || existing->type != config::WidgetType::kNote) {
    if (error) *error = i18n::F(i18n::S::kErrWidgetMissing, widget_id);
    return false;
  }
  if (!content_.FindNote(note_id)) {
    if (error) *error = i18n::F(i18n::S::kErrNoteMissing, note_id);
    return false;
  }
  config::Widget widget = *existing;
  widget.note_id = note_id;
  if (!ApplyWidget(widget, error)) return false;
  NotifyContentChanged();
  return true;
}

bool App::CreateListForWidget(const std::string& widget_id, std::string* error) {
  const config::Widget* existing = config_.FindWidget(widget_id);
  if (!existing || existing->type != config::WidgetType::kTodo) {
    if (error) *error = i18n::F(i18n::S::kErrWidgetMissing, widget_id);
    return false;
  }
  std::string list_id;
  const content::Result created =
      content_.CreateList(std::string(i18n::T(i18n::S::kTodoDefaultList)), &list_id);
  if (!created.ok() && !created.save_failed()) {
    if (error) *error = created.message;
    return false;
  }
  config::Widget widget = *existing;
  widget.list_id = list_id;
  if (!ApplyWidget(widget, error)) return false;
  NotifyContentChanged();
  return true;
}

bool App::RelinkListForWidget(const std::string& widget_id, const std::string& list_id,
                              std::string* error) {
  const config::Widget* existing = config_.FindWidget(widget_id);
  if (!existing || existing->type != config::WidgetType::kTodo) {
    if (error) *error = i18n::F(i18n::S::kErrWidgetMissing, widget_id);
    return false;
  }
  if (!content_.FindList(list_id)) {
    if (error) *error = i18n::T(i18n::S::kTodoNoLists);
    return false;
  }
  config::Widget widget = *existing;
  widget.list_id = list_id;
  if (!ApplyWidget(widget, error)) return false;
  NotifyContentChanged();
  return true;
}

void App::OpenEditorShell() {
  // 组件/布局编辑器与便签内容编辑窗口分开；编辑器只维护模板工作副本。
  if (!editor_shell_) editor_shell_ = std::make_unique<EditorShell>();
  ui::ThemePreference theme = ui::ThemePreference::kSystem;
  ui::ParseThemePreference(settings_.ui_theme, &theme);
  std::string error;
  if (!editor_shell_->Show(
          message_window_, &render_device_, theme, settings_.ui_accent, config_.config_dir,
          options_.data_dir, config_.theme,
          [this](const editor::Document& document, std::string* deploy_error) {
            return DeployTemplate(document, deploy_error);
          },
          &error)) {
    LogError("editor.shell.failed", {{"error", error}});
    ShowAlert(nullptr, Utf8ToUtf16(error.c_str()).c_str(),
                Utf8ToUtf16(i18n::T(i18n::S::kDlgErrorTitle)).c_str(), MB_OK | MB_ICONERROR);
    return;
  }
  LogInfo("editor.shell.open", {{"backend", editor_shell_->backend_name()}});
}

void App::ToggleTodoPanel(const std::string& widget_id, const config::Widget* child,
                          const std::string& date) {
  if (!panel_service_) return;
  const config::Widget* widget = child ? child : config_.FindWidget(widget_id);
  window::WidgetWindow* window = FindWindowById(widget_id);
  if (!widget || !window ||
      (date.empty() ? widget->type != config::WidgetType::kTodo
                    : (widget->type != config::WidgetType::kCalendar && widget->type != config::WidgetType::kDate))) return;
  std::string list_id = widget->list_id;
  if (!content_.FindList(list_id)) {
    if (const content::TaskList* fallback = content_.DefaultList()) {
      list_id = fallback->id;
    } else {
      std::string created;
      const content::Result result =
          content_.CreateList(i18n::T(i18n::S::kTodoDefaultList), &created);
      if (!result.ok()) {
        LogWarn("todo.panel.list_failed", {{"error", result.message}});
        return;
      }
      list_id = created;
      if (!child && date.empty()) {
        config::Widget copy = *widget;
        copy.list_id = list_id;
        std::string apply_error;
        if (!ApplyWidget(copy, &apply_error)) {
          LogWarn("todo.panel.bind_failed", {{"error", apply_error}});
        }
      }
    }
  }
  ui::ThemePreference theme = ui::ThemePreference::kSystem;
  ui::ParseThemePreference(settings_.ui_theme, &theme);
  const RECT anchor = window->window_rect();
  MONITORINFO monitor_info{};
  monitor_info.cbSize = sizeof(monitor_info);
  const HMONITOR monitor = MonitorFromWindow(window->hwnd(), MONITOR_DEFAULTTONEAREST);
  if (!monitor || !GetMonitorInfoW(monitor, &monitor_info)) return;
  runtime::PanelSpec spec;
  spec.owner_id = widget_id;
  spec.panel_key = date.empty() ? (child ? "todo:" + child->id : "todo") : "calendar-day";
  spec.owner_hwnd = window->hwnd();
  spec.anchor = anchor;
  spec.work_area = monitor_info.rcWork;
  spec.dpi = GetDpiForWindow(window->hwnd());
  spec.width_px = MulDiv(440, static_cast<int>(spec.dpi), 96);
  spec.height_px = MulDiv(540, static_cast<int>(spec.dpi), 96);
  const std::string captured_list = list_id;
  const std::string accent = settings_.ui_accent;
  auto factory = [this, captured_list, theme, accent, date] {
    auto panel = std::make_unique<TodoPanel>(
        &content_, captured_list, theme, accent, [this] { NotifyContentChanged(); }, date);
    todo_panel_ = panel.get();
    return panel;
  };
  std::string error;
  if (!panel_service_->Toggle(spec, factory, &error)) {
    todo_panel_ = nullptr;
    LogWarn("todo.panel.open_failed", {{"error", error}});
  } else {
    LogInfo("todo.panel.toggle", {{"widget", widget_id}, {"list", list_id}});
  }
}

void App::RequestWeatherFor(const config::Widget& widget, bool force) {
  if (!weather_provider_ || widget.type != config::WidgetType::kWeather) return;
  data::WeatherRequest request;
  request.latitude = widget.weather_latitude;
  request.longitude = widget.weather_longitude;
  request.location = widget.weather_location;
  request.unit = widget.weather_unit;
  request.refresh_minutes = widget.weather_refresh_minutes;
  request.force = force;
  weather_provider_->Request(request);
}

void App::ToggleWeatherPanel(const std::string& widget_id, const std::string& child_route) {
  if (!panel_service_ || !weather_provider_) return;
  const config::Widget* widget = config_.FindWidget(widget_id);
  config::Widget child;
  std::string child_action;
  if (!child_route.empty() && widget &&
      widget::ResolveContainerChild(*widget, child_route, &child, &child_action, nullptr)) {
    widget = &child;
  }
  window::WidgetWindow* window = FindWindowById(widget_id);
  if (!widget || widget->type != config::WidgetType::kWeather || !window) return;
  ui::ThemePreference theme = ui::ThemePreference::kSystem;
  ui::ParseThemePreference(settings_.ui_theme, &theme);
  MONITORINFO monitor_info{};
  monitor_info.cbSize = sizeof(monitor_info);
  const HMONITOR monitor = MonitorFromWindow(window->hwnd(), MONITOR_DEFAULTTONEAREST);
  if (!monitor || !GetMonitorInfoW(monitor, &monitor_info)) return;
  runtime::PanelSpec spec;
  spec.owner_id = widget_id;
  spec.panel_key = "weather";
  spec.owner_hwnd = window->hwnd();
  spec.anchor = window->window_rect();
  spec.work_area = monitor_info.rcWork;
  spec.dpi = GetDpiForWindow(window->hwnd());
  spec.width_px = std::min<int>(monitor_info.rcWork.right - monitor_info.rcWork.left, MulDiv(1048, static_cast<int>(spec.dpi), 96));
  spec.height_px = std::min<int>(monitor_info.rcWork.bottom - monitor_info.rcWork.top, MulDiv(760, static_cast<int>(spec.dpi), 96));
  data::WeatherRequest request;
  request.latitude = widget->weather_latitude;
  request.longitude = widget->weather_longitude;
  request.location = widget->weather_location;
  request.unit = widget->weather_unit;
  request.refresh_minutes = widget->weather_refresh_minutes;
  const std::string accent = settings_.ui_accent;
  auto factory = [this, request, theme, accent, widget_id, child_route] {
    auto panel = std::make_unique<WeatherPanel>(
        weather_provider_.get(), request, theme, accent, options_.data_dir / L"weather-cities.json",
        [this, widget_id, child_route](const data::WeatherRequest& updated) {
          const config::Widget* current = config_.FindWidget(widget_id);
          if (!current) return false;
          config::Widget copy = *current;
          if (!child_route.empty()) {
            config::Widget current_child;
            std::string resolved;
            if (!widget::ResolveContainerChild(*current, child_route, &current_child, &resolved,
                                               nullptr)) return false;
            json::Document settings;
            if (!json::Document::Parse(current_child.settings_json, json::Limits{}, &settings,
                                       nullptr)) return false;
            cJSON* root = settings.root();
            const auto set_number = [root](const char* name, double value) {
              cJSON_DeleteItemFromObjectCaseSensitive(root, name);
              cJSON_AddNumberToObject(root, name, value);
            };
            const auto set_text = [root](const char* name, const std::string& value) {
              cJSON_DeleteItemFromObjectCaseSensitive(root, name);
              cJSON_AddStringToObject(root, name, value.c_str());
            };
            set_number("latitude", updated.latitude);
            set_number("longitude", updated.longitude);
            set_number("refresh_minutes", updated.refresh_minutes);
            set_text("unit", updated.unit);
            set_text("location", updated.location);
            current_child.settings_json = json::PrintUnformatted(root);
            std::string error;
            if (!widget::PersistContainerChild(&copy, current_child, &error)) return false;
            return ApplyWidget(copy, &error);
          }
          copy.weather_latitude = updated.latitude;
          copy.weather_longitude = updated.longitude;
          copy.weather_location = updated.location;
          copy.weather_unit = updated.unit;
          copy.weather_refresh_minutes = updated.refresh_minutes;
          std::string error;
          if (!ApplyWidget(copy, &error)) {
            LogWarn("weather.panel.save_failed", {{"error", error}});
            return false;
          }
          return true;
        });
    // 按组件实例编号，同城也保留独立行。
    for (const auto& entry : config_.widgets) {
      if (entry.type != config::WidgetType::kWeather) continue;
      if (entry.id == widget_id) panel->origin = static_cast<int>(panel->cards.size());
      auto city = request;
      city.location = entry.weather_location;
      city.latitude = entry.weather_latitude;
      city.longitude = entry.weather_longitude;
      city.unit = entry.weather_unit;
      city.refresh_minutes = entry.weather_refresh_minutes;
      panel->cards.push_back(city);
    }
    if (!child_route.empty() || panel->cards.empty()) {
      panel->origin = static_cast<int>(panel->cards.size());
      panel->cards.push_back(request);
    }
    panel->active = panel->origin;
    // 拖放在目标显示器上一次性提交新卡与城市，避免写入中间默认城市。
    panel->create_card = [this](const data::WeatherRequest& city, POINT pt) {
      if (config_.widgets.size()>=64) return false;
      const auto monitors=window::EnumerateMonitors();
      for (const auto& monitor:monitors) {
        if (!PtInRect(&monitor.work,pt)) continue;
        auto card=MakeNewWidget(config::WidgetType::kWeather);
        card.weather_latitude=city.latitude;
        card.weather_longitude=city.longitude;
        card.weather_location=city.location;
        card.weather_unit=city.unit;
        card.weather_refresh_minutes=city.refresh_minutes;
        auto screen=layout_service::ScreenIdFor(monitor);
        layout::Placement placement;
        std::string failure;
        if (!layout_service::FirstFitFor(config_,screen,"main",widget::DefaultSpan(card.type),
                                         card.id,&placement,&failure)) return false;
        auto candidate=config_;
        candidate.widgets.push_back(card);
        if (!ApplyCandidatePlacement(&candidate,card.id,screen,"main",placement,&failure) ||
            !CommitConfig(candidate,&failure)) return false;
        ApplyConfigDiff(config_);
        NotifyContentChanged();
        return true;
      }
      return false;
    };
    weather_panel_ = panel.get();
    return panel;
  };
  std::string error;
  if (!panel_service_->Toggle(spec, factory, &error)) {
    weather_panel_ = nullptr;
    LogWarn("weather.panel.open_failed", {{"error", error}});
  } else {
    RequestWeatherFor(*widget, false);
    LogInfo("weather.panel.toggle", {{"widget", widget_id}});
  }
}

void App::RepositionPanelsForWidget(const std::string& widget_id, const RECT& rect) {
  if (panel_service_) panel_service_->RepositionOwner(widget_id, rect);
}

bool App::AddTaskForDate(HWND owner, const std::string& date,
                         const std::string& preferred_list_id,
                         std::string* chosen_list_id) {
  if (content_.lists().empty()) {
    std::string created;
    if (!PromptCreateList(owner, &created)) return false;
  }
  std::vector<InputField> fields;
  fields.push_back({Utf8ToUtf16(i18n::T(i18n::S::kTodoTaskTitle)), L"", false, {}});
  fields.push_back({Utf8ToUtf16(i18n::T(i18n::S::kTodoDueDate)), Utf8ToUtf16(date), false, {}});
  std::vector<std::wstring> list_names;
  std::wstring preferred_name;
  for (const auto& list : content_.lists()) {
    list_names.push_back(Utf8ToUtf16(ListLabel(list)));
    if (list.id == preferred_list_id) preferred_name = Utf8ToUtf16(ListLabel(list));
  }
  if (preferred_name.empty()) preferred_name = list_names.front();
  fields.push_back({Utf8ToUtf16(i18n::T(i18n::S::kPropTodoList)), preferred_name, false, list_names});
  if (!ShowInputDialog(owner, Utf8ToUtf16(i18n::T(i18n::S::kDlgNewTaskTitle)), &fields)) return false;
  const std::string title = Utf16ToUtf8(fields[0].value);
  const std::string due = TrimAscii(Utf16ToUtf8(fields[1].value));
  if (title.empty()) {
    ShowAlert(owner, Utf8ToUtf16(i18n::T(i18n::S::kDlgNameEmpty)).c_str(),
                Utf8ToUtf16(i18n::T(i18n::S::kDlgErrorTitle)).c_str(), MB_OK | MB_ICONWARNING);
    return false;
  }
  if (!due.empty()) {
    calendar::Date parsed;
    if (!calendar::ParseDate(due, &parsed)) {
      ShowAlert(owner, Utf8ToUtf16(i18n::T(i18n::S::kDlgInvalidDate)).c_str(),
                  Utf8ToUtf16(i18n::T(i18n::S::kDlgErrorTitle)).c_str(), MB_OK | MB_ICONWARNING);
      return false;
    }
  }
  std::string list_id = content_.DefaultListId();
  const std::wstring chosen = fields[2].value;
  for (const auto& list : content_.lists()) {
    if (Utf8ToUtf16(ListLabel(list)) == chosen) {
      list_id = list.id;
      break;
    }
  }
  std::string task_id;
  const content::Result result = content_.CreateTask(list_id, title, due, &task_id);
  if (!result.ok() && !result.save_failed()) {
    ShowContentSaveError(result);
    return false;
  }
  if (result.save_failed()) ShowContentSaveError(result);
  if (chosen_list_id) *chosen_list_id = list_id;
  NotifyContentChanged();
  return true;
}

bool App::AddTaskForList(HWND owner, const std::string& list_id,
                         const std::string& widget_id) {
  std::string target_list = list_id;
  const bool target_valid = !target_list.empty() && content_.FindList(target_list) != nullptr;
  std::vector<InputField> fields;
  fields.push_back({Utf8ToUtf16(i18n::T(i18n::S::kTodoTaskTitle)), L"", false, {}});
  fields.push_back({Utf8ToUtf16(i18n::T(i18n::S::kTodoDueDate)), L"", false, {}});
  std::wstring chosen_list_name;
  const bool choose_list = !target_valid && !content_.lists().empty();
  if (!target_valid) {
    if (content_.lists().empty()) {
      if (!PromptCreateList(owner, &target_list)) return false;
    } else {
      std::vector<std::wstring> names;
      for (const auto& list : content_.lists()) names.push_back(Utf8ToUtf16(ListLabel(list)));
      names.push_back(Utf8ToUtf16(i18n::T(i18n::S::kTodoCreateNewList)));
      fields.push_back({Utf8ToUtf16(i18n::T(i18n::S::kPropTodoList)), names.front(), false, names});
    }
  }
  if (!ShowInputDialog(owner, Utf8ToUtf16(i18n::T(i18n::S::kDlgNewTaskTitle)), &fields)) return false;
  const std::string title = Utf16ToUtf8(fields[0].value);
  const std::string due = TrimAscii(Utf16ToUtf8(fields[1].value));
  if (title.empty()) {
    ShowAlert(owner, Utf8ToUtf16(i18n::T(i18n::S::kDlgNameEmpty)).c_str(),
                Utf8ToUtf16(i18n::T(i18n::S::kDlgErrorTitle)).c_str(), MB_OK | MB_ICONWARNING);
    return false;
  }
  if (!due.empty()) {
    calendar::Date parsed;
    if (!calendar::ParseDate(due, &parsed)) {
      ShowAlert(owner, Utf8ToUtf16(i18n::T(i18n::S::kDlgInvalidDate)).c_str(),
                  Utf8ToUtf16(i18n::T(i18n::S::kDlgErrorTitle)).c_str(), MB_OK | MB_ICONWARNING);
      return false;
    }
  }
  if (choose_list) {
    chosen_list_name = fields[2].value;
    if (chosen_list_name == Utf8ToUtf16(i18n::T(i18n::S::kTodoCreateNewList))) {
      if (!PromptCreateList(owner, &target_list)) return false;
    } else {
      for (const auto& list : content_.lists()) {
        if (Utf8ToUtf16(ListLabel(list)) == chosen_list_name) {
          target_list = list.id;
          break;
        }
      }
    }
  }
  if (target_list.empty() || !content_.FindList(target_list)) {
    ShowAlert(owner, Utf8ToUtf16(i18n::T(i18n::S::kTodoNoLists)).c_str(),
                Utf8ToUtf16(i18n::T(i18n::S::kDlgInfoTitle)).c_str(), MB_OK | MB_ICONINFORMATION);
    return false;
  }
  std::string task_id;
  content::Result result = content_.CreateTask(target_list, title, due, &task_id);
  if (!result.ok() && !result.save_failed()) {
    ShowContentSaveError(result);
    return false;
  }
  if (result.save_failed()) ShowContentSaveError(result);
  if (!widget_id.empty()) {
    const config::Widget* widget = config_.FindWidget(widget_id);
    if (widget && widget->type == config::WidgetType::kTodo &&
        widget->list_id != target_list) {
      config::Widget updated = *widget;
      updated.list_id = target_list;
      std::string error;
      if (!ApplyWidget(updated, &error)) LogWarn("todo.bind_failed", {{"error", error}});
    }
  }
  NotifyContentChanged();
  return true;
}

void App::ShowContentSaveError(const content::Result& result) {
  if (result.ok()) return;
  const std::string message =
      i18n::F(i18n::S::kErrSaveContent, result.message.empty() ? "write failed" : result.message);
  ShowAlert(nullptr, Utf8ToUtf16(message.c_str()).c_str(),
              Utf8ToUtf16(i18n::T(i18n::S::kDlgErrorTitle)).c_str(), MB_OK | MB_ICONWARNING);
  if (management_) management_->OnContentChanged();
}

}  // namespace dw::app
