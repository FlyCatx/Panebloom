#include "support/test_harness.h"

#include <filesystem>
#include <string>

#include "common/path.h"
#include "content/content_store.h"
#include "content/agenda_query.h"
#include "content/note_model.h"
#include "runtime/time_session.h"
#include "runtime/clock_rules.h"

using namespace dw;
using namespace dw::content;
using namespace test;

namespace {

std::filesystem::path FreshDir(const char* name) {
  const std::filesystem::path directory = WorkDir() / name;
  std::error_code ec;
  std::filesystem::remove_all(directory, ec);
  path::EnsureDirectory(directory, nullptr);
  return directory;
}

}  // namespace

TEST_CASE(ReminderListStyleAndFlagsRoundTrip) {
  auto directory = FreshDir("reminder-styles");
  Store store;
  std::string error, list, task;
  CHECK(store.Load(directory, &error));
  CHECK(!store.CreateList("无效", &list, {12, "", false}).ok());
  CHECK(store.CreateList("采购", &list, {3, "🥕", true}).ok());
  TaskDetails details{3, "备忘", true, "#蔬菜", "菜市场"};
  CHECK(store.CreateTask(list, "胡萝卜", "", &task, "", 0, details).ok());
  CHECK(store.SetTaskDone(task, true).ok());
  Store restored;
  CHECK(restored.Load(directory, &error));
  const auto* category = restored.FindList(list);
  const auto* entry = restored.FindTask(task);
  CHECK(category && entry);
  CHECK(category->style.shopping && category->style.color == 3 && category->style.icon == "🥕");
  CHECK(entry->done && entry->details.flagged && entry->details.priority == 3);
  CHECK(entry->details.tags == "#蔬菜" && entry->details.location == "菜市场");
}

TEST_CASE(ContentNotesListsTasksPersistAndReload) {
  const std::filesystem::path directory = FreshDir("content-basic");
  Store store;
  std::string error;
  CHECK(store.Load(directory, &error));
  std::string list_id;
  CHECK(store.CreateList("我的待办", &list_id).ok());
  CHECK(!list_id.empty());
  std::string note_id;
  const Result note = store.CreateNote("标题", "第一行\n第二行", &note_id);
  CHECK(note.ok());
  CHECK(!note_id.empty());
  std::string task_id;
  CHECK(store.CreateTask(list_id, "买牛奶", "2026-10-22", &task_id).ok());
  CHECK_EQ(store.OpenCountForDate("2026-10-22"), 1);
  CHECK(path::PathExists(directory / L"content" / L"content.json"));

  Store reloaded;
  CHECK(reloaded.Load(directory, &error));
  CHECK_EQ(reloaded.notes().size(), static_cast<size_t>(1));
  CHECK_EQ(reloaded.lists().size(), static_cast<size_t>(1));
  CHECK_EQ(reloaded.tasks().size(), static_cast<size_t>(1));
  CHECK_EQ(reloaded.FindNote(note_id)->body, std::string("第一行\n第二行"));
  CHECK_EQ(reloaded.FindTask(task_id)->title, std::string("买牛奶"));
  CHECK_EQ(reloaded.OpenCountsByDate().at("2026-10-22"), 1);
}

TEST_CASE(NoteRichTextRoundTripAndPlainEdit) {
  const auto directory = FreshDir("content-rich");
  Store store;
  std::string error,id;
  CHECK(store.Load(directory,&error));
  const std::string rich=R"({\rtf1\ansi\b sample\b0})";
  CHECK(store.CreateNote("标题","sample",&id,{}, {},rich).ok());
  Store reloaded;
  CHECK(reloaded.Load(directory,&error));
  CHECK_EQ(reloaded.FindNote(id)->rich_text,rich);
  CHECK(reloaded.UpdateNote(id,reloaded.FindNote(id)->revision,"标题","已更改").ok());
  CHECK(reloaded.FindNote(id)->rich_text.empty());
}

