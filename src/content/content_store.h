#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <utility>
#include <vector>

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
};

struct TaskList {
  std::string id;
  std::string name;
  int64_t created_at = 0;
  int64_t updated_at = 0;
  uint64_t revision = 0;
};

struct Task {
  std::string id;
  std::string list_id;
  std::string title;
  bool done = false;
  int sort = 0;
  std::string due_date;  // YYYY-MM-DD or empty; local calendar date only
  int64_t created_at = 0;
  int64_t updated_at = 0;
  uint64_t revision = 0;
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

  Result CreateNote(const std::string& title, const std::string& body, std::string* id);
  Result UpdateNote(const std::string& id, uint64_t expected_revision,
                    const std::string& title, const std::string& body);
  Result DeleteNote(const std::string& id);

  Result CreateList(const std::string& name, std::string* id);
  Result RenameList(const std::string& id, uint64_t expected_revision,
                    const std::string& name);
  Result DeleteList(const std::string& id);

  Result CreateTask(const std::string& list_id, const std::string& title,
                    const std::string& due_date, std::string* id);
  Result UpdateTask(const std::string& id, uint64_t expected_revision,
                    const std::string& title, const std::string& due_date, bool done);
  Result SetTaskDone(const std::string& id, bool done);
  Result MoveTask(const std::string& id, int direction);
  Result DeleteTask(const std::string& id);

  Result RestoreTrash(const std::string& trash_id, std::string* restored_id = nullptr);
  Result PurgeTrash(const std::string& trash_id);
  Result PurgeTrash();
  Result RetrySave();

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
    std::vector<Note> notes;
    std::vector<TaskList> lists;
    std::vector<Task> tasks;
    std::vector<TrashEntry> trash;
  };

  bool LoadFromPath(const std::filesystem::path& path, ParsedState* state,
                    std::string* error, bool* unsupported_version) const;
  void Adopt(ParsedState state);
  std::string Serialize() const;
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
  std::vector<Note> notes_;
  std::vector<TaskList> lists_;
  std::vector<Task> tasks_;
  std::vector<TrashEntry> trash_;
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
