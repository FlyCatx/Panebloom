#pragma once

#include <string>

namespace dw::app::widget_layout {

// 功能：组件尺寸档位。档位只决定信息密度，不把全部内容等比缩小。
enum class SizeTier { kSmall, kMedium, kLarge };

// 功能：按 DIP 宽高选择档位。阈值对应 1x1、2x2 与 4x4 网格跨度附近的常用尺寸；
// 空间不足时先隐藏次要信息，再保证正文不低于最小字号。
SizeTier TierFor(double width_dip, double height_dip);
const char* TierName(SizeTier tier);

// 功能：各档位正文最低字号（DIP）。逐帧绘制只读该结果。
double MinimumBodyFontDip(SizeTier tier);

// 功能：把用户字号提升到档位下限；用户设置更大时保持原值。
double ClampBodyFont(double requested_dip, SizeTier tier);

// 功能：数据/列表组件在该档位直接显示的最大行数；超出部分用汇总行说明。
int DataRowLimit(SizeTier tier, int available_rows);

// 功能：是否显示日期、副标题等次要信息。小尺寸只保留一个主要指标。
bool ShowSecondaryDetails(SizeTier tier);

// 功能：紧凑卡片的基本形状。窗口是网格占用区域中心缩放的矩形，1x2、2x1
// 会得到明显更宽或更高的卡片，需要不同的信息排布。
enum class CompactShape { kSquare, kWide, kTall };

// 功能：按宽高比选择紧凑形状；容差内视为方形。
CompactShape CompactShapeFor(double width_dip, double height_dip);

// 功能：估算一段 UTF-8 文本在给定字号下的排版宽度（DIP）。按码点类别取近似
// 字宽（CJK 全角按 1 em，数字/拉丁字母按半角比例），只用于紧凑卡片选择字号，
// 不代替 DirectWrite 排版。
double EstimateTextWidthDip(const std::string& text, double font_size_dip);

// 功能：在不超过 max_width_dip 的前提下选最大字号，并限制在
// [min_size_dip, max_size_dip]。返回 0.25 DIP 对齐的稳定值，供布局缓存复用。
// 空文本或无可用宽度时返回下限，调用方应据此隐藏该段文字。
double FitFontSizeDip(const std::string& text, double max_width_dip, double max_size_dip,
                      double min_size_dip);

// 功能：把单行文字压缩到给定宽度内：先合并换行/连续空格，超宽时按 UTF-8 码点
// 截断并追加一个省略号。返回的文本在估算宽度内，交给 DirectWrite 时不会再被
// 二次裁剪；空文本返回空串。
std::string TruncateTextToWidth(const std::string& text, double max_width_dip,
                                double font_size_dip);

}  // namespace dw::app::widget_layout
