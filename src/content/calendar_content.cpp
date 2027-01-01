// 日历事件的读写和校验。主要接口为 ReadDateText、FormatHourMinute、RepeatFreqName。
#include "i18n/localization.h"
#include "content/calendar_content.h"

#include <algorithm>
#include <cstdio>
#include <set>

#include "cJSON.h"
#include "common/json.h"
#include "common/strings.h"
#include "common/time_util.h"

namespace dw::content {
namespace {

bool ReadDateText(const std::string& text, calendar::Date* date, int* minute, bool all_day) {
  if (!date) return false;
  if (all_day) {
    *minute = 0;
    return calendar::ParseDate(text, date);
  }
  // 定时事件固定 "YYYY-MM-DD HH:MM"；允许 'T' 分隔以兼容旧数据。
  std::string normalized = text;
  if (normalized.size() == 16 && normalized[10] == 'T') normalized[10] = ' ';
  if (normalized.size() != 16 || normalized[10] != ' ' || normalized[13] != ':') return false;
  if (!calendar::ParseDate(normalized.substr(0, 10), date)) return false;
  const std::string hour = normalized.substr(11, 2);
  const std::string minute_text = normalized.substr(14, 2);
  for (char c : hour + minute_text) {
    if (c < '0' || c > '9') return false;
  }
  const int h = std::stoi(hour);
  const int m = std::stoi(minute_text);
  if (h > 23 || m > 59) return false;
  *minute = h * 60 + m;
  return true;
}

// 功能：把“当日分钟数”格式化为 HH:MM，供拼装 "YYYY-MM-DD HH:MM" 使用。
std::string FormatHourMinute(int minute) {
  char buffer[8] = {};
  _snprintf_s(buffer, sizeof(buffer), _TRUNCATE, "%02d:%02d", minute / 60, minute % 60);
  return std::string(buffer);
}

const char* RepeatFreqName(calendar::RepeatFreq freq) {
  switch (freq) {
    case calendar::RepeatFreq::kDaily:
      return "daily";
    case calendar::RepeatFreq::kWeekly:
      return "weekly";
    case calendar::RepeatFreq::kMonthly:
      return "monthly";
    case calendar::RepeatFreq::kYearly:
      return "yearly";
    case calendar::RepeatFreq::kNone:
      break;
  }
  return "none";
}

bool ParseRepeatFreq(const std::string& text, calendar::RepeatFreq* freq) {
  if (text == "none") *freq = calendar::RepeatFreq::kNone;
  else if (text == "daily") *freq = calendar::RepeatFreq::kDaily;
  else if (text == "weekly") *freq = calendar::RepeatFreq::kWeekly;
  else if (text == "monthly") *freq = calendar::RepeatFreq::kMonthly;
  else if (text == "yearly") *freq = calendar::RepeatFreq::kYearly;
  else return false;
  return true;
}

const char* ReminderKindName(ReminderKind kind) {
  switch (kind) {
    case ReminderKind::kAtStart:
      return "at_start";
    case ReminderKind::kMinutesBefore:
      return "minutes_before";
    case ReminderKind::kNone:
      break;
  }
  return "none";
}

bool ParseReminderKind(const std::string& text, ReminderKind* kind) {
  if (text == "none") *kind = ReminderKind::kNone;
  else if (text == "at_start") *kind = ReminderKind::kAtStart;
  else if (text == "minutes_before") *kind = ReminderKind::kMinutesBefore;
  else return false;
  return true;
}

bool CheckBytes(const std::string& text, size_t max_bytes, const char* field,
                const std::string& path, std::string* error) {
  if (text.size() <= max_bytes) return true;
  if (error) {
    *error = json::ChildPath(path, field) + " 超过 " + std::to_string(max_bytes) + " 字节上限";
  }
  return false;
}

// 功能：读取可选的数值字段。缺失时保留默认值；负数按 0 处理（版本与时间戳不合法）。
bool OptionalNumber(const cJSON* object, const char* key, const std::string& path,
                    double* output, std::string* error) {
  if (!cJSON_GetObjectItemCaseSensitive(object, key)) return true;
  if (!json::GetNumber(object, key, json::ChildPath(path, key), output, error)) return false;
  if (*output < 0 || *output > 9.0e15) {
    if (error) *error = json::ChildPath(path, key) + i18n::T(i18n::S::kCalendarContentOutOfRange);
    return false;
  }
  return true;
}

bool RequiredString(const cJSON* object, const char* key, const std::string& path,
                    size_t max_bytes, std::string* output, std::string* error) {
  if (!json::GetString(object, key, json::ChildPath(path, key), output, error)) return false;
  if (output->empty()) {
    if (error) *error = json::ChildPath(path, key) + i18n::T(i18n::S::kCalendarContentIsRequired);
    return false;
  }
  return CheckBytes(*output, max_bytes, key, path, error);
}

bool OptionalString(const cJSON* object, const char* key, const std::string& path,
                    size_t max_bytes, std::string* output, std::string* error) {
  if (!cJSON_GetObjectItemCaseSensitive(object, key)) return true;
  return json::GetString(object, key, json::ChildPath(path, key), output, error) &&
         CheckBytes(*output, max_bytes, key, path, error);
}

}  // namespace

const CalendarCategory* CalendarContent::FindCategory(const std::string& id) const {
  for (const CalendarCategory& category : categories) {
    if (category.id == id) return &category;
  }
  return nullptr;
}

const Event* CalendarContent::FindEvent(const std::string& id) const {
  for (const Event& event : events) {
    if (event.id == id) return &event;
  }
  return nullptr;
}

Event* CalendarContent::FindEvent(const std::string& id) {
  for (Event& event : events) {
    if (event.id == id) return &event;
  }
  return nullptr;
}

const EventException* CalendarContent::FindException(const std::string& series_id,
                                                    const std::string& original_local_start) const {
  for (const EventException& exception : exceptions) {
    if (exception.series_id == series_id &&
        exception.original_local_start == original_local_start) {
      return &exception;
    }
  }
  return nullptr;
}

LocalSpan EventLocalSpan(const Event& event) {
  LocalSpan span;
  calendar::Date start_date;
  calendar::Date end_date;
  int start_minute = 0;
  int end_minute = 0;
  if (!ReadDateText(event.start_local, &start_date, &start_minute, event.all_day)) return span;
  if (!ReadDateText(event.end_local, &end_date, &end_minute, event.all_day)) return span;
  const int compare = calendar::CompareDate(end_date, start_date);
  if (compare < 0) return span;
  if (compare == 0 && end_minute <= start_minute) return span;
  span.start_date = start_date;
  span.start_minute = start_minute;
  span.end_date = end_date;
  span.end_minute = end_minute;
  span.valid = true;
  return span;
}

bool EventUtcRange(const Event& event, int64_t* start_ms, int64_t* end_ms) {
  if (!start_ms || !end_ms) return false;
  const LocalSpan span = EventLocalSpan(event);
  if (!span.valid) return false;
  if (!event.zone_id.empty() && event.zone_id != "local") {
    // 0.9.6 只处理本地区；带显式时区的事件在 0.9.8 交由 runtime::ClockRules 换算。
    return false;
  }
  const std::string start_text = calendar::FormatDate(span.start_date) + " " +
                                 FormatHourMinute(span.start_minute);
  const std::string end_text =
      calendar::FormatDate(span.end_date) + " " + FormatHourMinute(span.end_minute);
  int64_t start_value = 0;
  int64_t end_value = 0;
  if (!ParseLocalDateTimeMs(start_text, &start_value)) return false;
  if (!ParseLocalDateTimeMs(end_text, &end_value)) return false;
  if (end_value <= start_value) return false;
  *start_ms = start_value;
  *end_ms = end_value;
  return true;
}

std::string EventInstanceKey(const Event& event) {
  return event.id + "@" + event.start_local;
}

bool EventSortLess(const Event& a, const Event& b) {
  const LocalSpan span_a = EventLocalSpan(a);
  const LocalSpan span_b = EventLocalSpan(b);
  const int date_compare = calendar::CompareDate(span_a.start_date, span_b.start_date);
  if (date_compare != 0) return date_compare < 0;
  if (span_a.start_minute != span_b.start_minute) return span_a.start_minute < span_b.start_minute;
  if (a.all_day != b.all_day) return a.all_day;
  if (a.id != b.id) return a.id < b.id;
  return a.start_local < b.start_local;
}

bool ValidateCategory(const CalendarCategory& category, std::string* error) {
  if (error) error->clear();
  if (category.id.empty()) {
    if (error) *error = i18n::T(i18n::S::kCalendarContentMissingCategoryId);
    return false;
  }
  if (category.name.empty() || category.name.size() > kMaxCategoryNameBytes) {
    if (error) *error = i18n::T(i18n::S::kCalendarContentInvalidCategoryName);
    return false;
  }
  if (!category.color.empty()) {
    // 颜色只接受 #RRGGBB，避免主题层再解析多种写法。
    if (category.color.size() != 7 || category.color[0] != '#') {
      if (error) *error = i18n::T(i18n::S::kCalendarContentUseRrggbb);
      return false;
    }
  }
  return true;
}

bool ValidateEvent(const Event& event, std::string* error) {
  if (error) error->clear();
  if (event.id.empty() || event.calendar_id.empty()) {
    if (error) *error = i18n::T(i18n::S::kCalendarContentMissingEventIdOrCategory);
    return false;
  }
  if (event.title.empty()) {
    if (error) *error = i18n::T(i18n::S::kCalendarContentEnterAnEventTitle);
    return false;
  }
  if (event.title.size() > kMaxEventTitleBytes) {
    if (error) *error = i18n::T(i18n::S::kCalendarContentTitleExceeds512Bytes);
    return false;
  }
  for(const auto* field:{&event.location,&event.invitees,&event.url,&event.attachment,&event.travel}){
    if(field->size()>4096 || !IsValidUtf8(*field) || field->find('\0')!=std::string::npos){
      if(error)*error=i18n::T(i18n::S::kParamsInvalid);
      return false;
    }
  }
  if (event.notes.size() > kMaxEventNotesBytes) {
    if (error) *error = i18n::T(i18n::S::kCalendarContentNotesExceed8Kib);
    return false;
  }
  if (event.zone_id.size() > kMaxZoneIdBytes) {
    if (error) *error = i18n::T(i18n::S::kCalendarContentTimeZoneIdTooLong);
    return false;
  }
  if (!IsValidUtf8(event.title) || !IsValidUtf8(event.notes)) {
    if (error) *error = i18n::T(i18n::S::kCalendarContentInvalidEventUtf8);
    return false;
  }
  if (!EventLocalSpan(event).valid) {
    if (error) *error = i18n::T(i18n::S::kCalendarContentEndMustFollowStart);
    return false;
  }
  if (event.repeat.interval < 1 || event.repeat.interval > calendar::kMaxRecurrenceInterval) {
    if (error) *error = i18n::T(i18n::S::kCalendarContentInvalidRepeatInterval);
    return false;
  }
  if (!event.repeat.until.empty()) {
    calendar::Date until;
    if (!calendar::ParseDate(event.repeat.until, &until)) {
      if (error) *error = i18n::T(i18n::S::kCalendarContentInvalidRepeatEndDate);
      return false;
    }
  }
  if (event.repeat.count < 0 || event.repeat.count > calendar::kMaxRepeatCount) {
    if (error) *error = i18n::T(i18n::S::kCalendarContentInvalidRepeatCount);
    return false;
  }
  if (event.all_day && event.reminder.kind == ReminderKind::kMinutesBefore) {
    // 全天事件没有时刻，提前 N 分钟无从计算；要求显式改成本地时刻提醒。
    if (error) *error = i18n::T(i18n::S::kCalendarContentUseAFixedAlertTime);
    return false;
  }
  if (event.reminder.kind == ReminderKind::kMinutesBefore &&
      (event.reminder.minutes_before < 0 || event.reminder.minutes_before > 7 * 24 * 60)) {
    if (error) *error = i18n::T(i18n::S::kCalendarContentInvalidAlertOffset);
    return false;
  }
  return true;
}

bool ParseCalendarContent(const cJSON* root, CalendarContent* content, std::string* error) {
  if (!content) return false;
  if (error) error->clear();
  CalendarContent parsed;
  // ID 必须全局唯一：重复 ID 会让 FindEvent 静默命中最前一条，并把两条数据写成一条。
  std::set<std::string> category_ids;
  std::set<std::string> event_ids;
  std::set<std::string> exception_keys;
  const cJSON* block = root ? cJSON_GetObjectItemCaseSensitive(root, "calendar") : nullptr;
  if (!block) {
    *content = std::move(parsed);
    return true;
  }
  if (!cJSON_IsObject(block)) {
    if (error) *error = i18n::T(i18n::S::kCalendarContentInvalidCalendar);
    return false;
  }

  const cJSON* categories = cJSON_GetObjectItemCaseSensitive(block, "categories");
  if (categories) {
    if (!cJSON_IsArray(categories)) {
      if (error) *error = i18n::T(i18n::S::kCalendarContentInvalidCategories);
      return false;
    }
    if (cJSON_GetArraySize(categories) > static_cast<int>(kMaxCategoryCount)) {
      if (error) *error = i18n::T(i18n::S::kCalendarContentTooManyCategories);
      return false;
    }
    int index = 0;
    const cJSON* item = nullptr;
    cJSON_ArrayForEach(item, categories) {
      const std::string path = "calendar.categories[" + std::to_string(index) + "]";
      if (!cJSON_IsObject(item)) {
        if (error) *error = path + i18n::T(i18n::S::kCalendarContentMustBeAnObject);
        return false;
      }
      CalendarCategory category;
      if (!RequiredString(item, "id", path, 96, &category.id, error) ||
          !RequiredString(item, "name", path, kMaxCategoryNameBytes, &category.name, error) ||
          !OptionalString(item, "color", path, 16, &category.color, error) ||
          !OptionalString(item, "source", path, 32, &category.source, error)) {
        return false;
      }
      if (cJSON_GetObjectItemCaseSensitive(item, "writable") &&
          !json::GetBool(item, "writable", path, &category.writable, error)) {
        return false;
      }
      if (cJSON_GetObjectItemCaseSensitive(item, "visible") &&
          !json::GetBool(item, "visible", path, &category.visible, error)) {
        return false;
      }
      if (cJSON_GetObjectItemCaseSensitive(item, "sort") &&
          !json::GetInt(item, "sort", path, &category.sort, error)) {
        return false;
      }
      std::string reason;
      if (!ValidateCategory(category, &reason)) {
        if (error) *error = path + i18n::T(i18n::S::kCalendarContentInvalid) + reason;
        return false;
      }
      if (!category_ids.insert(category.id).second) {
        if (error) *error = path + i18n::T(i18n::S::kCalendarContentIdDuplicated) + category.id;
        return false;
      }
      parsed.categories.push_back(std::move(category));
      ++index;
    }
  }

  const cJSON* events = cJSON_GetObjectItemCaseSensitive(block, "events");
  if (events) {
    if (!cJSON_IsArray(events)) {
      if (error) *error = i18n::T(i18n::S::kCalendarContentInvalidEvents);
      return false;
    }
    if (cJSON_GetArraySize(events) > static_cast<int>(kMaxEventCount)) {
      if (error) *error = i18n::T(i18n::S::kCalendarContentTooManyEvents);
      return false;
    }
    int index = 0;
    const cJSON* item = nullptr;
    cJSON_ArrayForEach(item, events) {
      const std::string path = "calendar.events[" + std::to_string(index) + "]";
      if (!cJSON_IsObject(item)) {
        if (error) *error = path + i18n::T(i18n::S::kCalendarContentMustBeAnObject);
        return false;
      }
      Event event;
      if (!RequiredString(item, "id", path, 96, &event.id, error) ||
          !RequiredString(item, "calendar_id", path, 96, &event.calendar_id, error) ||
          !RequiredString(item, "title", path, kMaxEventTitleBytes, &event.title, error) ||
          !RequiredString(item, "start", path, 32, &event.start_local, error) ||
          !RequiredString(item, "end", path, 32, &event.end_local, error) ||
          !OptionalString(item, "zone_id", path, kMaxZoneIdBytes, &event.zone_id, error) ||
          !OptionalString(item,"course_color",path,7,&event.course_color,error) ||
          !OptionalString(item,"location",path,4096,&event.location,error) ||
          !OptionalString(item,"invitees",path,4096,&event.invitees,error) ||
          !OptionalString(item,"url",path,4096,&event.url,error) ||
          !OptionalString(item,"attachment",path,4096,&event.attachment,error) ||
          !OptionalString(item,"travel",path,4096,&event.travel,error) ||
          !OptionalString(item,"course_file",path,4096,&event.course_file,error) ||
          !OptionalString(item, "notes", path, kMaxEventNotesBytes, &event.notes, error)) {
        return false;
      }
      if (cJSON_GetObjectItemCaseSensitive(item, "all_day") &&
          !json::GetBool(item, "all_day", path, &event.all_day, error)) {
        return false;
      }
      const cJSON* repeat = cJSON_GetObjectItemCaseSensitive(item, "repeat");
      if (repeat) {
        if (!cJSON_IsObject(repeat)) {
          if (error) *error = json::ChildPath(path, "repeat") + i18n::T(i18n::S::kCalendarContentMustBeAnObject);
          return false;
        }
        std::string freq_name = "none";
        if (cJSON_GetObjectItemCaseSensitive(repeat, "freq") &&
            !json::GetString(repeat, "freq", json::ChildPath(path, "repeat"), &freq_name,
                             error)) {
          return false;
        }
        if (!ParseRepeatFreq(freq_name, &event.repeat.freq)) {
          if (error) *error = json::ChildPath(path, "repeat") + i18n::T(i18n::S::kCalendarContentInvalidFrequency) + freq_name;
          return false;
        }
        if (cJSON_GetObjectItemCaseSensitive(repeat, "interval") &&
            !json::GetInt(repeat, "interval", path, &event.repeat.interval, error)) {
          return false;
        }
        const cJSON* weekdays = cJSON_GetObjectItemCaseSensitive(repeat, "weekdays");
        if (weekdays) {
          if (!cJSON_IsArray(weekdays)) {
            if (error) *error = json::ChildPath(path, "repeat.weekdays") + i18n::T(i18n::S::kCalendarContentMustBeAnArray);
            return false;
          }
          const cJSON* day = nullptr;
          cJSON_ArrayForEach(day, weekdays) {
            if (!cJSON_IsNumber(day) || day->valueint < 0 || day->valueint > 6) {
              if (error) *error = json::ChildPath(path, "repeat.weekdays") + i18n::T(i18n::S::kCalendarContentInvalidWeekday);
              return false;
            }
            event.repeat.weekdays.push_back(day->valueint);
          }
        }
        if (cJSON_GetObjectItemCaseSensitive(repeat, "until") &&
            !json::GetString(repeat, "until", path, &event.repeat.until, error)) {
          return false;
        }
        if (cJSON_GetObjectItemCaseSensitive(repeat, "count") &&
            !json::GetInt(repeat, "count", path, &event.repeat.count, error)) {
          return false;
        }
      }
      const cJSON* reminder = cJSON_GetObjectItemCaseSensitive(item, "reminder");
      if (reminder) {
        if (!cJSON_IsObject(reminder)) {
          if (error) *error = json::ChildPath(path, "reminder") + i18n::T(i18n::S::kCalendarContentMustBeAnObject);
          return false;
        }
        std::string kind_name = "none";
        if (cJSON_GetObjectItemCaseSensitive(reminder, "kind") &&
            !json::GetString(reminder, "kind", json::ChildPath(path, "reminder"), &kind_name,
                             error)) {
          return false;
        }
        if (!ParseReminderKind(kind_name, &event.reminder.kind)) {
          if (error) *error = json::ChildPath(path, "reminder.kind") + i18n::T(i18n::S::kCalendarContentInvalid2) + kind_name;
          return false;
        }
        if (cJSON_GetObjectItemCaseSensitive(reminder, "minutes_before") &&
            !json::GetInt(reminder, "minutes_before", path, &event.reminder.minutes_before,
                          error)) {
          return false;
        }
        if (cJSON_GetObjectItemCaseSensitive(reminder, "zone_id") &&
            !json::GetString(reminder, "zone_id", path, &event.reminder.zone_id, error)) {
          return false;
        }
      }
      std::string reason;
      if (!ValidateEvent(event, &reason)) {
        if (error) *error = path + i18n::T(i18n::S::kCalendarContentInvalid) + reason;
        return false;
      }
      // 版本与时间戳必须读回：否则重载后 revision 归零，冲突检测与“未保存”判断失效。
      double number = 0.0;
      if (!OptionalNumber(item, "revision", path, &number, error)) return false;
      event.revision = static_cast<uint64_t>(number);
      number = 0.0;
      if (!OptionalNumber(item, "created_at", path, &number, error)) return false;
      event.created_at = static_cast<int64_t>(number);
      number = 0.0;
      if (!OptionalNumber(item, "updated_at", path, &number, error)) return false;
      event.updated_at = static_cast<int64_t>(number);
      if (!event_ids.insert(event.id).second) {
        if (error) *error = path + i18n::T(i18n::S::kCalendarContentIdDuplicated) + event.id;
        return false;
      }
      parsed.events.push_back(std::move(event));
      ++index;
    }
  }

  const cJSON* exceptions = cJSON_GetObjectItemCaseSensitive(block, "exceptions");
  if (exceptions) {
    if (!cJSON_IsArray(exceptions)) {
      if (error) *error = i18n::T(i18n::S::kCalendarContentInvalidExceptions);
      return false;
    }
    if (cJSON_GetArraySize(exceptions) > static_cast<int>(kMaxExceptionCount)) {
      if (error) *error = i18n::T(i18n::S::kCalendarContentTooManyExceptions);
      return false;
    }
    int index = 0;
    const cJSON* item = nullptr;
    cJSON_ArrayForEach(item, exceptions) {
      const std::string path = "calendar.exceptions[" + std::to_string(index) + "]";
      if (!cJSON_IsObject(item)) {
        if (error) *error = path + i18n::T(i18n::S::kCalendarContentMustBeAnObject);
        return false;
      }
      EventException exception;
      if (!RequiredString(item, "series_id", path, 96, &exception.series_id, error) ||
          !RequiredString(item, "original_local_start", path, 32,
                          &exception.original_local_start, error)) {
        return false;
      }
      if (cJSON_GetObjectItemCaseSensitive(item, "cancelled") &&
          !json::GetBool(item, "cancelled", path, &exception.cancelled, error)) {
        return false;
      }
      if (cJSON_GetObjectItemCaseSensitive(item, "done") &&
          !json::GetBool(item, "done", path, &exception.done, error)) {
        return false;
      }
      if (!OptionalString(item, "override_start", path, 32, &exception.override_start_local,
                          error) ||
          !OptionalString(item, "override_end", path, 32, &exception.override_end_local, error) ||
          !OptionalString(item, "override_title", path, kMaxEventTitleBytes,
                          &exception.override_title, error)) {
        return false;
      }
      double number = 0.0;
      if (!OptionalNumber(item, "revision", path, &number, error)) return false;
      exception.revision = static_cast<uint64_t>(number);
      if (!exception_keys.insert(exception.series_id + "@" + exception.original_local_start)
               .second) {
        if (error) *error = path + i18n::T(i18n::S::kCalendarContentDuplicateException);
        return false;
      }
      parsed.exceptions.push_back(std::move(exception));
      ++index;
    }
  }

  *content = std::move(parsed);
  return true;
}

void WriteCalendarContent(cJSON* root, const CalendarContent& content) {
  if (!root) return;
  cJSON* block = cJSON_CreateObject();
  if (!block) return;
  cJSON_AddItemToObject(root, "calendar", block);

  cJSON* categories = cJSON_AddArrayToObject(block, "categories");
  if (categories) {
    for (const CalendarCategory& category : content.categories) {
      cJSON* item = cJSON_CreateObject();
      if (!item) continue;
      cJSON_AddStringToObject(item, "id", category.id.c_str());
      cJSON_AddStringToObject(item, "name", category.name.c_str());
      if (!category.color.empty()) {
        cJSON_AddStringToObject(item, "color", category.color.c_str());
      }
      if (!category.source.empty()) {
        cJSON_AddStringToObject(item, "source", category.source.c_str());
      }
      cJSON_AddBoolToObject(item, "writable", category.writable);
      cJSON_AddBoolToObject(item, "visible", category.visible);
      cJSON_AddNumberToObject(item, "sort", category.sort);
      cJSON_AddItemToArray(categories, item);
    }
  }

  cJSON* events = cJSON_AddArrayToObject(block, "events");
  if (events) {
    for (const Event& event : content.events) {
      cJSON* item = cJSON_CreateObject();
      if (!item) continue;
      cJSON_AddStringToObject(item, "id", event.id.c_str());
      cJSON_AddStringToObject(item, "calendar_id", event.calendar_id.c_str());
      cJSON_AddStringToObject(item, "title", event.title.c_str());
      cJSON_AddStringToObject(item, "start", event.start_local.c_str());
      cJSON_AddStringToObject(item, "end", event.end_local.c_str());
      cJSON_AddBoolToObject(item, "all_day", event.all_day);
      if (!event.zone_id.empty()) {
        cJSON_AddStringToObject(item, "zone_id", event.zone_id.c_str());
      }
      if(!event.course_color.empty())cJSON_AddStringToObject(item,"course_color",event.course_color.c_str());
      if(!event.location.empty())cJSON_AddStringToObject(item,"location",event.location.c_str());
      if(!event.invitees.empty())cJSON_AddStringToObject(item,"invitees",event.invitees.c_str());
      if(!event.url.empty())cJSON_AddStringToObject(item,"url",event.url.c_str());
      if(!event.attachment.empty())cJSON_AddStringToObject(item,"attachment",event.attachment.c_str());
      if(!event.travel.empty())cJSON_AddStringToObject(item,"travel",event.travel.c_str());
      if(!event.course_file.empty())cJSON_AddStringToObject(item,"course_file",event.course_file.c_str());
      if (!event.notes.empty()) {
        cJSON_AddStringToObject(item, "notes", event.notes.c_str());
      }
      if (!event.repeat.none()) {
        cJSON* repeat = cJSON_AddObjectToObject(item, "repeat");
        if (repeat) {
          cJSON_AddStringToObject(repeat, "freq", RepeatFreqName(event.repeat.freq));
          cJSON_AddNumberToObject(repeat, "interval", event.repeat.interval);
          if (!event.repeat.weekdays.empty()) {
            cJSON* weekdays = cJSON_AddArrayToObject(repeat, "weekdays");
            for (int weekday : event.repeat.weekdays) {
              cJSON_AddItemToArray(weekdays, cJSON_CreateNumber(weekday));
            }
          }
          if (!event.repeat.until.empty()) {
            cJSON_AddStringToObject(repeat, "until", event.repeat.until.c_str());
          }
          if (event.repeat.count > 0) {
            cJSON_AddNumberToObject(repeat, "count", event.repeat.count);
          }
        }
      }
      if (event.reminder.kind != ReminderKind::kNone) {
        cJSON* reminder = cJSON_AddObjectToObject(item, "reminder");
        if (reminder) {
          cJSON_AddStringToObject(reminder, "kind", ReminderKindName(event.reminder.kind));
          if (event.reminder.kind == ReminderKind::kMinutesBefore) {
            cJSON_AddNumberToObject(reminder, "minutes_before", event.reminder.minutes_before);
          }
          if (!event.reminder.zone_id.empty()) {
            cJSON_AddStringToObject(reminder, "zone_id", event.reminder.zone_id.c_str());
          }
        }
      }
      cJSON_AddNumberToObject(item, "revision",
                              static_cast<double>(event.revision & 0x7FFFFFFFFFFFFFFFull));
      cJSON_AddNumberToObject(item, "created_at", static_cast<double>(event.created_at));
      cJSON_AddNumberToObject(item, "updated_at", static_cast<double>(event.updated_at));
      cJSON_AddItemToArray(events, item);
    }
  }

  cJSON* exceptions = cJSON_AddArrayToObject(block, "exceptions");
  if (exceptions) {
    for (const EventException& exception : content.exceptions) {
      cJSON* item = cJSON_CreateObject();
      if (!item) continue;
      cJSON_AddStringToObject(item, "series_id", exception.series_id.c_str());
      cJSON_AddStringToObject(item, "original_local_start",
                              exception.original_local_start.c_str());
      if (exception.cancelled) cJSON_AddBoolToObject(item, "cancelled", true);
      if (exception.done) cJSON_AddBoolToObject(item, "done", true);
      if (!exception.override_start_local.empty()) {
        cJSON_AddStringToObject(item, "override_start", exception.override_start_local.c_str());
      }
      if (!exception.override_end_local.empty()) {
        cJSON_AddStringToObject(item, "override_end", exception.override_end_local.c_str());
      }
      if (!exception.override_title.empty()) {
        cJSON_AddStringToObject(item, "override_title", exception.override_title.c_str());
      }
      cJSON_AddNumberToObject(item, "revision",
                              static_cast<double>(exception.revision & 0x7FFFFFFFFFFFFFFFull));
      cJSON_AddItemToArray(exceptions, item);
    }
  }
}

std::string SerializeCalendarContent(const CalendarContent& content) {
  cJSON* root = cJSON_CreateObject();
  if (!root) return std::string();
  WriteCalendarContent(root, content);
  cJSON* block = cJSON_GetObjectItemCaseSensitive(root, "calendar");
  char* printed = block ? cJSON_PrintUnformatted(block) : nullptr;
  std::string text = printed ? std::string(printed) : std::string();
  if (printed) cJSON_free(printed);
  cJSON_Delete(root);
  return text;
}

}  // namespace dw::content
