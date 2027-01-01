// 笔记、清单和日程的统一存储。主要接口为 Opt、ReadString、ReadInt64。
#include "i18n/localization.h"
#include "content/content_store.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <set>
#include <sstream>

#include "calendar/calendar_model.h"
#include "common/json.h"
#include "common/path.h"
#include "common/strings.h"
#include "cJSON.h"

namespace dw::content {
namespace {

const cJSON* Opt(const cJSON* object, const char* key) {
  return cJSON_GetObjectItemCaseSensitive(object, key);
}

bool ReadString(const cJSON* object, const char* key, std::string* value, bool required,
                std::string* error) {
  const cJSON* item = Opt(object, key);
  if (!item) {
    if (required && error) *error = std::string("missing string field: ") + key;
    return !required;
  }
  if (!cJSON_IsString(item) || !item->valuestring) {
    if (error) *error = std::string("field is not a string: ") + key;
    return false;
  }
  const size_t length = std::strlen(item->valuestring);
  if (!IsValidUtf8(item->valuestring, length)) {
    if (error) *error = std::string("field is not valid UTF-8: ") + key;
    return false;
  }
  *value = std::string(item->valuestring, length);
  return true;
}

bool ReadInt64(const cJSON* object, const char* key, int64_t* value, std::string* error) {
  const cJSON* item = Opt(object, key);
  if (!item) {
    *value = 0;
    return true;
  }
  if (!cJSON_IsNumber(item) || !std::isfinite(item->valuedouble) ||
      std::floor(item->valuedouble) != item->valuedouble || item->valuedouble < 0 ||
      item->valuedouble > 9007199254740991.0) {
    if (error) *error = std::string("field is not a non-negative integer: ") + key;
    return false;
  }
  *value = static_cast<int64_t>(item->valuedouble);
  return true;
}

bool ReadUInt64(const cJSON* object, const char* key, uint64_t* value, std::string* error) {
  int64_t signed_value = 0;
  if (!ReadInt64(object, key, &signed_value, error)) return false;
  *value = static_cast<uint64_t>(signed_value);
  return true;
}

bool ReadBool(const cJSON* object, const char* key, bool* value, std::string* error) {
  const cJSON* item = Opt(object, key);
  if (!item) {
    *value = false;
    return true;
  }
  if (!cJSON_IsBool(item)) {
    if (error) *error = std::string("field is not a boolean: ") + key;
    return false;
  }
  *value = cJSON_IsTrue(item) != 0;
  return true;
}

bool ValidId(const std::string& id) {
  if (id.empty() || id.size() > 64) return false;
  for (char c : id) {
    const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                    (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
    if (!ok) return false;
  }
  return true;
}

bool ValidText(const std::string& text, size_t max_bytes, bool allow_empty,
               std::string* error) {
  if (!allow_empty && text.empty()) {
    if (error) *error = "text must not be empty";
    return false;
  }
  if (text.size() > max_bytes) {
    if (error) *error = "text exceeds its length limit";
    return false;
  }
  if (!IsValidUtf8(text)) {
    if (error) *error = "text is not valid UTF-8";
    return false;
  }
  return true;
}

bool ValidStyles(const std::string& styles) {
  return styles.size() <= 4000 && styles.find_first_not_of("0123456x") == std::string::npos;
}

bool ValidTime(const std::string& date, const std::string& time) {
  return time.empty() || (!date.empty() && time.size() == 5 && time[2] == ':' &&
      time.find_first_not_of("0123456789:") == std::string::npos &&
      time.find(':') == 2 && time.rfind(':') == 2 && time.substr(0, 2) <= "23" && time[3] <= '5');
}

bool ParseNote(const cJSON* item, Note* note, std::string* error) {
  if (!cJSON_IsObject(item)) {
    if (error) *error = "note is not an object";
    return false;
  }
  if (!ReadString(item, "id", &note->id, true, error) || !ValidId(note->id)) {
    if (error && error->empty()) *error = "note id is invalid";
    return false;
  }
  if (!ReadString(item, "title", &note->title, false, error)) return false;
  if (!ReadString(item, "body", &note->body, false, error)) return false;
  if (auto* assets = Opt(item, "assets")) {
    if (!cJSON_IsArray(assets) || cJSON_GetArraySize(assets) > 128) return false;
    const cJSON* value;
    cJSON_ArrayForEach(value, assets) {
      NoteAsset asset;
      int64_t bytes = 0;
      std::string kind;
      asset.note_id = note->id;
      if (!ReadString(value,"id",&asset.id,true,error) || !ValidId(asset.id) ||
          !ReadString(value,"name",&asset.name,true,error) || asset.name.size() > 1024 ||
          asset.name.find_first_of("/\\:") != std::string::npos ||
          !ReadString(value,"path",&asset.relative_path,true,error) ||
          !ValidateRelativeAssetPath(asset.relative_path,error) ||
          !ReadString(value,"kind",&kind,true,error) || !ParseNoteAssetKind(kind,&asset.kind) ||
          !ReadString(value,"sha256",&asset.sha256,true,error) || asset.sha256.size() != 64 ||
          !ReadInt64(value,"bytes",&bytes,error) || bytes < 1 || bytes > static_cast<int64_t>(kMaxAssetBytes) ||
          !ReadInt64(value,"created_at",&asset.created_at,error)) return false;
      asset.bytes = static_cast<uint64_t>(bytes);
      note->assets.push_back(std::move(asset));
    }
  }
  if (!ReadString(item, "folder_id", &note->folder_id, false, error) ||
      (!note->folder_id.empty() && !ValidId(note->folder_id))) return false;
  if (Opt(item, "pinned") && !ReadBool(item, "pinned", &note->pinned, error)) return false;
  if (!ReadString(item, "rich_text", &note->rich_text, false, error) || note->rich_text.size() > 524288) return false;
  if (!ReadString(item, "line_styles", &note->line_styles, false, error) || !ValidStyles(note->line_styles)) return false;
  if (!ValidText(note->title, Store::kMaxNoteTitleBytes, true, error)) return false;
  if (!ValidText(note->body, Store::kMaxNoteBodyBytes, true, error)) return false;
  if (!ReadInt64(item, "created_at", &note->created_at, error) ||
      !ReadInt64(item, "updated_at", &note->updated_at, error) ||
      !ReadUInt64(item, "revision", &note->revision, error)) {
    return false;
  }
  return true;
}

bool ParseList(const cJSON* item, TaskList* list, std::string* error) {
  if (!cJSON_IsObject(item)) {
    if (error) *error = "list is not an object";
    return false;
  }
  if (!ReadString(item, "id", &list->id, true, error) || !ValidId(list->id)) {
    if (error && error->empty()) *error = "list id is invalid";
    return false;
  }
  if (!ReadString(item, "name", &list->name, true, error)) return false;
  if (!ValidText(list->name, Store::kMaxListNameBytes, false, error)) return false;
  if (const auto* color=Opt(item,"color")) {
    if (!cJSON_IsNumber(color) || color->valueint<0 || color->valueint>=12) return false;
    list->style.color=color->valueint;
  }
  if (!ReadString(item,"icon",&list->style.icon,false,error) || list->style.icon.size()>64) return false;
  list->style.shopping=cJSON_IsTrue(Opt(item,"shopping"));
  if (!ReadInt64(item, "created_at", &list->created_at, error) ||
      !ReadInt64(item, "updated_at", &list->updated_at, error) ||
      !ReadUInt64(item, "revision", &list->revision, error)) {
    return false;
  }
  return true;
}

bool ValidDetails(const TaskDetails& details, std::string* error) {
  calendar::Recurrence recurrence;
  if(details.repeat.size()>128 || !calendar::ParseRecurrenceText(details.repeat,&recurrence))return false;
  return details.priority >= 0 && details.priority <= 3 &&
         ValidText(details.tags,1024,true,error) && ValidText(details.location,512,true,error) &&
         ValidText(details.notes, 16384, true, error);
}

bool ParseTask(const cJSON* item, Task* task, std::string* error) {
  if (!cJSON_IsObject(item)) {
    if (error) *error = "task is not an object";
    return false;
  }
  if (!ReadString(item, "id", &task->id, true, error) || !ValidId(task->id)) {
    if (error && error->empty()) *error = "task id is invalid";
    return false;
  }
  if (!ReadString(item, "list_id", &task->list_id, true, error) ||
      !ReadString(item, "title", &task->title, true, error)) {
    return false;
  }
  if (!ValidText(task->title, Store::kMaxTaskTitleBytes, false, error)) return false;
  if (!ReadBool(item, "done", &task->done, error)) return false;
  int64_t sort = 0;
  if (!ReadInt64(item, "sort", &sort, error)) return false;
  if (sort < 0 || sort > 1000000) {
    if (error) *error = "task sort is out of range";
    return false;
  }
  task->sort = static_cast<int>(sort);
  if (!ReadString(item, "due_date", &task->due_date, false, error)) return false;
  if (const auto* priority = Opt(item, "priority")) {
    if (!cJSON_IsNumber(priority) || priority->valuedouble != priority->valueint) return false;
    task->details.priority = priority->valueint;
  }
  task->details.flagged=cJSON_IsTrue(Opt(item,"flagged"));
  if (!ReadString(item,"repeat",&task->details.repeat,false,error) ||
      !ReadString(item,"tags",&task->details.tags,false,error) ||
      !ReadString(item,"location",&task->details.location,false,error) ||
      !ReadString(item, "notes", &task->details.notes, false, error) ||
      !ValidDetails(task->details, error)) return false;
  if (const auto* reminder = Opt(item, "reminder_minutes")) {
    if (!cJSON_IsNumber(reminder) || !std::isfinite(reminder->valuedouble) ||
        reminder->valuedouble < -1 || reminder->valuedouble > 1440 ||
        std::floor(reminder->valuedouble) != reminder->valuedouble) return false;
    task->reminder_minutes = static_cast<int>(reminder->valuedouble);
  }
  if (!ReadString(item, "due_time", &task->due_time, false, error) || !ValidTime(task->due_date, task->due_time)) return false;
  if (!task->due_date.empty()) {
    calendar::Date date;
    if (!calendar::ParseDate(task->due_date, &date)) {
      if (error) *error = "task due date is not YYYY-MM-DD";
      return false;
    }
  }
  if (!ReadInt64(item, "created_at", &task->created_at, error) ||
      !ReadInt64(item, "updated_at", &task->updated_at, error) ||
      !ReadUInt64(item, "revision", &task->revision, error)) {
    return false;
  }
  return true;
}

bool ParseTrash(const cJSON* item, TrashEntry* entry, std::string* error) {
  if (!cJSON_IsObject(item)) {
    if (error) *error = "trash entry is not an object";
    return false;
  }
  if (!ReadString(item, "id", &entry->id, true, error) || !ValidId(entry->id)) {
    if (error && error->empty()) *error = "trash id is invalid";
    return false;
  }
  if (!ReadString(item, "kind", &entry->kind, true, error) ||
      !ReadString(item, "title", &entry->title, false, error) ||
      !ReadString(item, "payload", &entry->payload, true, error)) {
    return false;
  }
  if (entry->kind != "note" && entry->kind != "task" && entry->kind != "list" && entry->kind != "event") {
    if (error) *error = "trash kind is invalid";
    return false;
  }
  if (!ReadInt64(item, "deleted_at", &entry->deleted_at, error)) return false;
  if (entry->payload.size() > 2 * Store::kMaxFileBytes) {
    if (error) *error = "trash payload is too large";
    return false;
  }
  return true;
}

std::string SerializeNote(const Note& note) {
  std::string out = "{\"id\":\"" + JsonEscape(note.id) + "\",\"title\":\"" +
                    JsonEscape(note.title) + "\",\"rich_text\":\"" + JsonEscape(note.rich_text) + "\",\"body\":\"" + JsonEscape(note.body) + "\",\"line_styles\":\"" + note.line_styles +
                    "\",\"pinned\":" + (note.pinned ? "true" : "false") +
                    ",\"folder_id\":\"" + JsonEscape(note.folder_id) +
                    "\",\"created_at\":" + std::to_string(note.created_at) +
                    ",\"updated_at\":" + std::to_string(note.updated_at) +
                    ",\"revision\":" + std::to_string(note.revision) + ",\"assets\":[";
  for (const auto& a : note.assets) {
    if (out.back() != '[') out += ",";
    out += "{\"id\":\"" + JsonEscape(a.id) + "\",\"name\":\"" + JsonEscape(a.name) +
           "\",\"kind\":\"" + NoteAssetKindName(a.kind) + "\",\"path\":\"" + JsonEscape(a.relative_path) +
           "\",\"sha256\":\"" + JsonEscape(a.sha256) + "\",\"bytes\":" + std::to_string(a.bytes) +
           ",\"created_at\":" + std::to_string(a.created_at) + "}";
  }
  out += "]}";
  return out;
}

std::string SerializeList(const TaskList& list) {
  return "{\"id\":\"" + JsonEscape(list.id) + "\",\"name\":\"" + JsonEscape(list.name) +
         "\",\"color\":" + std::to_string(list.style.color) +
         ",\"shopping\":" + (list.style.shopping?"true":"false") +
         ",\"icon\":\"" + JsonEscape(list.style.icon) +
         "\",\"created_at\":" + std::to_string(list.created_at) +
         ",\"updated_at\":" + std::to_string(list.updated_at) +
         ",\"revision\":" + std::to_string(list.revision) + "}";
}

std::string SerializeTask(const Task& task) {
  return "{\"id\":\"" + JsonEscape(task.id) + "\",\"list_id\":\"" +
         JsonEscape(task.list_id) + "\",\"title\":\"" + JsonEscape(task.title) +
         "\",\"done\":" + (task.done ? "true" : "false") +
         ",\"sort\":" + std::to_string(task.sort) + ",\"due_date\":\"" +
         JsonEscape(task.due_date) + "\",\"priority\":" + std::to_string(task.details.priority) +
         ",\"flagged\":" + (task.details.flagged?"true":"false") +
         ",\"repeat\":\"" + JsonEscape(task.details.repeat) +
         "\",\"location\":\"" + JsonEscape(task.details.location) +
         "\",\"tags\":\"" + JsonEscape(task.details.tags) +
         "\",\"notes\":\"" + JsonEscape(task.details.notes) + "\",\"reminder_minutes\":" + std::to_string(task.reminder_minutes) + ",\"due_time\":\"" + task.due_time + "\",\"created_at\":" + std::to_string(task.created_at) +
         ",\"updated_at\":" + std::to_string(task.updated_at) +
         ",\"revision\":" + std::to_string(task.revision) + "}";
}

std::string SerializeTrash(const TrashEntry& entry) {
  return "{\"id\":\"" + JsonEscape(entry.id) + "\",\"kind\":\"" + JsonEscape(entry.kind) +
         "\",\"title\":\"" + JsonEscape(entry.title) + "\",\"deleted_at\":" +
         std::to_string(entry.deleted_at) + ",\"payload\":\"" +
         JsonEscape(entry.payload) + "\"}";
}

}  // namespace

bool Store::Load(const std::filesystem::path& data_dir, std::string* error) {
  data_dir_ = data_dir;
  path_ = data_dir / L"content" / L"content.json";
  backup_dir_ = data_dir / L"backups";
  folders_.clear();
  notes_.clear();
  lists_.clear();
  tasks_.clear();
  undo_tasks_.clear();
  trash_.clear();
  calendar_ = {};
  last_change_ = {};
  revision_ = 0;
  saved_revision_ = 0;
  load_warning_.clear();
  last_error_.clear();
  read_only_ = false;
  loaded_ = true;
  save_state_ = SaveState::kIdle;
  if (!path::PathExists(path_)) return true;

  ParsedState state;
  std::string parse_error;
  bool unsupported = false;
  if (LoadFromPath(path_, &state, &parse_error, &unsupported)) {
    Adopt(std::move(state));
    return true;
  }
  if (unsupported) {
    read_only_ = true;
    last_error_ = parse_error;
    load_warning_ = parse_error;
    if (error) *error = parse_error;
    return false;
  }

  // Try backups newest first.
  std::vector<std::filesystem::path> backups;
  std::error_code ec;
  if (std::filesystem::is_directory(backup_dir_, ec)) {
    for (const auto& entry : std::filesystem::directory_iterator(backup_dir_, ec)) {
      if (!entry.is_regular_file(ec)) continue;
      if (entry.path().extension() == L".json") backups.push_back(entry.path());
    }
  }
  std::sort(backups.begin(), backups.end(),
            [](const std::filesystem::path& a, const std::filesystem::path& b) {
              return a.filename().wstring() > b.filename().wstring();
            });
  for (const auto& candidate : backups) {
    ParsedState restored;
    std::string backup_error;
    bool backup_unsupported = false;
    if (LoadFromPath(candidate, &restored, &backup_error, &backup_unsupported)) {
      Adopt(std::move(restored));
      load_warning_ = "content.json was unreadable; restored from " +
                      Utf16ToUtf8(candidate.filename().wstring());
      save_state_ = SaveState::kSaved;
      return true;
    }
  }

  // Preserve the unreadable file instead of silently overwriting it, then
  // continue with an empty in-memory state. The warning is shown in the UI and
  // logged; the next successful commit creates a new content.json while the
  // original bytes remain in content/corrupt-*.json.
  const std::filesystem::path corrupt =
      path_.parent_path() /
      (L"corrupt-" + std::to_wstring(NowUnixMs()) + L".json");
  std::filesystem::copy_file(path_, corrupt, std::filesystem::copy_options::overwrite_existing,
                             ec);
  load_warning_ = "content.json was corrupt: " + parse_error +
                  "; original preserved as " + Utf16ToUtf8(corrupt.filename().wstring());
  last_error_ = load_warning_;
  save_state_ = SaveState::kFailed;
  if (error) *error = load_warning_;
  return true;
}

bool Store::LoadFromPath(const std::filesystem::path& file, ParsedState* state,
                         std::string* error, bool* unsupported_version) const {
  *unsupported_version = false;
  json::Document document;
  json::Limits limits;
  limits.max_bytes = kMaxFileBytes;
  limits.max_depth = 24;
  limits.max_string_bytes = kMaxFileBytes;
  std::string parse_error;
  if (!json::Document::ParseFile(file, limits, &document, &parse_error)) {
    if (error) *error = parse_error;
    return false;
  }
  const cJSON* root = document.root();
  if (!cJSON_IsObject(root)) {
    if (error) *error = "content root is not an object";
    return false;
  }
  const cJSON* version = Opt(root, "schema_version");
  if (!cJSON_IsNumber(version) || std::floor(version->valuedouble) != version->valuedouble) {
    if (error) *error = "missing integer schema_version";
    return false;
  }
  // 0.9.6 起写入 v2；v1 仍可读，读取后由 Adopt 统一按 v2 内存结构持有。
  if (version->valuedouble != 1 && version->valuedouble != 2 && version->valuedouble != 3) {
    *unsupported_version = true;
    if (error) {
      *error = "unsupported content schema_version " +
               Format("%.0f", version->valuedouble) + " (this build reads versions 1-3)";
    }
    return false;
  }
  if (!ReadUInt64(root, "revision", &state->revision, &parse_error)) {
    if (error) *error = parse_error;
    return false;
  }
  std::set<std::string> ids;
  auto read_array = [&](const char* key, auto&& parse_one, auto* target) -> bool {
    const cJSON* array = Opt(root, key);
    if (!array) return true;
    if (!cJSON_IsArray(array)) {
      if (error) *error = std::string(key) + " is not an array";
      return false;
    }
    for (const cJSON* item = array->child; item; item = item->next) {
      typename std::decay_t<decltype(*target)>::value_type parsed;
      if (!parse_one(item, &parsed, &parse_error)) {
        if (error) *error = std::string(key) + ": " + parse_error;
        return false;
      }
      if (!ids.insert(parsed.id).second) {
        if (error) *error = std::string(key) + ": duplicate id " + parsed.id;
        return false;
      }
      target->push_back(std::move(parsed));
    }
    return true;
  };
  if (!read_array("folders", ParseList, &state->folders)) return false;
  if (!read_array("notes", ParseNote, &state->notes)) return false;
  if (!read_array("lists", ParseList, &state->lists)) return false;
  if (!read_array("tasks", ParseTask, &state->tasks)) return false;
  if (!read_array("trash", ParseTrash, &state->trash)) return false;
  if (!ParseCalendarContent(root, &state->calendar, error)) return false;

  // Orphan tasks (their list vanished) are recovered into a visible list rather
  // than being silently dropped.
  for (size_t i = 0; i < state->tasks.size(); ++i) {
    Task& task = state->tasks[i];
    bool found = false;
    for (const auto& list : state->lists) {
      if (list.id == task.list_id) {
        found = true;
        break;
      }
    }
    if (found) continue;
    TaskList recovered;
    recovered.id = task.list_id.empty() ? "recovered" : task.list_id;
    if (!ValidId(recovered.id) || ids.count(recovered.id)) {
      recovered.id = "recovered-" + std::to_string(i + 1);
    }
    recovered.name = "Recovered";
    recovered.created_at = task.created_at;
    recovered.updated_at = task.updated_at;
    recovered.revision = ++state->revision;
    ids.insert(recovered.id);
    task.list_id = recovered.id;
    state->lists.push_back(recovered);
  }
  return true;
}

void Store::Adopt(ParsedState state) {
  revision_ = state.revision;
  saved_revision_ = state.revision;
  folders_ = std::move(state.folders);
  notes_ = std::move(state.notes);
  lists_ = std::move(state.lists);
  tasks_ = std::move(state.tasks);
  trash_ = std::move(state.trash);
  calendar_ = std::move(state.calendar);
  last_change_ = ChangeSet{};
  save_state_ = SaveState::kSaved;
}

std::string Store::Serialize() const {
  std::string out = "{\n  \"schema_version\": 3,\n  \"revision\": ";
  out += std::to_string(revision_);
  out += ",\n  \"saved_at\": \"";
  out += NowIso8601();
  out += "\",\n  \"notes\": [";
  for (size_t i = 0; i < notes_.size(); ++i) {
    if (i) out += ",";
    out += "\n    ";
    out += SerializeNote(notes_[i]);
  }
  out += "\n  ],\n  \"lists\": [";
  for (size_t i = 0; i < lists_.size(); ++i) {
    if (i) out += ",";
    out += "\n    ";
    out += SerializeList(lists_[i]);
  }
  out += "\n  ],\n  \"tasks\": [";
  for (size_t i = 0; i < tasks_.size(); ++i) {
    if (i) out += ",";
    out += "\n    ";
    out += SerializeTask(tasks_[i]);
  }
  out += "\n  ],\n  \"trash\": [";
  for (size_t i = 0; i < trash_.size(); ++i) {
    if (i) out += ",";
    out += "\n    ";
    out += SerializeTrash(trash_[i]);
  }
  const auto cal = SerializeCalendarContent(calendar_);
  if (cal.empty()) return {};
  out += "\n  ],\n  \"folders\": [";
  for (size_t i = 0; i < folders_.size(); ++i) {
    if (i) out += ",";
    out += SerializeList(folders_[i]);
  }
  out += "],\n  \"calendar\": " + cal + "\n}\n";
  return out;
}

void Store::BackupBeforeWrite() {
  if (!path::PathExists(path_)) return;
  if (save_count_ != 0 && save_count_ % 20 != 0) return;
  std::string directory_error;
  if (!path::EnsureDirectory(backup_dir_, &directory_error)) return;
  const std::filesystem::path backup =
      backup_dir_ /
      (L"content-" + std::to_wstring(revision_) + L"-" + std::to_wstring(NowUnixMs()) +
       L".json");
  std::error_code ec;
  std::filesystem::copy_file(path_, backup, std::filesystem::copy_options::overwrite_existing,
                             ec);
  if (ec) return;
  std::vector<std::filesystem::path> backups;
  for (const auto& entry : std::filesystem::directory_iterator(backup_dir_, ec)) {
    if (entry.is_regular_file(ec) && entry.path().extension() == L".json") {
      backups.push_back(entry.path());
    }
  }
  std::sort(backups.begin(), backups.end(),
            [](const std::filesystem::path& a, const std::filesystem::path& b) {
              return a.filename().wstring() < b.filename().wstring();
            });
  while (backups.size() > 8) {
    std::filesystem::remove(backups.front(), ec);
    backups.erase(backups.begin());
  }
}

Result Store::Commit() {
  if (!loaded_) return Fail(ResultCode::kInvalid, "content store is not loaded");
  if (read_only_) {
    return Fail(ResultCode::kInvalid,
                last_error_.empty() ? "content store is read-only" : last_error_);
  }
  if (fail_writes_) {
    save_state_ = SaveState::kFailed;
    last_error_ = "injected write failure";
    return Fail(ResultCode::kSaveFailed, last_error_);
  }
  save_state_ = SaveState::kSaving;
  BackupBeforeWrite();
  std::string error;
  const auto text = Serialize();
  if (text.size() > kMaxFileBytes) error = "content exceeds file size limit";
  if (text.empty() || !error.empty() || !path::WriteFileAtomic(path_, text, &error)) {
    save_state_ = SaveState::kFailed;
    last_error_ = error;
    return Fail(ResultCode::kSaveFailed, error);
  }
  ++save_count_;
  saved_revision_ = revision_;
  last_saved_unix_ms_ = NowUnixMs();
  last_error_.clear();
  save_state_ = SaveState::kSaved;
  return Result{};
}

Result Store::RetrySave() {
  if (!loaded_) return Fail(ResultCode::kInvalid, "content store is not loaded");
  return Commit();
}

Result Store::Fail(ResultCode code, const std::string& message) const {
  Result result;
  result.code = code;
  result.message = message;
  return result;
}

std::string Store::NewId(const char* prefix) const {
  for (int attempt = 0; attempt < 32; ++attempt) {
    const std::string id = std::string(prefix) + RandomHex(8);
    if (!IdExists(id)) return id;
  }
  return std::string(prefix) + std::to_string(NowUnixMs());
}

bool Store::IdExists(const std::string& id) const {
  for (const auto& folder : folders_) if (folder.id == id) return true;
  if (calendar_.FindEvent(id) || calendar_.FindCategory(id)) return true;
  for (const auto& note : notes_) {
    if (note.id == id) return true;
  }
  for (const auto& list : lists_) {
    if (list.id == id) return true;
  }
  for (const auto& task : tasks_) {
    if (task.id == id) return true;
  }
  for (const auto& entry : trash_) {
    if (entry.id == id) return true;
  }
  return false;
}

const Note* Store::FindNote(const std::string& id) const {
  for (const auto& note : notes_) {
    if (note.id == id) return &note;
  }
  return nullptr;
}

const TaskList* Store::FindList(const std::string& id) const {
  for (const auto& list : lists_) {
    if (list.id == id) return &list;
  }
  return nullptr;
}

const Task* Store::FindTask(const std::string& id) const {
  for (const auto& task : tasks_) {
    if (task.id == id) return &task;
  }
  return nullptr;
}

const TrashEntry* Store::FindTrash(const std::string& id) const {
  for (const auto& entry : trash_) {
    if (entry.id == id) return &entry;
  }
  return nullptr;
}

const TrashEntry* Store::FindTrashEntity(const std::string& kind,
                                         const std::string& entity_id) const {
  if (entity_id.empty()) return nullptr;
  for (const auto& entry : trash_) {
    if (entry.kind != kind) continue;
    json::Document document;
    std::string error;
    if (!json::Document::Parse(entry.payload, json::Limits{}, &document, &error)) continue;
    const cJSON* root = document.root();
    if (!root || !cJSON_IsObject(root)) continue;
    const cJSON* entity = root;
    if (kind == "list") entity = cJSON_GetObjectItemCaseSensitive(root, "list");
    if (!entity || !cJSON_IsObject(entity)) continue;
    const cJSON* id = cJSON_GetObjectItemCaseSensitive(entity, "id");
    if (cJSON_IsString(id) && id->valuestring && entity_id == id->valuestring) return &entry;
  }
  return nullptr;
}

const TaskList* Store::DefaultList() const {
  return lists_.empty() ? nullptr : &lists_.front();
}

std::string Store::DefaultListId() const {
  const TaskList* list = DefaultList();
  return list ? list->id : std::string();
}

Result Store::AttachFile(const std::string& id, uint64_t expected, const std::filesystem::path& source) {
  if (!loaded_ || read_only_) return Fail(ResultCode::kInvalid, "read-only");
  auto it = std::find_if(notes_.begin(), notes_.end(), [&](const auto& n) { return n.id == id; });
  if (it == notes_.end() || it->revision != expected) return Fail(ResultCode::kConflict, "note changed");
  if (it->assets.size() >= 128) return Fail(ResultCode::kLimit, i18n::T(i18n::S::kContentStoreAttachmentLimitReached));
  const auto root = path_.parent_path() / L"assets";
  std::string error;
  if (!path::EnsureDirectory(root, &error)) return Fail(ResultCode::kSaveFailed,error);
  AssetBudget budget;
  std::error_code ec;
  for (std::filesystem::directory_iterator files(root,ec), end; !ec && files!=end; files.increment(ec)) {
    if (files->is_regular_file(ec)) {
      budget.used_bytes += files->file_size(ec);
      ++budget.count;
    }
  }
  if (ec) return Fail(ResultCode::kSaveFailed,ec.message());
  StagedAsset staged;
  const auto ext = AssetExtensionFor(source);
  auto kind = ext == "png" || ext == "jpg" || ext == "jpeg" ? NoteAssetKind::kImage : NoteAssetKind::kFile;
  if (!StageAsset(root,source,kind,id,budget,&staged,&error)) return Fail(ResultCode::kInvalid,error);
  for (const auto& existing : it->assets) {
    if (existing.sha256 != staged.sha256) continue;
    DiscardStagedAsset(root,staged,nullptr);
    return save_state_ == SaveState::kFailed ? RetrySave() : Result{};
  }
  NoteAsset asset;
  if (!CommitAsset(root,staged,&asset,&error)) {
    DiscardStagedAsset(root,staged,nullptr);
    return Fail(ResultCode::kSaveFailed,error);
  }
  asset.name = Utf16ToUtf8(source.filename().wstring());
  it->assets.push_back(std::move(asset));
  it->updated_at = NowUnixMs();
  it->revision = ++revision_;
  return Commit();
}

Result Store::CreateFolder(const std::string& name, std::string* id) {
  std::string error;
  if (!loaded_ || read_only_ || folders_.size() >= 256 ||
      !ValidText(name, kMaxListNameBytes, false, &error)) return Fail(ResultCode::kInvalid, i18n::T(i18n::S::kContentStoreInvalidFolder));
  for (const auto& folder : folders_) if (folder.name == name) return Fail(ResultCode::kConflict, i18n::T(i18n::S::kContentStoreNameTaken));
  TaskList folder;
  folder.name = name;
  folder.id = NewId("folder-");
  folder.created_at = folder.updated_at = NowUnixMs();
  folder.revision = ++revision_;
  folders_.push_back(folder);
  if (id) *id = folder.id;
  return Commit();
}

Result Store::OrganizeNote(const std::string& id, uint64_t expected, const std::string& folder, bool pinned) {
  if (!loaded_ || read_only_) return Fail(ResultCode::kInvalid, "read-only");
  if (!folder.empty() && std::none_of(folders_.begin(), folders_.end(),
      [&](const auto& f) {return f.id == folder;})) return Fail(ResultCode::kInvalid, "missing folder");
  for (auto& note : notes_) {
    if (note.id != id) continue;
    if (note.revision != expected) return Fail(ResultCode::kConflict, "revision conflict");
    note.folder_id = folder;
    note.pinned = pinned;
    note.updated_at = NowUnixMs();
    note.revision = ++revision_;
    return Commit();
  }
  return Fail(ResultCode::kNotFound, "missing note");
}

Result Store::CreateNote(const std::string& title, const std::string& body,
                         std::string* id, const std::string& styles, const std::string& folder, const std::string& rich) {
  if (rich.size()>524288) return Fail(ResultCode::kInvalid,"rich text too large");
  if (!folder.empty() && std::none_of(folders_.begin(), folders_.end(),
      [&](const auto& f) {return f.id == folder;})) return Fail(ResultCode::kInvalid, "missing folder");
  if (!ValidStyles(styles)) return Fail(ResultCode::kInvalid, "invalid styles");
  if (!loaded_ || read_only_) return Fail(ResultCode::kInvalid, "content store is read-only");
  std::string error;
  if (!ValidText(title, kMaxNoteTitleBytes, true, &error) ||
      !ValidText(body, kMaxNoteBodyBytes, true, &error)) {
    return Fail(ResultCode::kLimit, error);
  }
  Note note;
  note.id = NewId("note-");
  note.title = title;
  note.body = body;
  note.line_styles = styles;
  note.rich_text = rich;
  note.folder_id = folder;
  const int64_t now = NowUnixMs();
  note.created_at = now;
  note.updated_at = now;
  note.revision = ++revision_;
  notes_.push_back(note);
  if (id) *id = note.id;
  return Commit();
}

Result Store::UpdateNote(const std::string& id, uint64_t expected_revision,
                         const std::string& title, const std::string& body, const std::string* styles, const std::string* rich) {
  if (rich && rich->size()>524288) return Fail(ResultCode::kInvalid,"rich text too large");
  if (styles && !ValidStyles(*styles)) return Fail(ResultCode::kInvalid, "invalid styles");
  if (!loaded_ || read_only_) return Fail(ResultCode::kInvalid, "content store is read-only");
  Note* note = nullptr;
  for (auto& candidate : notes_) {
    if (candidate.id == id) note = &candidate;
  }
  if (!note) return Fail(ResultCode::kNotFound, "note not found");
  if (expected_revision != 0 && note->revision != expected_revision) {
    return Fail(ResultCode::kConflict, "note revision conflict");
  }
  std::string error;
  if (!ValidText(title, kMaxNoteTitleBytes, true, &error) ||
      !ValidText(body, kMaxNoteBodyBytes, true, &error)) {
    return Fail(ResultCode::kLimit, error);
  }
  note->title = title;
  if (rich) note->rich_text = *rich;
  else if (body != note->body) note->rich_text.clear();
  note->body = body;
  if (styles) note->line_styles = *styles;
  note->updated_at = NowUnixMs();
  note->revision = ++revision_;
  return Commit();
}

Result Store::DeleteNote(const std::string& id) {
  if (!loaded_ || read_only_) return Fail(ResultCode::kInvalid, "content store is read-only");
  for (auto it = notes_.begin(); it != notes_.end(); ++it) {
    if (it->id != id) continue;
    TrashEntry entry;
    entry.id = NewId("trash-");
    entry.kind = "note";
    entry.title = MakeTrashTitle("note", it->title, "Untitled note");
    entry.deleted_at = NowUnixMs();
    entry.payload = SerializeNote(*it);
    trash_.push_back(entry);
    notes_.erase(it);
    ++revision_;
    return Commit();
  }
  return Fail(ResultCode::kNotFound, "note not found");
}

Result Store::CreateList(const std::string& name, std::string* id, const ListStyle& style) {
  if (style.color<0 || style.color>=12 || style.icon.size()>64) return Fail(ResultCode::kInvalid,i18n::T(i18n::S::kContentStoreInvalidListStyle));
  if (!loaded_ || read_only_) return Fail(ResultCode::kInvalid, "content store is read-only");
  std::string error;
  if (!ValidText(name, kMaxListNameBytes, false, &error)) {
    return Fail(ResultCode::kLimit, error);
  }
  TaskList list;
  list.id = NewId("list-");
  list.style=style;
  list.name = name;
  const int64_t now = NowUnixMs();
  list.created_at = now;
  list.updated_at = now;
  list.revision = ++revision_;
  lists_.push_back(list);
  if (id) *id = list.id;
  return Commit();
}

Result Store::RenameList(const std::string& id, uint64_t expected_revision,
                         const std::string& name) {
  if (!loaded_ || read_only_) return Fail(ResultCode::kInvalid, "content store is read-only");
  TaskList* list = nullptr;
  for (auto& candidate : lists_) {
    if (candidate.id == id) list = &candidate;
  }
  if (!list) return Fail(ResultCode::kNotFound, "list not found");
  if (expected_revision != 0 && list->revision != expected_revision) {
    return Fail(ResultCode::kConflict, "list revision conflict");
  }
  std::string error;
  if (!ValidText(name, kMaxListNameBytes, false, &error)) {
    return Fail(ResultCode::kLimit, error);
  }
  list->name = name;
  list->updated_at = NowUnixMs();
  list->revision = ++revision_;
  return Commit();
}

Result Store::DeleteList(const std::string& id) {
  if (!loaded_ || read_only_) return Fail(ResultCode::kInvalid, "content store is read-only");
  for (auto it = lists_.begin(); it != lists_.end(); ++it) {
    if (it->id != id) continue;
    std::string payload = "{\"list\":" + SerializeList(*it) + ",\"tasks\":[";
    bool first = true;
    for (const auto& task : tasks_) {
      if (task.list_id != id) continue;
      if (!first) payload += ",";
      first = false;
      payload += SerializeTask(task);
    }
    payload += "]}";
    TrashEntry entry;
    entry.id = NewId("trash-");
    entry.kind = "list";
    entry.title = it->name;
    entry.deleted_at = NowUnixMs();
    entry.payload = payload;
    trash_.push_back(entry);
    tasks_.erase(std::remove_if(tasks_.begin(), tasks_.end(),
                                [&](const Task& task) { return task.list_id == id; }),
                 tasks_.end());
    lists_.erase(it);
    ++revision_;
    return Commit();
  }
  return Fail(ResultCode::kNotFound, "list not found");
}

Result Store::CreateTask(const std::string& list_id, const std::string& title,
                         const std::string& due_date, std::string* id, const std::string& time, int reminder,
                         const TaskDetails& details) {
  if (!ValidDetails(details, nullptr)) return Fail(ResultCode::kInvalid, i18n::T(i18n::S::kContentStoreInvalidPriorityOrNotesToo));
  if (reminder < -1 || reminder > 1440 || !ValidTime(due_date, time)) return Fail(ResultCode::kInvalid, "HH:MM");
  if (!loaded_ || read_only_) return Fail(ResultCode::kInvalid, "content store is read-only");
  if (!FindList(list_id)) return Fail(ResultCode::kNotFound, "list not found");
  std::string error;
  if (!ValidText(title, kMaxTaskTitleBytes, false, &error)) {
    return Fail(ResultCode::kLimit, error);
  }
  if (!due_date.empty()) {
    calendar::Date date;
    if (!calendar::ParseDate(due_date, &date)) {
      return Fail(ResultCode::kInvalid, "due date must be YYYY-MM-DD");
    }
  }
  Task task;
  task.id = NewId("task-");
  task.list_id = list_id;
  task.title = title;
  task.due_date = due_date;
  task.details = details;
  task.due_time = time;
  task.reminder_minutes = reminder;
  int next_sort = 0;
  for (const auto& existing : tasks_) {
    if (existing.list_id == list_id && existing.sort >= next_sort) next_sort = existing.sort + 1;
  }
  task.sort = next_sort;
  const int64_t now = NowUnixMs();
  task.created_at = now;
  task.updated_at = now;
  task.revision = ++revision_;
  tasks_.push_back(task);
  if (id) *id = task.id;
  return Commit();
}

Result Store::UpdateTask(const std::string& id, uint64_t expected_revision,
                         const std::string& title, const std::string& due_date, bool done, const std::string* time, int reminder,
                         const TaskDetails* details, const std::string* destination) {
  if (destination && !FindList(*destination)) return Fail(ResultCode::kNotFound, i18n::T(i18n::S::kContentStoreListDeleted));
  if (details && !ValidDetails(*details, nullptr)) return Fail(ResultCode::kInvalid, i18n::T(i18n::S::kContentStoreInvalidPriorityOrNotesToo));
  if (reminder < -2 || reminder > 1440) return Fail(ResultCode::kInvalid, "invalid reminder");
  if (time && !ValidTime(due_date, *time)) return Fail(ResultCode::kInvalid, "HH:MM");
  if (!loaded_ || read_only_) return Fail(ResultCode::kInvalid, "content store is read-only");
  Task* task = nullptr;
  for (auto& candidate : tasks_) {
    if (candidate.id == id) task = &candidate;
  }
  if (!task) return Fail(ResultCode::kNotFound, "task not found");
  if (expected_revision != 0 && task->revision != expected_revision) {
    return Fail(ResultCode::kConflict, "task revision conflict");
  }
  std::string error;
  if (!ValidText(title, kMaxTaskTitleBytes, false, &error)) {
    return Fail(ResultCode::kLimit, error);
  }
  if (!due_date.empty()) {
    calendar::Date date;
    if (!calendar::ParseDate(due_date, &date)) {
      return Fail(ResultCode::kInvalid, "due date must be YYYY-MM-DD");
    }
  }
  if (undo_tasks_.size() >= 50) undo_tasks_.erase(undo_tasks_.begin());
  undo_tasks_.emplace_back(*task, revision_ + 1);
  if (details) task->details = *details;
  if (destination) task->list_id = *destination;
  if (reminder != -2) task->reminder_minutes = reminder;
  task->title = title;
  task->due_date = due_date;
  if (time) task->due_time = *time;
  if (due_date.empty()) task->due_time.clear();
  task->done = done;
  task->updated_at = NowUnixMs();
  task->revision = ++revision_;
  return Commit();
}

Result Store::SetTaskDone(const std::string& id, bool done) {
  if (!loaded_ || read_only_) return Fail(ResultCode::kInvalid, "content store is read-only");
  Task* task = nullptr;
  for (auto& candidate : tasks_) {
    if (candidate.id == id) task = &candidate;
  }
  if (!task) return Fail(ResultCode::kNotFound, "task not found");
  // 单次完成推进到下一到期日；同一事务保留撤销记录，截止后正常完成。
  if(done && !task->done && !task->details.repeat.empty()){
    calendar::Date start{},next{};
    calendar::Recurrence rule;
    if(calendar::ParseDate(task->due_date,&start) &&
       calendar::ParseRecurrenceText(task->details.repeat,&rule) &&
       !rule.none() && calendar::NextOccurrence(rule,start,start,&next)){
      auto details=task->details;
      if(rule.count>0)--rule.count;
      details.repeat=calendar::FormatRecurrenceText(rule);
      return UpdateTask(id,task->revision,task->title,calendar::FormatDate(next),false,nullptr,-2,&details);
    }
  }
  return UpdateTask(id, task->revision, task->title, task->due_date, done);
}

Result Store::UndoTaskChange() {
  if (!loaded_ || read_only_) return Fail(ResultCode::kInvalid, "read-only");
  while (!undo_tasks_.empty()) {
    const auto [previous, expected] = undo_tasks_.back();
    undo_tasks_.pop_back();
    for (auto& task : tasks_) {
      if (task.id != previous.id || task.revision != expected) continue;
      task = previous;
      task.revision = ++revision_;
      task.updated_at = NowUnixMs();
      for (auto it = undo_tasks_.rbegin(); it != undo_tasks_.rend(); ++it) {
        if (it->first.id != task.id) continue;
        if (it->second == previous.revision) it->second = task.revision;
        break;
      }
      return Commit();
    }
  }
  return Fail(ResultCode::kNotFound, i18n::T(i18n::S::kContentStoreNothingToUndo));
}

Result Store::MoveTask(const std::string& id, int direction) {
  if (!loaded_ || read_only_) return Fail(ResultCode::kInvalid, "content store is read-only");
  Task* task = nullptr;
  for (auto& candidate : tasks_) {
    if (candidate.id == id) task = &candidate;
  }
  if (!task) return Fail(ResultCode::kNotFound, "task not found");
  if (direction != -1 && direction != 1) return Fail(ResultCode::kInvalid, "invalid direction");
  std::vector<Task*> group;
  for (auto& candidate : tasks_) {
    if (candidate.list_id == task->list_id && candidate.done == task->done) {
      group.push_back(&candidate);
    }
  }
  std::sort(group.begin(), group.end(), [](const Task* a, const Task* b) {
    if (a->sort != b->sort) return a->sort < b->sort;
    if (a->created_at != b->created_at) return a->created_at < b->created_at;
    return a->id < b->id;
  });
  size_t index = group.size();
  for (size_t i = 0; i < group.size(); ++i) {
    if (group[i]->id == id) index = i;
  }
  if (index >= group.size()) return Fail(ResultCode::kNotFound, "task not found");
  const int target = static_cast<int>(index) + direction;
  if (target < 0 || target >= static_cast<int>(group.size())) {
    return Result{};  // already at the edge; not an error
  }
  std::swap(group[static_cast<size_t>(index)], group[static_cast<size_t>(target)]);
  for (size_t i = 0; i < group.size(); ++i) group[i]->sort = static_cast<int>(i);
  task->updated_at = NowUnixMs();
  task->revision = ++revision_;
  return Commit();
}

Result Store::DeleteTask(const std::string& id) {
  if (!loaded_ || read_only_) return Fail(ResultCode::kInvalid, "content store is read-only");
  for (auto it = tasks_.begin(); it != tasks_.end(); ++it) {
    if (it->id != id) continue;
    TrashEntry entry;
    entry.id = NewId("trash-");
    entry.kind = "task";
    entry.title = MakeTrashTitle("task", it->title, "Untitled todo");
    entry.deleted_at = NowUnixMs();
    entry.payload = SerializeTask(*it);
    trash_.push_back(entry);
    tasks_.erase(it);
    ++revision_;
    return Commit();
  }
  return Fail(ResultCode::kNotFound, "task not found");
}

std::string Store::MakeTrashTitle(const std::string& kind, const std::string& title,
                                  const std::string& fallback) const {
  (void)kind;
  return title.empty() ? fallback : title;
}

Result Store::RestoreTrash(const std::string& trash_id, std::string* restored_id) {
  if (!loaded_ || read_only_) return Fail(ResultCode::kInvalid, "content store is read-only");
  const TrashEntry* entry = FindTrash(trash_id);
  if (entry && entry->kind == "event") return RestoreEventFromTrash(trash_id, restored_id);
  if (!entry) return Fail(ResultCode::kNotFound, "trash entry not found");
  json::Document document;
  std::string error;
  if (!json::Document::Parse(entry->payload, json::Limits{}, &document, &error)) {
    return Fail(ResultCode::kInvalid, "trash payload is corrupt: " + error);
  }
  const cJSON* root = document.root();
  const std::string kind = entry->kind;
  if (kind == "note") {
    Note note;
    if (!ParseNote(root, &note, &error)) return Fail(ResultCode::kInvalid, error);
    if (IdExists(note.id)) note.id = NewId("note-");
    note.revision = ++revision_;
    note.updated_at = NowUnixMs();
    if (restored_id) *restored_id = note.id;
    notes_.push_back(note);
  } else if (kind == "task") {
    Task task;
    if (!ParseTask(root, &task, &error)) return Fail(ResultCode::kInvalid, error);
    if (IdExists(task.id)) task.id = NewId("task-");
    if (!FindList(task.list_id)) {
      if (lists_.empty()) {
        TaskList list;
        list.id = NewId("list-");
        list.name = "Recovered";
        list.created_at = NowUnixMs();
        list.updated_at = list.created_at;
        list.revision = ++revision_;
        lists_.push_back(list);
      }
      task.list_id = lists_.front().id;
    }
    task.revision = ++revision_;
    task.updated_at = NowUnixMs();
    if (restored_id) *restored_id = task.id;
    tasks_.push_back(task);
  } else if (kind == "list") {
    const cJSON* list_value = Opt(root, "list");
    const cJSON* tasks_value = Opt(root, "tasks");
    TaskList list;
    if (!list_value || !ParseList(list_value, &list, &error)) {
      return Fail(ResultCode::kInvalid, error.empty() ? "trash list is missing" : error);
    }
    if (IdExists(list.id)) list.id = NewId("list-");
    list.revision = ++revision_;
    list.updated_at = NowUnixMs();
    const std::string list_id = list.id;
    if (restored_id) *restored_id = list.id;
    lists_.push_back(list);
    if (tasks_value && cJSON_IsArray(tasks_value)) {
      for (const cJSON* item = tasks_value->child; item; item = item->next) {
        Task task;
        if (!ParseTask(item, &task, &error)) return Fail(ResultCode::kInvalid, error);
        task.list_id = list_id;
        if (IdExists(task.id)) task.id = NewId("task-");
        task.revision = ++revision_;
        task.updated_at = NowUnixMs();
        tasks_.push_back(task);
      }
    }
  } else {
    return Fail(ResultCode::kInvalid, "unknown trash kind");
  }
  trash_.erase(std::remove_if(trash_.begin(), trash_.end(),
                              [&](const TrashEntry& candidate) {
                                return candidate.id == trash_id;
                              }),
               trash_.end());
  return Commit();
}

Result Store::PurgeTrash(const std::string& trash_id) {
  if (!loaded_ || read_only_) return Fail(ResultCode::kInvalid, "content store is read-only");
  const auto before = trash_.size();
  trash_.erase(std::remove_if(trash_.begin(), trash_.end(),
                              [&](const TrashEntry& entry) { return entry.id == trash_id; }),
               trash_.end());
  if (trash_.size() == before) return Fail(ResultCode::kNotFound, "trash entry not found");
  ++revision_;
  return Commit();
}

Result Store::PurgeTrash() {
  if (!loaded_ || read_only_) return Fail(ResultCode::kInvalid, "content store is read-only");
  trash_.clear();
  calendar_ = {};
  last_change_ = {};
  ++revision_;
  return Commit();
}

std::map<std::string, int> Store::OpenCountsByDate() const {
  std::map<std::string, int> counts;
  for (const auto& task : tasks_) {
    if (task.done || task.due_date.empty()) continue;
    ++counts[task.due_date];
  }
  return counts;
}

int Store::OpenCountForDate(const std::string& date) const {
  int count = 0;
  for (const auto& task : tasks_) {
    if (!task.done && task.due_date == date) ++count;
  }
  return count;
}

std::vector<const Task*> Store::OpenTasksForDate(const std::string& date) const {
  std::vector<const Task*> result;
  for (const auto& task : tasks_) {
    if (!task.done && task.due_date == date) result.push_back(&task);
  }
  std::sort(result.begin(), result.end(), [](const Task* a, const Task* b) {
    if (a->list_id != b->list_id) return a->list_id < b->list_id;
    if (a->sort != b->sort) return a->sort < b->sort;
    return a->created_at < b->created_at;
  });
  return result;
}

std::vector<const Task*> Store::TasksForList(const std::string& list_id,
                                             bool include_done) const {
  std::vector<const Task*> result;
  for (const auto& task : tasks_) {
    if (task.list_id != list_id) continue;
    if (!include_done && task.done) continue;
    result.push_back(&task);
  }
  std::sort(result.begin(), result.end(), [](const Task* a, const Task* b) {
    if (a->done != b->done) return !a->done;
    if (a->sort != b->sort) return a->sort < b->sort;
    if (a->created_at != b->created_at) return a->created_at < b->created_at;
    return a->id < b->id;
  });
  return result;
}

int Store::OpenCountForList(const std::string& list_id) const {
  int count = 0;
  for (const auto& task : tasks_) {
    if (task.list_id == list_id && !task.done) ++count;
  }
  return count;
}

}  // namespace dw::content