TEST_CASE(ContentMissingReferenceClassifiesRecycleBin) {
  const std::filesystem::path directory = FreshDir("content-missing-reference");
  Store store;
  CHECK(store.Load(directory, nullptr));
  std::string note_id;
  CHECK(store.CreateNote("临时", "正文", &note_id).ok());
  CHECK(store.FindTrashEntity("note", note_id) == nullptr);
  CHECK(store.DeleteNote(note_id).ok());
  CHECK(store.FindNote(note_id) == nullptr);
  const TrashEntry* trashed = store.FindTrashEntity("note", note_id);
  CHECK(trashed != nullptr);
  CHECK_EQ(trashed->kind, std::string("note"));
  std::string restored_id;
  CHECK(store.RestoreTrash(trashed->id, &restored_id).ok());
  CHECK_EQ(restored_id, note_id);
  CHECK(store.FindNote(note_id) != nullptr);
  CHECK(store.FindTrashEntity("note", note_id) == nullptr);
  // 永久不存在的 ID 不会命中回收站，界面必须提供创建/重新关联路径。
  CHECK(store.FindTrashEntity("note", "note-does-not-exist") == nullptr);
}

TEST_CASE(ContentRevisionConflictDoesNotOverwriteNewerEdit) {
  const std::filesystem::path directory = FreshDir("content-conflict");
  Store store;
  CHECK(store.Load(directory, nullptr));
  std::string note_id;
  CHECK(store.CreateNote("标题", "v1", &note_id).ok());
  const uint64_t original = store.FindNote(note_id)->revision;
  CHECK(store.UpdateNote(note_id, original, "标题", "v2").ok());
  const Result stale = store.UpdateNote(note_id, original, "标题", "stale");
  CHECK(stale.code == ResultCode::kConflict);
  CHECK_EQ(store.FindNote(note_id)->body, std::string("v2"));

  Store reloaded;
  CHECK(reloaded.Load(directory, nullptr));
  CHECK_EQ(reloaded.FindNote(note_id)->body, std::string("v2"));
}

TEST_CASE(ContentDeleteTrashRestoreAndPurge) {
  const std::filesystem::path directory = FreshDir("content-trash");
  Store store;
  CHECK(store.Load(directory, nullptr));
  std::string note_id;
  CHECK(store.CreateNote("恢复我", "正文", &note_id).ok());
  CHECK(store.DeleteNote(note_id).ok());
  CHECK(store.FindNote(note_id) == nullptr);
  CHECK_EQ(store.trash().size(), static_cast<size_t>(1));
  const std::string trash_id = store.trash().front().id;
  CHECK(store.RestoreTrash(trash_id).ok());
  CHECK(store.FindNote(note_id) != nullptr);
  CHECK_EQ(store.trash().size(), static_cast<size_t>(0));
  CHECK(store.DeleteNote(note_id).ok());
  CHECK(store.PurgeTrash().ok());
  CHECK_EQ(store.trash().size(), static_cast<size_t>(0));
}

TEST_CASE(ContentListDeleteRestoresTasks) {
  const std::filesystem::path directory = FreshDir("content-list-trash");
  Store store;
  CHECK(store.Load(directory, nullptr));
  std::string list_id;
  CHECK(store.CreateList("工作", &list_id).ok());
  std::string task_id;
  CHECK(store.CreateTask(list_id, "报告", "", &task_id).ok());
  CHECK(store.DeleteList(list_id).ok());
  CHECK_EQ(store.lists().size(), static_cast<size_t>(0));
  CHECK_EQ(store.tasks().size(), static_cast<size_t>(0));
  CHECK_EQ(store.trash().size(), static_cast<size_t>(1));
  CHECK(store.RestoreTrash(store.trash().front().id).ok());
  CHECK_EQ(store.lists().size(), static_cast<size_t>(1));
  CHECK_EQ(store.tasks().size(), static_cast<size_t>(1));
  CHECK_EQ(store.tasks().front().title, std::string("报告"));
}

