#include "layout/grid.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace dw::layout {
namespace {

// 最小可读节距（DIP）。小于该值时减少有效格数而不是把内容缩到不可读。
constexpr double kMinPitch = 96.0;
constexpr int kMaxCells = 64;

bool Finite(double value) { return std::isfinite(value); }

double Clamp(double value, double low, double high) {
  return std::min(std::max(value, low), high);
}

}  // namespace

bool LegalSpan(const Span& span) {
  for (const Span& candidate : kSpans) {
    if (candidate == span) return true;
  }
  return false;
}

int SpanArea(const Span& span) { return span.columns * span.rows; }

std::string SpanName(const Span& span) {
  char buffer[32] = {};
  std::snprintf(buffer, sizeof(buffer), "%dx%d", span.columns, span.rows);
  return buffer;
}

bool ValidateRegion(const Region& region, std::string* error) {
  auto fail = [&](const char* message) {
    if (error) *error = message;
    return false;
  };
  if (!Finite(region.origin_x) || !Finite(region.origin_y) ||
      !Finite(region.pitch) || !Finite(region.gap)) {
    return fail("网格参数必须是有限数值");
  }
  if (region.origin_x < 0.0 || region.origin_x > 0.95 ||
      region.origin_y < 0.0 || region.origin_y > 0.95) {
    return fail("网格原点必须在工作区的 0%..95% 之间");
  }
  if (region.pitch < 0.03 || region.pitch > 0.5) {
    return fail("网格节距必须在工作区宽度的 3%..50% 之间");
  }
  if (region.columns < 1 || region.columns > 16 || region.rows < 1 || region.rows > 16) {
    return fail("网格行列数必须在 1..16 之间");
  }
  if (region.gap < 0.0 || region.gap > 64.0) {
    return fail("网格间距必须在 0..64 DIP 之间");
  }
  return true;
}

Metrics ComputeMetrics(const Region& region, const WorkArea& work) {
  Metrics metrics;
  metrics.work = work;
  metrics.gap = Clamp(Finite(region.gap) ? region.gap : 12.0, 0.0, 64.0);
  if (!Finite(work.width) || !Finite(work.height) || work.width < 1.0 || work.height < 1.0) {
    return metrics;
  }
  const double pitch_fraction = Finite(region.pitch) ? Clamp(region.pitch, 0.03, 0.5) : 0.12;
  metrics.pitch = Clamp(pitch_fraction * work.width, kMinPitch, work.width);
  if (metrics.pitch < kMinPitch || metrics.pitch <= metrics.gap) return metrics;
  const double origin_fraction_x = Finite(region.origin_x) ? Clamp(region.origin_x, 0.0, 0.95) : 0.0;
  const double origin_fraction_y = Finite(region.origin_y) ? Clamp(region.origin_y, 0.0, 0.95) : 0.0;
  metrics.origin_x = origin_fraction_x * work.width;
  metrics.origin_y = origin_fraction_y * work.height;
  const int configured_columns = std::clamp(region.columns, 1, 16);
  const int configured_rows = std::clamp(region.rows, 1, 16);
  // 组件外框宽 = span*pitch - gap，因此可容纳列数按 (剩余宽度 + gap)/pitch。
  const double available_columns =
      (work.width - metrics.origin_x + metrics.gap) / metrics.pitch;
  const double available_rows = (work.height - metrics.origin_y + metrics.gap) / metrics.pitch;
  metrics.columns = std::clamp(static_cast<int>(std::floor(available_columns)), 0,
                               std::min(configured_columns, kMaxCells));
  metrics.rows = std::clamp(static_cast<int>(std::floor(available_rows)), 0,
                            std::min(configured_rows, kMaxCells));
  metrics.valid = metrics.columns > 0 && metrics.rows > 0;
  return metrics;
}

bool Inside(const Metrics& metrics, const Placement& placement) {
  if (!metrics.valid || !LegalSpan(placement.span)) return false;
  if (placement.column < 0 || placement.row < 0) return false;
  if (placement.span.columns > metrics.columns || placement.span.rows > metrics.rows) {
    return false;
  }
  return placement.column <= metrics.columns - placement.span.columns &&
         placement.row <= metrics.rows - placement.span.rows;
}

bool Overlaps(const Placement& a, const Placement& b) {
  if (!LegalSpan(a.span) || !LegalSpan(b.span)) return false;
  return a.column < b.column + b.span.columns &&
         b.column < a.column + a.span.columns &&
         a.row < b.row + b.span.rows && b.row < a.row + a.span.rows;
}

RectD CellRect(const Metrics& metrics, const Placement& placement) {
  RectD rect;
  if (!Inside(metrics, placement)) return rect;
  rect.x = metrics.work.x + metrics.origin_x + placement.column * metrics.pitch;
  rect.y = metrics.work.y + metrics.origin_y + placement.row * metrics.pitch;
  rect.width = std::max(0.0, placement.span.columns * metrics.pitch - metrics.gap);
  rect.height = std::max(0.0, placement.span.rows * metrics.pitch - metrics.gap);
  return rect;
}

