// 由 App::OpenWorkspace 创建或复用各工作区，EditAgenda 协调日程与任务编辑。
#include "widget/content_labels.h"
#include "i18n/localization.h"
#include "app/app.h"
#include "workspace/schedule/course_window.h"

#include <algorithm>
#include <sstream>

#include "workspace/shared/input_dialog.h"
#include "widget/registry.h"
#include "app/desktop/tray.h"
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
  ShowAlert(GetActiveWindow(), Utf8ToUtf16(message).c_str(), i18n::TW(i18n::S::kAppTitle), MB_ICONWARNING);
}

std::vector<runtime::CityEntry> Cities() { return {
    {"beijing", "China Standard Time", i18n::T(i18n::S::kWorkspacesBeijing), 39.90, 116.4, 0},
    {"tokyo", "Tokyo Standard Time", i18n::T(i18n::S::kWorkspacesTokyo), 35.68, 139.69, 1},
    {"london", "GMT Standard Time", i18n::T(i18n::S::kWorkspacesLondon), 51.51, -0.13, 2},
    {"nyc", "Eastern Standard Time", i18n::T(i18n::S::kWorkspacesNewYork), 40.71, -74.01, 3},
    {"paris", "Romance Standard Time", i18n::T(i18n::S::kWorkspacesParis), 48.86, 2.35, 4},
    {"sydney", "AUS Eastern Standard Time", i18n::T(i18n::S::kWorkspacesSydney), -33.87, 151.21, 5},
    {"cupertino", "Pacific Standard Time", i18n::T(i18n::S::kWorkspacesCupertino), 37.32, -122.03, 6},
    {"delhi", "India Standard Time", i18n::T(i18n::S::kWorkspacesNewDelhi), 28.61, 77.21, 7},
    {"nepal", "Nepal Standard Time", i18n::T(i18n::S::kWorkspacesKathmandu), 27.72, 85.32, 8},
    {"seoul", "Korea Standard Time", i18n::T(i18n::S::kWorkspacesSeoul), 37.57, 126.98, 9},
    {"singapore", "Singapore Standard Time", i18n::T(i18n::S::kClockWindowSingapore), 1.29, 103.85, 10},
    {"hk", "China Standard Time", i18n::T(i18n::S::kAtlasPanelHongKong), 22.32, 114.17, 11},
    {"shanghai", "China Standard Time", i18n::T(i18n::S::kAppShanghai), 31.23, 121.47, 12},
    {"dubai", "Arabian Standard Time", i18n::T(i18n::S::kWorkspacesDubai), 25.2, 55.27, 13},
    {"bkk", "SE Asia Standard Time", i18n::T(i18n::S::kWorkspacesBangkok), 13.76, 100.5, 14},
    {"moscow", "Russian Standard Time", i18n::T(i18n::S::kWorkspacesMoscow), 55.75, 37.62, 15},
    {"berlin", "W. Europe Standard Time", i18n::T(i18n::S::kWorkspacesBerlin), 52.52, 13.4, 16},
    {"rome", "W. Europe Standard Time", i18n::T(i18n::S::kWorkspacesRome), 41.9, 12.5, 17},
    {"la", "Pacific Standard Time", i18n::T(i18n::S::kWorkspacesLosAngeles), 34.05, -118.24, 18},
    {"chicago", "Central Standard Time", i18n::T(i18n::S::kWorkspacesChicago), 41.88, -87.63, 19},
    {"denver", "Mountain Standard Time", i18n::T(i18n::S::kWorkspacesDenver), 39.74, -104.99, 20},
    {"vancouver", "Pacific Standard Time", i18n::T(i18n::S::kWorkspacesVancouver), 49.28, -123.12, 21},
    {"toronto", "Eastern Standard Time", i18n::T(i18n::S::kWorkspacesToronto), 43.65, -79.38, 22},
    {"rio", "E. South America Standard Time", i18n::T(i18n::S::kWorkspacesRioDeJaneiro), -22.9, -43.17, 23},
    {"lima", "SA Pacific Standard Time", i18n::T(i18n::S::kWorkspacesLima), -12.05, -77.04, 24},
    {"cairo", "Egypt Standard Time", i18n::T(i18n::S::kWorkspacesCairo), 30.04, 31.24, 25},
    {"cape", "South Africa Standard Time", i18n::T(i18n::S::kWorkspacesCapeTown), -33.92, 18.42, 26},
    {"nairobi", "E. Africa Standard Time", i18n::T(i18n::S::kWorkspacesNairobi), -1.29, 36.82, 27},
    {"auckland", "New Zealand Standard Time", i18n::T(i18n::S::kWorkspacesAuckland), -36.85, 174.76, 28},
    {"perth", "W. Australia Standard Time", i18n::T(i18n::S::kWorkspacesPerth), -31.95, 115.86, 29},
    {"hawaii", "Hawaiian Standard Time", i18n::T(i18n::S::kWorkspacesHonolulu), 21.31, -157.86, 30},
    {"anchorage", "Alaskan Standard Time", i18n::T(i18n::S::kWorkspacesAnchorage), 61.22, -149.9, 31},
    {"mexico", "Central Standard Time (Mexico)", i18n::T(i18n::S::kWorkspacesMexicoCity), 19.43, -99.13, 32},
    {"buenos", "Argentina Standard Time", i18n::T(i18n::S::kWorkspacesBuenosAires), -34.6, -58.38, 33},
    {"dhaka", "Bangladesh Standard Time", i18n::T(i18n::S::kWorkspacesDhaka), 23.81, 90.41, 34},
    {"karachi", "Pakistan Standard Time", i18n::T(i18n::S::kWorkspacesKarachi), 24.86, 67.01, 35},
    {"istanbul", "Turkey Standard Time", i18n::T(i18n::S::kWorkspacesIstanbul), 41.01, 28.98, 36}}; }
}  // namespace

