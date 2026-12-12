#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace dw::data {

enum class WeatherStatus { kLoading, kReady, kStale, kError };

struct WeatherHour {
  std::string time;  // HH:MM
  double temperature = 0;
  int code = 0;
};

struct WeatherDay {
  std::string date;  // MM-DD
  double minimum = 0;
  double maximum = 0;
  int code = 0;
  int weekday = -1;
};

// 功能：不可变天气快照。UI 只读；status 为 stale 时必须同时展示 error 与时间。
struct WeatherSnapshot {
  WeatherStatus status = WeatherStatus::kLoading;
  double latitude = 0;
  double longitude = 0;
  std::string location;
  std::string unit = "celsius";
  std::string timezone;
  double temperature = 0;
  double wind_speed = 0;
  int daylight = -1;
  int code = 0;
  double daily_minimum = 0;
  double daily_maximum = 0;
  std::vector<WeatherHour> hourly;
  std::vector<WeatherDay> daily;
  int64_t fetched_at_unix_ms = 0;
  int64_t expires_at_unix_ms = 0;
  std::string error;
  uint64_t generation = 0;
};

struct WeatherRequest {
  double latitude = 31.2304;
  double longitude = 121.4737;
  std::string location = "上海";
  std::string unit = "celsius";
  int refresh_minutes = 10;
  bool force = false;
};

// 功能：按 (纬度,经度,单位) 共享的真实天气服务。相同 key 的多个卡片只发起一次
// 请求；失败保留旧快照并标 stale；TTL 后刷新。只由后台线程做 HTTP/解析。
class WeatherProvider {
 public:
  using Callback = std::function<void(const std::shared_ptr<const WeatherSnapshot>&)>;
  using Transport = std::function<bool(const std::string& url, std::string* body,
                                       std::string* error)>;

  WeatherProvider();
  ~WeatherProvider();
  WeatherProvider(const WeatherProvider&) = delete;
  WeatherProvider& operator=(const WeatherProvider&) = delete;

  bool Start(Callback callback, std::string* error);
  void Stop();
  void Request(const WeatherRequest& request);
  std::shared_ptr<const WeatherSnapshot> Get(const std::string& key) const;
  static std::string MakeKey(double latitude, double longitude, const std::string& unit);
  static std::string CodeText(int code, bool chinese);

  // 验收注入：替代真实 HTTP；生产不调用。
  void SetTransportForTesting(Transport transport);

 private:
  void Run();
  std::shared_ptr<const WeatherSnapshot> Fetch(const WeatherRequest& request);
  bool FetchHttp(const std::string& url, std::string* body, std::string* error) const;
  static bool ParseForecast(const std::string& body, const WeatherRequest& request,
                            WeatherSnapshot* snapshot, std::string* error);

  Callback callback_;
  Transport transport_;
  std::thread thread_;
  mutable std::mutex mutex_;
  std::condition_variable wake_;
  std::atomic<bool> stop_{false};
  bool started_ = false;
  std::string active_key_;
  std::map<std::string, WeatherRequest> pending_;
  std::map<std::string, std::shared_ptr<const WeatherSnapshot>> cache_;
  uint64_t generation_ = 0;
};

}  // namespace dw::data
