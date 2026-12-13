// 功能：天气服务的共享 key、解析、TTL/强制刷新、失败保留旧值的测试。
#include "support/test_harness.h"

#include <windows.h>

#include <atomic>
#include <functional>
#include <memory>
#include <string>

#include "common/strings.h"
#include "data/weather.h"

using namespace dw;
using namespace test;

namespace {

const char* kForecastJson =
    "{\"timezone\":\"Asia/Shanghai\","
    "\"current\":{\"temperature_2m\":24.5,\"weather_code\":2,\"wind_speed_10m\":8.0},"
    "\"hourly\":{\"time\":[\"2026-10-23T10:00\",\"2026-10-23T11:00\"],"
    "\"temperature_2m\":[23.0,24.0],\"weather_code\":[1,2]},"
    "\"daily\":{\"time\":[\"2026-10-23\",\"2026-10-24\"],"
    "\"temperature_2m_min\":[18.0,17.0],\"temperature_2m_max\":[26.0,25.0],"
    "\"weather_code\":[2,3]}}";

bool WaitFor(const std::function<bool()>& condition, int timeout_ms) {
  for (int i = 0; i < timeout_ms; i += 10) {
    if (condition()) return true;
    Sleep(10);
  }
  return condition();
}

}  // namespace

TEST_CASE(WeatherExtendedDataAndCityLookup) {
  data::WeatherProvider provider;
  std::string error;
  provider.SetTransportForTesting([](const std::string& url, std::string* body, std::string*) {
    if (url.find("geocoding-api") != std::string::npos) {
      if (url.find("%E5%8C%97%E4%BA%AC") == std::string::npos) return false;
      *body = R"({"results":[{"name":"bad","latitude":190,"longitude":1},{"name":"北京","latitude":39.9,"longitude":116.4,"country":"中国"}]})";
      return true;
    }
    *body = R"({"utc_offset_seconds":28800,
      "current":{"temperature_2m":10,"weather_code":2,"relative_humidity_2m":71,"apparent_temperature":8,"uv_index":null,"precipitation":0},
      "hourly":{"time":["2026-12-13T12:00"],"temperature_2m":[13],"weather_code":[3],"precipitation_probability":[65]},
      "daily":{"time":["2026-12-13"],"temperature_2m_min":[4],"temperature_2m_max":[15],"weather_code":[3],
               "sunrise":["2026-12-13T07:16"],"sunset":["2026-12-13T17:15"],"precipitation_probability_max":[102]}})";
    return true;
  });
  CHECK(provider.Start([](auto){}, &error));
  auto id = provider.SearchCities("北京", true);
  CHECK(WaitFor([&]{ return provider.SearchState().done; }, 2000));
  const auto cities = provider.SearchState();
  CHECK(cities.id == id && !cities.failed && cities.results.size() == 1);
  const auto city = cities.results.front().city;
  CHECK(city.location == "北京");
  provider.Request(city);
  const auto key = data::WeatherProvider::MakeKey(city.latitude,city.longitude,city.unit);
  CHECK(WaitFor([&]{ return provider.Get(key) != nullptr; }, 2000));
  const auto s = provider.Get(key);
  CHECK(s->local_time_known && s->utc_offset == 28800 && s->humidity == 71 && !s->uv);
  CHECK(s->apparent == 8 && s->rainfall == 0 && s->wind_speed < 0);
  CHECK(s->daily.size() == 1 && s->daily[0].sunrise == "07:16" && s->daily[0].sunset == "17:15");
  CHECK(s->daily[0].rain_chance < 0 && s->hourly.size() == 1 && s->hourly[0].rain_chance == 65);
  provider.Stop();
}

TEST_CASE(WeatherProviderSharesRequestsAndParsesRealShape) {
  data::WeatherProvider provider;
  std::atomic<int> transport_calls{0};
  std::atomic<int> callbacks{0};
  provider.SetTransportForTesting([&](const std::string& url, std::string* body,
                                      std::string* error) {
    CHECK(url.find("api.open-meteo.com") != std::string::npos);
    CHECK(url.find("temperature_unit=celsius") != std::string::npos);
    transport_calls.fetch_add(1);
    (void)error;
    *body = kForecastJson;
    return true;
  });
  std::string error;
  CHECK(provider.Start(
      [&callbacks](std::shared_ptr<const data::WeatherSnapshot> snapshot) {
        CHECK(snapshot != nullptr);
        callbacks.fetch_add(1);
      },
      &error));
  data::WeatherRequest request;
  request.latitude = 31.2304;
  request.longitude = 121.4737;
  request.location = "上海";
  request.unit = "celsius";
  const std::string key =
      data::WeatherProvider::MakeKey(request.latitude, request.longitude, request.unit);
  provider.Request(request);
  // 两个卡片同 key 只触发一次真实请求。
  provider.Request(request);
  CHECK(WaitFor([&] {
          const auto snapshot = provider.Get(key);
          return snapshot && snapshot->status == data::WeatherStatus::kReady;
        }, 2000));
  CHECK_EQ(transport_calls.load(), 1);
  CHECK_EQ(callbacks.load(), 1);
  const auto snapshot = provider.Get(key);
  CHECK(snapshot != nullptr);
  CHECK_NEAR(snapshot->temperature, 24.5, 0.01);
  CHECK_EQ(snapshot->code, 2);
  CHECK_EQ(snapshot->hourly.size(), static_cast<size_t>(2));
  CHECK_EQ(snapshot->hourly[0].time, std::string("10:00"));
  CHECK_EQ(snapshot->daily.size(), static_cast<size_t>(2));
  CHECK_NEAR(snapshot->daily_maximum, 26.0, 0.01);
  CHECK(snapshot->expires_at_unix_ms > snapshot->fetched_at_unix_ms);

  // 强制刷新会再次请求，旧快照不会让新地点请求被吞掉。
  request.force = true;
  provider.Request(request);
  CHECK(WaitFor([&] { return transport_calls.load() >= 2; }, 2000));
  provider.Stop();
}

