/*
 * 功能：组件尺寸档位与最低字号策略。
 * 结构：纯函数，不读写配置或渲染资源；场景构建与命中测试可共用。
 * 主要函数：TierFor、ClampBodyFont、DataRowLimit。
 * 线程：只读纯函数，可在 UI 线程或测试中调用。
 */
#include "app/widget_metrics.h"

#include <algorithm>

namespace dw::app::widget_layout {

SizeTier TierFor(double width_dip, double height_dip) {
  if (width_dip < 240.0 || height_dip < 160.0) return SizeTier::kSmall;
  if (width_dip >= 400.0 && height_dip >= 300.0) return SizeTier::kLarge;
  return SizeTier::kMedium;
}

const char* TierName(SizeTier tier) {
  switch (tier) {
    case SizeTier::kSmall: return "small";
    case SizeTier::kMedium: return "medium";
    case SizeTier::kLarge: return "large";
  }
  return "medium";
}

double MinimumBodyFontDip(SizeTier tier) {
  switch (tier) {
    case SizeTier::kSmall: return 11.0;
    case SizeTier::kMedium: return 12.0;
    case SizeTier::kLarge: return 13.0;
  }
  return 12.0;
}

double ClampBodyFont(double requested_dip, SizeTier tier) {
  return std::max(requested_dip, MinimumBodyFontDip(tier));
}

int DataRowLimit(SizeTier tier, int available_rows) {
  if (available_rows <= 0) return 0;
  switch (tier) {
    case SizeTier::kSmall: return std::min(available_rows, 2);
    case SizeTier::kMedium: return std::min(available_rows, 4);
    case SizeTier::kLarge: return available_rows;
  }
  return available_rows;
}

bool ShowSecondaryDetails(SizeTier tier) {
  return tier != SizeTier::kSmall;
}

}  // namespace dw::app::widget_layout
