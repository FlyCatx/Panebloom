/*
 * 功能：颜色解析/格式化、混色和 WCAG 对比度。
 * 主要函数：ParseColor、FormatColor、Mix、ContrastRatio。
 * 生命周期：纯值函数，无资源所有权。
 */
#include "ui/types.h"

#include <cctype>
#include <cstdio>
#include <cstdlib>

namespace dw::ui {
namespace {

int HexDigit(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

float ChannelToLinear(float channel) {
  return channel <= 0.04045f ? channel / 12.92f
                             : std::pow((channel + 0.055f) / 1.055f, 2.4f);
}

}  // namespace

bool ParseColor(std::string_view text, Color* color) {
  if (!color) return false;
  if (text.size() != 7 && text.size() != 9) return false;
  if (text[0] != '#') return false;
  int digits[8] = {};
  for (size_t i = 1; i < text.size(); ++i) {
    const int value = HexDigit(text[i]);
    if (value < 0) return false;
    digits[i - 1] = value;
  }
  Color parsed;
  parsed.r = static_cast<float>(digits[0] * 16 + digits[1]) / 255.0f;
  parsed.g = static_cast<float>(digits[2] * 16 + digits[3]) / 255.0f;
  parsed.b = static_cast<float>(digits[4] * 16 + digits[5]) / 255.0f;
  parsed.a = text.size() == 9 ? static_cast<float>(digits[6] * 16 + digits[7]) / 255.0f : 1.0f;
  *color = parsed;
  return true;
}

std::string FormatColor(const Color& color) {
  const auto channel = [](float value) {
    return static_cast<int>(std::lround(std::clamp(value, 0.0f, 1.0f) * 255.0f));
  };
  char buffer[12] = {};
  std::snprintf(buffer, sizeof(buffer), "#%02X%02X%02X%02X", channel(color.r), channel(color.g),
                channel(color.b), channel(color.a));
  return std::string(buffer);
}

Color Mix(const Color& a, const Color& b, float t) {
  const float clamped = std::clamp(t, 0.0f, 1.0f);
  return Color{a.r + (b.r - a.r) * clamped, a.g + (b.g - a.g) * clamped,
               a.b + (b.b - a.b) * clamped, a.a + (b.a - a.a) * clamped};
}

float RelativeLuminance(const Color& color) {
  return 0.2126f * ChannelToLinear(color.r) + 0.7152f * ChannelToLinear(color.g) +
         0.0722f * ChannelToLinear(color.b);
}

float ContrastRatio(const Color& foreground, const Color& background) {
  const Color backdrop{background.r, background.g, background.b, 1.0f};
  const float fg_alpha = std::clamp(foreground.a, 0.0f, 1.0f);
  const Color blended = Mix(backdrop,
                            Color{foreground.r, foreground.g, foreground.b, 1.0f}, fg_alpha);
  const float first = RelativeLuminance(blended);
  const float second = RelativeLuminance(backdrop);
  const float lighter = std::max(first, second);
  const float darker = std::min(first, second);
  return (lighter + 0.05f) / (darker + 0.05f);
}

}  // namespace dw::ui
