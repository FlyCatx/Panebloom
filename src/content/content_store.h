// Store 持有笔记、清单和日程，Load 恢复本地状态。调用方负责串行变更。
#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <utility>
#include <vector>
#include "content/calendar_content.h"
#include "content/note_assets.h"

namespace dw::content {

enum class ResultCode { kOk, kNotFound, kConflict, kInvalid, kLimit, kSaveFailed };

struct Result {
  ResultCode code = ResultCode::kOk;
  std::string message;

  bool ok() const { return code == ResultCode::kOk; }
  bool save_failed() const { return code == ResultCode::kSaveFailed; }
};

enum class SaveState { kIdle, kSaving, kSaved, kFailed };

struct Note {
  std::string id;
  std::string title;
  std::string body;
  int64_t created_at = 0;
  int64_t updated_at = 0;
  uint64_t revision = 0;
  std::string line_styles;
  std::string rich_text;
  std::vector<NoteAsset> assets;
  std::string folder_id;
  bool pinned = false;
};

// 列表外观跟随列表一起保存，旧数据使用橙色列表图标。
struct ListStyle {
  int color=1;
  std::string icon;
  bool shopping=false;
};

struct TaskList {
  std::string id;
  std::string name;
  int64_t created_at = 0;
  int64_t updated_at = 0;
  uint64_t revision = 0;
  ListStyle style;
};

struct TaskDetails {
  int priority = 0;
  std::string notes;
  bool flagged=false;
  std::string tags;
  std::string location;
  std::string repeat;  // 与日历共用规范化重复规则。
};

struct Task {
  std::string id;
  std::string list_id;
  std::string title;
  bool done = false;
  int sort = 0;
  std::string due_date;
  int64_t created_at = 0;
  int64_t updated_at = 0;
  uint64_t revision = 0;
  std::string due_time;
  TaskDetails details;
  int reminder_minutes = 0;  // -1 disabled, 0 at due time
};

// 功能：一次写入的语义结果。UI 与提醒服务只接受已提交版本。
// 说明：notify 侧必须用 affected_dates 定点刷新，不能整表重绘；
//       保存失败时 revision 前进而 saved_revision 未变，界面据此显示“未保存”。
struct ChangeSet {
  std::string operation_id;
  uint64_t expected_revision = 0;
  uint64_t revision = 0;
  uint64_t saved_revision = 0;
  std::vector<std::string> affected_dates;  // YYYY-MM-DD
  std::vector<std::string> affected_ids;
  ResultCode code = ResultCode::kOk;

  bool saved() const { return code == ResultCode::kOk && revision == saved_revision; }
};
struct TrashEntry {
  std::string id;
  std::string kind;  // note | task | list
  std::string title;
  int64_t deleted_at = 0;
  std::string payload;  // JSON object with the deleted entity/entities
};

// Single-writer content service for notes, todo lists and tasks. The host owns
// the only instance; the management center, desktop widgets and calendar all
// observe this same state. All mutations update memory first and then commit
// the whole content document atomically; when the commit fails the in-memory
// draft is retained and SaveState becomes kFailed so the UI can retry without
// pretending the content was saved.
class Store {
 public:
  Store() = default;
  // 功能：以只读局部对象构造固定组件预览；调用方无需加载或保存配置。
  Store(std::vector<Note> notes, std::vector<TaskList> lists, std::vector<Task> tasks)
      : notes_(std::move(notes)), lists_(std::move(lists)), tasks_(std::move(tasks)) {}
  ~Store() = default;
  Store(const Store&) = delete;
  Store& operator=(const Store&) = delete;

  bool Load(const std::filesystem::path& data_dir, std::string* error);

  // Test/fault-injection hook. When enabled, commits fail without touching the
  // existing file; memory keeps the draft.
  void SetFailWritesForTest(bool enabled) { fail_writes_ = enabled; }

  uint64_t revision() const { return revision_; }
  uint64_t saved_revision() const { return saved_revision_; }
  SaveState save_state() const { return save_state_; }
  const std::string& last_error() const { return last_error_; }
  const std::string& load_warning() const { return load_warning_; }
  const std::filesystem::path& path() const { return path_; }
  const std::filesystem::path& backup_dir() const { return backup_dir_; }
  int64_t last_saved_unix_ms() const { return last_saved_unix_ms_; }

  const std::vector<Note>& notes() const { return notes_; }
  const std::vector<TaskList>& lists() const { return lists_; }
  const std::vector<Task>& tasks() const { return tasks_; }
  const std::vector<TrashEntry>& trash() const { return trash_; }
  // 功能：内容 v2 的日历分类、事件与重复例外。只读；写入必须走下面的命令。
  const CalendarContent& calendar() const { return calendar_; }

  const Note* FindNote(const std::string& id) const;
  const TaskList* FindList(const std::string& id) const;
  const Task* FindTask(const std::string& id) const;
  const TrashEntry* FindTrash(const std::string& id) const;
  // 功能：按实体 kind（note/task/list）和原 ID 查找回收站记录，用于区分
  // “已删除可恢复”和“永久缺失”。payload 损坏时返回 nullptr。
  const TrashEntry* FindTrashEntity(const std::string& kind,
                                    const std::string& entity_id) const;

  const TaskList* DefaultList() const;
  std::string DefaultListId() const;

  Result CreateNote(const std::string& title, const std::string& body, std::string* id,
                    const std::string& styles = {}, const std::string& folder = {}, const std::string& rich = {});
  Result AttachFile(const std::string& id, uint64_t expected, const std::filesystem::path& source);
  Result CreateFolder(const std::string& name, std::string* id);
  Result OrganizeNote(const std::string& id, uint64_t expected, const std::string& folder, bool pinned);
  const std::vector<TaskList>& folders() const { return folders_; }
  Result UpdateNote(const std::string& id, uint64_t expected_revision,
                    const std::string& title, const std::string& body,
                    const std::string* styles = nullptr, const std::string* rich = nullptr);
  Result DeleteNote(const std::string& id);