TEST_CASE(ContentDoneSemanticsAndOrdering) {
  const std::filesystem::path directory = FreshDir("content-order");
  Store store;
  CHECK(store.Load(directory, nullptr));
  std::string list_id;
  CHECK(store.CreateList("清单", &list_id).ok());
  std::string first;
  std::string second;
  std::string third;
  CHECK(store.CreateTask(list_id, "一", "2026-10-21", &first).ok());
  CHECK(store.CreateTask(list_id, "二", "2026-10-20", &second).ok());
  CHECK(store.CreateTask(list_id, "三", "", &third).ok());
  CHECK_EQ(store.OpenCountForDate("2026-10-21"), 1);
  CHECK_EQ(store.OpenCountForDate("2026-10-19"), 0);
  CHECK(store.MoveTask(third, -1).ok());
  auto tasks = store.TasksForList(list_id, true);
  CHECK_EQ(tasks[0]->id, first);
  CHECK_EQ(tasks[1]->id, third);
  CHECK_EQ(tasks[2]->id, second);
  CHECK(store.SetTaskDone(second, true).ok());
  CHECK_EQ(store.OpenCountForDate("2026-10-20"), 0);
  tasks = store.TasksForList(list_id, true);
  CHECK_EQ(tasks.back()->id, second);
  CHECK(store.SetTaskDone(second, false).ok());
  CHECK_EQ(store.OpenCountForDate("2026-10-20"), 1);
}

TEST_CASE(ContentLimitsAndInvalidDates) {
  const std::filesystem::path directory = FreshDir("content-limits");
  Store store;
  CHECK(store.Load(directory, nullptr));
  const std::string huge(Store::kMaxNoteBodyBytes + 1, 'a');
  std::string id;
  CHECK(store.CreateNote("标题", huge, &id).code == ResultCode::kLimit);
  CHECK(store.CreateNote("", std::string("\xFF", 1), &id).code == ResultCode::kLimit);
  std::string list_id;
  CHECK(store.CreateList("清单", &list_id).ok());
  CHECK(store.CreateTask(list_id, "任务", "2024-02-30", &id).code == ResultCode::kInvalid);
  CHECK(store.CreateTask(list_id, "任务", "2024-02-29", &id).ok());
  CHECK(store.CreateTask(list_id, "", "", &id).code == ResultCode::kLimit);
}

TEST_CASE(ContentWriteFailureKeepsDraftAndRetries) {
  const std::filesystem::path directory = FreshDir("content-failure");
  Store store;
  CHECK(store.Load(directory, nullptr));
  std::string note_id;
  CHECK(store.CreateNote("标题", "稳定内容", &note_id).ok());
  std::string before;
  std::string error;
  CHECK(path::ReadFileToString(directory / L"content" / L"content.json", 2 * 1024 * 1024,
                               &before, &error));
  const uint64_t revision = store.FindNote(note_id)->revision;
  store.SetFailWritesForTest(true);
  const Result failed = store.UpdateNote(note_id, revision, "标题", "失败草稿");
  CHECK(failed.code == ResultCode::kSaveFailed);
  CHECK(store.save_state() == SaveState::kFailed);
  CHECK_EQ(store.FindNote(note_id)->body, std::string("失败草稿"));
  std::string after;
  CHECK(path::ReadFileToString(directory / L"content" / L"content.json", 2 * 1024 * 1024,
                               &after, &error));
  CHECK_EQ(after, before);
  store.SetFailWritesForTest(false);
  CHECK(store.RetrySave().ok());
  CHECK(store.save_state() == SaveState::kSaved);
  Store reloaded;
  CHECK(reloaded.Load(directory, nullptr));
  CHECK_EQ(reloaded.FindNote(note_id)->body, std::string("失败草稿"));
}

TEST_CASE(ContentCorruptFileRecoversFromBackup) {
  const std::filesystem::path directory = FreshDir("content-corrupt");
  Store store;
  CHECK(store.Load(directory, nullptr));
  std::string note_id;
  CHECK(store.CreateNote("备份", "恢复内容", &note_id).ok());
  const std::filesystem::path content = directory / L"content" / L"content.json";
  const std::filesystem::path backups = directory / L"backups";
  path::EnsureDirectory(backups, nullptr);
  std::error_code ec;
  std::filesystem::copy_file(content, backups / L"content-1-1.json",
                             std::filesystem::copy_options::overwrite_existing, ec);
  CHECK(!ec);
  CHECK(path::WriteFileAtomic(content, "{not valid json", nullptr));
  Store recovered;
  const bool loaded = recovered.Load(directory, nullptr);
  CHECK(loaded);
  CHECK_EQ(recovered.notes().size(), static_cast<size_t>(1));
  CHECK(recovered.load_warning().find("restored from") != std::string::npos);
  CHECK_EQ(recovered.FindNote(note_id)->body, std::string("恢复内容"));
}