void App::LocalizeClock() {if(clock_window_) clock_window_->LocalizeCities(Cities());}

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
        event.notes = i18n::T(i18n::S::kWorkspacesImportedAsOneHourCheck);
      } else {
        event.end_local = (end < start ? next : date) + " " + end;
        if (end < start) event.notes = i18n::T(i18n::S::kWorkspacesImportedAsAMultiDay);
      }
      batch.push_back(std::move(event));
    }
    auto result = content_.ImportSchedule(source,batch);
    if (!result.ok()) LogWarn("schedule.import",{{"source",source},{"error",result.message}});
  };
  for (const auto& w : config_.widgets) {
    if(w.type==config::WidgetType::kTimetable){
      const auto source="course-"+w.id;
      if(content_.calendar().FindCategory(source)||GetPrivateProfileIntW(Utf8ToUtf16(source).c_str(),L"deleted",0,(options_.data_dir/L"timetable.ini").c_str()))continue;
      json::Document old;
      if(!json::Document::Parse(w.settings_json,json::Limits{},&old,nullptr))continue;
      const auto* entries=cJSON_GetObjectItemCaseSensitive(old.root(),"entries");
      if(!cJSON_IsArray(entries))continue;
      auto today=calendar::TodayLocal();
      auto monday=calendar::AddDays(today,-calendar::DayOfWeekMonday(today));
      std::vector<content::Event> legacy;
      const cJSON* item;
      cJSON_ArrayForEach(item,entries){
        auto name=field(item,"name"),start=field(item,"start"),end=field(item,"end");
        const auto* day=cJSON_GetObjectItemCaseSensitive(item,"day");
        if(name.empty()||!cJSON_IsNumber(day)||day->valueint<1||day->valueint>7)continue;
        if(start.size()==4)start="0"+start;
        if(end.size()==4)end="0"+end;
        auto date=calendar::FormatDate(calendar::AddDays(monday,day->valueint-1));
        content::Event event;
        event.title=name;event.notes=field(item,"room");
        event.start_local=date+" "+start;event.end_local=date+" "+end;
        event.repeat.freq=calendar::RepeatFreq::kWeekly;
        if(content::EventLocalSpan(event).valid)legacy.push_back(event);
      }
      auto result=content_.ImportSchedule(source,legacy);
      if(!result.ok())LogWarn("course.import",{{"error",result.message}});
      continue;
    }
    if (w.type != config::WidgetType::kSchedule && !config::IsStack(w.type) &&
        w.type != config::WidgetType::kGroup) continue;
    json::Document doc;
    std::string error;
    if (json::Document::Parse(w.settings_json,json::Limits{},&doc,&error))
      visit(visit,doc.root(),w.id,0);
  }
}

