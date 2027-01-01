// 日程事件的增删改查。主要接口为 CollectAffectedDates、OriginalStartOf、HourMinute。
#include "i18n/localization.h"
#include <algorithm>
#include <cstdio>
#include <utility>

#include "cJSON.h"
#include "common/json.h"
#include "common/strings.h"
#include "content/calendar_content.h"
#include "content/content_store.h"

namespace dw::content {
namespace {

void CollectAffectedDates(const Event& event, std::vector<std::string>* dates) {
  if (!dates) return;
  const LocalSpan span = EventLocalSpan(event);
  if (!span.valid) return;
  dates->push_back(calendar::FormatDate(span.start_date));
  const calendar::Date last = calendar::AddDays(span.end_date, -1);
  dates->push_back(calendar::FormatDate(calendar::CompareDate(last, span.start_date) > 0
                                            ? last
                                            : span.start_date));
}

// 功能：从实例键取出该实例的原始当地起点。实例键格式为
// "<事件ID>@<该实例原始起点>[#<可见片段日期>]"；取不到时退回事件自身起点。
std::string OriginalStartOf(const Event& event, const std::string& occurrence_key) {
  if (occurrence_key.empty()) return event.start_local;
  const size_t at = occurrence_key.find('@');
  if (at == std::string::npos) return event.start_local;
  std::string tail = occurrence_key.substr(at + 1);
  const size_t hash = tail.find('#');
  if (hash != std::string::npos) tail = tail.substr(0, hash);
  return tail.empty() ? event.start_local : tail;
}

// 功能：把分钟数格式化为 HH:MM。
std::string HourMinute(int minute) {
  char buffer[8] = {};
  _snprintf_s(buffer, sizeof(buffer), _TRUNCATE, "%02d:%02d", minute / 60, minute % 60);
  return std::string(buffer);
}

// 功能：解析 "YYYY-MM-DD HH:MM"。失败返回 false。
bool ParseStart(const std::string& text, calendar::Date* date, int* minute) {
  if (!date || !minute || text.size() < 16 || text[13] != ':') return false;
  if (!calendar::ParseDate(text.substr(0, 10), date)) return false;
  const char* hour = text.c_str() + 11;
  if (hour[0] < '0' || hour[0] > '9' || hour[1] < '0' || hour[1] > '9' || hour[3] < '0' ||
      hour[3] > '9' || hour[4] < '0' || hour[4] > '9') {
    return false;
  }
  const int value = ((hour[0] - '0') * 10 + (hour[1] - '0')) * 60 + (hour[3] - '0') * 10 +
                    (hour[4] - '0');
  if (value > 1439) return false;
  *minute = value;
  return true;
}

// 功能：更新 ChangeSet 的公共尾部（条目数、版本、结果码）。
void FinishChange(ChangeSet* change, const Result& result, uint64_t revision,
                  uint64_t saved_revision) {
  if (!change) return;
  change->code = result.code;
  change->revision = revision;
  change->saved_revision = saved_revision;
}

}  // namespace

// ---- 事件 -----------------------------------------------------------------

Result Store::ImportSchedule(const std::string& source, const std::vector<Event>& events) {
  if (!loaded_ || read_only_) return Fail(ResultCode::kInvalid, "read-only");
  if (events.empty() || calendar_.FindCategory(source)) return {};
  CalendarCategory category{source, i18n::T(i18n::S::kContentStoreEventsImportedEvents), "#C868ED", "imported"};
  std::string error;
  if(source.starts_with("course-")){category.name="原课程表";category.source="local";}
  if (IdExists(source) || !ValidateCategory(category, &error) ||
      calendar_.categories.size() >= kMaxCategoryCount ||
      calendar_.events.size() + events.size() > kMaxEventCount)
    return Fail(ResultCode::kLimit, "schedule source limit");
  auto batch = events;
  for (size_t i = 0; i < batch.size(); ++i) {
    auto& event = batch[i];
    event.id = source + "-" + std::to_string(i);
    event.calendar_id = source;
    event.revision = 1;
    event.created_at = event.updated_at = NowUnixMs();
    if (IdExists(event.id) || !ValidateEvent(event, &error))
      return Fail(ResultCode::kInvalid, error);
  }
  calendar_.categories.push_back(category);
  calendar_.events.insert(calendar_.events.end(), batch.begin(), batch.end());
  ++revision_;
  return Commit();
}

Result Store::CreateCalendarEvent(const Event& event, std::string* id) {
  if (!loaded_) return Fail(ResultCode::kInvalid, i18n::T(i18n::S::kContentStoreEventsLibraryNotLoaded));
  if (read_only_) return Fail(ResultCode::kInvalid, i18n::T(i18n::S::kContentStoreEventsReadOnlyLibrary));
  std::string reason;
  Event stored = event;
  stored.id = event.id.empty() ? NewId("event-") : event.id;
  if (!ValidateEvent(stored, &reason)) return Fail(ResultCode::kInvalid, reason);
  if (calendar_.events.size() >= kMaxEventCount) {
    return Fail(ResultCode::kLimit, i18n::T(i18n::S::kContentStoreEventsTooManyEvents));
  }
  if (!calendar_.FindCategory(event.calendar_id)) {
    return Fail(ResultCode::kNotFound, i18n::T(i18n::S::kContentStoreEventsCategoryMissing));
  }

  // IdExists 只覆盖 notes/lists/tasks/trash，必须同时查日历自己的 ID 空间。
  if (calendar_.FindEvent(stored.id) || IdExists(stored.id)) {
    return Fail(ResultCode::kConflict, i18n::T(i18n::S::kContentStoreEventsDuplicateEventId));
  }
  stored.revision = 1;
  stored.updated_at = NowUnixMs();
  if (stored.created_at == 0) stored.created_at = stored.updated_at;

  ++revision_;
  calendar_.events.push_back(stored);
  last_change_ = ChangeSet{};
  last_change_.operation_id = NewId("op-");
  last_change_.expected_revision = 0;
  last_change_.affected_ids.push_back(stored.id);
  CollectAffectedDates(stored, &last_change_.affected_dates);

  const Result result = Commit();
  FinishChange(&last_change_, result, revision_, saved_revision_);
  if (id) *id = stored.id;
  return result;
}

Result Store::UpdateEvent(const std::string& id, uint64_t expected_revision,
                          const Event& event) {
  if (!loaded_) return Fail(ResultCode::kInvalid, i18n::T(i18n::S::kContentStoreEventsLibraryNotLoaded));
  if (read_only_) return Fail(ResultCode::kInvalid, i18n::T(i18n::S::kContentStoreEventsReadOnlyLibrary));
  Event* existing = calendar_.FindEvent(id);
  if (!existing) return Fail(ResultCode::kNotFound, i18n::T(i18n::S::kContentStoreEventsEventNotFound));
  if (expected_revision != 0 && existing->revision != expected_revision) {
    return Fail(ResultCode::kConflict, i18n::T(i18n::S::kContentStoreEventsEventChangedInAnotherView));
  }
  std::string reason;
  Event stored = event;
  stored.id = event.id.empty() ? NewId("event-") : event.id;
  if (!ValidateEvent(stored, &reason)) return Fail(ResultCode::kInvalid, reason);
  if (!calendar_.FindCategory(event.calendar_id)) {
    return Fail(ResultCode::kNotFound, i18n::T(i18n::S::kContentStoreEventsCategoryMissing));
  }

  const std::string previous_start = existing->start_local;
  Event updated = event;
  updated.id = id;  // ID 不允许通过更新改变
  updated.revision = existing->revision + 1;
  updated.created_at = existing->created_at;
  updated.updated_at = NowUnixMs();

  ++revision_;
  *existing = updated;
  // 起点变化后，以旧起点为键的实例例外全部失去意义；一并清理，避免恢复出幽灵实例。
  if (previous_start != updated.start_local) {
    calendar_.exceptions.erase(
        std::remove_if(calendar_.exceptions.begin(), calendar_.exceptions.end(),
                       [&](const EventException& exception) {
                         return exception.series_id == id &&
                                exception.original_local_start == previous_start;
                       }),
        calendar_.exceptions.end());
  }

  last_change_ = ChangeSet{};
  last_change_.operation_id = NewId("op-");
  last_change_.expected_revision = expected_revision;
  last_change_.affected_ids.push_back(id);
  if (previous_start != updated.start_local) {
    // 改期要撤销旧排期：提醒队列按受影响日期重新生成，不沿用旧时刻。
    last_change_.affected_dates.push_back(previous_start.substr(0, 10));
  }
  CollectAffectedDates(updated, &last_change_.affected_dates);

  const Result result = Commit();
  FinishChange(&last_change_, result, revision_, saved_revision_);
  return result;
}

Result Store::DeleteEvent(const std::string& id) {
  auto status=StageDeletion(id);
  if(!status.ok())return status;
  auto result=Commit();
  FinishChange(&last_change_,result,revision_,saved_revision_);
  return result;
}

Result Store::StageDeletion(const std::string& id) {
  if (!loaded_) return Fail(ResultCode::kInvalid, i18n::T(i18n::S::kContentStoreEventsLibraryNotLoaded));
  if (read_only_) return Fail(ResultCode::kInvalid, i18n::T(i18n::S::kContentStoreEventsReadOnlyLibrary));
  const auto found = std::find_if(calendar_.events.begin(), calendar_.events.end(),
                                  [&id](const Event& event) { return event.id == id; });
  if (found == calendar_.events.end()) return Fail(ResultCode::kNotFound, i18n::T(i18n::S::kContentStoreEventsEventNotFound));

  const Event removed = *found;
  // 系列例外随系列一起进回收站 payload，恢复后不会留下孤立实例。
  CalendarContent payload;
  payload.events.push_back(removed);
  for (const EventException& exception : calendar_.exceptions) {
    if (exception.series_id == id) payload.exceptions.push_back(exception);
  }
  cJSON* root = cJSON_CreateObject();
  std::string payload_text;
  if (root) {
    WriteCalendarContent(root, payload);
    char* printed = cJSON_PrintUnformatted(root);
    if (printed) {
      payload_text = printed;
      cJSON_free(printed);
    }
    cJSON_Delete(root);
  }
  if (payload_text.empty()) return Fail(ResultCode::kSaveFailed, i18n::T(i18n::S::kContentStoreEventsCannotSerializeDeletedEvent));

  ++revision_;
  calendar_.events.erase(found);
  calendar_.exceptions.erase(
      std::remove_if(calendar_.exceptions.begin(), calendar_.exceptions.end(),
                     [&id](const EventException& exception) { return exception.series_id == id; }),
      calendar_.exceptions.end());

  TrashEntry entry;
  entry.id = NewId("trash-");
  entry.kind = "event";
  entry.title = removed.title;
  entry.deleted_at = NowUnixMs();
  entry.payload = std::move(payload_text);
  trash_.push_back(entry);

  last_change_ = ChangeSet{};
  last_change_.operation_id = NewId("op-");
  last_change_.affected_ids.push_back(id);
  CollectAffectedDates(removed, &last_change_.affected_dates);

  return {};
}

// 将整个课表的课程送入回收站。序列化失败则撤销尚未提交的删除。
Result Store::DeleteTimetable(const std::string& id){
 const auto* cat=calendar_.FindCategory(id);
 if(!loaded_||read_only_||!id.starts_with("course-")||!cat||!cat->writable)return Fail(ResultCode::kInvalid,"课表不可删除");
 auto before=calendar_;auto rev=revision_;auto count=trash_.size();auto change=last_change_;
 for(auto& e:before.events)if(e.calendar_id==id){
 auto r=StageDeletion(e.id);
 if(!r.ok()){calendar_=std::move(before);revision_=rev;trash_.resize(count);last_change_=change;return r;}
 }
 return DeleteCategory(id);
}

// 每个时段一个周重复系列。未勾选的周用取消例外表示，日历和提醒共用规则。
Result Store::CreateCourseSlots(std::vector<Event> batch,const std::vector<std::string>& skipped){
 if(!loaded_||read_only_||batch.empty()||batch.size()>16||skipped.size()>60||
 calendar_.events.size()+batch.size()>kMaxEventCount||calendar_.exceptions.size()+batch.size()*skipped.size()>kMaxExceptionCount)
 return Fail(ResultCode::kLimit,"无法写入课表或已超出容量");
 std::vector<EventException> exclusions;
 auto group=NewId("lesson-");
 size_t index=0;
 for(auto& event:batch){
 auto* category=calendar_.FindCategory(event.calendar_id);
 if(!category||!category->writable||!event.calendar_id.starts_with("course-"))return Fail(ResultCode::kInvalid,"无效课表");
 event.id=group+"-"+std::to_string(index++);
 event.revision=1;event.created_at=event.updated_at=NowUnixMs();
 std::string reason;
 if(IdExists(event.id)||!ValidateEvent(event,&reason)||event.course_file.size()>4096||event.course_color.size()>7)return Fail(ResultCode::kInvalid,reason);
 calendar::Date day{};
 if(!calendar::ParseDate(event.start_local.substr(0,10),&day))return Fail(ResultCode::kInvalid,"无效上课日期");
 for(auto& monday:skipped){
 calendar::Date week{};
 if(!calendar::ParseDate(monday,&week))return Fail(ResultCode::kInvalid,"无效周次");
 auto original=calendar::FormatDate(calendar::AddDays(week,calendar::DayOfWeekMonday(day)));
 if(original<event.start_local.substr(0,10)||original>event.repeat.until)continue;
 EventException ex;ex.series_id=event.id;ex.cancelled=true;ex.original_local_start=original+event.start_local.substr(10);ex.revision=1;
 exclusions.push_back(ex);
 }
 }
 last_change_={};last_change_.operation_id=NewId("op-");
 for(auto& e:batch){last_change_.affected_ids.push_back(e.id);CollectAffectedDates(e,&last_change_.affected_dates);calendar_.events.push_back(std::move(e));}
 calendar_.exceptions.insert(calendar_.exceptions.end(),exclusions.begin(),exclusions.end());
 ++revision_;auto result=Commit();FinishChange(&last_change_,result,revision_,saved_revision_);return result;
}

Result Store::SetEventDone(const std::string& id, const std::string& occurrence_key,
                           bool done) {
  if (!loaded_) return Fail(ResultCode::kInvalid, i18n::T(i18n::S::kContentStoreEventsLibraryNotLoaded));
  if (read_only_) return Fail(ResultCode::kInvalid, i18n::T(i18n::S::kContentStoreEventsReadOnlyLibrary));
  const Event* event = calendar_.FindEvent(id);
  if (!event) return Fail(ResultCode::kNotFound, i18n::T(i18n::S::kContentStoreEventsEventNotFound));
  const CalendarCategory* category = calendar_.FindCategory(event->calendar_id);
  if (category && !category->writable) {
    return Fail(ResultCode::kInvalid, i18n::T(i18n::S::kContentStoreEventsReadOnlyEvent));
  }

  const std::string original_start = OriginalStartOf(*event, occurrence_key);
  auto existing = std::find_if(
      calendar_.exceptions.begin(), calendar_.exceptions.end(),
      [&](const EventException& exception) {
        return exception.series_id == id && exception.original_local_start == original_start;
      });
  if (existing != calendar_.exceptions.end() && existing->done == done) {
    // 无变化时不产生语义变更，也不留上一次的 ChangeSet 给调用方误用。
    last_change_ = ChangeSet{};
    return Result{};
  }

  ++revision_;
  if (existing == calendar_.exceptions.end()) {
    EventException exception;
    exception.series_id = id;
    exception.original_local_start = original_start;
    exception.done = done;
    exception.revision = 1;
    calendar_.exceptions.push_back(exception);
  } else {
    existing->done = done;
    ++existing->revision;
  }

  last_change_ = ChangeSet{};
  last_change_.operation_id = NewId("op-");
  last_change_.affected_ids.push_back(id);
  CollectAffectedDates(*event, &last_change_.affected_dates);

  const Result result = Commit();
  FinishChange(&last_change_, result, revision_, saved_revision_);
  return result;
}

Result Store::MoveEventOccurrence(const std::string& id, const std::string& occurrence_key,
                                  const std::string& new_start_local) {
  if (!loaded_) return Fail(ResultCode::kInvalid, i18n::T(i18n::S::kContentStoreEventsLibraryNotLoaded));
  if (read_only_) return Fail(ResultCode::kInvalid, i18n::T(i18n::S::kContentStoreEventsReadOnlyLibrary));
  const Event* event = calendar_.FindEvent(id);
  if (!event) return Fail(ResultCode::kNotFound, i18n::T(i18n::S::kContentStoreEventsEventNotFound));
  const CalendarCategory* category = calendar_.FindCategory(event->calendar_id);
  if (category && !category->writable) {
    return Fail(ResultCode::kInvalid, i18n::T(i18n::S::kContentStoreEventsCannotRescheduleReadOnlyEvent));
  }
  const LocalSpan span = EventLocalSpan(*event);
  if (!span.valid) return Fail(ResultCode::kInvalid, i18n::T(i18n::S::kContentStoreEventsInvalidEventTimes));

  calendar::Date moved_date;
  int moved_minute = 0;
  if (!ParseStart(new_start_local, &moved_date, &moved_minute)) {
    return Fail(ResultCode::kInvalid, i18n::T(i18n::S::kContentStoreEventsInvalidStart));
  }

  // 只移动起点，时长保持不变；结束按同一时长推算。
  const int duration = calendar::ShiftOccurrenceDate(span.start_date, span.end_date) * 1440 +
                       (span.end_minute - span.start_minute);
  const int total = moved_minute + duration;
  const calendar::Date end_date = calendar::AddDays(moved_date, total / 1440);
  const int end_minute = total % 1440;
  const std::string override_end = calendar::FormatDate(end_date) + " " +
                                   HourMinute(end_minute);
  const std::string original_start = OriginalStartOf(*event, occurrence_key);

  ++revision_;
  auto existing = std::find_if(
      calendar_.exceptions.begin(), calendar_.exceptions.end(),
      [&](const EventException& exception) {
        return exception.series_id == id && exception.original_local_start == original_start;
      });
  if (existing == calendar_.exceptions.end()) {
    EventException exception;
    exception.series_id = id;
    exception.original_local_start = original_start;
    exception.override_start_local = new_start_local;
    exception.override_end_local = override_end;
    exception.revision = 1;
    calendar_.exceptions.push_back(exception);
  } else {
    existing->override_start_local = new_start_local;
    existing->override_end_local = override_end;
    ++existing->revision;
  }

  last_change_ = ChangeSet{};
  last_change_.operation_id = NewId("op-");
  last_change_.affected_ids.push_back(id);
  last_change_.affected_dates.push_back(original_start.substr(0, 10));
  last_change_.affected_dates.push_back(new_start_local.substr(0, 10));

  const Result result = Commit();
  FinishChange(&last_change_, result, revision_, saved_revision_);
  return result;
}

// ---- 分类 -----------------------------------------------------------------

Result Store::CreateCategory(const CalendarCategory& category, std::string* id) {
  if (!loaded_) return Fail(ResultCode::kInvalid, i18n::T(i18n::S::kContentStoreEventsLibraryNotLoaded));
  if (read_only_) return Fail(ResultCode::kInvalid, i18n::T(i18n::S::kContentStoreEventsReadOnlyLibrary));
  std::string reason;
  CalendarCategory stored = category;
  stored.id = category.id.empty() ? NewId("cat-") : category.id;
  if (!ValidateCategory(stored, &reason)) return Fail(ResultCode::kInvalid, reason);
  if (calendar_.categories.size() >= kMaxCategoryCount) {
    return Fail(ResultCode::kLimit, i18n::T(i18n::S::kContentStoreEventsTooManyCategories));
  }

  if (calendar_.FindCategory(stored.id) || IdExists(stored.id)) {
    return Fail(ResultCode::kConflict, i18n::T(i18n::S::kContentStoreEventsDuplicateCategoryId));
  }

  ++revision_;
  calendar_.categories.push_back(stored);
  last_change_ = ChangeSet{};
  last_change_.operation_id = NewId("op-");
  last_change_.affected_ids.push_back(stored.id);
  const Result result = Commit();
  FinishChange(&last_change_, result, revision_, saved_revision_);
  if (id) *id = stored.id;
  return result;
}

Result Store::UpdateCategory(const std::string& id, const CalendarCategory& category) {
  if (!loaded_) return Fail(ResultCode::kInvalid, i18n::T(i18n::S::kContentStoreEventsLibraryNotLoaded));
  if (read_only_) return Fail(ResultCode::kInvalid, i18n::T(i18n::S::kContentStoreEventsReadOnlyLibrary));
  CalendarCategory* existing = nullptr;
  for (CalendarCategory& candidate : calendar_.categories) {
    if (candidate.id == id) existing = &candidate;
  }
  if (!existing) return Fail(ResultCode::kNotFound, i18n::T(i18n::S::kContentStoreEventsCategoryMissing2));
  if (!existing->writable) return Fail(ResultCode::kInvalid, i18n::T(i18n::S::kContentStoreEventsCannotEditReadOnlySource));
  std::string reason;
  CalendarCategory stored = category;
  stored.id = category.id.empty() ? NewId("cat-") : category.id;
  if (!ValidateCategory(stored, &reason)) return Fail(ResultCode::kInvalid, reason);

  ++revision_;
  CalendarCategory updated = category;
  updated.id = id;
  updated.source = existing->source;
  updated.writable = existing->writable;
  *existing = updated;

  last_change_ = ChangeSet{};
  last_change_.operation_id = NewId("op-");
  last_change_.affected_ids.push_back(id);
  const Result result = Commit();
  FinishChange(&last_change_, result, revision_, saved_revision_);
  return result;
}

Result Store::DeleteCategory(const std::string& id) {
  if (!loaded_) return Fail(ResultCode::kInvalid, i18n::T(i18n::S::kContentStoreEventsLibraryNotLoaded));
  if (read_only_) return Fail(ResultCode::kInvalid, i18n::T(i18n::S::kContentStoreEventsReadOnlyLibrary));
  const auto found = std::find_if(calendar_.categories.begin(), calendar_.categories.end(),
                                  [&id](const CalendarCategory& category) {
                                    return category.id == id;
                                  });
  if (found == calendar_.categories.end()) return Fail(ResultCode::kNotFound, i18n::T(i18n::S::kContentStoreEventsCategoryMissing2));
  if (!found->writable) return Fail(ResultCode::kInvalid, i18n::T(i18n::S::kContentStoreEventsCannotDeleteReadOnlySource));
  for (const Event& event : calendar_.events) {
    if (event.calendar_id == id) {
      // 有事件的分类不允许直接删除，避免产生孤儿事件；由调用方先迁移或删除事件。
      return Fail(ResultCode::kConflict, i18n::T(i18n::S::kContentStoreEventsCategoryStillInUse));
    }
  }

  ++revision_;
  calendar_.categories.erase(found);
  last_change_ = ChangeSet{};
  last_change_.operation_id = NewId("op-");
  last_change_.affected_ids.push_back(id);
  const Result result = Commit();
  FinishChange(&last_change_, result, revision_, saved_revision_);
  return result;
}

// ---- 回收站恢复 ------------------------------------------------------------

Result Store::RestoreEventFromTrash(const std::string& trash_id, std::string* restored_id) {
  if (!loaded_) return Fail(ResultCode::kInvalid, i18n::T(i18n::S::kContentStoreEventsLibraryNotLoaded));
  if (read_only_) return Fail(ResultCode::kInvalid, i18n::T(i18n::S::kContentStoreEventsReadOnlyLibrary));
  const TrashEntry* entry = FindTrash(trash_id);
  if (!entry || entry->kind != "event") return Fail(ResultCode::kNotFound, i18n::T(i18n::S::kContentStoreEventsTrashItemMissing));

  json::Limits limits;
  limits.max_bytes = kMaxFileBytes;
  json::Document document;
  std::string parse_error;
  if (!json::Document::Parse(entry->payload, limits, &document, &parse_error)) {
    return Fail(ResultCode::kInvalid, i18n::T(i18n::S::kContentStoreEventsInvalidEventInTrash) + parse_error);
  }
  CalendarContent recovered;
  if (!ParseCalendarContent(document.root(), &recovered, &parse_error)) {
    return Fail(ResultCode::kInvalid, i18n::T(i18n::S::kContentStoreEventsCannotRestoreEvent) + parse_error);
  }
  if (recovered.events.empty()) return Fail(ResultCode::kInvalid, i18n::T(i18n::S::kContentStoreEventsNoEventInTrash));

  // 分类被删除时落到第一个可写分类，并在结果里保留可定位的说明，不静默丢弃事件。
  std::string fallback;
  for (const CalendarCategory& category : calendar_.categories) {
    if (category.writable) {
      fallback = category.id;
      break;
    }
  }
  for (Event& event : recovered.events) {
    if (IdExists(event.id)) return Fail(ResultCode::kConflict, "event id already in use");
    if (calendar_.FindCategory(event.calendar_id)) continue;
    if (fallback.empty()) return Fail(ResultCode::kInvalid, i18n::T(i18n::S::kContentStoreEventsNoCalendarCategory));
    event.calendar_id = fallback;
  }

  ++revision_;
  for (const auto& event : recovered.events) calendar_.events.push_back(event);
  for (EventException& exception : recovered.exceptions) {
    calendar_.exceptions.push_back(std::move(exception));
  }
  trash_.erase(std::find_if(trash_.begin(), trash_.end(),
                            [&](const TrashEntry& item) { return item.id == trash_id; }),
               trash_.end());

  last_change_ = ChangeSet{};
  last_change_.operation_id = NewId("op-");
  for (const Event& event : recovered.events) {
    last_change_.affected_ids.push_back(event.id);
    CollectAffectedDates(event, &last_change_.affected_dates);
  }
  const Result result = Commit();
  FinishChange(&last_change_, result, revision_, saved_revision_);
  if (result.ok() && restored_id && !recovered.events.empty()) {
    *restored_id = recovered.events.front().id;
  }
  return result;
}

ChangeSet Store::last_change() const { return last_change_; }

void Store::ClearLastChange() { last_change_ = ChangeSet{}; }

}  // namespace dw::content
