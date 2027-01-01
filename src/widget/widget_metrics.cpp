/*
 * 功能：组件尺寸档位、紧凑卡片形状与文字宽度估算的纯函数集合。
 * 结构：不读写配置或渲染资源；场景构建、命中测试和单元测试共用同一套决策。
 * 主要函数：TierFor、CompactShapeFor、FitFontSizeDip。
 * 线程：只读纯函数，可在 UI 线程或测试中调用。
 */
#include "widget/widget_metrics.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace dw::app::widget_layout {
namespace {

// 功能：把一个近似字宽换算成 em 比例。数值来自常见 UI 字体的平均宽度，
// 只用于“是否会溢出”的估算；真实排版仍由 DirectWrite 完成。
double GlyphWidthEm(uint32_t code_point) {
  if (code_point < 0x80) {
    if (code_point == ' ' || code_point == '.' || code_point == ',' ||
        code_point == ':' || code_point == ';' || code_point == '\'' ||
        code_point == '|' || code_point == '!') {
      return 0.32;
    }
    if (code_point >= '0' && code_point <= '9') return 0.58;
    if (code_point >= 'A' && code_point <= 'Z') return 0.68;
    if (code_point >= 'a' && code_point <= 'z') return 0.56;
    if (code_point == '%' || code_point == '-' || code_point == '/' ||
        code_point == '+' || code_point == '(' || code_point == ')') {
      return 0.44;
    }
    return 0.58;
  }
  // CJK、假名、韩文与全角标点按 1 em。
  if ((code_point >= 0x2E80 && code_point <= 0x9FFF) ||
      (code_point >= 0xAC00 && code_point <= 0xD7AF) ||
      (code_point >= 0xF900 && code_point <= 0xFAFF) ||
      (code_point >= 0xFF00 && code_point <= 0xFFEF)) {
    return 1.0;
  }
  // 常见符号与西里尔/希腊字母略窄于全角。
  if (code_point >= 0x1F000) return 1.15;
  return 0.92;
}

// 功能：解码一个 UTF-8 码点并前进索引；非法序列按替换宽度处理。
uint32_t ReadCodePoint(const std::string& text, size_t* index) {
  const unsigned char first = static_cast<unsigned char>(text[*index]);
  if (first < 0x80) {
    ++*index;
    return first;
  }
  size_t length = 0;
  uint32_t value = 0;
  if ((first & 0xE0) == 0xC0) {
    length = 2;
    value = first & 0x1Fu;
  } else if ((first & 0xF0) == 0xE0) {
    length = 3;
    value = first & 0x0Fu;
  } else if ((first & 0xF8) == 0xF0) {
    length = 4;
    value = first & 0x07u;
  } else {
    ++*index;
    return 0xFFFD;
  }
  if (*index + length > text.size()) {
    *index = text.size();
    return 0xFFFD;
  }
  for (size_t i = 1; i < length; ++i) {
    const unsigned char next = static_cast<unsigned char>(text[*index + i]);
    if ((next & 0xC0) != 0x80) {
      *index += i;
      return 0xFFFD;
    }
    value = (value << 6) | (next & 0x3Fu);
  }
  *index += length;
  return value;
}

}  // namespace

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

CompactShape CompactShapeFor(double width_dip, double height_dip) {
  if (!std::isfinite(width_dip) || !std::isfinite(height_dip) || width_dip <= 0.0 ||
      height_dip <= 0.0) {
    return CompactShape::kSquare;
  }
  if (width_dip > height_dip * 1.15) return CompactShape::kWide;
  if (height_dip > width_dip * 1.15) return CompactShape::kTall;
  return CompactShape::kSquare;
}

double EstimateTextWidthDip(const std::string& text, double font_size_dip) {
  if (text.empty() || !(font_size_dip > 0.0) || !std::isfinite(font_size_dip)) return 0.0;
  double total_em = 0.0;
  size_t index = 0;
  // 循环上界由 index 推进保证；额外限制防止损坏输入造成超长扫描。
  const size_t limit = std::min<size_t>(text.size(), 4096);
  while (index < limit) {
    total_em += GlyphWidthEm(ReadCodePoint(text, &index));
  }
  return total_em * font_size_dip;
}

double FitFontSizeDip(const std::string& text, double max_width_dip, double max_size_dip,
                      double min_size_dip) {
  if (!std::isfinite(max_size_dip) || max_size_dip <= 0.0) return 0.0;
  const double floor_size =
      std::clamp(std::isfinite(min_size_dip) ? min_size_dip : 8.0, 6.0, max_size_dip);
  if (text.empty() || !std::isfinite(max_width_dip) || max_width_dip <= 0.0) {
    return floor_size;
  }
  const double width_at_max = EstimateTextWidthDip(text, max_size_dip);
  if (width_at_max <= 0.0) return floor_size;
  double fitted = max_size_dip;
  if (width_at_max > max_width_dip) {
    // 估算宽度与字号线性相关，一次比例即可；预留 3% 余量吸收字距与四舍五入，
    // 避免刚好卡在边界时被截断成省略号。
    fitted = max_size_dip * (max_width_dip * 0.97 / width_at_max);
  }
  fitted = std::clamp(fitted, floor_size, max_size_dip);
  return std::round(fitted * 4.0) / 4.0;
}

std::string TruncateTextToWidth(const std::string& text, double max_width_dip,
                                double font_size_dip) {
  if (text.empty() || !(max_width_dip > 0.0) || !(font_size_dip > 0.0)) return std::string();
  // 合并换行与连续空格：卡片里的一行文字不能把换行原样带进布局。
  std::string cleaned;
  cleaned.reserve(std::min<size_t>(text.size(), 512));
  bool pending_space = false;
  for (const char raw : text) {
    const char c = (raw == '\n' || raw == '\r' || raw == '\t') ? ' ' : raw;
    if (c == ' ') {
      if (!cleaned.empty()) pending_space = true;
      continue;
    }
    if (pending_space) {
      cleaned.push_back(' ');
      pending_space = false;
    }
    cleaned.push_back(c);
    if (cleaned.size() >= 512) break;
  }
  while (!cleaned.empty() && cleaned.back() == ' ') cleaned.pop_back();
  if (cleaned.empty()) return cleaned;
  if (EstimateTextWidthDip(cleaned, font_size_dip) <= max_width_dip) return cleaned;
  // 省略号本身也占宽度，先预留再按码点回退。
  const double ellipsis_width = EstimateTextWidthDip("\xE2\x80\xA6", font_size_dip);
  const double budget = std::max(0.0, max_width_dip - ellipsis_width);
  size_t bytes = 0;
  size_t index = 0;
  double used = 0.0;
  while (index < cleaned.size()) {
    const size_t before = index;
    const uint32_t code_point = ReadCodePoint(cleaned, &index);
    const double width = GlyphWidthEm(code_point) * font_size_dip;
    if (used + width > budget) {
      index = before;
      break;
    }
    used += width;
    bytes = index;
  }
  if (bytes == 0) return std::string();
  return cleaned.substr(0, bytes) + "\xE2\x80\xA6";
}

}  // namespace dw::app::widget_layout