TEST_CASE(WeatherProviderKeepsOldSnapshotAsStaleOnFailure) {
  data::WeatherProvider provider;
  int call = 0;
  provider.SetTransportForTesting([&](const std::string&, std::string* body,
                                      std::string* error) {
    ++call;
    if (call == 1) {
      *body = kForecastJson;
      return true;
    }
    if (error) *error = "offline";
    return false;
  });
  std::string error;
  CHECK(provider.Start([](std::shared_ptr<const data::WeatherSnapshot>) {}, &error));
  data::WeatherRequest request;
  request.latitude = 31.2304;
  request.longitude = 121.4737;
  request.location = "上海";
  const std::string key =
      data::WeatherProvider::MakeKey(request.latitude, request.longitude, request.unit);
  provider.Request(request);
  CHECK(WaitFor([&] {
          const auto snapshot = provider.Get(key);
          return snapshot && snapshot->status == data::WeatherStatus::kReady;
        }, 2000));
  request.force = true;
  provider.Request(request);
  CHECK(WaitFor([&] {
          const auto snapshot = provider.Get(key);
          return snapshot && snapshot->status == data::WeatherStatus::kStale;
        }, 2000));
  const auto stale = provider.Get(key);
  CHECK(stale != nullptr);
  CHECK_NEAR(stale->temperature, 24.5, 0.01);
  CHECK(!stale->error.empty());
  provider.Stop();
}

TEST_CASE(WeatherKeyAndCodeTextAreDeterministic) {
  CHECK_EQ(data::WeatherProvider::MakeKey(31.2304, 121.4737, "celsius"),
           data::WeatherProvider::MakeKey(31.23041, 121.47372, "celsius"));
  CHECK(data::WeatherProvider::MakeKey(31.23, 121.47, "fahrenheit") !=
        data::WeatherProvider::MakeKey(31.23, 121.47, "celsius"));
  CHECK_EQ(data::WeatherProvider::CodeText(0, true), std::string("晴"));
  CHECK_EQ(data::WeatherProvider::CodeText(61, false), std::string("Rain"));
  CHECK(data::WeatherProvider::CodeText(999, true) != std::string("晴"));
}

TEST_CASE(WeatherProviderReportsParseFailureWithoutFakeValues) {
  data::WeatherProvider provider;
  std::atomic<int> delivered{0};
  provider.SetTransportForTesting(
      [](const std::string&, std::string* body, std::string* error) {
        (void)error;
        *body = "{\"current\":{}}";
        return true;
      });
  std::string error;
  CHECK(provider.Start([&](std::shared_ptr<const data::WeatherSnapshot>) { ++delivered; }, &error));
  data::WeatherRequest request;
  request.latitude = 1.0;
  request.longitude = 2.0;
  const std::string key =
      data::WeatherProvider::MakeKey(request.latitude, request.longitude, request.unit);
  provider.Request(request);
  CHECK(WaitFor([&] {
          const auto snapshot = provider.Get(key);
          return snapshot && snapshot->status == data::WeatherStatus::kError;
        }, 2000));
  const auto failed = provider.Get(key);
  CHECK(failed != nullptr);
  CHECK(!failed->error.empty());
  CHECK_NEAR(failed->temperature, 0.0, 0.01);
  CHECK(WaitFor([&] { return delivered.load() == 1; }, 2000));
  request.force = true;
  provider.Request(request);
  CHECK(WaitFor([&] { return delivered.load() == 2; }, 2000));
  CHECK(provider.Get(key)->status == data::WeatherStatus::kError);
  provider.Stop();
}

// 缺测日保留空位，第十一天不补进来。
TEST_CASE(WeatherTenDayWindow) {
  data::WeatherProvider provider;
  std::string error;
  provider.SetTransportForTesting([](const std::string& url,std::string* body,std::string*) {
    if (url.find("forecast_days=10")==std::string::npos) return false;
    *body=R"({"current":{"temperature_2m":4,"weather_code":1,"wind_direction_10m":270},
      "daily":{"time":["01","02","03","04","05","06","07","08","09","10","11"],
      "weather_code":[1,1,1,1,1,1,1,1,1,1,1],"temperature_2m_min":[1,null,1,1,1,1,1,1,1,1,1],
      "temperature_2m_max":[5,5,5,5,5,5,5,5,5,5,5],"precipitation_sum":[0]}})";
    return true;
  });
  CHECK(provider.Start([](auto){},&error));
  data::WeatherRequest city;
  provider.Request(city);
  auto key=data::WeatherProvider::MakeKey(city.latitude,city.longitude,city.unit);
  CHECK(WaitFor([&]{return provider.Get(key)!=nullptr;},2000));
  auto s=provider.Get(key);
  CHECK(s->daily.size()==9 && s->daily.back().slot==9 && s->daily[1].slot==2);
  CHECK(s->direction==270 && s->daily.front().precipitation==0 && !s->daily.back().precipitation);
  provider.Stop();
}
