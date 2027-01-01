#include "i18n/localization.h"
#include "layout/grid.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace dw::layout {
namespace {

// 最小可读节距（DIP）。小于该值时减少有效格数而不是把内容缩到不可读。
constexpr double kMinPitch = 40.0;
constexpr double kPreviousMinPitch = 96.0;
// 自动区域的目标逻辑节距与安全边距。节距按工作区取整后用于两个方向，
// 保持方格；余数平均分配到两侧，不产生屏幕中央大块留白。
constexpr double kAutoTargetPitch = 164.0;
constexpr double kAutoMargin = 12.0;
constexpr int kMaxCells = 64;

bool Finite(double value) { return std::isfinite(value); }

double Clamp(double value, double low, double high) {
  return std::min(std::max(value, low), high);
}

Region MakeAutoRegion(const WorkArea& work, bool legacy, double target_pitch,
                      double minimum_pitch, double gap) {
  Region region;
  region.gap = gap;
  if (!Finite(work.width) || !Finite(work.height) || work.width < 1.0 || work.height < 1.0) {
    return region;
  }
  if (legacy) {
    // 仅用于升级识别：0.2.0 的 6x4 算法，节距由宽高共同约束并居中。
    region.columns = 6;
    region.rows = 4;
    double pitch = std::min(work.width * 0.13, work.height * 0.16);
    pitch = std::max(96.0, pitch);
    pitch = std::min(pitch, std::min(work.width, work.height) / 2.0);
    region.pitch = pitch / work.width;
    const double used_width = region.columns * pitch;
    const double used_height = region.rows * pitch;
    region.origin_x = Clamp((work.width - used_width) / 2.0 / work.width, 0.0, 0.9);
    region.origin_y = Clamp((work.height - used_height) / 2.0 / work.height, 0.0, 0.9);
    return region;
  }
  const double usable_width = std::max(1.0, work.width - 2.0 * kAutoMargin);
  const double usable_height = std::max(1.0, work.height - 2.0 * kAutoMargin);
  // 方格节距必须在宽高两个方向同时接近铺满。枚举列数并让行数贴合高度，
  // 选择两侧留白总和最小的组合；不牺牲右侧/底部内容，也不回到居中大块。
  int best_columns = 1;
  int best_rows = 1;
  double best_pitch = minimum_pitch;
  double best_waste = 1e30;
  for (int columns = 1; columns <= kMaxCells; ++columns) {
    const double pitch_by_width = (usable_width + region.gap) / columns;
    if (pitch_by_width < minimum_pitch) continue;
    int rows = static_cast<int>(std::lround(usable_height / pitch_by_width));
    rows = std::clamp(rows, 1, kMaxCells);
    const double pitch = std::min(pitch_by_width, (usable_height + region.gap) / rows);
    if (pitch < minimum_pitch) continue;
    const double used_width = columns * pitch - region.gap;
    const double used_height = rows * pitch - region.gap;
    if (used_width > usable_width + 0.5 || used_height > usable_height + 0.5) continue;
    const double waste = (usable_width - used_width) + (usable_height - used_height);
    const double score = waste + std::fabs(pitch - target_pitch) *
                                     (minimum_pitch == kPreviousMinPitch ? 0.002 : 2.0);
    if (score < best_waste - 0.01) {
      best_waste = score;
      best_columns = columns;
      best_rows = rows;
      best_pitch = pitch;
    }
  }
  const double used_width = best_columns * best_pitch - region.gap;
  const double used_height = best_rows * best_pitch - region.gap;
  region.columns = best_columns;
  region.rows = best_rows;
  region.pitch = best_pitch / work.width;
  region.origin_x = Clamp((work.width - used_width) / 2.0 / work.width, 0.0, 0.95);
  region.origin_y = Clamp((work.height - used_height) / 2.0 / work.height, 0.0, 0.95);
  return region;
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
    return fail(i18n::T(i18n::S::kGridFinite));
  }
  if (region.origin_x < 0.0 || region.origin_x > 0.95 ||
      region.origin_y < 0.0 || region.origin_y > 0.95) {
    return fail(i18n::T(i18n::S::kGridOriginRange));
  }
  if (region.pitch < 0.01 || region.pitch > 0.5) {
    return fail(i18n::T(i18n::S::kGridPitchRange));
  }
  if (region.columns < 1 || region.columns > 64 || region.rows < 1 || region.rows > 64) {
    return fail(i18n::T(i18n::S::kGridCountRange));
  }
  if (region.gap < 0.0 || region.gap > 64.0) {
    return fail(i18n::T(i18n::S::kGridGapRange));
  }
  return true;
}