  Result CreateList(const std::string& name, std::string* id, const ListStyle& style = {});
  Result RenameList(const std::string& id, uint64_t expected_revision,
                    const std::string& name);
  Result DeleteList(const std::string& id);

  Result CreateTask(const std::string& list_id, const std::string& title,
                    const std::string& due_date, std::string* id, const std::string& time = {}, int reminder = 0,
                    const TaskDetails& details = {});
  Result UpdateTask(const std::string& id, uint64_t expected_revision,
                    const std::string& title, const std::string& due_date, bool done,
                    const std::string* time = nullptr, int reminder = -2,
                    const TaskDetails* details = nullptr, const std::string* destination = nullptr);
  Result UndoTaskChange();
  Result SetTaskDone(const std::string& id, bool done);
  Result MoveTask(const std::string& id, int direction);
  Result DeleteTask(const std::string& id);

  Result RestoreTrash(const std::string& trash_id, std::string* restored_id = nullptr);
  Result PurgeTrash(const std::string& trash_id);
  Result PurgeTrash();
  // 功能：从回收站恢复一条事件（kind == "event"）。分类缺失时落到默认分类。
  Result RestoreEventFromTrash(const std::string& trash_id,
                               std::string* restored_id = nullptr);
  Result RetrySave();
  // ---- 0.9.6 日历写入 ----------------------------------------------------
  // 全部命令遵守同一规则：先校验、再改内存、最后一次原子提交；提交失败保留内存草稿，
  // SaveState 变为 kFailed，由 RetrySave 重试。expected_revision 为 0 表示不校验。
  Result ImportSchedule(const std::string& source, const std::vector<Event>& events);
  Result CreateCourseSlots(std::vector<Event> events,const std::vector<std::string>& skipped);
  Result DeleteTimetable(const std::string& id);
  Result CreateCalendarEvent(const Event& event, std::string* id);
  Result UpdateEvent(const std::string& id, uint64_t expected_revision, const Event& event);
  // 删除事件时连同该系列的例外一起进入回收站，恢复后不留孤儿实例。
  Result DeleteEvent(const std::string& id);
  // 完成状态按实例保存；occurrence_key 为空时作用于事件自身。
  Result SetEventDone(const std::string& id, const std::string& occurrence_key, bool done);
  // 只移动指定实例的起点，时长保持不变；原实例键继续指向原对象。
  Result MoveEventOccurrence(const std::string& id, const std::string& occurrence_key,
                             const std::string& new_start_local);

  Result CreateCategory(const CalendarCategory& category, std::string* id);
  Result UpdateCategory(const std::string& id, const CalendarCategory& category);
  // 分类下仍有事件时拒绝删除，避免产生孤儿事件。
  Result DeleteCategory(const std::string& id);

  ChangeSet last_change() const;
  void ClearLastChange();

  // Aggregates used by the calendar and todos. A single task change updates the
  // content state and all views derive from these queries.
  std::map<std::string, int> OpenCountsByDate() const;
  int OpenCountForDate(const std::string& date) const;
  std::vector<const Task*> OpenTasksForDate(const std::string& date) const;
  std::vector<const Task*> TasksForList(const std::string& list_id,
                                        bool include_done = true) const;
  int OpenCountForList(const std::string& list_id) const;

  static constexpr size_t kMaxNoteBodyBytes = 64 * 1024;
  static constexpr size_t kMaxNoteTitleBytes = 200;
  static constexpr size_t kMaxListNameBytes = 120;
  static constexpr size_t kMaxTaskTitleBytes = 512;
  static constexpr size_t kMaxFileBytes = 8 * 1024 * 1024;

 private:
  struct ParsedState {
    uint64_t revision = 0;
    std::vector<TaskList> folders;
    std::vector<Note> notes;
    std::vector<TaskList> lists;
    std::vector<Task> tasks;
    CalendarContent calendar;
    std::vector<TrashEntry> trash;
  };

  bool LoadFromPath(const std::filesystem::path& path, ParsedState* state,
                    std::string* error, bool* unsupported_version) const;
  void Adopt(ParsedState state);
  std::string Serialize() const;
  Result StageDeletion(const std::string& id);
  Result Commit();
  Result Fail(ResultCode code, const std::string& message) const;
  void BackupBeforeWrite();
  std::string NewId(const char* prefix) const;
  bool IdExists(const std::string& id) const;
  std::string MakeTrashTitle(const std::string& kind, const std::string& title,
                             const std::string& fallback) const;

  std::filesystem::path data_dir_;
  std::filesystem::path path_;
  std::filesystem::path backup_dir_;
  std::vector<TaskList> folders_;
  std::vector<Note> notes_;
  std::vector<TaskList> lists_;
  std::vector<Task> tasks_;
  std::vector<std::pair<Task, uint64_t>> undo_tasks_;
  std::vector<TrashEntry> trash_;
  CalendarContent calendar_;
  ChangeSet last_change_;
  uint64_t revision_ = 0;
  uint64_t saved_revision_ = 0;
  uint64_t save_count_ = 0;
  int64_t last_saved_unix_ms_ = 0;
  SaveState save_state_ = SaveState::kIdle;
  std::string last_error_;
  std::string load_warning_;
  bool fail_writes_ = false;
  bool read_only_ = false;
  bool loaded_ = false;
};

}  // namespace dw::content