TEST_CASE(ContentRejectsUnsupportedVersionWithoutOverwrite) {
  const std::filesystem::path directory = FreshDir("content-version");
  path::EnsureDirectory(directory / L"content", nullptr);
  const std::filesystem::path content = directory / L"content" / L"content.json";
  CHECK(path::WriteFileAtomic(
      content, "{\"schema_version\":4,\"revision\":1,\"notes\":[]}", nullptr));
  std::string before;
  CHECK(path::ReadFileToString(content, 1024 * 1024, &before, nullptr));
  Store store;
  std::string error;
  CHECK(!store.Load(directory, &error));
  CHECK(!store.load_warning().empty());
  std::string id;
  CHECK(store.CreateNote("x", "y", &id).code == ResultCode::kInvalid);
  std::string after;
  CHECK(path::ReadFileToString(content, 1024 * 1024, &after, nullptr));
  CHECK_EQ(after, before);
}

TEST_CASE(RecurringReminderSkipsWeekendAndSupportsUndo) {
  const auto dir=FreshDir("task-weekdays");
  Store store;
  std::string err,list,id;
  CHECK(store.Load(dir,&err));
  CHECK(store.CreateList("工作",&list).ok());
  TaskDetails details;
  details.repeat="weekly:1:1,2,3,4,5";
  CHECK(store.CreateTask(list,"周报","2026-12-18",&id,"09:00",15,details).ok());
  Store loaded;
  CHECK(loaded.Load(dir,&err));
  CHECK(loaded.SetTaskDone(id,true).ok());
  CHECK_EQ(loaded.FindTask(id)->due_date,std::string("2026-12-21"));
  CHECK(!loaded.FindTask(id)->done && loaded.FindTask(id)->reminder_minutes==15);
  CHECK(loaded.UndoTaskChange().ok());
  CHECK_EQ(loaded.FindTask(id)->due_date,std::string("2026-12-18"));
}

TEST_CASE(WeeklyRepeatWithTwoEndConditionsRoundTrips) {
  calendar::Recurrence rule;
  const std::string value="weekly:2:1,3,5;until=2027-01-31;count=6";
  CHECK(calendar::ParseRecurrenceText(value,&rule));
  CHECK_EQ(calendar::FormatRecurrenceText(rule),value);
  CHECK(rule.weekdays.size()==3 && rule.count==6 && rule.interval==2);
}

