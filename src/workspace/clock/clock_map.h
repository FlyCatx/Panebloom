#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "runtime/clock_rules.h"
#include "runtime/time_session.h"
#include "ui/types.h"

namespace dw::app {

// 功能：地图投影视口。等距圆柱投影：经度线性映射到 x，纬度线性映射到 y；
// center_lon 为视口中央经线，lat_top/lat_bottom 为上下边界。默认覆盖 ±87.8°，
// 使宽高比约为 2.05:1，与图 3 的地图区一致。
struct MapViewport {
  ui::RectF rect;
  double center_lon = 0.0;
  double lat_top = 87.8;
  double lat_bottom = -87.8;
};

// 功能：在给定区域内按 2.05:1 放置地图，多余空间留作海洋边。
// 参数：area 为可用 DIP 矩形；非有限或空矩形返回空视口（rect 宽高为 0）。
MapViewport FitViewport(const ui::RectF& area);

// 功能：经纬度投影到屏幕 DIP。
// 返回：视口为空、坐标非有限或纬度超出视口时返回 false，不写输出。
bool Project(const MapViewport& viewport, double lon, double lat, float* x, float* y);

// 功能：生成经线屏幕线段，返回扁平点列 [x0,y0,x1,y1, x2,y2,x3,y3, ...]。
// 参数：count 为经线条数（含左右边界），取 2..25；超出范围夹取。
// 说明：经线按 360/(count-1) 等距分布，投影后随视口和 DPI 一起缩放。
std::vector<float> GraticuleLon(const MapViewport& viewport, int count);

// 功能：把指定 UTC 的晨昏线投影为屏幕点列 [x0,y0,x1,y1,...]。
// 说明：TerminatorPoints 的点列在经度 ±180° 处不闭合；调用方按相邻 x 跳变的
//       大小切段绘制，不要在这里跨接。纬度夹到视口上下边界，避免线跑出地图。
std::vector<float> TerminatorCurve(int64_t utc_ms, const MapViewport& viewport);

// 功能：一个城市的标签布局结果。x/y 是城市点中心；anchor_right 表示文字放在
// 点的右侧（靠右边界时反向放左侧）。label 为空表示标签放不下，调用方保留点并
// 计入“另 N 个城市”，不要隐藏城市点。
struct CityMarker {
  std::string city_id;
  std::string label;
  std::string time_label;
  float x = 0.0f;
  float y = 0.0f;
  bool anchor_right = false;
  float label_left=0,label_top=0;
};

// 功能：为每个城市选择标签位置。依次尝试右上、右下、左上、左下；靠近右边界时
// 先试左侧；与已放置标签或视口边界冲突时换下一个锚点。全部失败时保留城市点并
// 清空两个文本字段，由调用方汇总计数。
// 参数：cities 与 times 按 city_id 匹配（不要求同序）；text_width/text_height 是
//       两行标签的测量尺寸，由 DirectWrite 一次测量后传入。
// 返回：与 cities 等长、顺序一致；投影失败的城市 x/y=-1 且无标签。
std::vector<CityMarker> PlaceCities(const MapViewport& viewport,
                                    const std::vector<runtime::CityEntry>& cities,
                                    const std::vector<runtime::CityTime>& times,
                                    float text_width, float text_height);

}  // namespace dw::app
