// 控件样式与侧栏动效。主要接口为 ResolveColor、ResolveText、ControlHeight。
#include "ui/ui_standard.h"

#include <algorithm>
#include <cmath>

namespace dw::ui_standard {

using ui::TextStyle;

namespace {

TextStyle MakeStyle(const ui::TypeStyle& style) {
  TextStyle result;
  result.size = style.size;
  result.weight = style.weight;
  return result;
}

}  // namespace

Color ResolveColor(const Palette& palette, ColorRole role) {
  switch (role) {
    case ColorRole::kPrimaryText: return palette.text;
    case ColorRole::kSecondaryText: return palette.secondary;
    case ColorRole::kDisabledText: return palette.disabled;
    case ColorRole::kSurface: return palette.card;
    case ColorRole::kControl: return palette.control;
    case ColorRole::kAccent: return palette.accent;
    case ColorRole::kError: return palette.error;
    case ColorRole::kSuccess: return palette.success;
    case ColorRole::kBorder: return palette.border;
    case ColorRole::kFocus: return palette.focus;
  }
  return palette.text;
}

TextStyle ResolveText(const Tokens& tokens, TextRole role) {
  switch (role) {
    case TextRole::kCaption: return MakeStyle(tokens.typography.caption);
    case TextRole::kSection: return MakeStyle(tokens.typography.section);
    case TextRole::kTitle: return MakeStyle(tokens.typography.title);
    case TextRole::kBody:
    default: return MakeStyle(tokens.typography.body);
  }
}

float ControlHeight(const Tokens& tokens, ControlTier tier) {
  const float base = std::max(20.0f, tokens.sizes.control);
  switch (tier) {
    case ControlTier::kSmall: return std::max(20.0f, base - 4.0f);
    case ControlTier::kLarge: return base + 8.0f;
    case ControlTier::kRegular:
    default: return base;
  }
}

float ControlPadding(const Tokens& tokens, ControlTier tier) {
  const float base = std::max(8.0f, tokens.spacing[2]);
  return tier == ControlTier::kSmall ? base * 0.75f : base;
}

float ControlRadius(const Tokens& tokens) { return std::max(0.0f, tokens.radii.control); }

float HitTarget(const Tokens& tokens) {
  return std::max(32.0f, tokens.sizes.control + 4.0f);
}

SettingRowMetrics Metrics(const Tokens& tokens) {
  SettingRowMetrics metrics;
  metrics.padding = std::max(8.0f, tokens.sizes.card_padding);
  metrics.gap = std::max(6.0f, tokens.spacing[2]);
  metrics.label_min = 160.0f;
  metrics.action_min = 180.0f;
  metrics.min_height = std::max(ControlHeight(tokens) + 24.0f, tokens.sizes.setting_row_min);
  return metrics;
}

RowLayout LayoutSettingRow(float width, const SettingRowMetrics& metrics,
                           float measured_text_height, float action_height) {
  RowLayout layout;
  if (!std::isfinite(width) || !std::isfinite(measured_text_height) ||
      !std::isfinite(action_height) || width <= 0.0f) {
    return layout;
  }
  const float available = std::max(0.0f, width - 2.0f * metrics.padding);
  layout.stacked = available < metrics.label_min + metrics.action_min + metrics.gap;
  if (layout.stacked) {
    layout.text = RectF{metrics.padding, metrics.padding, width - metrics.padding,
                        metrics.padding + measured_text_height};
    layout.action = RectF{metrics.padding, layout.text.bottom + metrics.gap,
                          width - metrics.padding,
                          layout.text.bottom + metrics.gap + action_height};
    layout.height = std::max(metrics.min_height,
                             layout.action.bottom + metrics.padding);
  } else {
    const float action_width = std::min(metrics.action_min * 1.5f,
                                        available - metrics.label_min - metrics.gap);
    const float text_width = available - action_width - metrics.gap;
    layout.text = RectF{metrics.padding, metrics.padding, metrics.padding + text_width,
                        metrics.padding + measured_text_height};
    layout.action = RectF{width - metrics.padding - action_width,
                          metrics.padding + (measured_text_height - action_height) * 0.5f,
                          width - metrics.padding,
                          metrics.padding + (measured_text_height - action_height) * 0.5f +
                              action_height};
    layout.height = std::max(metrics.min_height,
                             2.0f * metrics.padding + std::max(measured_text_height,
                                                               action_height));
  }
  return layout;
}

}  // namespace dw::ui_standard