Region AutoWorkAreaRegion(const WorkArea& work,double scale) {
  // 以 2560×1600、150% 的 67 DIP 方格为基准，屏幕变化只调整容量。
  Region region;
  if(!Finite(work.width)||!Finite(work.height)||work.width<1||work.height<1) return region;
  scale=Finite(scale)?std::clamp(scale,.8,1.25):1.;
  const double pitch=67.*scale;
  region.origin_x=region.origin_y=.01;
  region.gap=8.*scale;
  region.pitch=std::clamp(pitch/work.width,.01,.5);
  region.columns=std::clamp(int(std::ceil(work.width/pitch)),1,kMaxCells);
  region.rows=std::clamp(int(std::floor((work.height*.99+region.gap)/pitch)),1,kMaxCells);
  return region;
}

Region LegacyDefaultRegion(const WorkArea& work) {
  return MakeAutoRegion(work, true, kAutoTargetPitch, kPreviousMinPitch, 12.0);
}

Metrics ComputeMetrics(const Region& region, const WorkArea& work) {
  Metrics metrics;
  metrics.work = work;
  metrics.gap = Clamp(Finite(region.gap) ? region.gap : 12.0, 0.0, 64.0);
  if (!Finite(work.width) || !Finite(work.height) || work.width < 1.0 || work.height < 1.0) {
    return metrics;
  }
  const double pitch_fraction = Finite(region.pitch) ? Clamp(region.pitch, 0.01, 0.5) : 0.12;
  metrics.pitch = Clamp(pitch_fraction * work.width,
                        std::max(kMinPitch, metrics.gap + 16.0), work.width);
  if (metrics.pitch < kMinPitch || metrics.pitch <= metrics.gap) return metrics;
  const double origin_fraction_x = Finite(region.origin_x) ? Clamp(region.origin_x, 0.0, 0.95) : 0.0;
  const double origin_fraction_y = Finite(region.origin_y) ? Clamp(region.origin_y, 0.0, 0.95) : 0.0;
  metrics.origin_x = origin_fraction_x * work.width;
  metrics.origin_y = origin_fraction_y * work.height;
  const int configured_columns = std::clamp(region.columns, 1, 64);
  const int configured_rows = std::clamp(region.rows, 1, 64);
  // 组件外框宽 = span*pitch - gap，因此可容纳列数按 (剩余宽度 + gap)/pitch。
  const double available_columns =
      (work.width - metrics.origin_x + metrics.gap) / metrics.pitch;
  const double available_rows = (work.height - metrics.origin_y + metrics.gap) / metrics.pitch;
  metrics.columns = std::clamp(static_cast<int>(std::floor(available_columns + 1e-9)), 0,
                               std::min(configured_columns, kMaxCells));
  metrics.rows = std::clamp(static_cast<int>(std::floor(available_rows + 1e-9)), 0,
                            std::min(configured_rows, kMaxCells));
  metrics.valid = metrics.columns > 0 && metrics.rows > 0;
  return metrics;
}

bool Inside(const Metrics& metrics, const Placement& placement) {
  if (!metrics.valid || !GridSpan(placement.span)) return false;
  if (placement.column < 0 || placement.row < 0) return false;
  if (placement.span.columns > metrics.columns || placement.span.rows > metrics.rows) {
    return false;
  }
  return placement.column <= metrics.columns - placement.span.columns &&
         placement.row <= metrics.rows - placement.span.rows;
}

bool Overlaps(const Placement& a, const Placement& b) {
  if (!GridSpan(a.span) || !GridSpan(b.span)) return false;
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
  placement.span = GridSpan(span) ? span : Span{1, 1};
  if (!metrics.valid) return placement;
  const int max_column = std::max(0, metrics.columns - placement.span.columns);
  const int max_row = std::max(0, metrics.rows - placement.span.rows);
  const double relative_x = x - metrics.work.x - metrics.origin_x;
  const double relative_y = y - metrics.work.y - metrics.origin_y;
  const double column = std::floor(relative_x / metrics.pitch);
  const double row = std::floor(relative_y / metrics.pitch);
  if (!Finite(column) || !Finite(row)) return placement;
  placement.column = static_cast<int>(Clamp(column, 0.0, max_column));
  placement.row = static_cast<int>(Clamp(row, 0.0, max_row));
  return placement;
}