Placement CellAtPoint(const Metrics& metrics, double x, double y, const Span& span) {
  Placement placement;
  placement.span = LegalSpan(span) ? span : Span{1, 1};
  if (!metrics.valid) return placement;
  const int max_column = std::max(0, metrics.columns - placement.span.columns);
  const int max_row = std::max(0, metrics.rows - placement.span.rows);
  const double relative_x = x - metrics.work.x - metrics.origin_x;
  const double relative_y = y - metrics.work.y - metrics.origin_y;
  const double column = std::floor(relative_x / metrics.pitch);
  const double row = std::floor(relative_y / metrics.pitch);
  if (!Finite(column) || !Finite(row)) return placement;
  placement.column = std::clamp(static_cast<int>(column), 0, max_column);
  placement.row = std::clamp(static_cast<int>(row), 0, max_row);
  return placement;
}

Placement SnapOrigin(const Metrics& metrics, double x, double y, const Span& span) {
  Placement placement;
  placement.span = LegalSpan(span) ? span : Span{1, 1};
  if (!metrics.valid) return placement;
  const int max_column = std::max(0, metrics.columns - placement.span.columns);
  const int max_row = std::max(0, metrics.rows - placement.span.rows);
  const double relative_x = x - metrics.work.x - metrics.origin_x;
  const double relative_y = y - metrics.work.y - metrics.origin_y;
  if (!Finite(relative_x) || !Finite(relative_y)) return placement;
  placement.column =
      std::clamp(static_cast<int>(std::lround(relative_x / metrics.pitch)), 0, max_column);
  placement.row =
      std::clamp(static_cast<int>(std::lround(relative_y / metrics.pitch)), 0, max_row);
  return placement;
}

bool CanPlace(const Metrics& metrics, const std::vector<Occupant>& items,
              const std::string& self, const Placement& candidate) {
  if (!Inside(metrics, candidate)) return false;
  if (items.size() > 4096) return false;
  for (const Occupant& item : items) {
    if (!item.placed || (!self.empty() && item.id == self)) continue;
    // 损坏的现存位置先阻止新放置，避免在未知布局上叠加。
    if (!Inside(metrics, item.placement) || Overlaps(candidate, item.placement)) return false;
  }
  return true;
}

std::optional<Placement> FirstFit(const Metrics& metrics, const std::vector<Occupant>& items,
                                  const Span& span, const std::string& self) {
  if (!metrics.valid || !LegalSpan(span)) return std::nullopt;
  if (span.columns > metrics.columns || span.rows > metrics.rows) return std::nullopt;
  for (int row = 0; row <= metrics.rows - span.rows; ++row) {
    for (int column = 0; column <= metrics.columns - span.columns; ++column) {
      Placement candidate{column, row, span};
      if (CanPlace(metrics, items, self, candidate)) return candidate;
    }
  }
  return std::nullopt;
}

std::optional<Placement> NearestFit(const Metrics& metrics, const std::vector<Occupant>& items,
                                    const Span& span, int preferred_column, int preferred_row,
                                    const std::string& self) {
  if (!metrics.valid || !LegalSpan(span)) return std::nullopt;
  if (span.columns > metrics.columns || span.rows > metrics.rows) return std::nullopt;
  preferred_column = std::clamp(preferred_column, 0, std::max(0, metrics.columns - 1));
  preferred_row = std::clamp(preferred_row, 0, std::max(0, metrics.rows - 1));
  std::optional<Placement> best;
  int best_distance = 0;
  for (int row = 0; row <= metrics.rows - span.rows; ++row) {
    for (int column = 0; column <= metrics.columns - span.columns; ++column) {
      Placement candidate{column, row, span};
      const int distance = std::abs(column - preferred_column) +
                           std::abs(row - preferred_row);
      // 严格小于保持扫描顺序（行优先）作为稳定的同距决胜。
      if (best && distance >= best_distance) continue;
      if (!CanPlace(metrics, items, self, candidate)) continue;
      best = candidate;
      best_distance = distance;
    }
  }
  return best;
}

std::optional<Span> BestSpanForSize(const std::vector<Span>& supported, double width,
                                    double height, double pitch, double gap) {
  if (!Finite(width) || !Finite(height) || !Finite(pitch) || pitch <= 0.0) {
    return std::nullopt;
  }
  width = std::max(width, 1.0);
  height = std::max(height, 1.0);
  std::optional<Span> best;
  double best_score = 0.0;
  for (const Span& span : supported) {
    if (!LegalSpan(span)) continue;
    const double expected_width = std::max(1.0, span.columns * pitch - gap);
    const double expected_height = std::max(1.0, span.rows * pitch - gap);
    const double score = std::fabs(std::log(expected_width / width)) +
                         std::fabs(std::log(expected_height / height));
    if (!best || score < best_score) {
      best = span;
      best_score = score;
    }
  }
  return best;
}

}  // namespace dw::layout
