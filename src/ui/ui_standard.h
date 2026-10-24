#pragma once

// 功能：页面统一界面标准的唯一入口。颜色/排版/控件尺寸从强类型 Tokens 解析，
// 设置行按真实文本测量高度并在窄窗口下堆叠；底层绘制仍复用 controls/geometry，
// 不在这里维护第二份竞争参数。
// 线程：纯函数，只读 Tokens；可在 UI 线程任意调用。

#include <string>

#include "ui/controls.h"
#include "ui/tokens.h"
#include "ui/types.h"

namespace dw::ui_standard {

using ui::Color;
using ui::Palette;
using ui::RectF;
using ui::TextStyle;
using ui::Tokens;

enum class ColorRole {
  kPrimaryText,
  kSecondaryText,
  kDisabledText,
  kSurface,
  kControl,
  kAccent,
  kError,
  kSuccess,
  kBorder,
  kFocus,
};

Color ResolveColor(const Palette& palette, ColorRole role);

enum class TextRole { kBody, kCaption, kSection, kTitle };
TextStyle ResolveText(const Tokens& tokens, TextRole role);

enum class ControlTier { kSmall, kRegular, kLarge };
float ControlHeight(const Tokens& tokens, ControlTier tier = ControlTier::kRegular);
float ControlPadding(const Tokens& tokens, ControlTier tier = ControlTier::kRegular);
float ControlRadius(const Tokens& tokens);
float HitTarget(const Tokens& tokens);

struct SettingRowMetrics {
  float padding = 16.0f;
  float gap = 12.0f;
  float label_min = 160.0f;
  float action_min = 180.0f;
  float min_height = 56.0f;
};

SettingRowMetrics Metrics(const Tokens& tokens);

struct RowLayout {
  RectF text;
  RectF action;
  float height = 0.0f;
  bool stacked = false;
};

// 功能：按可用宽度决定标签/操作区并排或堆叠；measured_text_height 来自
// DirectWrite 测量，action_height 来自控件档位。非有限尺寸返回空布局。
RowLayout LayoutSettingRow(float width, const SettingRowMetrics& metrics,
                           float measured_text_height, float action_height);

}  // namespace dw::ui_standard
