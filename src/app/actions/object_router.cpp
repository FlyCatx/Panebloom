#include "i18n/localization.h"
#include "app/actions/object_router.h"

#include <algorithm>

namespace dw::app {

bool OpenTargetEqual(const OpenTarget& a, const OpenTarget& b) {
  if (a.app != b.app) return false;
  if (a.entity_kind != b.entity_kind) return false;
  if (a.entity_id != b.entity_id) return false;
  // 同一事件的不同实例是不同对象；同一实例的展开与完整窗口是同一对象。
  if (a.occurrence_key != b.occurrence_key) return false;
  if (a.child_id != b.child_id) return false;
  // 视图差异不改变对象身份：从月视图和日程页打开同一条事件应激活同一个详情。
  return true;
}

MissingState ResolveMissing(OpenEntityKind kind, const std::string& entity_id,
                            const content::Store& store, std::string* reason) {
  if (reason) reason->clear();
  if (entity_id.empty()) {
    if (reason) *reason = i18n::T(i18n::S::kObjectRouterMissingId);
    return MissingState::kGone;
  }
  switch (kind) {
    case OpenEntityKind::kNote:
      if (store.FindNote(entity_id)) return MissingState::kPresent;
      if (store.FindTrashEntity("note", entity_id)) {
        if (reason) *reason = i18n::T(i18n::S::kObjectRouterNoteInRecentlyDeleted);
        return MissingState::kInTrash;
      }
      if (reason) *reason = i18n::T(i18n::S::kObjectRouterNoteNoLongerExists);
      return MissingState::kGone;
    case OpenEntityKind::kTask:
      if (store.FindTask(entity_id)) return MissingState::kPresent;
      if (store.FindTrashEntity("task", entity_id)) {
        if (reason) *reason = i18n::T(i18n::S::kObjectRouterTaskInRecentlyDeleted);
        return MissingState::kInTrash;
      }
      if (reason) *reason = i18n::T(i18n::S::kObjectRouterTaskNoLongerExists);
      return MissingState::kGone;
    case OpenEntityKind::kList:
      if (store.FindList(entity_id)) return MissingState::kPresent;
      if (store.FindTrashEntity("list", entity_id)) {
        if (reason) *reason = i18n::T(i18n::S::kObjectRouterListInRecentlyDeleted);
        return MissingState::kInTrash;
      }
      if (reason) *reason = i18n::T(i18n::S::kObjectRouterListNoLongerExists);
      return MissingState::kGone;
    case OpenEntityKind::kNone:
    case OpenEntityKind::kEvent:
    case OpenEntityKind::kCategory:
    case OpenEntityKind::kCity:
    case OpenEntityKind::kSession:
      // 事件、分类、城市与会话不在 content::Store 的 v1 回收站里；
      // 它们的可恢复性由 0.9.6 的日历回收站接口判定（见集成说明）。
      return MissingState::kPresent;
  }
  return MissingState::kPresent;
}

void ObjectRouter::Visit(const OpenTarget& target, const OpenFilters& filters,
                         const std::string& scroll_anchor, int focus_action) {
  // 同一对象重复打开只刷新状态，避免历史里出现两条相同目标。
  if (!entries_.empty() && index_ < entries_.size() &&
      OpenTargetEqual(entries_[index_].target, target)) {
    entries_[index_].filters = filters;
    entries_[index_].scroll_anchor = scroll_anchor;
    entries_[index_].focus_action = focus_action;
    return;
  }
  // 前进后再次导航：丢弃前进区，符合浏览器的分支语义。
  if (index_ + 1 < entries_.size()) {
    entries_.erase(entries_.begin() + static_cast<std::ptrdiff_t>(index_ + 1), entries_.end());
  }
  OpenLocation location;
  location.target = target;
  location.filters = filters;
  location.scroll_anchor = scroll_anchor;
  location.focus_action = focus_action;
  entries_.push_back(std::move(location));
  if (entries_.size() > kMaxHistory) {
    entries_.erase(entries_.begin());
  }
  index_ = entries_.size() - 1;
}

bool ObjectRouter::Back(OpenLocation* location) {
  if (!CanBack()) return false;
  --index_;
  if (location) *location = entries_[index_];
  return true;
}

bool ObjectRouter::Forward(OpenLocation* location) {
  if (!CanForward()) return false;
  ++index_;
  if (location) *location = entries_[index_];
  return true;
}

const OpenLocation& ObjectRouter::current() const {
  // 空历史返回一个稳定的空条目，调用方不必先判空；不要让 operator[] 越界。
  static const OpenLocation kEmpty;
  if (entries_.empty() || index_ >= entries_.size()) return kEmpty;
  return entries_[index_];
}

void ObjectRouter::Clear() {
  entries_.clear();
  index_ = 0;
}

void ObjectRouter::UpdateCurrentState(const std::string& scroll_anchor, int focus_action) {
  if (entries_.empty()) return;
  entries_[index_].scroll_anchor = scroll_anchor;
  entries_[index_].focus_action = focus_action;
}

const char* OpenAppName(OpenApp app) {
  switch (app) {
    case OpenApp::kCalendar:
      return "calendar";
    case OpenApp::kTodo:
      return "todo";
    case OpenApp::kNotes:
      return "notes";
    case OpenApp::kClock:
      return "clock";
  }
  return "unknown";
}

const char* OpenViewName(OpenView view) {
  switch (view) {
    case OpenView::kMonth:
      return "month";
    case OpenView::kWeek:
      return "week";
    case OpenView::kDay:
      return "day";
    case OpenView::kYear:
      return "year";
    case OpenView::kAgenda:
      return "agenda";
    case OpenView::kTodoToday:
      return "todo.today";
    case OpenView::kTodoPlanned:
      return "todo.planned";
    case OpenView::kTodoAll:
      return "todo.all";
    case OpenView::kTodoDone:
      return "todo.done";
    case OpenView::kTodoList:
      return "todo.list";
    case OpenView::kNoteList:
      return "note.list";
    case OpenView::kNoteBody:
      return "note.body";
    case OpenView::kClockWorld:
      return "clock.world";
    case OpenView::kClockAlarm:
      return "clock.alarm";
    case OpenView::kClockStopwatch:
      return "clock.stopwatch";
    case OpenView::kClockTimer:
      return "clock.timer";
    case OpenView::kClockFocus:
      return "clock.focus";
  }
  return "unknown";
}

const char* OpenEntityKindName(OpenEntityKind kind) {
  switch (kind) {
    case OpenEntityKind::kNone:
      return "none";
    case OpenEntityKind::kEvent:
      return "event";
    case OpenEntityKind::kTask:
      return "task";
    case OpenEntityKind::kNote:
      return "note";
    case OpenEntityKind::kList:
      return "list";
    case OpenEntityKind::kCategory:
      return "category";
    case OpenEntityKind::kCity:
      return "city";
    case OpenEntityKind::kSession:
      return "session";
  }
  return "unknown";
}

}  // namespace dw::app