TEST_CASE(WorkspaceContentRoundTrip) {
  const auto dir = FreshDir("workspace-roundtrip");
  Store store;
  std::string error, list, task, category, event, note, folder;
  CHECK(store.Load(dir, &error));
  CHECK(store.CreateList("清单", &list).ok());
  CHECK(store.CreateTask(list, "交样稿", "2026-12-14", &task, "15:00", 10, {3, "任务备注"}).ok());
  CHECK(!store.CreateTask(list, "bad", "2026-12-14", nullptr, "24:01").ok());
  CHECK(store.CreateCategory({"", "个人", "#00ABFF", "local"}, &category).ok());
  Event meeting;
  meeting.calendar_id = category;
  meeting.start_local = "2026-12-14 23:30";
  meeting.end_local = "2026-12-15 01:00";
  meeting.title = "跨日";
  meeting.location="会议室";meeting.invitees="小明";meeting.travel="15 min";
  meeting.url="https://example.org";meeting.attachment="agenda.txt";
  meeting.reminder.kind=ReminderKind::kMinutesBefore;
  meeting.reminder.minutes_before=15;
  CHECK(store.CreateCalendarEvent(meeting, &event).ok());
  CHECK(store.CreateFolder("文档", &folder).ok());
  CHECK(store.CreateNote("备忘录", "第一行\n第二行", &note, "1x", folder).ok());
  CHECK(store.OrganizeNote(note, store.FindNote(note)->revision, folder, true).ok());
  Store again;
  CHECK(again.Load(dir, &error));
  CHECK_EQ(again.tasks().size(), size_t{1});
  CHECK_EQ(again.folders().size(), size_t{1});
  CHECK_EQ(again.notes().size(), size_t{1});
  CHECK_EQ(again.calendar().events.size(), size_t{1});
  const auto& savedMeeting=again.calendar().events.at(0);
  CHECK(savedMeeting.location==meeting.location && savedMeeting.invitees==meeting.invitees);
  CHECK(savedMeeting.url==meeting.url && savedMeeting.attachment==meeting.attachment);
  CHECK(savedMeeting.travel==meeting.travel && savedMeeting.reminder.minutes_before==15);
  NoteDocument doc;
  CHECK(DocumentFromLegacyNote(*again.FindNote(note), &doc, &error));
  CHECK(doc.pinned && doc.folder_id == folder && doc.blocks.size() == 2);
  CHECK(doc.blocks.front().type == NoteBlockType::kHeading && doc.blocks.back().checked);
  AgendaQuery query;
  query.start_date = "2026-12-14";
  query.end_exclusive = "2026-12-16";
  auto agenda = QueryAgenda(query, again.calendar(), again.tasks(), again.lists());
  CHECK_EQ(agenda.items.size(), size_t{3});
  CHECK_EQ(agenda.items.front().start_minute, 900);
  CHECK(again.UpdateTask(task, again.FindTask(task)->revision, "交样稿", "2026-12-15", false).ok());
  CHECK(again.SetTaskDone(task, true).ok());
  CHECK(again.UndoTaskChange().ok());
  CHECK(!again.FindTask(task)->done);
  CHECK(again.UndoTaskChange().ok());
  CHECK_EQ(again.FindTask(task)->due_date, std::string("2026-12-14"));
  CHECK(again.SetTaskDone(task,true).ok());
  CHECK(again.DeleteEvent(event).ok());
  Store restored;
  CHECK(restored.Load(dir, &error));
  CHECK_EQ(restored.trash().size(), size_t{1});
  CHECK(restored.RestoreTrash(restored.trash().front().id, nullptr).ok());
  CHECK_EQ(restored.calendar().events.size(), size_t{1});
  CHECK_EQ(restored.FindTask(task)->details.priority, 3);
  CHECK_EQ(restored.FindTask(task)->details.notes, std::string("任务备注"));
  CHECK(restored.FindTask(task)->done);
  CHECK_EQ(restored.FindTask(task)->due_time, std::string("15:00"));
}

TEST_CASE(RecentTimersRoundTripFiveAndPromoteDuplicates) {
  runtime::TimeSession session;
  for(int i=1;i<=6;++i) session.RememberTimer(i*60000,i%4);
  CHECK_EQ(session.recent().size(),size_t(5));
  session.RememberTimer(120000,2);
  CHECK_EQ(session.recent().front().duration_ms,120000);
  runtime::TimeSession loaded;
  std::string error;
  CHECK(loaded.LoadFromJson(session.Serialize(),&error));
  CHECK_EQ(loaded.recent().size(),size_t(5));
  CHECK_EQ(loaded.recent()[0].sound,2);
  CHECK_EQ(loaded.recent()[1].duration_ms,360000);
  loaded.ForgetTimer(0);
  CHECK_EQ(loaded.recent().size(),size_t(4));
  CHECK_EQ(loaded.recent().front().duration_ms,360000);
}

TEST_CASE(WorldClockUsesWindowsRulesForExtendedCatalog) {
  for(auto zone:{"SE Asia Standard Time","Russian Standard Time","E. South America Standard Time",
                 "SA Pacific Standard Time","Egypt Standard Time","E. Africa Standard Time",
                 "New Zealand Standard Time","W. Australia Standard Time","Hawaiian Standard Time",
                 "Alaskan Standard Time","Central Standard Time (Mexico)","Argentina Standard Time",
                 "Bangladesh Standard Time","Pakistan Standard Time","Turkey Standard Time"}){
    runtime::CityEntry city{"sample",zone,"city"};
    auto result=runtime::LocalTimeFor(city,1735689600000LL);
    CHECK(result.local_minutes>=0 && result.local_minutes<1440);
  }
  runtime::CityEntry nz{"nz","New Zealand Standard Time","Auckland"};
  CHECK_EQ(runtime::LocalTimeFor(nz,1735689600000LL).offset_minutes,780);
  CHECK_EQ(runtime::LocalTimeFor(nz,1751328000000LL).offset_minutes,720);
}

