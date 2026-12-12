/*
 * 功能：真实天气服务（Open-Meteo）。后台线程 HTTP、限长读取、JSON 解析，
 * 按（纬度,经度,单位）共享快照；失败保留旧值并标 stale。
 * 结构：WeatherProvider 单工作线程 + key 级 pending/cache；UI 只读不可变快照。
 * 主要函数：Request、Fetch、ParseForecast、FetchHttp。
 * 生命周期：Stop 等待当前 HTTP 超时返回；不 detach 持有宿主对象的线程。
 * 线程：Request/Get 在 UI 线程；网络与解析只在工作线程。
 */
#include "data/weather.h"

#include <windows.h>
#include <winhttp.h>

#include <cJSON.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>

#include "common/json.h"
#include "common/strings.h"

namespace dw::data {
namespace {

constexpr size_t kMaxResponseBytes = 512 * 1024;
constexpr size_t kMaxCacheEntries = 8;
constexpr int kHttpTimeoutMs = 8000;

std::wstring Widen(const std::string& text) {
  if (text.empty()) return std::wstring();
  const int size = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, nullptr, 0);
  if (size <= 1) return std::wstring();
  std::wstring wide(static_cast<size_t>(size - 1), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, wide.data(), size);
  return wide;
}

bool JsonNumber(const cJSON* object, const char* key, double* value) {
  const cJSON* item = cJSON_GetObjectItemCaseSensitive(object, key);
  if (!cJSON_IsNumber(item) || !std::isfinite(item->valuedouble)) return false;
  *value = item->valuedouble;
  return true;
}

bool JsonInt(const cJSON* object, const char* key, int* value) {
  double number = 0;
  if (!JsonNumber(object, key, &number) || number < -1000000 || number > 1000000) {
    return false;
  }
  *value = static_cast<int>(std::lround(number));
  return true;
}

std::string HourLabel(const std::string& iso) {
  const size_t pos = iso.find('T');
  if (pos == std::string::npos || pos + 5 > iso.size()) return iso;
  return iso.substr(pos + 1, 5);
}

std::string DayLabel(const std::string& iso) {
  if (iso.size() >= 10) return iso.substr(5, 5);
  return iso;
}

}  // namespace

WeatherProvider::WeatherProvider() = default;
WeatherProvider::~WeatherProvider() { Stop(); }

std::string WeatherProvider::MakeKey(double latitude, double longitude,
                                     const std::string& unit) {
  char buffer[96] = {};
  std::snprintf(buffer, sizeof(buffer), "%.3f|%.3f|%s", latitude, longitude,
                unit.empty() ? "celsius" : unit.c_str());
  return buffer;
}

std::string WeatherProvider::CodeText(int code, bool chinese) {
  if (code == 0) return chinese ? "晴" : "Clear";
  if (code >= 1 && code <= 3) return chinese ? "多云" : "Cloudy";
  if (code == 45 || code == 48) return chinese ? "雾" : "Fog";
  if (code >= 51 && code <= 57) return chinese ? "毛毛雨" : "Drizzle";
  if (code >= 61 && code <= 67) return chinese ? "雨" : "Rain";
  if (code >= 71 && code <= 77) return chinese ? "雪" : "Snow";
  if (code >= 80 && code <= 82) return chinese ? "阵雨" : "Showers";
  if (code == 85 || code == 86) return chinese ? "阵雪" : "Snow showers";
  if (code >= 95 && code <= 99) return chinese ? "雷雨" : "Thunderstorm";
  return chinese ? "未知" : "Unknown";
}

bool WeatherProvider::Start(Callback callback, std::string* error) {
  if (started_) {
    if (error) *error = "weather provider is already running";
    return false;
  }
  {
    std::lock_guard<std::mutex> lock(mutex_);
    callback_ = std::move(callback);
    stop_ = false;
    started_ = true;
  }
  thread_ = std::thread([this] { Run(); });
  return true;
}

void WeatherProvider::Stop() {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!started_) return;
    stop_ = true;
  }
  wake_.notify_all();
  if (thread_.joinable()) thread_.join();
  std::lock_guard<std::mutex> lock(mutex_);
  started_ = false;
  pending_.clear();
  active_key_.clear();
  cache_.clear();
}

void WeatherProvider::SetTransportForTesting(Transport transport) {
  std::lock_guard<std::mutex> lock(mutex_);
  transport_ = std::move(transport);
}

std::shared_ptr<const WeatherSnapshot> WeatherProvider::Get(
    const std::string& key) const {
  std::lock_guard<std::mutex> lock(mutex_);
  const auto it = cache_.find(key);
  return it == cache_.end() ? nullptr : it->second;
}

