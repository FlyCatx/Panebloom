/*
 * 功能：实现用户约定的三次贝塞尔圆角矩形及按尺寸/半径缓存。
 * 主要函数：CreateBezierRoundedRect、GeometryCache::Get。
 * 生命周期：调用方拥有输出几何；缓存必须短于 D2D factory。
 */
#include "ui/geometry.h"

#include <d2d1helper.h>

#include <algorithm>
#include <cmath>

namespace dw::ui {
namespace {

uint64_t CacheKey(float width, float height, float radius) {
  const uint64_t w = static_cast<uint64_t>(std::lround(width * 4.0f));
  const uint64_t h = static_cast<uint64_t>(std::lround(height * 4.0f));
  const uint64_t r = static_cast<uint64_t>(std::lround(radius * 4.0f));
  return (w << 32) | (h << 16) | r;
}

}  // namespace

HRESULT CreateBezierRoundedRect(ID2D1Factory* factory, const D2D1_RECT_F& bounds, float radius,
                                ID2D1PathGeometry** out_geometry) noexcept {
  if (!out_geometry) return E_POINTER;
  *out_geometry = nullptr;
  if (!factory) return E_POINTER;
  const float width = bounds.right - bounds.left;
  const float height = bounds.bottom - bounds.top;
  if (!std::isfinite(bounds.left) || !std::isfinite(bounds.top) ||
      !std::isfinite(bounds.right) || !std::isfinite(bounds.bottom) ||
      !std::isfinite(width) || !std::isfinite(height) || !std::isfinite(radius) ||
      width <= 0.0f || height <= 0.0f || radius < 0.0f) {
    return E_INVALIDARG;
  }
  const float limit = (width < height ? width : height) * 0.5f;
  const float r = std::min(radius, limit);
  const float handle = r * 0.675f;
  const float epsilon = handle * 0.000155f;

  ID2D1PathGeometry* geometry = nullptr;
  HRESULT hr = factory->CreatePathGeometry(&geometry);
  if (FAILED(hr)) return hr;
  ID2D1GeometrySink* sink = nullptr;
  hr = geometry->Open(&sink);
  if (FAILED(hr)) {
    geometry->Release();
    return hr;
  }
  sink->SetFillMode(D2D1_FILL_MODE_WINDING);
  sink->BeginFigure(D2D1::Point2F(bounds.left + r, bounds.top),
                    D2D1_FIGURE_BEGIN_FILLED);
  if (r == 0.0f) {
    sink->AddLine(D2D1::Point2F(bounds.right, bounds.top));
    sink->AddLine(D2D1::Point2F(bounds.right, bounds.bottom));
    sink->AddLine(D2D1::Point2F(bounds.left, bounds.bottom));
  } else {
    // 右上角：保留用户约定的 handle 与 epsilon 系数。
    sink->AddLine(D2D1::Point2F(bounds.right - r, bounds.top));
    sink->AddBezier(D2D1::BezierSegment(
        D2D1::Point2F(bounds.right - r + handle, bounds.top + epsilon),
        D2D1::Point2F(bounds.right - epsilon, bounds.top + r - handle),
        D2D1::Point2F(bounds.right, bounds.top + r)));
    sink->AddLine(D2D1::Point2F(bounds.right, bounds.bottom - r));
    sink->AddBezier(D2D1::BezierSegment(
        D2D1::Point2F(bounds.right - epsilon, bounds.bottom - r + handle),
        D2D1::Point2F(bounds.right - r + handle, bounds.bottom - epsilon),
        D2D1::Point2F(bounds.right - r, bounds.bottom)));
    sink->AddLine(D2D1::Point2F(bounds.left + r, bounds.bottom));
    sink->AddBezier(D2D1::BezierSegment(
        D2D1::Point2F(bounds.left + r - handle, bounds.bottom - epsilon),
        D2D1::Point2F(bounds.left + epsilon, bounds.bottom - r + handle),
        D2D1::Point2F(bounds.left, bounds.bottom - r)));
    sink->AddLine(D2D1::Point2F(bounds.left, bounds.top + r));
    sink->AddBezier(D2D1::BezierSegment(
        D2D1::Point2F(bounds.left + epsilon, bounds.top + r - handle),
        D2D1::Point2F(bounds.left + r - handle, bounds.top + epsilon),
        D2D1::Point2F(bounds.left + r, bounds.top)));
  }
  sink->EndFigure(D2D1_FIGURE_END_CLOSED);
  // AddLine/AddBezier 不返回 HRESULT，写入错误通过 Close 汇总。
  hr = sink->Close();
  sink->Release();
  if (FAILED(hr)) {
    geometry->Release();
    return hr;
  }
  *out_geometry = geometry;
  return S_OK;
}

bool ContainsRoundedRect(float width, float height, float radius, float x, float y) {
  if (!std::isfinite(width) || !std::isfinite(height) || width <= 0.0f || height <= 0.0f ||
      !std::isfinite(x) || !std::isfinite(y)) {
    return false;
  }
  if (x < 0.0f || y < 0.0f || x >= width || y >= height) return false;
  const float limit = std::min(width, height) * 0.5f;
  const float r = std::clamp(std::isfinite(radius) ? radius : 0.0f, 0.0f, limit);
  if (r <= 0.0f) return true;
  const float cx = x < r ? r : (x > width - r ? width - r : x);
  const float cy = y < r ? r : (y > height - r ? height - r : y);
  const float dx = x - cx;
  const float dy = y - cy;
  return dx * dx + dy * dy <= r * r;
}

Microsoft::WRL::ComPtr<ID2D1PathGeometry> GeometryCache::Get(float width, float height,
                                                             float radius) {
  if (!factory_ || !std::isfinite(width) || !std::isfinite(height) ||
      !std::isfinite(radius) || width <= 0.0f || height <= 0.0f || radius < 0.0f) {
    return nullptr;
  }
  const uint64_t key = CacheKey(width, height, radius);
  auto it = geometries_.find(key);
  if (it != geometries_.end()) return it->second;
  Microsoft::WRL::ComPtr<ID2D1PathGeometry> geometry;
  const HRESULT hr = CreateBezierRoundedRect(
      factory_, D2D1::RectF(0.0f, 0.0f, width, height), radius, &geometry);
  if (FAILED(hr)) return nullptr;
  if (geometries_.size() > 512) geometries_.clear();
  geometries_[key] = geometry;
  return geometry;
}

}  // namespace dw::ui
