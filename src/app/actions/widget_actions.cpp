// 组件命中、内容命令和宿主操作分发。在宿主 UI 线程执行，状态归 App 所有。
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
#include "workspace/tools/color_picker.h"
#include "workspace/schedule/course_window.h"
#include "workspace/schedule/todo_panel.h"
#include "workspace/weather/weather_panel.h"
#include "widget/content_labels.h"
#include "ui/menu.h"
#include <shellapi.h>

namespace dw::app {
bool App::OnWidgetHit(window::WidgetWindow* window, double x, double y) {
  if (!window || edit_mode_) return false;
  const config::Widget* widget = config_.FindWidget(window->config().id);
  if (!widget) return false;
  // 功能：鼠标使用最后一次成功呈现的操作区域，避免更新中的数据改变目标。
  const std::string visible_action = window->SceneActionAt(x, y);
  // 按释放点配对，拖动、编辑和卡内按钮不参与双击。
  using Type = config::WidgetType;
  const bool weather = visible_action.ends_with("weather.details");
  const auto todo_action = TodoCardAction(visible_action);
  const bool todo = todo_action == "todo.details" || todo_action == "todo.open" ||
                    todo_action.starts_with("todo.edit:");
  const bool passive = widget->type==Type::kData || widget->type==Type::kTimetable || todo || visible_action.empty() || weather || visible_action == "schedule.manage" ||
      visible_action == "date.open" || visible_action.starts_with("cal.select:");
  const auto type = widget->type;
  if(visible_action=="monitor.refresh"){HandleWidgetAction(window,visible_action);last_card_target_.clear();return true;}
  if (passive && (type==Type::kTimetable || todo || weather || type == Type::kWeather || type == Type::kClock ||
      type == Type::kAnalogClock || type == Type::kCalendar || type == Type::kDate ||
      type == Type::kSchedule || type == Type::kStopwatch || type == Type::kPomodoro ||
      type == Type::kCountdown || type == Type::kData || type == Type::kBattery)) {
    const auto target = widget->id + "/" + visible_action;
    const DWORD now = GetTickCount();
    POINT pt{static_cast<LONG>(x * GetDpiForWindow(window->hwnd()) / 96.0),
             static_cast<LONG>(y * GetDpiForWindow(window->hwnd()) / 96.0)};
    ClientToScreen(window->hwnd(), &pt);
    const bool twice = target == last_card_target_ && now - last_card_click_ <= GetDoubleClickTime() &&
        std::abs(pt.x-last_card_position_.x)*2 <= GetSystemMetrics(SM_CXDOUBLECLK) &&
        std::abs(pt.y-last_card_position_.y)*2 <= GetSystemMetrics(SM_CYDOUBLECLK);
    last_card_target_ = twice ? "" : target;
    last_card_position_ = pt;
    last_card_click_ = now;
    if (todo) {
      // 图标在第一次松手打开，第二击只结束配对。标题和任务文字等到第二次松手。
      if (twice != (todo_action == "todo.open")) HandleWidgetAction(window, visible_action);
      return true;
    }
    if (twice) {
      if (type == Type::kTimetable) OpenWorkspace(9);
      else if (weather || type == Type::kWeather) ToggleWeatherPanel(widget->id, type == Type::kWeather ? "" : visible_action);
      else if (type == Type::kDate || type == Type::kCalendar || type == Type::kSchedule)
        OpenWorkspace(1,visible_action.starts_with("cal.select:")?visible_action.substr(11):"");
      else if (type == Type::kData || type == Type::kBattery) OpenMonitor();
      else OpenWorkspace(4, type == Type::kStopwatch ? "stopwatch" : type == Type::kPomodoro ?
                         "focus" : type == Type::kCountdown ? "timer" : "world");
      return true;
    }
    if (!visible_action.starts_with("cal.select:")) return true;
  } else last_card_target_.clear();
  if (!visible_action.empty()) {
    LogDebug("widget.hit", {{"widget", widget->id}, {"action", visible_action}});
    HandleWidgetAction(window, visible_action);
    return true;
  }
  if (widget::Handles(widget->type) || UsesDirectWidgetControls(widget->type)) return false;
  if (widget->span_columns <= 2 && widget->span_rows <= 2 &&
      widget->type != config::WidgetType::kRect) {
    POINT point{static_cast<LONG>(x * GetDpiForWindow(window->hwnd()) / 96.0),
                static_cast<LONG>(y * GetDpiForWindow(window->hwnd()) / 96.0)};
    ClientToScreen(window->hwnd(), &point);
    ShowWidgetContextMenu(window->hwnd(), widget->id, point);
    return true;
  }
  CalendarView view;
  if (widget->type == config::WidgetType::kCalendar) view = CalendarViewFor(widget->id);
  std::string action;
  if (!HitTestWidget(*widget, config_.theme, content_, settings_, view, x, y, &action)) {
    LogDebug("widget.hit.miss", {{"widget", widget->id}, {"x", FormatDouble(x)},
                                 {"y", FormatDouble(y)}});
    return false;
  }
  if (action.empty()) return false;
  LogDebug("widget.hit", {{"widget", widget->id}, {"action", action}});
  HandleWidgetAction(window, action);
  return true;
}

void App::HandleWidgetAction(window::WidgetWindow* window, const std::string& action) {
  if (!window) return;
  const std::string widget_id = window->config().id;
  if(action=="monitor.refresh"){
    if(window->config().span_columns==2 || window->config().span_rows==4)window->NextMonitorPage();
    else if(data_service_)data_service_->RequestSample();
    return;
  }
  if(action=="calc.open" && window->config().type==config::WidgetType::kCalculator) {OpenCalculator(window->config());return;}
  if(action=="usage.open") {OpenManagerWindow(9);return;}
  if (action.starts_with("atlas.") && window->config().type==config::WidgetType::kMap) {
    if (action=="atlas.open") OpenAtlas(true, widget_id);
    else {
      atlas::Change(atlas::Model().maps[widget_id],action);
      atlas::Save();
      atlas::Request(window->config());
      window->RequestRender(0);
    }
    return;
  }
  if (action.starts_with("quote:") && window->config().type==config::WidgetType::kStocks) {
    OpenAtlas(false,widget_id,action.substr(6));
    return;
  }
  if (action.rfind("metric:", 0) == 0 && window->config().type == config::WidgetType::kData) {
    data::Key key{};
    if (!data::ParseKey(action.substr(7), &key)) return;
    const auto snapshot = data_snapshot_;
    const auto* current = snapshot ? snapshot->Get(key) : nullptr;
    const auto format = [&](double v) {
      auto value = *current;
      value.value = v;
      return Utf8ToUtf16(FormatDataValue(value, key));
    };
    [[maybe_unused]] const bool zh = i18n::CurrentLocale() == i18n::Locale::kZhCN;
    std::vector<ui::MenuItem> rows;
    rows.push_back({Utf8ToUtf16(DataLabel(key)), current && current->valid ? format(current->value) : L"—", 1});
    if (current && current->valid && snapshot->history.count(key)) {
      const auto& samples = snapshot->history.at(key);
      if (!samples.empty()) {
        const auto [low, high] = std::minmax_element(samples.begin(), samples.end());
        rows.push_back({i18n::TW(i18n::S::kUiRecentLow), format(*low), 2});
        rows.push_back({i18n::TW(i18n::S::kUiRecentHigh), format(*high), 3});
      }
    }
    POINT point{};
    GetCursorPos(&point);
    ui::PopupMenu menu;
    menu.Show(nullptr, point, std::move(rows), !WidgetUsesLightTheme(), true);
    return;
  }
  if (SharedTimerAction(widget_id, action)) return;
  if(action=="timetable.open")return OpenWorkspace(9);
  if (action == "schedule.manage" || action == "date.open") return OpenWorkspace(1);
  if (action == "launch.configure") {
    OpenManagerForWidget(widget_id);
    if (management_) management_->FocusContentTab();
    return;
  }
  // 0.2.0 组件：先应用进程内状态转换（计时/游戏/习惯等），再处理系统动作。
  if (const config::Widget* current = config_.FindWidget(widget_id)) {
    if (widget::Handles(current->type)) {
      config::Widget updated = *current;
      std::string state_error;
      if (widget::ApplyStateAction(&updated, action, &state_error)) {
        std::string apply_error;
        if (!ApplyWidget(updated, &apply_error)) {
          ShowAlert(window->hwnd(), Utf8ToUtf16(apply_error.c_str()).c_str(),
                      Utf8ToUtf16(i18n::T(i18n::S::kDlgErrorTitle)).c_str(), MB_OK | MB_ICONWARNING);
        }
        return;
      }
      if (widget::IsHostAction(action)) {
        std::string host_error;
        if (!HandleWidgetHostAction(window, action, &host_error) && !host_error.empty()) {
          ShowAlert(window->hwnd(), Utf8ToUtf16(host_error.c_str()).c_str(),
                      Utf8ToUtf16(i18n::T(i18n::S::kDlgErrorTitle)).c_str(), MB_OK | MB_ICONWARNING);
        }
        return;
      }
    }
  }
  // 独立卡片与容器子项使用与绘制时一致的清单。只给独立卡片回写新建清单绑定。
  const auto todo_command = [&](const config::Widget& card, const std::string& command) {
    if (card.type != config::WidgetType::kTodo) return false;
    const auto* list = content_.FindList(card.list_id);
    if (!list) list = content_.DefaultList();
    const std::string list_id = list ? list->id : std::string{};
    if (command == "todo.details" || command == "todo.open") {
      OpenWorkspace(2, list_id);
    } else if (command == "todo.add") {
      AddTaskForList(window->hwnd(), list_id, window->config().type == config::WidgetType::kTodo ? widget_id : "");
    } else if (command.starts_with("todo.edit:")) {
      const auto* task = content_.FindTask(command.substr(10));
      if (list && task && task->list_id == list_id) EditAgenda("task:" + task->id, {}, true);
    } else return false;
    return true;
  };
  // 容器子项：服务/系统/打开/媒体动作需要宿主执行，不能只改子项 settings。
  if (const config::Widget* current = config_.FindWidget(widget_id)) {
    if (todo_command(*current, action)) return;
    if (action.rfind("stack.child:", 0) == 0 ||
        action.rfind("group.child:", 0) == 0) {
      config::Widget child;
      std::string child_action;
      std::string resolve_error;
      if (!widget::ResolveContainerChild(*current, action, &child, &child_action,
                                         &resolve_error)) {
        ShowAlert(window->hwnd(), Utf8ToUtf16(resolve_error.c_str()).c_str(),
                    Utf8ToUtf16(i18n::T(i18n::S::kDlgErrorTitle)).c_str(), MB_OK | MB_ICONWARNING);
        return;
      }
      if(child.type==config::WidgetType::kNote) {
        if(child_action=="note.edit" && !child.note_id.empty()) OpenNote(child.note_id,child.content_readonly);
        else if(child_action.starts_with("note.open:") && child.recent_notes) OpenNote(child_action.substr(10),child.content_readonly);
        return;
      }
      if (child.type == config::WidgetType::kWeather) {
        if (child_action == "weather.details") ToggleWeatherPanel(widget_id, action);
        if (child_action == "weather.refresh") RequestWeatherFor(child, true);
        return;
      }
      if (child.type == config::WidgetType::kTodo) {
        if (todo_command(child, child_action)) return;
        const content::TaskList* list = content_.FindList(child.list_id);
        if (!list) list = content_.DefaultList();
        if (StartsWith(child_action, "todo.toggle:") || StartsWith(child_action, "todo.up:") ||
            StartsWith(child_action, "todo.down:")) {
          const auto* task = content_.FindTask(child_action.substr(child_action.find(':') + 1));
          if (list && task && task->list_id == list->id) HandleWidgetAction(window, child_action);
          return;
        }
      }
      if (widget::IsHostAction(child_action)) {
        std::string host_error;
        if (!HandleWidgetHostAction(window, child_action, &host_error, &child,
                                    current->id) &&
            !host_error.empty()) {
          ShowAlert(window->hwnd(), Utf8ToUtf16(host_error.c_str()).c_str(),
                      Utf8ToUtf16(i18n::T(i18n::S::kDlgErrorTitle)).c_str(), MB_OK | MB_ICONWARNING);
        }
      } else {
        ShowAlert(window->hwnd(), i18n::TW(i18n::S::kAppUnsupportedChildAction),
                    Utf8ToUtf16(i18n::T(i18n::S::kDlgErrorTitle)).c_str(), MB_OK | MB_ICONWARNING);
      }
      return;
    }
  }
  if (action == "countdown.reset") {
    std::string error;
    if (!ApplyCountdownReset(widget_id, &error)) {
      ShowAlert(window->hwnd(), Utf8ToUtf16(error.c_str()).c_str(),
                  Utf8ToUtf16(i18n::T(i18n::S::kDlgErrorTitle)).c_str(), MB_OK | MB_ICONWARNING);
    }
    return;
  }
  if (action.rfind("pomodoro.", 0) == 0) {
    std::string error;
    const std::string name = action.substr(std::string("pomodoro.").size());
    if (!ApplyPomodoroAction(widget_id, name, &error)) {
      ShowAlert(window->hwnd(), Utf8ToUtf16(error.c_str()).c_str(),
                  Utf8ToUtf16(i18n::T(i18n::S::kDlgErrorTitle)).c_str(), MB_OK | MB_ICONWARNING);
    }
    return;
  }
  if (action.rfind("launch:", 0) == 0) {
    const std::string item_id = action.substr(std::string("launch:").size());
    std::string error;
    if (!LaunchShortcut(widget_id, item_id, &error)) {
      ShowAlert(window->hwnd(), Utf8ToUtf16(error.c_str()).c_str(),
                  Utf8ToUtf16(i18n::T(i18n::S::kDlgErrorTitle)).c_str(), MB_OK | MB_ICONWARNING);
    }
    return;
  }
  if (action.rfind("note.open:", 0) == 0) {
    const auto* w = config_.FindWidget(widget_id);
    if (w && w->recent_notes && content_.FindNote(action.substr(10)))
      OpenNote(action.substr(10), w->content_readonly);
    return;
  }
  if (action == "note.edit") {
    const config::Widget* widget = config_.FindWidget(widget_id);
    if (widget && !widget->note_id.empty()) {
      OpenNote(widget->note_id, widget->content_readonly);
    }
    return;
  }
  if (action.rfind("todo.toggle:", 0) == 0) {
    const std::string task_id = action.substr(std::string("todo.toggle:").size());
    const content::Task* task = content_.FindTask(task_id);
    if (!task) return;
    const content::Result result = content_.SetTaskDone(task_id, !task->done);
    if (result.ok()) {
      NotifyContentChanged();
    } else {
      ShowContentSaveError(result);
    }
    return;
  }
  if (action.rfind("todo.up:", 0) == 0 || action.rfind("todo.down:", 0) == 0) {
    const bool up = action.rfind("todo.up:", 0) == 0;
    const std::string prefix = up ? "todo.up:" : "todo.down:";
    const std::string task_id = action.substr(prefix.size());
    const content::Result result = content_.MoveTask(task_id, up ? -1 : 1);
    if (result.ok()) {
      NotifyContentChanged();
    } else {
      ShowContentSaveError(result);
    }
    return;
  }
  if (action == "todo.toggle_hide") {
    config::Widget widget = window->config();
    widget.hide_done = !widget.hide_done;
    std::string error;
    if (!ApplyWidget(widget, &error)) ShowContentSaveError({content::ResultCode::kSaveFailed,
                                                            error});
    return;
  }
  if (action == "weather.details") {
    ToggleWeatherPanel(widget_id);
    return;
  }
  if (action == "weather.refresh") {
    const config::Widget* widget = config_.FindWidget(widget_id);
    if (widget) RequestWeatherFor(*widget, true);
    return;
  }
  if (action == "cal.prev" || action == "cal.next" || action == "cal.today" ||
      action.rfind("cal.select:", 0) == 0 || action == "cal.add") {
    CalendarView& view = CalendarViewFor(widget_id);
    const calendar::Date today = calendar::TodayLocal();
    if (action == "cal.prev") {
      const calendar::Date first = calendar::FirstOfMonth(view.year, view.month);
      const calendar::Date target = calendar::AddMonths(first, -1);
      view.year = target.year;
      view.month = target.month;
      view.selected = calendar::AddMonths(view.selected, -1);
      if (!view.selected.valid()) view.selected = target;
      view.follow_today = false;
    } else if (action == "cal.next") {
      const calendar::Date first = calendar::FirstOfMonth(view.year, view.month);
      const calendar::Date target = calendar::AddMonths(first, 1);
      view.year = target.year;
      view.month = target.month;
      view.selected = calendar::AddMonths(view.selected, 1);
      if (!view.selected.valid()) view.selected = target;
      view.follow_today = false;
    } else if (action == "cal.today") {
      view.year = today.year;
      view.month = today.month;
      view.selected = today;
      view.follow_today = true;
    } else if (action == "cal.add") {
      const config::Widget* widget = config_.FindWidget(widget_id);
      std::string preferred = content_.DefaultListId();
      auto choice = calendar_list_choice_.find(widget_id);
      if (choice != calendar_list_choice_.end() && content_.FindList(choice->second)) {
        preferred = choice->second;
      }
      (void)widget;
      std::string chosen;
      if (AddTaskForDate(window->hwnd(), calendar::FormatDate(view.selected), preferred,
                         &chosen) &&
          !chosen.empty()) {
        calendar_list_choice_[widget_id] = chosen;
      }
      return;
    } else {
      const std::string date = action.substr(std::string("cal.select:").size());
      calendar::Date parsed;
      if (!calendar::ParseDate(date, &parsed)) return;
      view.selected = parsed;
      view.year = parsed.year;
      view.month = parsed.month;
      view.follow_today = false;
    }
    window->RequestRender(0);
    return;
  }
  if (action == "menu") {
    POINT point{};
    GetCursorPos(&point);
    ShowWidgetContextMenu(window->hwnd(), widget_id, point);
    return;
  }
  LogInfo("widget.action", {{"widget", widget_id}, {"action", action}});
}

bool App::PromptCreateList(HWND owner, std::string* list_id) {
  if (!list_id) return false;
  std::vector<InputField> fields;
  fields.push_back({Utf8ToUtf16(i18n::T(i18n::S::kPropTodoList)),
                    Utf8ToUtf16(i18n::T(i18n::S::kTodoDefaultList)), false, {}});
  if (!ShowInputDialog(owner, Utf8ToUtf16(i18n::T(i18n::S::kTodoCreateList)), &fields)) return false;
  const std::string name = TrimAscii(Utf16ToUtf8(fields[0].value));
  if (name.empty()) {
    ShowAlert(owner, Utf8ToUtf16(i18n::T(i18n::S::kDlgNameEmpty)).c_str(),
                Utf8ToUtf16(i18n::T(i18n::S::kDlgErrorTitle)).c_str(), MB_OK | MB_ICONWARNING);
    return false;
  }
  std::string created;
  const content::Result result = content_.CreateList(name, &created);
  if (!result.ok() && !result.save_failed()) {
    ShowAlert(owner, Utf8ToUtf16(i18n::F(i18n::S::kTodoCreateListFailed, result.message).c_str()).c_str(),
                Utf8ToUtf16(i18n::T(i18n::S::kDlgErrorTitle)).c_str(), MB_OK | MB_ICONERROR);
    return false;
  }
  if (result.save_failed()) ShowContentSaveError(result);
  *list_id = created;
  NotifyContentChanged();
  return true;
}

bool App::OpenTarget(const std::string& target, std::string* error) {
  if (target.empty() || target.size() > 4096) {
    if (error) *error = "target is empty or too long";
    return false;
  }
  for (char c : target) {
    if (static_cast<unsigned char>(c) < 0x20) {
      if (error) *error = "target contains control characters";
      return false;
    }
  }
  const std::string lowered = ToLowerAscii(target);
  const size_t scheme = lowered.find("://");
  if (scheme != std::string::npos) {
    const std::string protocol = lowered.substr(0, scheme);
    if (protocol != "http" && protocol != "https" && protocol != "file") {
      if (error) *error = "unsupported URL scheme: " + protocol;
      return false;
    }
  } else if (lowered.rfind("javascript:", 0) == 0 || lowered.rfind("vbscript:", 0) == 0 ||
             lowered.rfind("data:", 0) == 0) {
    if (error) *error = "unsupported URL scheme";
    return false;
  }
  const std::wstring wide = Utf8ToUtf16(target);
  const HINSTANCE result =
      ShellExecuteW(nullptr, L"open", wide.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
  if (reinterpret_cast<INT_PTR>(result) <= 32) {
    if (error) *error = i18n::T(i18n::S::kCommonUnavailable);
    return false;
  }
  return true;
}

bool App::SetClipboardText(const std::string& text) {
  if (!OpenClipboard(message_window_)) return false;
  EmptyClipboard();
  const std::wstring wide = Utf8ToUtf16(text);
  const size_t bytes = (wide.size() + 1) * sizeof(wchar_t);
  HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes);
  bool ok = false;
  if (memory) {
    void* destination = GlobalLock(memory);
    if (destination) {
      std::memcpy(destination, wide.c_str(), bytes);
      GlobalUnlock(memory);
      if (SetClipboardData(CF_UNICODETEXT, memory)) {
        ok = true;
      } else {
        GlobalFree(memory);
      }
    } else {
      GlobalFree(memory);
    }
  }
  CloseClipboard();
  return ok;
}

bool App::HandleWidgetHostAction(window::WidgetWindow* window, const std::string& action,
                                 std::string* error, const config::Widget* child_context,
                                 const std::string& parent_id) {
  if (action == "game.expand" && window && !child_context) {
    return SetWidgetSpan(window->config().id, {4, 4}, error);
  }
  if (action.rfind("copy:", 0) == 0) {
    if (SetClipboardText(action.substr(5))) return true;
    if (error) *error = i18n::T(i18n::S::kCommonUnavailable);
    return false;
  }
  if (!window) return false;
  const config::Widget* current = child_context ? child_context
                                                : config_.FindWidget(window->config().id);
  if (!current) return false;
  const config::Widget* child_parent =
      child_context && !parent_id.empty() ? config_.FindWidget(parent_id) : nullptr;
  const widget::Settings settings(*current);
  const auto update_settings = [&](const std::function<void(cJSON*)>& mutate) {
    config::Widget updated = *current;
    json::Document document;
    std::string parse_error;
    if (!json::Document::Parse(updated.settings_json.empty() ? "{}" : updated.settings_json,
                               json::Limits{}, &document, &parse_error) ||
        !document.root() || !cJSON_IsObject(document.root())) {
      if (error) *error = parse_error;
      return false;
    }
    mutate(document.root());
    updated.settings_json = json::PrintUnformatted(document.root());
    if (child_parent) {
      config::Widget parent_copy = *child_parent;
      if (!widget::PersistContainerChild(&parent_copy, updated, error)) return false;
      std::string apply_error;
      if (!ApplyWidget(parent_copy, &apply_error)) {
        if (error) *error = apply_error;
        return false;
      }
      return true;
    }
    std::string apply_error;
    if (!ApplyWidget(updated, &apply_error)) {
      if (error) *error = apply_error;
      return false;
    }
    return true;
  };

  if (!action.empty() && action.rfind("ai.", 0) == 0) {
    return HandleAiAction(window, action, error);
  }
  if (action.rfind("open:", 0) == 0) {
    return OpenTarget(action.substr(5), error);
  }
  if (action == "links.manage") {
    OpenManagerWindow(0);
    if (management_) management_->FocusWidget(current->id);
    return true;
  }
  if (action == "conv.edit.from" || action == "conv.edit.to") {
    if (current->type != config::WidgetType::kConverter) return false;
    InputField value_field;
    const bool edit_source = action == "conv.edit.from";
    value_field.label = edit_source ? i18n::TW(i18n::S::kAppEnterSourceValue) : i18n::TW(i18n::S::kAppEnterTargetValue);
    if (edit_source) {
      char number[64] = {};
      std::snprintf(number, sizeof(number), "%.10g", settings.GetNumber("value", 1.0,
                                                                        -1e9, 1e9));
      value_field.value = Utf8ToUtf16(number);
    }
    std::vector<InputField> fields{std::move(value_field)};
    if (!ShowInputDialog(window->hwnd(), i18n::TW(i18n::S::kTypeConverter), &fields)) return true;
    config::Widget updated = *current;
    const std::string state_action =
        std::string(edit_source ? "conv.set-input:" : "conv.set-output:") +
        Utf16ToUtf8(fields.front().value);
    if (!widget::ApplyStateAction(&updated, state_action, error)) return false;
    if (child_parent) {
      config::Widget parent = *child_parent;
      if (!widget::PersistContainerChild(&parent, updated, error)) return false;
      std::string apply_error;
      if (!ApplyWidget(parent, &apply_error)) {
        if (error) *error = apply_error;
        return false;
      }
      return true;
    }
    std::string apply_error;
    if (!ApplyWidget(updated, &apply_error)) {
      if (error) *error = apply_error;
      return false;
    }
    return true;
  }
  if (action == "search.open") {
    InputField query_field;
    query_field.label = i18n::TW(i18n::S::kAppSearchRegisteredAppsFilesAnd);
    query_field.value = L"";
    // ShowInputDialog接收调用者持有的表单，取回用户输入后只搜索此组件登记的入口。
    std::vector<InputField> query_fields{std::move(query_field)};
    if (!ShowInputDialog(window->hwnd(), i18n::TW(i18n::S::kUiSearch), &query_fields)) return true;
    const std::wstring query = query_fields.front().value;
    json::Document document;
    std::vector<std::pair<std::wstring, std::string>> matches;
    if (json::Document::Parse(current->settings_json.empty() ? "{}" : current->settings_json,
                              json::Limits{}, &document, nullptr) && document.root()) {
      const cJSON* items = cJSON_GetObjectItemCaseSensitive(document.root(), "items");
      if (items && cJSON_IsArray(items)) {
        const int count = std::min(cJSON_GetArraySize(items), 64);
        for (int i = 0; i < count; ++i) {
          const cJSON* item = cJSON_GetArrayItem(items, i);
          const cJSON* label = item ? cJSON_GetObjectItemCaseSensitive(item, "label") : nullptr;
          const cJSON* link = item ? cJSON_GetObjectItemCaseSensitive(item, "target") : nullptr;
          if (!cJSON_IsString(label) || !label->valuestring ||
              !cJSON_IsString(link) || !link->valuestring || !*link->valuestring) {
            continue;
          }
          const std::wstring wide_label = Utf8ToUtf16(label->valuestring);
          bool matched = query.empty();
          if (!matched && query.size() <= wide_label.size()) {
            for (size_t offset = 0; offset + query.size() <= wide_label.size(); ++offset) {
              if (CompareStringOrdinal(wide_label.data() + offset,
                                       static_cast<int>(query.size()), query.data(),
                                       static_cast<int>(query.size()), TRUE) == CSTR_EQUAL) {
                matched = true;
                break;
              }
            }
          }
          if (matched) {
            matches.emplace_back(wide_label, link->valuestring);
          }
        }
      }
    }
    if (matches.empty()) {
      ShowAlert(window->hwnd(), i18n::TW(i18n::S::kAppNoMatchesAddAppsFiles),
                  i18n::TW(i18n::S::kUiSearch), MB_OK | MB_ICONINFORMATION);
      return true;
    }
    std::string target;
    if (matches.size() == 1) {
      target = matches.front().second;
    } else {
      InputField result_field;
      result_field.label = i18n::TW(i18n::S::kAppChooseAnItem);
      for (const auto& match : matches) {
        result_field.choices.push_back(match.first + L" — " + Utf8ToUtf16(match.second));
      }
      result_field.value = result_field.choices.front();
      std::vector<InputField> result_fields{std::move(result_field)};
      if (!ShowInputDialog(window->hwnd(), i18n::TW(i18n::S::kAppSearchResults), &result_fields)) return true;
      const auto selected = std::find_if(matches.begin(), matches.end(), [&](const auto& match) {
        return (match.first + L" — " + Utf8ToUtf16(match.second)) ==
               result_fields.front().value;
      });
      if (selected == matches.end()) return false;
      target = selected->second;
    }
    return OpenTarget(target, error);
  }
  if (action.rfind("links.open:", 0) == 0) {
    const int index = std::atoi(action.c_str() + 11);
    json::Document document;
    std::string parse_error;
    if (!json::Document::Parse(current->settings_json, json::Limits{}, &document,
                               &parse_error)) {
      if (error) *error = parse_error;
      return false;
    }
    const cJSON* items = cJSON_GetObjectItemCaseSensitive(document.root(), "items");
    const cJSON* item = items && cJSON_IsArray(items) ? cJSON_GetArrayItem(items, index) : nullptr;
    const cJSON* url = item ? cJSON_GetObjectItemCaseSensitive(item, "url") : nullptr;
    if (!url || !cJSON_IsString(url) || !url->valuestring) {
      if (error) *error = i18n::T(i18n::S::kCommonUnavailable);
      return false;
    }
    return OpenTarget(url->valuestring, error);
  }
  if (action == "color.copy") {
    const std::string hex = settings.GetString("last_hex", "#000000", 16);
    if (!SetClipboardText(hex)) {
      if (error) *error = i18n::T(i18n::S::kCommonUnavailable);
      return false;
    }
    return true;
  }
  if (action == "glass.reset") {
    config::Widget updated = *current;
    if (!widget::ResetSettings(&updated)) return false;
    std::string apply_error;
    if (!ApplyWidget(updated, &apply_error)) {
      if (error) *error = apply_error;
      return false;
    }
    return true;
  }
  if (action == "glass.mode") {
    return update_settings([](cJSON* root) {
      const cJSON* mode = cJSON_GetObjectItemCaseSensitive(root, "mode");
      const bool plain = mode && cJSON_IsString(mode) && mode->valuestring &&
                         std::string(mode->valuestring) == "plain";
      cJSON_DeleteItemFromObjectCaseSensitive(root, "mode");
      cJSON_AddStringToObject(root, "mode", plain ? "glass" : "plain");
    });
  }
  if (action == "slideshow.next" || action == "slideshow.prev") {
    const bool forward = action == "slideshow.next";
    return update_settings([forward](cJSON* root) {
      const cJSON* index = cJSON_GetObjectItemCaseSensitive(root, "index");
      int value = index && cJSON_IsNumber(index) ? static_cast<int>(index->valuedouble) : 0;
      value = std::max(0, value + (forward ? 1 : -1));
      cJSON_DeleteItemFromObjectCaseSensitive(root, "index");
      cJSON_AddNumberToObject(root, "index", value);
    });
  }
  // 媒体控制、AI 与文件夹打开由各自服务处理；未接入时静默忽略而不是伪造成功。
  if (HandleSystemAction(window, action, error, child_context)) return true;
  return false;
}

}  // namespace dw::app