void WeatherProvider::Request(const WeatherRequest& request) {
  const std::string key = MakeKey(request.latitude, request.longitude, request.unit);
  const int64_t now = NowUnixMs();
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (active_key_ == key) return;
    const auto cached = cache_.find(key);
    if (!request.force && cached != cache_.end() && cached->second &&
        now < cached->second->expires_at_unix_ms) {
      return;
    }
    pending_[key] = request;
  }
  wake_.notify_one();
}

bool WeatherProvider::FetchHttp(const std::string& url, std::string* body,
                                std::string* error) const {
  if (!body) return false;
  body->clear();
  const std::wstring wide_url = Widen(url);
  URL_COMPONENTS components{};
  components.dwStructSize = sizeof(components);
  components.dwSchemeLength = static_cast<DWORD>(-1);
  components.dwHostNameLength = static_cast<DWORD>(-1);
  components.dwUrlPathLength = static_cast<DWORD>(-1);
  components.dwExtraInfoLength = static_cast<DWORD>(-1);
  if (!WinHttpCrackUrl(wide_url.c_str(), 0, 0, &components)) {
    if (error) *error = "invalid weather URL";
    return false;
  }
  const std::wstring host(components.lpszHostName, components.dwHostNameLength);
  std::wstring target(components.lpszUrlPath, components.dwUrlPathLength);
  if (components.dwExtraInfoLength > 0) {
    target.append(components.lpszExtraInfo, components.dwExtraInfoLength);
  }
  HINTERNET session = WinHttpOpen(L"DesktopWidget/0.1", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                  WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
  if (!session) {
    if (error) *error = "WinHttpOpen failed";
    return false;
  }
  WinHttpSetTimeouts(session, kHttpTimeoutMs, kHttpTimeoutMs, kHttpTimeoutMs,
                     kHttpTimeoutMs);
  HINTERNET connection = WinHttpConnect(session, host.c_str(),
                                        static_cast<INTERNET_PORT>(components.nPort), 0);
  HINTERNET request = connection
                          ? WinHttpOpenRequest(connection, L"GET", target.c_str(), nullptr,
                                               WINHTTP_NO_REFERER,
                                               WINHTTP_DEFAULT_ACCEPT_TYPES,
                                               components.nScheme == INTERNET_SCHEME_HTTPS
                                                   ? WINHTTP_FLAG_SECURE
                                                   : 0)
                          : nullptr;
  bool ok = false;
  std::string failure;
  if (!connection) {
    failure = "WinHttpConnect failed";
  } else if (!request) {
    failure = "WinHttpOpenRequest failed";
  } else if (!WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                                 WINHTTP_NO_REQUEST_DATA, 0, 0, 0)) {
    failure = "WinHttpSendRequest failed";
  } else if (!WinHttpReceiveResponse(request, nullptr)) {
    failure = "WinHttpReceiveResponse failed";
  } else {
    DWORD status = 0;
    DWORD status_size = sizeof(status);
    if (!WinHttpQueryHeaders(request,
                             WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                             WINHTTP_HEADER_NAME_BY_INDEX, &status, &status_size,
                             WINHTTP_NO_HEADER_INDEX)) {
      failure = "WinHttpQueryHeaders failed";
    } else if (status != 200) {
      failure = "weather HTTP status " + std::to_string(status);
    } else {
      ok = true;
      for (;;) {
        DWORD available = 0;
        if (!WinHttpQueryDataAvailable(request, &available)) {
          ok = false;
          failure = "WinHttpQueryDataAvailable failed";
          break;
        }
        if (available == 0) break;
        if (body->size() + available > kMaxResponseBytes) {
          ok = false;
          failure = "weather response exceeds 512 KiB";
          break;
        }
        std::string chunk(available, '\0');
        DWORD read = 0;
        if (!WinHttpReadData(request, chunk.data(), available, &read)) {
          ok = false;
          failure = "WinHttpReadData failed";
          break;
        }
        chunk.resize(read);
        body->append(chunk);
        if (read == 0) break;
      }
    }
  }
  if (request) WinHttpCloseHandle(request);
  if (connection) WinHttpCloseHandle(connection);
  WinHttpCloseHandle(session);
  if (!ok && error) *error = failure;
  return ok;
}

