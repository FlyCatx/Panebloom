#pragma once

#include <d2d1.h>
#include <d2d1helper.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>

namespace dw::ui {

// 功能：界面层使用的颜色与矩形基础类型。
// 生命周期：纯值类型，可跨线程复制；不持有 D2D 资源。
struct Color {
  float r = 0.0f;
  float g = 0.0f;
  float b = 0.0f;
  float a = 1.0f;

  D2D1_COLOR_F ToD2D() const { return D2D1::ColorF(r, g, b, a); }
};

struct RectF {
  float left = 0.0f;
  float top = 0.0f;
  float right = 0.0f;
  float bottom = 0.0f;

  float Width() const { return right - left; }
  float Height() const { return bottom - top; }
  D2D1_POINT_2F Center() const {
    return D2D1::Point2F((left + right) * 0.5f, (top + bottom) * 0.5f);
  }
  bool Contains(float x, float y) const {
    return x >= left && x < right && y >= top && y < bottom;
  }
  RectF Inset(float amount) const {
    return RectF{left + amount, top + amount, right - amount, bottom - amount};
  }
  RectF Offset(float dx, float dy) const {
    return RectF{left + dx, top + dy, right + dx, bottom + dy};
  }
  D2D1_RECT_F ToD2D() const { return D2D1::RectF(left, top, right, bottom); }
};

inline RectF MakeRect(float left, float top, float width, float height) {
  return RectF{left, top, left + width, top + height};
}

// 功能：以 #RRGGBB 或 #RRGGBBAA 解析颜色。
// 返回：成功时写入 color 并返回 true；非法输入不修改 color。
bool ParseColor(std::string_view text, Color* color);

// 功能：输出 #RRGGBBAA 形式，用于诊断和设置保存。
std::string FormatColor(const Color& color);

// 功能：对颜色做线性插值，用于悬停、按下和选中底色。
Color Mix(const Color& a, const Color& b, float t);

// 功能：覆盖颜色的 alpha，保持 RGB 不变。
inline Color WithAlpha(const Color& color, float alpha) {
  return Color{color.r, color.g, color.b, std::clamp(alpha, 0.0f, 1.0f)};
}

// 功能：sRGB 相对亮度，用于对比度检查。
float RelativeLuminance(const Color& color);

// 功能：两种不透明颜色的 WCAG 对比度；输入带 alpha 时先按白色背景合成。
float ContrastRatio(const Color& foreground, const Color& background);

}  // namespace dw::ui
