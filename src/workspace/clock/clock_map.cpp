// 世界时钟城市位置与投影换算。主要接口为 Finite、EmptyRect、Inflate。
#include "workspace/clock/clock_map.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace dw::app {
namespace {

constexpr double kMapAspectRatio = 2.05;
constexpr double kMapLatitudeTop = 87.8;
constexpr double kMapLatitudeBottom = -87.8;
constexpr double kMinLatitudeMargin = 0.05;
constexpr float kLabelGap = 6.0f;

bool Finite(double value) { return std::isfinite(value); }

bool EmptyRect(const ui::RectF& rect) {
  return !(rect.Width() > 0.0f) || !(rect.Height() > 0.0f) || !std::isfinite(rect.Width()) ||
         !std::isfinite(rect.Height());
}

ui::RectF Inflate(const ui::RectF& rect, float amount) {
  return ui::RectF{rect.left - amount, rect.top - amount, rect.right + amount,
                   rect.bottom + amount};
}

bool Overlaps(const ui::RectF& a, const ui::RectF& b) {
  return a.left < b.right && b.left < a.right && a.top < b.bottom && b.top < a.bottom;
}

double WrapLongitude(double longitude) {
  // 保留 ±180 两个端点：-180 在地图左沿、+180 在右沿，跨日界线切段由调用方处理。
  while (longitude < -180.0) longitude += 360.0;
  while (longitude > 180.0) longitude -= 360.0;
  return longitude;
}

std::string TimeText(const runtime::CityTime* time) {
  if (!time || time->local_minutes < 0) return "\xE2\x80\x94";  // U+2014
  char buffer[8] = {};
  std::snprintf(buffer, sizeof(buffer), "%02d:%02d", time->local_minutes / 60,
                time->local_minutes % 60);
  return buffer;
}

}  // namespace

MapViewport FitViewport(const ui::RectF& area) {
  MapViewport viewport;
  viewport.lat_top = kMapLatitudeTop;
  viewport.lat_bottom = kMapLatitudeBottom;
  viewport.center_lon = 0.0;
  if (EmptyRect(area)) return viewport;
  const float width = area.Width();
  const float height = area.Height();
  const float width_limited_height = static_cast<float>(width / kMapAspectRatio);
  if (width_limited_height <= height) {
    const float top = area.top + (height - width_limited_height) * 0.5f;
    viewport.rect = ui::RectF{area.left, top, area.right, top + width_limited_height};
  } else {
    const float height_limited_width = static_cast<float>(height * kMapAspectRatio);
    const float left = area.left + (width - height_limited_width) * 0.5f;
    viewport.rect = ui::RectF{left, area.top, left + height_limited_width, area.bottom};
  }
  return viewport;
}

bool Project(const MapViewport& viewport, double lon, double lat, float* x, float* y) {
  if (EmptyRect(viewport.rect)) return false;
  if (!Finite(lon) || !Finite(lat)) return false;
  if (lat < viewport.lat_bottom || lat > viewport.lat_top) return false;
  const double span = viewport.lat_top - viewport.lat_bottom;
  if (!(span > 0.0)) return false;
  const double delta = WrapLongitude(lon - viewport.center_lon);
  const float px = viewport.rect.left +
                   static_cast<float>((delta + 180.0) / 360.0 * viewport.rect.Width());
  const float py = viewport.rect.top +
                   static_cast<float>((viewport.lat_top - lat) / span *
                                      viewport.rect.Height());
  if (x) *x = px;
  if (y) *y = py;
  return true;
}

std::vector<float> GraticuleLon(const MapViewport& viewport, int count) {
  std::vector<float> points;
  if (EmptyRect(viewport.rect)) return points;
  const int lines = std::clamp(count, 2, 25);
  points.reserve(static_cast<size_t>(lines) * 4);
  const double step = 360.0 / static_cast<double>(lines - 1);
  for (int index = 0; index < lines; ++index) {
    const double longitude = -180.0 + step * static_cast<double>(index);
    float top_x = 0.0f;
    float top_y = 0.0f;
    float bottom_x = 0.0f;
    float bottom_y = 0.0f;
    if (!Project(viewport, longitude, viewport.lat_top, &top_x, &top_y)) continue;
    if (!Project(viewport, longitude, viewport.lat_bottom, &bottom_x, &bottom_y)) continue;
    points.push_back(top_x);
    points.push_back(top_y);
    points.push_back(bottom_x);
    points.push_back(bottom_y);
  }
  return points;
}