void App::AddNoteCard(const std::string& id) {
  if (!content_.FindNote(id) || config_.widgets.size() >= 64) return Report(i18n::T(i18n::S::kWorkspacesCouldNotAddNote));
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
  const LONG w = std::min<LONG>(area.right - area.left, MulDiv(page == 1 ? 936 : page == 4 ? 1047 : page == 2 ? 1235 : 1000, dpi, 96));
  const LONG h = std::min<LONG>(area.bottom - area.top, MulDiv(page == 1 ? 600 : page == 4 ? 831 : page == 2 ? 680 : 660, dpi, 96));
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
  if(page==9){
    if(!courses_)courses_=std::make_unique<CourseWindow>(content_,options_.data_dir,[this]{NotifyContentChanged();},[this](std::string key){EditAgenda(key,{},false);});
    view=courses_.get();
    if(!view->hwnd()&&!courses_->Show(rect,&error))return Report(error);
    courses_->Refresh();
  } else if (page == 1) {
    if (!calendar_window_) {
      if (content_.calendar().categories.empty()) {
        content_.CreateCategory({"personal", i18n::T(i18n::S::kWorkspacesPersonal), "#33B5E5", "local"}, nullptr);
        content_.CreateCategory({"work", i18n::T(i18n::S::kAtlasPanelWork), "#D451E6", "local"}, nullptr);
      }
      CalendarCallbacks cb;
      cb.on_changed = [this] { NotifyContentChanged(); };
      cb.on_open_item = [this](const auto& key) { EditAgenda(key, {}, key.starts_with("task:")); };
      cb.on_request_create = [this](auto date, bool quick) {
        std::vector<InputField> line{{i18n::TW(i18n::S::kWorkspacesQuickEvent),L""}};
        const auto answer=quick?AgendaSheet(GetActiveWindow(),&line,false,true,true):IDOK;
        if (answer==IDOK || answer==IDYES || answer==IDNO)
          EditAgenda({},calendar::FormatDate(date),answer==IDNO,line.front().value);
      };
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
      cb.copy=[this](const std::string& text){SetClipboardText(text);};
      cb.on_changed = [this] { NotifyContentChanged(); };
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
    if (!clock_loaded_) return Report(i18n::T(i18n::S::kWorkspacesCouldNotReadClockData));
    if (!clock_window_) clock_window_ = std::make_unique<ClockWindow>(
        &time_session_, Cities(), tokens, theme, accent, [this] { SaveClock(); });
    clock_window_->LocalizeCities(Cities());
    view = clock_window_.get();
    if (!view->hwnd() && !clock_window_->Show(nullptr, rect, dpi, &error)) return Report(error);
    if (id == "world") clock_window_->SetTab(0);
    if (id == "timer") clock_window_->SetTab(3);
    if (id == "focus") clock_window_->SetTab(4);
    if (id == "stopwatch") clock_window_->SetTab(2);
    clock_window_->Refresh();
  }
  view->SetTheme(theme, accent);
  ShowWindow(view->hwnd(), IsIconic(view->hwnd()) ? SW_RESTORE : SW_SHOW);
  SetForegroundWindow(view->hwnd());
}

void App::EditAgenda(const std::string& key, const std::string& date, bool task, std::wstring seed) {
  const auto id = key.substr(0, key.find('@'));
  const auto today = calendar::TodayLocal();
  calendar::Date day=today;
  const bool dated=calendar::ParseDate(date,&day);
  if (!dated) day=today;
  int hour=9,minute=0;
  bool timed=false;
  // 仅解释开头的日期和时间，提交前在卡片上核对。
  auto consume=[&](std::wstring_view prefix) {
    if (!seed.starts_with(prefix)) return false;
    seed.erase(0,prefix.size());
    seed.erase(0,seed.find_first_not_of(L" "));
    return true;
  };
  if (consume(i18n::TW(i18n::S::kUiTomorrow2))) day=calendar::AddDays(today,1);
  else if (consume(i18n::TW(i18n::S::kTodoWindowDayAfterTomorrow))) day=calendar::AddDays(today,2);
  else if (consume(i18n::TW(i18n::S::kUiToday))) day=today;
  else if (seed.size()>1 && seed[0]==L'周') {
    auto n=std::wstring_view(i18n::TW(i18n::S::kInputDialogSmtwtfs)).find(seed[1]);
    if (n!=std::wstring_view::npos) {
      day=calendar::AddDays(today,(int(n)+7-calendar::DayOfWeekSunday(today))%7);
      seed.erase(0,2);
    }
  }
  const auto saved=seed;
  bool pm=consume(i18n::TW(i18n::S::kTodoWindowAfternoon)) || consume(i18n::TW(i18n::S::kWorkspacesEvening));
  if (!pm) consume(i18n::TW(i18n::S::kTodoWindowMorning));
  wchar_t* tail=nullptr;
  const long hh=wcstol(seed.c_str(),&tail,10);
  if (tail!=seed.c_str() && hh>=0 && hh<24 && (*tail==L'点' || *tail==L':' || *tail==L'：')) {
    const bool clock=*tail!=L'点';
    auto start=tail+1;
    long mm=wcstol(start,&tail,10);
    if ((!clock || tail!=start) && mm>=0 && mm<60) {
      timed=true;
      hour=int(hh)+(pm && hh<12?12:0);
      minute=*tail==L'半'?30:int(mm);
      seed=std::wstring(tail+(*tail==L'分'||*tail==L'半'?1:0));
      seed.erase(0,seed.find_first_not_of(L" "));
    }
  }
  if (!timed) seed=saved;
  auto time_text=[&](int h) {
    return std::to_string(100+h%24).substr(1)+":"+std::to_string(100+minute).substr(1);
  };
  const std::vector<int> offsets{-1,0,5,10,15,30,60,120,1440,2880};
  auto alertLabels=[&](bool isTask){
    std::vector<std::wstring> labels{i18n::TW(i18n::S::kCommonNone),i18n::TW(isTask?i18n::S::kWorkspacesWhenDue:i18n::S::kWorkspacesAtStart)};
    for(int minutes:offsets)if(minutes>0 && (!isTask || minutes<=1440)){
      const int unit=minutes>=1440?1440:minutes>=60?60:1;
      labels.push_back(std::to_wstring(minutes/unit)+(unit==1440?i18n::TW(i18n::S::kAgendaDBefore):unit==60?i18n::TW(i18n::S::kAgendaHBefore):i18n::TW(i18n::S::kAgendaMinBefore)));
    }
    return labels;
  };
    const std::vector<std::string> rules{"","daily:1","weekly:1:1,2,3,4,5","weekly:1:0,6","weekly:1","weekly:2","monthly:1","monthly:3","monthly:6","yearly:1"};
    const auto baseRepeats=std::vector<std::wstring>{i18n::TW(i18n::S::kAgendaNever),i18n::TW(i18n::S::kAgendaDaily),i18n::TW(i18n::S::kAgendaWeekdays),i18n::TW(i18n::S::kAgendaWeekends),i18n::TW(i18n::S::kAgendaWeekly),i18n::TW(i18n::S::kAgendaEveryTwoWeeks),i18n::TW(i18n::S::kAgendaMonthly),i18n::TW(i18n::S::kAgendaQuarterly),i18n::TW(i18n::S::kAgendaEverySixMonths),i18n::TW(i18n::S::kAgendaYearly)};
  std::vector<InputField> drafts[2];
  RECT sheetAnchor{};
  for (;;) {
  if (task) {
    content::Task value;
    if (!id.empty()) {
      auto* old = content_.FindTask(id.substr(5));
      if (!old) return;
      value = *old;
    } else {
      value.list_id = dated ? "" : date;
      value.title=Utf16ToUtf8(seed);
      if (timed) value.due_time=time_text(hour);
      if (value.list_id.empty() && !content_.lists().empty()) value.list_id = content_.lists().front().id;
      if (value.list_id.empty() && !PromptCreateList(GetActiveWindow(), &value.list_id)) return;
      value.due_date = calendar::FormatDate(day);
    }
    std::vector<InputField> fields{{i18n::TW(i18n::S::kWorkspacesTask), Utf8ToUtf16(value.title)},
        {i18n::TW(i18n::S::kListDate), Utf8ToUtf16(value.due_date)}, {i18n::TW(i18n::S::kCatTime), Utf8ToUtf16(value.due_time)}};
    auto choices=alertLabels(true);
    size_t option=1;
    for(size_t i=0;i<choices.size();++i) if(offsets[i]==value.reminder_minutes)option=i;
    if(offsets[option]!=value.reminder_minutes){
      option=choices.size();choices.push_back(std::to_wstring(value.reminder_minutes)+L" min");
    }
    fields.push_back({i18n::TW(i18n::S::kWorkspacesTimedAlert),choices[option],false,choices});
    const std::vector<std::wstring> levels{i18n::TW(i18n::S::kCommonNone), i18n::TW(i18n::S::kUiLow2), i18n::TW(i18n::S::kWorkspacesMedium), i18n::TW(i18n::S::kUiHigh2)};
    fields.push_back({i18n::TW(i18n::S::kWorkspacesPriority), levels[value.details.priority], false, levels});
    InputField lists{i18n::TW(i18n::S::kWorkspacesList), L""};
    std::vector<std::string> list_ids;
    for (const auto& list : content_.lists()) {
      list_ids.push_back(list.id);
      lists.choices.push_back(std::to_wstring(list_ids.size()) + L". " + Utf8ToUtf16(ListLabel(list)));
      if (list.id == value.list_id) lists.value = lists.choices.back();
    }
    fields.push_back(lists);
    fields.push_back({i18n::TW(i18n::S::kTodoWindowNotes), Utf8ToUtf16(value.details.notes), true});
    fields.push_back({i18n::TW(i18n::S::kClockWindowLabel),Utf8ToUtf16(value.details.tags)});
    fields.push_back({i18n::TW(i18n::S::kPropPositionTab),Utf8ToUtf16(value.details.location)});
    fields.push_back({i18n::TW(i18n::S::kTodoWindowFlagged),value.details.flagged?i18n::TW(i18n::S::kWorkspacesFlagged):i18n::TW(i18n::S::kCommonNone),false,{i18n::TW(i18n::S::kCommonNone),i18n::TW(i18n::S::kWorkspacesFlagged)}});
    auto taskRepeats=baseRepeats;
    const auto selected=std::find(rules.begin(),rules.end(),value.details.repeat)-rules.begin();
    if(size_t(selected)==rules.size())taskRepeats.push_back(Utf8ToUtf16(value.details.repeat));
    fields.push_back({i18n::TW(i18n::S::kClockWindowRepeat2),taskRepeats[selected],false,taskRepeats});
    if (!drafts[1].empty()) fields=drafts[1];
    fields[0].value=id.empty()?seed:fields[0].value;
    const int result_sheet=AgendaSheet(GetActiveWindow(),&fields,true,false,id.empty(),&sheetAnchor);
    if (result_sheet==IDRETRY) {
      drafts[1]=fields; seed=fields[0].value; task=false; continue;
    }
    if (result_sheet!=IDOK) return;
    for(size_t i=0;i<rules.size();++i)if(fields[10].value==taskRepeats[i])value.details.repeat=rules[i];
    if(!value.details.repeat.empty() && fields[1].value.empty()){
      Report(i18n::T(i18n::S::kAgendaChooseADateForARepeating));
      drafts[1]=fields;seed=fields[0].value;continue;
    }
    value.details.tags=Utf16ToUtf8(fields[7].value);
    value.details.location=Utf16ToUtf8(fields[8].value);
    value.details.flagged=fields[9].value==i18n::TW(i18n::S::kWorkspacesFlagged);
    for (int i = 0; i < 4; ++i) if (levels[i] == fields[4].value) value.details.priority = i;
    for (size_t i = 0; i < list_ids.size(); ++i)
      if (lists.choices[i] == fields[5].value) value.list_id = list_ids[i];
    value.details.notes = Utf16ToUtf8(fields[6].value);
    for (size_t i=0; i<offsets.size()-1; ++i) if (choices[i] == fields[3].value) value.reminder_minutes = offsets[i];
    auto title = fields[0].value;
    if (title.starts_with(i18n::TW(i18n::S::kWorkspacesTomorrow)) || title.starts_with(i18n::TW(i18n::S::kWorkspacesDayAfterTomorrow)) || title.starts_with(i18n::TW(i18n::S::kWorkspacesToday))) {
      fields[1].value = Utf8ToUtf16(calendar::FormatDate(calendar::AddDays(today,
          title.starts_with(i18n::TW(i18n::S::kWorkspacesTomorrow)) ? 1 : title.starts_with(i18n::TW(i18n::S::kWorkspacesDayAfterTomorrow)) ? 2 : 0)));
      title.erase(0, wcslen(title.starts_with(i18n::TW(i18n::S::kWorkspacesTomorrow))?i18n::TW(i18n::S::kWorkspacesTomorrow):title.starts_with(i18n::TW(i18n::S::kWorkspacesDayAfterTomorrow))?i18n::TW(i18n::S::kWorkspacesDayAfterTomorrow):i18n::TW(i18n::S::kWorkspacesToday)));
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
      if(!event.all_day && !event.repeat.none()&&key.find('@')!=std::string::npos){
        const int choice=PickItem(GetActiveWindow(),i18n::TW(i18n::S::kAgendaRecurringEvent),{i18n::TW(i18n::S::kAgendaMoveThisOccurrence),i18n::TW(i18n::S::kAgendaEditSeries)});
        if(choice<0)return;
        if(choice==0){
          std::vector<InputField> change{{i18n::TW(i18n::S::kAgendaNewStart),Utf8ToUtf16(key.substr(key.find('@')+1,16))}};
          if(ShowInputDialog(GetActiveWindow(),i18n::TW(i18n::S::kAgendaThisOccurrence),&change)){
            auto moved=content_.MoveEventOccurrence(id,key,Utf16ToUtf8(change[0].value));
            if(!moved.ok())return Report(moved.message);
            NotifyContentChanged();
          }
          return;
        }
      }
    } else {
      event.title=Utf16ToUtf8(seed);
      event.start_local=calendar::FormatDate(day)+" "+time_text(hour);
      event.end_local=calendar::FormatDate(calendar::AddDays(day,hour==23?1:0))+" "+time_text(hour+1);
    }
    std::vector<InputField> fields{{i18n::TW(i18n::S::kListTitle), Utf8ToUtf16(event.title)},
        {i18n::TW(i18n::S::kListStart), Utf8ToUtf16(event.start_local)}, {i18n::TW(i18n::S::kListEnd), Utf8ToUtf16(event.end_local)},
        {i18n::TW(i18n::S::kTodoWindowNotes), Utf8ToUtf16(event.notes), true}};
    InputField categories{i18n::TW(i18n::S::kCalCategories), L""};
    std::vector<std::string> ids;
    for (const auto& cat : content_.calendar().categories) {
      if (!cat.writable) continue;
      ids.push_back(cat.id);
      categories.choices.push_back(std::to_wstring(ids.size()) + L". " + Utf8ToUtf16(CategoryLabel(cat)));
      if (cat.id == event.calendar_id || categories.value.empty()) categories.value = categories.choices.back();
    }
    fields.push_back(categories);
    auto repeats=baseRepeats;
    auto previous=calendar::FormatRecurrenceText(event.repeat);
    auto selected=std::find(rules.begin(),rules.end(),previous)-rules.begin();
    if(size_t(selected)==rules.size())repeats.push_back(Utf8ToUtf16(previous));
    const std::wstring custom=i18n::TW(i18n::S::kAgendaCustom);
    repeats.push_back(custom);
    fields.push_back({i18n::TW(i18n::S::kClockWindowRepeat2),repeats[selected],false,repeats});
    auto alerts=alertLabels(false);
    int lead=event.reminder.kind==content::ReminderKind::kNone?-1:event.reminder.kind==content::ReminderKind::kAtStart?0:event.reminder.minutes_before;
    auto choice=std::find(offsets.begin(),offsets.end(),lead)-offsets.begin();
    if(size_t(choice)==offsets.size())alerts.push_back(std::to_wstring(lead)+L" min");
    alerts.push_back(custom);
    fields.push_back({i18n::TW(i18n::S::kAgendaAlert),alerts[choice],false,alerts});
    const std::vector<std::wstring> allDay{i18n::TW(i18n::S::kInputDialogNo),i18n::TW(i18n::S::kInputDialogYes)};
    fields.push_back({i18n::TW(i18n::S::kAgendaAllDay),allDay[event.all_day?1:0],false,allDay});
    fields.push_back({i18n::TW(i18n::S::kAgendaLocation),Utf8ToUtf16(event.location)});
    const std::wstring more=i18n::TW(i18n::S::kAgendaEditDetails);
    const std::wstring summary=event.invitees.empty() && event.url.empty() && event.travel.empty() && event.attachment.empty()?
      (i18n::TW(i18n::S::kAgendaGuestsTravelUrlOrFile)):(i18n::TW(i18n::S::kAgendaDetailsAdded));
    fields.push_back({i18n::TW(i18n::S::kClockMore),summary,false,{summary,more}});
    if (!id.empty()) fields.push_back({i18n::TW(i18n::S::kCommonActions), i18n::TW(i18n::S::kDraftSave), false, {i18n::TW(i18n::S::kDraftSave), i18n::TW(i18n::S::kWorkspacesMoveToRecentlyDeleted)}});
    if (!drafts[0].empty()) fields=drafts[0];
    fields[0].value=id.empty()?seed:fields[0].value;
    const int result_sheet=AgendaSheet(GetActiveWindow(),&fields,false,false,id.empty(),&sheetAnchor);
    if (result_sheet==IDRETRY) {
      drafts[0]=fields; seed=fields[0].value; task=true; continue;
    }
    if (result_sheet!=IDOK) return;
    event.location=Utf16ToUtf8(fields[8].value);
    if(fields[9].value==more){
      std::vector<InputField> extra{
        {i18n::TW(i18n::S::kAgendaGuestsLocal),Utf8ToUtf16(event.invitees)},
        {i18n::TW(i18n::S::kAgendaTravelTime),Utf8ToUtf16(event.travel)},
        {L"URL",Utf8ToUtf16(event.url)},
        {i18n::TW(i18n::S::kAgendaFilePath),Utf8ToUtf16(event.attachment)}};
      if(!ShowInputDialog(GetActiveWindow(),more,&extra)){drafts[0]=fields;seed=fields[0].value;continue;}
      event.invitees=Utf16ToUtf8(extra[0].value);event.travel=Utf16ToUtf8(extra[1].value);
      event.url=Utf16ToUtf8(extra[2].value);event.attachment=Utf16ToUtf8(extra[3].value);
    }
    event.title = Utf16ToUtf8(fields[0].value);
    event.start_local = Utf16ToUtf8(fields[1].value);
    event.end_local = Utf16ToUtf8(fields[2].value);
    if(fields[7].value==allDay[1]){
      event.start_local=event.start_local.substr(0,10);
      event.end_local=event.end_local.substr(0,10);
      calendar::Date first{};
      if(event.start_local==event.end_local && calendar::ParseDate(event.start_local,&first))
        event.end_local=calendar::FormatDate(calendar::AddDays(first,1));
    }else if(event.all_day && event.start_local.size()==10 && event.end_local.size()==10){
      event.start_local+=" 09:00";event.end_local+=" 10:00";
    }
    event.all_day = event.start_local.size() == 10;
    event.notes = Utf16ToUtf8(fields[3].value);
    for (size_t i=0; i<ids.size(); ++i)
      if (categories.choices[i] == fields[4].value) event.calendar_id = ids[i];
    std::string rule=previous;
    for(size_t i=0;i<rules.size();++i)if(fields[5].value==repeats[i])rule=rules[i];
    if(fields[5].value==custom){
      auto freq=std::vector<std::wstring>{i18n::TW(i18n::S::kAgendaDaily),i18n::TW(i18n::S::kAgendaWeekly),i18n::TW(i18n::S::kAgendaMonthly),i18n::TW(i18n::S::kAgendaYearly)};
      auto parts=previous.substr(0,previous.find(';'));
      auto sep=parts.find(':');
      auto next=parts.find(':',sep==std::string::npos?0:sep+1);
      const std::string keys[]={"daily","weekly","monthly","yearly"};
      int kind=1;
      for(int j=0;j<4;++j)if(keys[j]==parts.substr(0,sep))kind=j;
      std::vector<InputField> details{
        {i18n::TW(i18n::S::kAgendaFrequency),freq[kind],false,freq},
        {i18n::TW(i18n::S::kAgendaInterval),std::to_wstring(std::max(1,event.repeat.interval))},
        {i18n::TW(i18n::S::kAgendaSunSat06),next==std::string::npos?L"":Utf8ToUtf16(parts.substr(next+1))},
        {i18n::TW(i18n::S::kAgendaUntil),Utf8ToUtf16(event.repeat.until)},
        {i18n::TW(i18n::S::kAgendaCount),event.repeat.count?std::to_wstring(event.repeat.count):L""}};
      if(!ShowInputDialog(GetActiveWindow(),custom,&details)){drafts[0]=fields;seed=fields[0].value;continue;}
      for(int j=0;j<4;++j)if(details[0].value==freq[j])kind=j;
      rule=keys[kind]+":"+Utf16ToUtf8(details[1].value);
      if(kind==1 && !details[2].value.empty())rule+=":"+Utf16ToUtf8(details[2].value);
      if(!details[3].value.empty())rule+=";until="+Utf16ToUtf8(details[3].value);
      if(!details[4].value.empty())rule+=";count="+Utf16ToUtf8(details[4].value);
    }
    if(!calendar::ParseRecurrenceText(rule,&event.repeat))
      return Report(i18n::T(i18n::S::kWorkspacesExamplesDaily1Weekly1));
    for(size_t j=0;j<offsets.size();++j)if(fields[6].value==alerts[j])lead=offsets[j];
    if(fields[6].value==custom){
      std::vector<InputField> minutes{{i18n::TW(i18n::S::kAgendaMinutesBefore),L"15"}};
      if(!ShowInputDialog(GetActiveWindow(),custom,&minutes)){drafts[0]=fields;seed=fields[0].value;continue;}
      const auto& text=minutes[0].value;
      if(text.empty() || text.size()>5 || text.find_first_not_of(L"0123456789")!=std::wstring::npos)return Report("0–10080");
      lead=_wtoi(text.c_str());
    }
    event.reminder.kind=lead<0?content::ReminderKind::kNone:lead==0?content::ReminderKind::kAtStart:content::ReminderKind::kMinutesBefore;
    event.reminder.minutes_before=std::max(0,lead);
    if (event.calendar_id.empty()) {
      for (const auto& cat : content_.calendar().categories) if (cat.writable) { event.calendar_id = cat.id; break; }
      if (event.calendar_id.empty()) {
        auto result = content_.CreateCategory({"", i18n::T(i18n::S::kWorkspacesPersonal), "#36B5E5", "local"}, &event.calendar_id);
        if (!result.ok()) return Report(result.message);
      }
    }
    auto result = id.empty() ? content_.CreateCalendarEvent(event, nullptr) :
        fields.back().value == i18n::TW(i18n::S::kDraftSave) ? content_.UpdateEvent(id, event.revision, event) : content_.DeleteEvent(id);
    if (!result.ok()) return Report(result.message);
  }
  break;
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
            text += alarm && !alarm->label.empty() ? Utf8ToUtf16(alarm->label) : i18n::TW(i18n::S::kWorkspacesAlarm);
          } else {
            text += notice.kind == runtime::SessionKind::kFocus ? i18n::TW(i18n::S::kWorkspacesFocusSessionComplete) : i18n::TW(i18n::S::kWorkspacesTimeSUp);
          }
        }
        tray_->ShowNotification(i18n::TW(i18n::S::kClockWindowTitle), text);
      }
      const auto* ringing=time_session_.FindAlarm(due.front().session_id);
      const auto* countdown=time_session_.FindSession(due.front().session_id);
      const int sound=ringing ? ringing->sound : countdown ? countdown->sound : 0;
      if (sound!=3 || due.size()>1)
        MessageBeep(sound==1 ? MB_ICONEXCLAMATION : sound==2 ? MB_OK : MB_ICONINFORMATION);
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
    if (path::WriteFileAtomic(ledger, text, &error) && tray_) tray_->ShowNotification(i18n::TW(i18n::S::kWorkspacesEventsAndTasks), body);
  }
}
}  // namespace dw::app
