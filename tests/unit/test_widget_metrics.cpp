/*
 * 功能：紧凑卡片排版纯函数的单元测试：形状选择、文字宽度估算与字号拟合。
 * 约束：只调用纯函数，不创建窗口、不查询系统或读取配置。
 */

#include <cmath>
#include <string>

#include "widget/widget_metrics.h"
#include "support/test_harness.h"

using namespace dw;
using namespace dw::app;
using namespace test;

TEST_CASE(CompactShapeFollowsAspectRatio) {
  using widget_layout::CompactShape;
  CHECK(widget_layout::CompactShapeFor(132.0, 132.0) == CompactShape::kSquare);
  CHECK(widget_layout::CompactShapeFor(132.0, 68.0) == CompactShape::kWide);
  CHECK(widget_layout::CompactShapeFor(68.0, 132.0) == CompactShape::kTall);
  // 1x1 卡片在部分 DPI 下略呈长方形，仍按方形处理。
  CHECK(widget_layout::CompactShapeFor(70.0, 68.0) == CompactShape::kSquare);
  // 非法输入回落方形，避免除零或 NaN 传到布局。
  CHECK(widget_layout::CompactShapeFor(0.0, 68.0) == CompactShape::kSquare);
  CHECK(widget_layout::CompactShapeFor(-1.0, -1.0) == CompactShape::kSquare);
}

TEST_CASE(TextWidthEstimateSeparatesCjkAndLatin) {
  using widget_layout::EstimateTextWidthDip;
  const double cjk = EstimateTextWidthDip("系统状态", 12.0);
  const double latin = EstimateTextWidthDip("CPU", 12.0);
  // 四个 CJK 字符明显宽于三个拉丁字符。
  CHECK(cjk > latin);
  CHECK_NEAR(cjk, 48.0, 0.01);
  CHECK(latin > 0.0);
  // 空文本和非法字号返回 0，调用方据此不绘制。
  CHECK_NEAR(EstimateTextWidthDip("", 12.0), 0.0, 0.001);
  CHECK_NEAR(EstimateTextWidthDip("CPU", 0.0), 0.0, 0.001);
  // 非法 UTF-8 不应越界或返回负值。
  const double malformed = EstimateTextWidthDip(std::string("\xE4\xB8"), 10.0);
  CHECK(malformed > 0.0);
}

TEST_CASE(FitFontSizeHonorsWidthAndBounds) {
  using widget_layout::FitFontSizeDip;
  // 很短的文本保持最大字号。
  CHECK_NEAR(FitFontSizeDip("12:32", 100.0, 24.0, 10.0), 24.0, 0.001);
  // 窄容器把字号压到可容纳范围。
  const double fitted = FitFontSizeDip("系统状态", 40.0, 24.0, 9.0);
  CHECK(fitted < 24.0);
  CHECK(fitted >= 9.0);
  // 极端窄容器不低于下限。
  CHECK_NEAR(FitFontSizeDip("系统状态", 4.0, 24.0, 9.0), 9.0, 0.001);
  // 空文本或零宽度返回下限，调用方不应继续绘制。
  CHECK_NEAR(FitFontSizeDip("", 40.0, 24.0, 9.0), 9.0, 0.001);
  CHECK_NEAR(FitFontSizeDip("12:32", 0.0, 24.0, 9.0), 9.0, 0.001);
  // 返回 0.25 DIP 对齐的稳定值，避免布局缓存键抖动。
  const double quantized = FitFontSizeDip("RAM 34%", 37.3, 20.0, 8.0);
  CHECK(std::fabs(quantized * 4.0 - std::round(quantized * 4.0)) < 1e-9);
  CHECK(quantized >= 8.0 && quantized <= 20.0);
}

TEST_CASE(TruncateTextToWidthKeepsSingleLine) {
  using widget_layout::EstimateTextWidthDip;
  using widget_layout::TruncateTextToWidth;
  // 放得下时原样返回。
  CHECK_EQ(TruncateTextToWidth("12:32", 80.0, 12.0), std::string("12:32"));
  // 换行与连续空格合并为一行。
  CHECK_EQ(TruncateTextToWidth("第一行\n第二行", 200.0, 10.0), std::string("第一行 第二行"));
  // 超宽时截断并保证估算宽度不超过上限。
  const std::string shortened = TruncateTextToWidth("系统状态显示内容很长", 40.0, 10.0);
  CHECK(!shortened.empty());
  CHECK(shortened.size() >= 4);
  CHECK(EstimateTextWidthDip(shortened, 10.0) <= 40.0);
  CHECK_EQ(shortened.substr(shortened.size() - 3), std::string("\xE2\x80\xA6"));
  // 连一个字符都放不下时返回空串，调用方据此跳过绘制。
  CHECK_EQ(TruncateTextToWidth("系统", 5.0, 10.0), std::string());
}