bool WeatherProvider::ParseForecast(const std::string& body,
                                    const WeatherRequest& request,
                                    WeatherSnapshot* snapshot, std::string* error) {
  if (!snapshot) return false;
  json::Limits limits;
  limits.max_bytes = kMaxResponseBytes;
  limits.max_string_bytes = 64 * 1024;
  limits.max_depth = 16;
  json::Document document;
  std::string parse_error;
  if (!json::Document::Parse(body, limits, &document, &parse_error)) {
    if (error) *error = "weather JSON: " + parse_error;
    return false;
  }
  const cJSON* root = document.root();
  if (!cJSON_IsObject(root)) {
    if (error) *error = "weather root must be an object";
    return false;
  }
  WeatherSnapshot parsed;
  parsed.status = WeatherStatus::kReady;
  parsed.latitude = request.latitude;
  parsed.longitude = request.longitude;
  parsed.location = request.location;
  parsed.unit = request.unit;
  parsed.generation = 0;
  const cJSON* timezone = cJSON_GetObjectItemCaseSensitive(root, "timezone");
  if (cJSON_IsString(timezone) && timezone->valuestring) {
    parsed.timezone = timezone->valuestring;
  }
  const cJSON* current = cJSON_GetObjectItemCaseSensitive(root, "current");
  if (!cJSON_IsObject(current) ||
      !JsonNumber(current, "temperature_2m", &parsed.temperature) ||
      !JsonInt(current, "weather_code", &parsed.code)) {
    if (error) *error = "weather current conditions are missing";
    return false;
  }
  JsonNumber(current, "wind_speed_10m", &parsed.wind_speed);
  JsonInt(current, "is_day", &parsed.daylight);
  std::string current_hour;
  const cJSON* current_time = cJSON_GetObjectItemCaseSensitive(current, "time");
  if (cJSON_IsString(current_time) && current_time->valuestring) {
    current_hour = std::string(current_time->valuestring).substr(0, 13);  // YYYY-MM-DDTHH
  }

  const cJSON* hourly = cJSON_GetObjectItemCaseSensitive(root, "hourly");
  if (cJSON_IsObject(hourly)) {
    const cJSON* times = cJSON_GetObjectItemCaseSensitive(hourly, "time");
    const cJSON* temps = cJSON_GetObjectItemCaseSensitive(hourly, "temperature_2m");
    const cJSON* codes = cJSON_GetObjectItemCaseSensitive(hourly, "weather_code");
    const int count = cJSON_IsArray(times) ? cJSON_GetArraySize(times) : 0;
    if (count > 0 && count <= 240 && cJSON_IsArray(temps) && cJSON_IsArray(codes) &&
        cJSON_GetArraySize(temps) == count && cJSON_GetArraySize(codes) == count) {
      for (int i = 0; i < count && parsed.hourly.size() < 24; ++i) {
        const cJSON* time = cJSON_GetArrayItem(times, i);
        const cJSON* temp = cJSON_GetArrayItem(temps, i);
        const cJSON* code = cJSON_GetArrayItem(codes, i);
        if (!cJSON_IsString(time) || !cJSON_IsNumber(temp) || !cJSON_IsNumber(code) ||
            !std::isfinite(temp->valuedouble)) {
          continue;
        }
        // 只展示当前小时及以后，避免下午仍从 00:00 开始。
        if (!current_hour.empty() && time->valuestring &&
            std::string(time->valuestring).substr(0, 13) < current_hour) {
          continue;
        }
        WeatherHour hour;
        hour.time = HourLabel(time->valuestring ? time->valuestring : "");
        hour.temperature = temp->valuedouble;
        hour.code = static_cast<int>(std::lround(code->valuedouble));
        parsed.hourly.push_back(std::move(hour));
      }
    }
  }
  const cJSON* daily = cJSON_GetObjectItemCaseSensitive(root, "daily");
  if (cJSON_IsObject(daily)) {
    const cJSON* times = cJSON_GetObjectItemCaseSensitive(daily, "time");
    const cJSON* minimums = cJSON_GetObjectItemCaseSensitive(daily, "temperature_2m_min");
    const cJSON* maximums = cJSON_GetObjectItemCaseSensitive(daily, "temperature_2m_max");
    const cJSON* codes = cJSON_GetObjectItemCaseSensitive(daily, "weather_code");
    const int count = cJSON_IsArray(times) ? cJSON_GetArraySize(times) : 0;
    if (count > 0 && count <= 16 && cJSON_IsArray(minimums) &&
        cJSON_IsArray(maximums) && cJSON_IsArray(codes) &&
        cJSON_GetArraySize(minimums) == count && cJSON_GetArraySize(maximums) == count &&
        cJSON_GetArraySize(codes) == count) {
      for (int i = 0; i < count && parsed.daily.size() < 7; ++i) {
        const cJSON* time = cJSON_GetArrayItem(times, i);
        const cJSON* min = cJSON_GetArrayItem(minimums, i);
        const cJSON* max = cJSON_GetArrayItem(maximums, i);
        const cJSON* code = cJSON_GetArrayItem(codes, i);
        if (!cJSON_IsString(time) || !cJSON_IsNumber(min) || !cJSON_IsNumber(max) ||
            !cJSON_IsNumber(code) || !std::isfinite(min->valuedouble) ||
            !std::isfinite(max->valuedouble) || max->valuedouble < min->valuedouble) {
          continue;
        }
        WeatherDay day;
        day.date = DayLabel(time->valuestring ? time->valuestring : "");
        // 使用预报当地公历日期，不以本机时区推断星期。
        int year = 0, month = 0, date = 0;
        if (time->valuestring && std::sscanf(time->valuestring, "%4d-%2d-%2d", &year, &month, &date) == 3 &&
            month >= 1 && month <= 12 && year >= 1 && date >= 1 && date <= 31) {
          static constexpr int offsets[] = {0,3,2,5,0,3,5,1,4,6,2,4};
          if (month < 3) --year;
          day.weekday = (year + year/4 - year/100 + year/400 + offsets[month-1] + date + 6) % 7;
        }
        day.minimum = min->valuedouble;
        day.maximum = max->valuedouble;
        day.code = static_cast<int>(std::lround(code->valuedouble));
        parsed.daily.push_back(std::move(day));
      }
    }
  }
  if (!parsed.daily.empty()) {
    parsed.daily_minimum = parsed.daily.front().minimum;
    parsed.daily_maximum = parsed.daily.front().maximum;
  }
  *snapshot = std::move(parsed);
  return true;
}

