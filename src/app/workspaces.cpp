#include "app/app.h"

#include <algorithm>
#include <sstream>

#include "app/input_dialog.h"
#include "widget/registry.h"
#include "app/tray.h"
#include "widget/lunar.h"
#include "widget/widget_ui.h"
#include "common/path.h"
#include "common/json.h"
#include "cJSON.h"
#include "common/time_util.h"
#include "common/strings.h"

namespace dw::app {
namespace {
void Report(const std::string& message) {
  MessageBoxW(GetActiveWindow(), Utf8ToUtf16(message).c_str(), L"Desktop Widget", MB_ICONWARNING);
}

const std::vector<runtime::CityEntry> cities = {
    {"beijing", "China Standard Time", "北京", 39.90, 116.4, 0},
    {"tokyo", "Tokyo Standard Time", "东京", 35.68, 139.69, 1},
    {"london", "GMT Standard Time", "伦敦", 51.51, -0.13, 2},
    {"nyc", "Eastern Standard Time", "纽约", 40.71, -74.01, 3},
    {"paris", "Romance Standard Time", "巴黎", 48.86, 2.35, 4},
    {"sydney", "AUS Eastern Standard Time", "悉尼", -33.87, 151.21, 5},
    {"cupertino", "Pacific Standard Time", "库比提诺", 37.32, -122.03, 6},
    {"delhi", "India Standard Time", "新德里", 28.61, 77.21, 7},
    {"nepal", "Nepal Standard Time", "加德满都", 27.72, 85.32, 8}};
}  // namespace

void App::ImportSchedules() {
  const auto field = [](const cJSON* obj, const char* name) -> std::string {
    const auto* value = cJSON_GetObjectItemCaseSensitive(obj, name);
    return cJSON_IsString(value) ? value->valuestring : "";
  };
  auto visit = [&](auto&& self, const cJSON* root, const std::string& id, int depth) -> void {
    if (!root || depth > 8) return;
    const auto* children = cJSON_GetObjectItemCaseSensitive(root,"children");
    int index = 0;
    const cJSON* child;
    cJSON_ArrayForEach(child, children) {
      auto child_id = field(child, "id");
      if (child_id.empty()) child_id = id + ".child" + std::to_string(index);
      self(self,cJSON_GetObjectItemCaseSensitive(child,"settings"),child_id,depth+1);
      ++index;
    }
    const auto* events = cJSON_GetObjectItemCaseSensitive(root,"events");
    if (!cJSON_IsArray(events) || !cJSON_GetArraySize(events)) return;
    const auto source = "schedule-" + id;
    if (content_.calendar().FindCategory(source)) return;
    std::vector<content::Event> batch;
    const cJSON* item;
    cJSON_ArrayForEach(item, events) {
      auto date = field(item,"date"), start = field(item,"start"), end = field(item,"end");
      content::Event event;
      event.title = field(item, "title");
      calendar::Date day;
      if (!calendar::ParseDate(date,&day)) {
        LogWarn("schedule.invalid_date",{{"source",source}});
        return;
      }
      const auto next = calendar::FormatDate(calendar::AddDays(day,1));
      event.all_day = start.empty() && end.empty();
      event.start_local = event.all_day ? date : date + " " + start;
      if (event.all_day) event.end_local = next;
      else if (end.empty()) {
        int64_t stamp = 0;
        if (!ParseLocalDateTimeMs(event.start_local, &stamp)) return;
        event.end_local = FormatLocalDateTimeMs(stamp + 3600000, false);
        event.notes = "导入时暂按一小时计算，请核对结束时间。";
      } else {
        event.end_local = (end < start ? next : date) + " " + end;
        if (end < start) event.notes = "导入为跨日事件，请核对结束日期。";
      }
      batch.push_back(std::move(event));
    }
    auto result = content_.ImportSchedule(source,batch);
    if (!result.ok()) LogWarn("schedule.import",{{"source",source},{"error",result.message}});
  };
  for (const auto& w : config_.widgets) {
    if (w.type != config::WidgetType::kSchedule && !config::IsStack(w.type) &&
        w.type != config::WidgetType::kGroup) continue;
    json::Document doc;
    std::string error;
    if (json::Document::Parse(w.settings_json,json::Limits{},&doc,&error))
      visit(visit,doc.root(),w.id,0);
  }
}

void App::AddNoteCard(const std::string& id) {
  if (!content_.FindNote(id) || config_.widgets.size() >= 64) return Report("无法添加便签");
  POINT pt{};
  GetCursorPos(&pt);
  const auto monitors = window::EnumerateMonitors();
  const auto* monitor = window::MonitorForRect({pt.x,pt.y,pt.x+1,pt.y+1},monitors);
  if (!monitor) return;
  const auto screen = layout_service::ScreenIdFor(*monitor);
  auto card = MakeNewWidget(config::WidgetType::kNote);
  card.note_id = id;
  card.recent_notes = false;
  layout::Placement placement;
  std::string error;
  if (!layout_service::FirstFitFor(config_,screen,"main",widget::DefaultSpan(card.type),
                                   card.id,&placement,&error)) return Report(error);
  auto candidate = config_;
  candidate.widgets.push_back(card);
  if (!ApplyCandidatePlacement(&candidate,card.id,screen,"main",placement,&error) ||
      !CommitConfig(candidate,&error)) return Report(error);
  ApplyConfigDiff(config_);
  NotifyContentChanged();
}

void App::OpenWorkspace(int page, const std::string& id) {
  POINT pt{};
  GetCursorPos(&pt);
  const auto monitors = window::EnumerateMonitors();
  const auto* monitor = window::MonitorForRect({pt.x, pt.y, pt.x + 1, pt.y + 1}, monitors);
  if (!monitor) return;
  const auto& area = monitor->work;
  const UINT dpi = monitor->dpi;
  const LONG w = std::min<LONG>(area.right - area.left, MulDiv(page == 1 ? 936 : page == 4 ? 1047 : 1000, dpi, 96));
  const LONG h = std::min<LONG>(area.bottom - area.top, MulDiv(page == 1 ? 600 : page == 4 ? 831 : 660, dpi, 96));
  const LONG x = (area.left + area.right - w) / 2;
  const LONG y = (area.top + area.bottom - h) / 2;
  RECT rect{x, y, x+w, y+h};
  const auto tokens_path = path::ExecutableDirectory() / L"resources/design_tokens.json";
  static const auto tokens = [&] {
    auto t = ui::WorkspaceTokens::Defaults();
    std::string warning;
    if (!ui::LoadWorkspaceTokens(tokens_path, &t, &warning)) LogWarn("workspace.theme", {{"error", warning}});
    return t;
  }();
  ui::ThemePreference theme = ui::ThemePreference::kSystem;
  ui::ParseThemePreference(settings_.ui_theme, &theme);
  const auto& accent = settings_.ui_accent;
  std::string error;
  ui::Window* view = nullptr;
  if (page == 1) {
    if (!calendar_window_) {
      if (content_.calendar().categories.empty()) {
        content_.CreateCategory({"personal", "个人", "#33B5E5", "local"}, nullptr);
        content_.CreateCategory({"work", "工作", "#D451E6", "local"}, nullptr);
      }
      CalendarCallbacks cb;
      cb.on_changed = [this] { NotifyContentChanged(); };
      cb.on_open_item = [this](const auto& key) { EditAgenda(key, {}, key.starts_with("task:")); };
      cb.on_request_create = [this](auto date, bool) { EditAgenda({}, calendar::FormatDate(date), false); };
      cb.on_content_error = Report;
      calendar_window_ = std::make_unique<CalendarWindow>(&content_, &settings_, tokens, theme, accent, cb);
    }
    view = calendar_window_.get();
    calendar_window_->SetLunarProvider(widget::LunarLabel);
    if (!view->hwnd() && !calendar_window_->Show(nullptr, rect, dpi, &error)) return Report(error);
    calendar::Date date;
    if (calendar::ParseDate(id, &date)) calendar_window_->SetSelectedDate(date);
    calendar_window_->Refresh();
  } else if (page == 2) {
    if (!todo_window_) {
      TodoCallbacks cb;
      cb.on_changed = [this] { NotifyContentChanged(); };
      cb.on_request_create = [this](const auto& list) { EditAgenda({}, list, true); };
      cb.on_open_task = [this](const auto& key) { EditAgenda("task:" + key, {}, true); };
      cb.on_error = Report;
      todo_window_ = std::make_unique<TodoWindow>(&content_, &settings_, tokens, theme, accent, cb);
    }
    view = todo_window_.get();
    if (!view->hwnd() && !todo_window_->Show(nullptr, rect, dpi, &error)) return Report(error);
    if (!id.empty()) todo_window_->SetSmartList(TodoSmartList::kList, id);
    todo_window_->Refresh();
  } else if (page == 3) {
    if (!notes_window_) notes_window_ = std::make_unique<NotesWindow>(
        &content_, &settings_, tokens, theme, accent,
        [this](const auto&) { NotifyContentChanged(); }, [this](auto note) { AddNoteCard(note); });
    view = notes_window_.get();
    if (!view->hwnd() && !notes_window_->Show(nullptr, rect, dpi, tokens_path, &error)) return Report(error);
    notes_window_->Refresh();
    if (!id.empty()) notes_window_->SelectNote(id);
  } else {
    if (!clock_loaded_) return Report("无法读取时钟数据，原文件已保留");
    if (!clock_window_) clock_window_ = std::make_unique<ClockWindow>(
        &time_session_, cities, tokens, theme, accent, [this] { SaveClock(); });
    view = clock_window_.get();
    if (!view->hwnd() && !clock_window_->Show(nullptr, rect, dpi, &error)) return Report(error);
    if (id == "focus") clock_window_->SetTab(4);
    if (id == "stopwatch") clock_window_->SetTab(2);
    clock_window_->Refresh();
  }
  view->SetTheme(theme, accent);
  ShowWindow(view->hwnd(), IsIconic(view->hwnd()) ? SW_RESTORE : SW_SHOW);
  SetForegroundWindow(view->hwnd());
}

void App::EditAgenda(const std::string& key, const std::string& date, bool task) {
  const auto id = key.substr(0, key.find('@'));
  const auto today = calendar::TodayLocal();
  if (task) {
    content::Task value;
    if (!id.empty()) {
      auto* old = content_.FindTask(id.substr(5));
      if (!old) return;
      value = *old;
    } else {
      value.list_id = date;
      if (value.list_id.empty() && !content_.lists().empty()) value.list_id = content_.lists().front().id;
      if (value.list_id.empty() && !PromptCreateList(GetActiveWindow(), &value.list_id)) return;
      value.due_date = calendar::FormatDate(today);
    }
    std::vector<InputField> fields{{L"任务", Utf8ToUtf16(value.title)},
        {L"日期 YYYY-MM-DD", Utf8ToUtf16(value.due_date)}, {L"时间 HH:MM", Utf8ToUtf16(value.due_time)}};
    const std::vector<std::wstring> choices{L"无",L"到期时",L"提前 10 分钟",L"提前 30 分钟",L"提前 1 小时"};
    const int offsets[] = {-1,0,10,30,60};
    int option = 1;
    for (int i=0; i<5; ++i) if (offsets[i] == value.reminder_minutes) option = i;
    fields.push_back({L"定时提醒",choices[option],false,choices});
    const std::vector<std::wstring> levels{L"无", L"低", L"中", L"高"};
    fields.push_back({L"优先级", levels[value.details.priority], false, levels});
    InputField lists{L"清单", L""};
    std::vector<std::string> list_ids;
    for (const auto& list : content_.lists()) {
      list_ids.push_back(list.id);
      lists.choices.push_back(std::to_wstring(list_ids.size()) + L". " + Utf8ToUtf16(list.name));
      if (list.id == value.list_id) lists.value = lists.choices.back();
    }
    fields.push_back(lists);
    fields.push_back({L"备注", Utf8ToUtf16(value.details.notes), true});
    if (!ShowInputDialog(GetActiveWindow(), L"待办", &fields)) return;
    for (int i = 0; i < 4; ++i) if (levels[i] == fields[4].value) value.details.priority = i;
    for (size_t i = 0; i < list_ids.size(); ++i)
      if (lists.choices[i] == fields[5].value) value.list_id = list_ids[i];
    value.details.notes = Utf16ToUtf8(fields[6].value);
    for (int i=0; i<5; ++i) if (choices[i] == fields[3].value) value.reminder_minutes = offsets[i];
    auto title = fields[0].value;
    if (title.starts_with(L"明天 ") || title.starts_with(L"后天 ") || title.starts_with(L"今天 ")) {
      fields[1].value = Utf8ToUtf16(calendar::FormatDate(calendar::AddDays(today,
          title[0] == L'明' ? 1 : title[0] == L'后' ? 2 : 0)));
      title.erase(0, 3);
      if (title.size() > 6 && title[2] == ':' && title[5] == ' ') {
        fields[2].value = title.substr(0, 5);
        title.erase(0, 6);
      }
    }
    const auto due = Utf16ToUtf8(fields[1].value);
    const auto time = Utf16ToUtf8(fields[2].value);
    auto result = id.empty() ? content_.CreateTask(value.list_id, Utf16ToUtf8(title), due, &value.id, time, value.reminder_minutes, value.details)
        : content_.UpdateTask(value.id, value.revision, Utf16ToUtf8(title), due, value.done, &time, value.reminder_minutes, &value.details, &value.list_id);
    if (!result.ok()) return Report(result.message);
    if (todo_window_) {
      todo_window_->SetSmartList(TodoSmartList::kList, value.list_id);
      todo_window_->SetSelectedTask(value.id);
    }
  } else {
    content::Event event;
    if (!id.empty()) {
      auto* old = content_.calendar().FindEvent(id);
      if (!old) return;
      event = *old;
    } else {
      event.start_local = date + " 09:00";
      event.end_local = date + " 10:00";
    }
    std::vector<InputField> fields{{L"标题", Utf8ToUtf16(event.title)},
        {L"开始", Utf8ToUtf16(event.start_local)}, {L"结束", Utf8ToUtf16(event.end_local)},
        {L"备注", Utf8ToUtf16(event.notes), true}};
    InputField categories{L"日历", L""};
    std::vector<std::string> ids;
    for (const auto& cat : content_.calendar().categories) {
      if (!cat.writable) continue;
      ids.push_back(cat.id);
      categories.choices.push_back(std::to_wstring(ids.size()) + L". " + Utf8ToUtf16(cat.name));
      if (cat.id == event.calendar_id || categories.value.empty()) categories.value = categories.choices.back();
    }
    fields.push_back(categories);
    fields.push_back({L"重复规则", Utf8ToUtf16(calendar::FormatRecurrenceText(event.repeat))});
    fields.push_back({L"提醒", event.reminder.kind == content::ReminderKind::kNone ? L"无" : L"开始时",
                      false, {L"无",L"开始时"}});
    if (!id.empty()) fields.push_back({L"操作", L"保存", false, {L"保存", L"移到最近删除"}});
    if (!ShowInputDialog(GetActiveWindow(), L"日程", &fields)) return;
    event.title = Utf16ToUtf8(fields[0].value);
    event.start_local = Utf16ToUtf8(fields[1].value);
    event.end_local = Utf16ToUtf8(fields[2].value);
    event.all_day = event.start_local.size() == 10;
    event.notes = Utf16ToUtf8(fields[3].value);
    for (size_t i=0; i<ids.size(); ++i)
      if (categories.choices[i] == fields[4].value) event.calendar_id = ids[i];
    if (!calendar::ParseRecurrenceText(Utf16ToUtf8(fields[5].value), &event.repeat))
      return Report("重复规则示例 daily:1 / weekly:1:1,3 / monthly:1");
    event.reminder.kind = fields[6].value == L"无" ? content::ReminderKind::kNone : content::ReminderKind::kAtStart;
    if (event.calendar_id.empty()) {
      for (const auto& cat : content_.calendar().categories) if (cat.writable) { event.calendar_id = cat.id; break; }
      if (event.calendar_id.empty()) {
        auto result = content_.CreateCategory({"", "个人", "#36B5E5", "local"}, &event.calendar_id);
        if (!result.ok()) return Report(result.message);
      }
    }
    auto result = id.empty() ? content_.CreateCalendarEvent(event, nullptr) :
        fields.back().value == L"保存" ? content_.UpdateEvent(id, event.revision, event) : content_.DeleteEvent(id);
    if (!result.ok()) return Report(result.message);
  }
  NotifyContentChanged();
}

bool App::SharedTimerAction(const std::string& widget_id, const std::string& action) {
  if (!clock_loaded_ || widget_id.empty()) return false;
  const bool sw = widget_id == shared_stopwatch_ && action.starts_with("stopwatch.");
  if (!sw && !(widget_id == shared_focus_ && action.starts_with("pomodoro."))) return false;
  const std::string id = sw ? "stopwatch" : "focus";
  std::string error;
  auto* session = time_session_.EnsureSession(id, sw ? runtime::SessionKind::kStopwatch :
      runtime::SessionKind::kFocus, sw ? 0 : time_session_.FocusPhaseDurationMs("focus"), &error);
  if (!session) { Report(error); return true; }
  const auto rev = session->revision;
  auto command = action.substr(action.find('.') + 1);
  if (command == "toggle") command = session->state == runtime::SessionState::kRunning ? "pause" : "start";
  bool ok = false;
  if (command == "pause") ok = time_session_.Pause(id, rev, &error);
  else if (command == "reset") ok = time_session_.Reset(id, rev, &error);
  else if (command == "lap") ok = time_session_.AddLap(id, rev, &error);
  else if (command == "skip") ok = time_session_.Skip(id, rev, &error);
  else if (command == "start") ok = session->state == runtime::SessionState::kPaused ?
      time_session_.Resume(id, rev, &error) : time_session_.Start(id, rev, &error);
  else return false;
  if (ok) {
    SaveClock();
    if (clock_window_) clock_window_->Refresh();
  } else Report(error);
  return true;
}

void App::SaveClock() {
  RefreshScenes(true);
  std::string error;
  if (clock_loaded_ && !time_session_.Save(options_.data_dir / L"time-session.json", &error)) Report(error);
}

void App::TickWorkspace(int64_t now) {
  std::string error;
  const auto ledger = options_.data_dir / L"reminders.txt";
  if (!last_check_) {
    const auto file = options_.data_dir / L"time-session.json";
    std::error_code ec;
    clock_loaded_ = !std::filesystem::exists(file, ec) && !ec;
    if (!clock_loaded_) clock_loaded_ = time_session_.LoadFromFile(file, &error);
    std::string text;
    if (path::ReadFileToString(ledger, 1048576, &text, &error)) {
      std::istringstream lines(text);
      for (std::string line; std::getline(lines, line);) delivered_.insert(line);
    }
  }
  if (clock_loaded_) {
    if (!shared_stopwatch_.empty() && !config_.FindWidget(shared_stopwatch_)) shared_stopwatch_.clear();
    if (!shared_focus_.empty() && !config_.FindWidget(shared_focus_)) shared_focus_.clear();
    for (const auto& w : config_.widgets) {
      const bool sw = w.type == config::WidgetType::kStopwatch;
      if (!sw && w.type != config::WidgetType::kPomodoro) continue;
      auto& binding = sw ? shared_stopwatch_ : shared_focus_;
      if (!binding.empty()) continue;
      binding = w.id;
      const std::string id = sw ? "stopwatch" : "focus";
      if (time_session_.FindSession(id)) continue;
      if (!sw) time_session_.SetFocusSettings({w.pomodoro_focus_minutes, w.pomodoro_short_minutes,
          w.pomodoro_long_minutes, w.pomodoro_rounds_before_long, w.pomodoro_auto_start}, &error);
      const auto duration = sw ? 0 : time_session_.FocusPhaseDurationMs(w.pomodoro_phase);
      auto* timer = time_session_.EnsureSession(id, sw ? runtime::SessionKind::kStopwatch :
          runtime::SessionKind::kFocus, duration, &error);
      if (!timer) { binding.clear(); continue; }
      const widget::Settings settings(w);
      const bool running = sw ? settings.GetBool("running", false) : w.pomodoro_running;
      int64_t elapsed = 0;
      if (sw) {
        elapsed = static_cast<int64_t>(settings.GetNumber("elapsed_ms", 0, 0, 864000000));
        const auto start = static_cast<int64_t>(settings.GetNumber("started_ms", 0, 0, 4102444800000.0));
        if (running && start > 0) elapsed += std::max<int64_t>(0, now - start);
      } else {
        timer->phase = w.pomodoro_phase;
        timer->round = w.pomodoro_completed_rounds;
        if (running) elapsed = duration - (w.pomodoro_deadline_unix_ms - now);
        else if (w.pomodoro_remaining_ms > 0) elapsed = duration - w.pomodoro_remaining_ms;
      }
      if (running) time_session_.Start(id, timer->revision, &error);
      else if (elapsed > 0) timer->state = runtime::SessionState::kPaused;
      timer->accumulated_ms = std::clamp<int64_t>(elapsed, 0, sw ? runtime::kMaxTimerDurationMs : duration);
      if (!sw && running) timer->deadline_unix_ms = w.pomodoro_deadline_unix_ms;
      SaveClock();
    }
    const auto due = time_session_.CollectDue(now);
    if (!due.empty()) {
      SaveClock();
      if (clock_window_) clock_window_->Refresh();
      if (tray_) {
        std::wstring text;
        for (const auto& notice : due) {
          if (!text.empty()) text += L"\n";
          if (notice.kind == runtime::SessionKind::kAlarm) {
            const auto* alarm = time_session_.FindAlarm(notice.session_id);
            text += alarm && !alarm->label.empty() ? Utf8ToUtf16(alarm->label) : L"闹钟响了";
          } else {
            text += notice.kind == runtime::SessionKind::kFocus ? L"专注阶段已结束" : L"计时结束";
          }
        }
        tray_->ShowNotification(L"时钟", text);
      }
      MessageBeep(MB_ICONINFORMATION);
    }
  }
  if (last_check_ / 60000 == now / 60000 || content_.revision() != content_.saved_revision()) return;
  const auto stamp = FormatLocalDateTimeMs(now, false).substr(0, 16);
  const auto since = last_check_ ? FormatLocalDateTimeMs(last_check_, false).substr(0, 16) : stamp.substr(0, 10);
  last_check_ = now;
  std::wstring body;
  for (const auto& task : content_.tasks()) {
    if (task.done || task.due_time.empty() || task.reminder_minutes < 0) continue;
    int64_t due = 0;
    if (!ParseLocalDateTimeMs(task.due_date + " " + task.due_time, &due)) continue;
    const auto when = FormatLocalDateTimeMs(due - 60000LL * task.reminder_minutes, false);
    if (when > stamp || when <= since || !delivered_.insert(when + task.id).second) continue;
    if (!body.empty()) body += L"\n";
    body += Utf8ToUtf16(task.title);
  }
  content::AgendaQuery range;
  range.start_date = std::min(since.substr(0,10), stamp.substr(0,10));
  range.end_exclusive = calendar::FormatDate(calendar::AddDays(calendar::LocalDateFromUnixMs(now), 1));
  range.include_hidden_categories = true;
  range.limit = 4096;
  const auto agenda = content::QueryAgenda(range, content_.calendar(), {}, {});
  for (const auto& item : agenda.items) {
    const auto* event = content_.calendar().FindEvent(item.source_id);
    if (!event || item.continues_before || event->reminder.kind == content::ReminderKind::kNone) continue;
    auto when = item.start_local + (item.all_day ? " 09:00" : "");
    if (when > stamp || when <= since || !delivered_.insert(when+item.source_id).second) continue;
    if (!body.empty()) body += L"\\n";
    body += Utf8ToUtf16(item.title);
  }
  if (!body.empty()) {
    while (delivered_.size() > 2048) delivered_.erase(delivered_.begin());
    std::string text;
    for (const auto& entry : delivered_) text += entry + "\n";
    if (path::WriteFileAtomic(ledger, text, &error) && tray_) tray_->ShowNotification(L"日程与待办", body);
  }
}
}  // namespace dw::app
