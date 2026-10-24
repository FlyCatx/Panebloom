#pragma once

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

}  // namespace dw::app::widget_layout