std::shared_ptr<const WeatherSnapshot> WeatherProvider::Fetch(
    const WeatherRequest& request) {
  const std::string key = MakeKey(request.latitude, request.longitude, request.unit);
  const int64_t now = NowUnixMs();
  std::shared_ptr<const WeatherSnapshot> previous;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = cache_.find(key);
    if (it != cache_.end() && it->second &&
        (it->second->status == WeatherStatus::kReady || it->second->status == WeatherStatus::kStale)) {
      previous = it->second;
    }
  }
  char url[512] = {};
  std::snprintf(
      url, sizeof(url),
      "https://api.open-meteo.com/v1/forecast?latitude=%.4f&longitude=%.4f"
      "&current=temperature_2m,weather_code,wind_speed_10m,is_day"
      "&hourly=temperature_2m,weather_code"
      "&daily=weather_code,temperature_2m_max,temperature_2m_min"
      "&timezone=auto&forecast_days=7&temperature_unit=%s",
      request.latitude, request.longitude,
      request.unit == "fahrenheit" ? "fahrenheit" : "celsius");
  std::string body;
  std::string error;
  Transport transport;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    transport = transport_;
  }
  const bool fetched = transport ? transport(url, &body, &error)
                                 : FetchHttp(url, &body, &error);
  WeatherSnapshot snapshot;
  if (fetched && ParseForecast(body, request, &snapshot, &error)) {
    snapshot.fetched_at_unix_ms = now;
    snapshot.expires_at_unix_ms =
        now + static_cast<int64_t>(std::max(5, request.refresh_minutes)) * 60000;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      snapshot.generation = ++generation_;
    }
  } else {
    // 失败不发布伪造的 0 度：保留上一张可用快照并标记 stale。
    snapshot = previous ? *previous : WeatherSnapshot{};
    snapshot.status = previous ? WeatherStatus::kStale : WeatherStatus::kError;
    snapshot.error = error.empty() ? "weather request failed" : error;
    snapshot.latitude = request.latitude;
    snapshot.longitude = request.longitude;
    snapshot.location = request.location;
    snapshot.unit = request.unit;
    snapshot.generation = previous ? previous->generation : 0;
    if (!previous) snapshot.fetched_at_unix_ms = 0;
    // 失败短 TTL；stale 也避免每个 UI 帧重复发起请求。
    snapshot.expires_at_unix_ms =
        std::max(previous ? previous->expires_at_unix_ms : 0, now + 30000);
  }
  auto published = std::make_shared<const WeatherSnapshot>(std::move(snapshot));
  {
    std::lock_guard<std::mutex> lock(mutex_);
    cache_[key] = published;
    if (cache_.size() > kMaxCacheEntries) {
      auto oldest = cache_.begin();
      for (auto it = cache_.begin(); it != cache_.end(); ++it) {
        if (it->first == key) continue;
        if (oldest->first == key ||
            it->second->fetched_at_unix_ms < oldest->second->fetched_at_unix_ms) {
          oldest = it;
        }
      }
      if (oldest->first != key) cache_.erase(oldest);
    }
  }
  return published;
}

void WeatherProvider::Run() {
  for (;;) {
    WeatherRequest request;
    std::string key;
    {
      std::unique_lock<std::mutex> lock(mutex_);
      wake_.wait(lock, [this] { return stop_.load() || !pending_.empty(); });
      if (stop_.load()) break;
      auto it = pending_.begin();
      key = it->first;
      active_key_ = key;
      request = it->second;
      pending_.erase(it);
    }
    const auto snapshot = Fetch(request);
    Callback callback;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      active_key_.clear();
      callback = callback_;
    }
    if (callback && snapshot) {
      try {
        callback(snapshot);
      } catch (...) {
        // 回调失败不能终止天气线程；下一次快照仍会发布。
      }
    }
  }
}

}  // namespace dw::data