std::vector<float> TerminatorCurve(int64_t utc_ms, const MapViewport& viewport) {
  std::vector<float> points;
  if (EmptyRect(viewport.rect)) return points;
  const std::vector<std::pair<double, double>> world =
      runtime::TerminatorPoints(utc_ms);
  points.reserve(world.size() * 2);
  for (const auto& point : world) {
    const double latitude =
        std::clamp(point.second, viewport.lat_bottom + kMinLatitudeMargin,
                   viewport.lat_top - kMinLatitudeMargin);
    float x = 0.0f;
    float y = 0.0f;
    if (!Project(viewport, point.first, latitude, &x, &y)) continue;
    points.push_back(x);
    points.push_back(y);
  }
  return points;
}

std::vector<CityMarker> PlaceCities(const MapViewport& viewport,
                                    const std::vector<runtime::CityEntry>& cities,
                                    const std::vector<runtime::CityTime>& times,
                                    float text_width, float text_height) {
  std::vector<CityMarker> markers;
  markers.reserve(cities.size());
  if (EmptyRect(viewport.rect)) return markers;
  text_width = std::max(text_width, 0.0f);
  text_height = std::max(text_height, 0.0f);
  std::map<std::string, const runtime::CityTime*> by_id;
  for (const runtime::CityTime& time : times) by_id[time.city_id] = &time;

  std::vector<ui::RectF> occupied;
  occupied.reserve(cities.size());
  for (const runtime::CityEntry& city : cities) {
    CityMarker marker;
    marker.city_id = city.city_id;
    float x = 0.0f;
    float y = 0.0f;
    const auto found = by_id.find(city.city_id);
    const runtime::CityTime* time = found == by_id.end() ? nullptr : found->second;
    const std::string time_label = TimeText(time);
    if (!Project(viewport, city.longitude, city.latitude, &x, &y)) {
      // 投影失败留 -1 哨兵；调用方据此跳过点与标签，不能把 (0,0) 当成有效坐标。
      marker.x = -1.0f;
      marker.y = -1.0f;
      markers.push_back(std::move(marker));
      continue;
    }
    marker.x = x;
    marker.y = y;
    marker.label = city.local_name;
    marker.time_label = time_label;
    if (marker.label.empty() || text_width <= 0.0f || text_height <= 0.0f) {
      marker.label.clear();
      marker.time_label.clear();
      markers.push_back(std::move(marker));
      continue;
    }

    // 靠右边界时反向放文字；其余情况优先右侧。
    const bool near_right =
        marker.x + text_width + kLabelGap > viewport.rect.right - 2.0f;
    struct Anchor {
      float left;
      float top;
      bool right;
    };
    const Anchor right_top{marker.x + kLabelGap, marker.y - text_height - 2.0f, true};
    const Anchor right_bottom{marker.x + kLabelGap, marker.y + 2.0f, true};
    const Anchor left_top{marker.x - text_width - kLabelGap,
                          marker.y - text_height - 2.0f, false};
    const Anchor left_bottom{marker.x - text_width - kLabelGap, marker.y + 2.0f, false};
    const Anchor anchors[4] = {near_right ? left_top : right_top,
                               near_right ? left_bottom : right_bottom,
                               near_right ? right_top : left_top,
                               near_right ? right_bottom : left_bottom};
    bool placed = false;
    for(int shift:{0,-1,1,-2,2,-3,3}){
      if(placed) break;
      for (auto anchor : anchors) {
      anchor.top+=shift*(text_height+4);
      const ui::RectF label_rect{anchor.left, anchor.top, anchor.left + text_width,
                                 anchor.top + text_height};
      if (label_rect.left < viewport.rect.left + 2.0f ||
          label_rect.right > viewport.rect.right - 2.0f ||
          label_rect.top < viewport.rect.top + 2.0f ||
          label_rect.bottom > viewport.rect.bottom - 2.0f) {
        continue;
      }
      bool collision = false;
      for (const ui::RectF& used : occupied) {
        if (Overlaps(Inflate(used, 2.0f), label_rect)) {
          collision = true;
          break;
        }
      }
      if (collision) continue;
      occupied.push_back(label_rect);
      marker.label_left=label_rect.left;
      marker.label_top=label_rect.top;
      marker.anchor_right = anchor.right;
      placed = true;
      break;
    }
    }
    if (!placed) {
      // 密集时保留城市点，标签由调用方汇总为“另 N 个城市”。
      marker.label.clear();
      marker.time_label.clear();
      marker.anchor_right = false;
    }
    markers.push_back(std::move(marker));
  }
  return markers;
}

}  // namespace dw::app