TEST_CASE(WorkspaceTimerClaimOnce) {
  runtime::TimeSession session;
  std::string error;
  int64_t now = 1797200000000LL;
  session.SetClockForTesting([&] {return now;});
  auto* timer = session.EnsureSession("test", runtime::SessionKind::kCountdown, 60000, &error);
  CHECK(timer != nullptr);
  CHECK(session.Start("test", timer->revision, &error));
  now += 70000;
  CHECK_EQ(session.CollectDue(now).size(), size_t{1});
  CHECK(session.CollectDue(now).empty());
  runtime::TimeSession restored;
  CHECK(restored.LoadFromJson(session.Serialize(), &error));
  CHECK(restored.CollectDue(now).empty());
}

TEST_CASE(WorkspaceAttachmentAndLegacyImport) {
  auto dir = FreshDir("workspace-assets");
  Store store;
  std::string error,id;
  CHECK(store.Load(dir,&error));
  CHECK(store.CreateNote("test","body",&id).ok());
  auto file = dir/L"export.txt";
  CHECK(path::WriteFileAtomic(file,"abc",&error));
  CHECK(store.AttachFile(id,store.FindNote(id)->revision,file).ok());
  CHECK(store.AttachFile(id,store.FindNote(id)->revision,file).ok());
  Event event;
  event.title = "all-day";
  event.start_local = "2026-12-31";
  event.end_local = "2027-01-01";
  event.all_day = true;
  CHECK(store.ImportSchedule("source", {event,event}).ok());
  CHECK(store.ImportSchedule("source", {event,event}).ok());
  Store again;
  CHECK(again.Load(dir,&error));
  CHECK_EQ(again.calendar().events.size(),size_t{2});
  CHECK_EQ(again.FindNote(id)->assets.size(),size_t{1});
  CHECK_EQ(again.FindNote(id)->assets.front().sha256,
           std::string("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
  CHECK(again.DeleteNote(id).ok());
  CHECK(again.RestoreTrash(again.trash().front().id,nullptr).ok());
  CHECK_EQ(again.FindNote(id)->assets.front().name,std::string("export.txt"));
}

TEST_CASE(CourseSlotsWeeksAndTrash) {
  auto directory=FreshDir("term-weeks");
  Store store;std::string error,id;
  CHECK(store.Load(directory,&error));
  CHECK(store.CreateCategory({"course-a","春季","#3389EF","local"},&id).ok());
  Event a;a.calendar_id=id;a.title="课程";a.start_local="2026-12-14 08:30";a.end_local="2026-12-14 09:15";
  a.repeat.freq=calendar::RepeatFreq::kWeekly;a.repeat.interval=1;a.repeat.until="2027-01-04";
  a.course_color="#3389EF";a.course_file="lesson.pdf";
  Event b=a;b.start_local="2026-12-16 14:00";b.end_local="2026-12-16 14:45";b.repeat.until="2027-01-06";
  auto invalid=b;invalid.title.clear();
  CHECK(!store.CreateCourseSlots({a,invalid},{}).ok());
  CHECK(store.calendar().events.empty());
  CHECK(store.CreateCourseSlots({a,b},{"2026-12-21"}).ok());
  Store loaded;CHECK(loaded.Load(directory,&error));
  CHECK_EQ(loaded.calendar().events.size(),size_t(2));
  if(loaded.calendar().events.empty())return;
  CHECK_EQ(loaded.calendar().events.front().course_file,a.course_file);
  CHECK_EQ(loaded.calendar().events.front().course_color,a.course_color);
  AgendaQuery q;q.start_date="2026-12-14";q.end_exclusive="2027-01-10";q.category_ids={id};
  auto all=QueryAgenda(q,loaded.calendar(),{},{});
  CHECK_EQ(all.items.size(),size_t(6));
  for(auto& e:all.items)CHECK(e.day<"2026-12-21"||e.day>="2026-12-28");
  CHECK(loaded.DeleteTimetable(id).ok());
  CHECK(loaded.calendar().events.empty());
  CHECK(loaded.calendar().exceptions.empty());
  CHECK(!loaded.calendar().FindCategory(id));
  CHECK_EQ(loaded.trash().size(),size_t(2));
}