Placement SnapOrigin(const Metrics& metrics, double x, double y, const Span& span) {
  Placement placement;
  placement.span = GridSpan(span) ? span : Span{1, 1};
  if (!metrics.valid) return placement;
  const int max_column = std::max(0, metrics.columns - placement.span.columns);
  const int max_row = std::max(0, metrics.rows - placement.span.rows);
  const double relative_x = x - metrics.work.x - metrics.origin_x;
  const double relative_y = y - metrics.work.y - metrics.origin_y;
  if (!Finite(relative_x) || !Finite(relative_y)) return placement;
  placement.column =
      static_cast<int>(std::lround(Clamp(relative_x / metrics.pitch, 0.0, max_column)));
  placement.row =
      static_cast<int>(std::lround(Clamp(relative_y / metrics.pitch, 0.0, max_row)));
  return placement;
}

namespace {

uint64_t ColumnMask(const Placement& placement) {
  return ((uint64_t{1} << placement.span.columns) - 1) << placement.column;
}

// 功能：每次查找只投影一次已占用的单元格。屏幕临时缩小时，完整位于有效网格内
// 的卡片才会显示并占位；出界的已保存坐标留到网格恢复后重新使用。
class OccupiedCells {
 public:
  OccupiedCells(const Metrics& metrics, const std::vector<Occupant>& items,
                const std::string& self)
      : valid_(metrics.valid && metrics.columns <= kMaxCells && metrics.rows <= kMaxCells &&
               items.size() <= rows_.size() * rows_.size()) {
    if (!valid_) return;
    for (const Occupant& item : items) {
      if (!item.placed || (!self.empty() && item.id == self) ||
          !Inside(metrics, item.placement)) continue;
      const auto& placement = item.placement;
      const uint64_t mask = ColumnMask(placement);
      for (int row = placement.row; row < placement.row + placement.span.rows; ++row) {
        rows_[row] |= mask;
      }
    }
  }

  bool Free(const Placement& candidate) const {
    if (!valid_) return false;
    const uint64_t mask = ColumnMask(candidate);
    for (int row = candidate.row; row < candidate.row + candidate.span.rows; ++row) {
      if (rows_[row] & mask) return false;
    }
    return true;
  }

 private:
  std::array<uint64_t, kMaxCells> rows_{};
  bool valid_;
};

}  // namespace

bool CanPlace(const Metrics& metrics, const std::vector<Occupant>& items,
              const std::string& self, const Placement& candidate) {
  return Inside(metrics, candidate) && OccupiedCells(metrics, items, self).Free(candidate);
}

std::optional<Placement> FirstFit(const Metrics& metrics, const std::vector<Occupant>& items,
                                  const Span& span, const std::string& self) {
  if (!metrics.valid || !GridSpan(span)) return std::nullopt;
  if (span.columns > metrics.columns || span.rows > metrics.rows) return std::nullopt;
  const OccupiedCells occupied(metrics, items, self);
  for (int row = 0; row <= metrics.rows - span.rows; ++row) {
    for (int column = 0; column <= metrics.columns - span.columns; ++column) {
      Placement candidate{column, row, span};
      if (occupied.Free(candidate)) return candidate;
    }
  }
  return std::nullopt;
}

std::optional<Placement> NearestFit(const Metrics& metrics, const std::vector<Occupant>& items,
                                    const Span& span, int preferred_column, int preferred_row,
                                    const std::string& self) {
  if (!metrics.valid || !GridSpan(span)) return std::nullopt;
  if (span.columns > metrics.columns || span.rows > metrics.rows) return std::nullopt;
  const OccupiedCells occupied(metrics, items, self);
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
      if (!occupied.Free(candidate)) continue;
      best = candidate;
      best_distance = distance;
    }
  }
  return best;
}

std::optional<Placement> NearestFitToCenter(const Metrics& metrics,
                                            const std::vector<Occupant>& items,
                                            const Span& span, double x, double y,
                                            const std::string& self) {
  const RectD origin = CellRect(metrics, {0, 0, span});
  if (origin.width <= 0 || origin.height <= 0 || !Finite(x) || !Finite(y)) return std::nullopt;
  const OccupiedCells occupied(metrics, items, self);
  const double center_x = (x - origin.x - origin.width * 0.5) / metrics.pitch;
  const double center_y = (y - origin.y - origin.height * 0.5) / metrics.pitch;
  std::optional<Placement> best;
  double best_distance = 0;
  for (int row = 0; row <= metrics.rows - span.rows; ++row) {
    for (int column = 0; column <= metrics.columns - span.columns; ++column) {
      const double dx = column - center_x;
      const double dy = row - center_y;
      const double distance = dx * dx + dy * dy;
      const Placement candidate{column, row, span};
      if ((!best || distance < best_distance) && occupied.Free(candidate)) {
        best = candidate;
        best_distance = distance;
      }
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
    if (!GridSpan(span)) continue;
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
