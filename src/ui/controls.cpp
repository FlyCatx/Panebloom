/*
 * 功能：基础控件的纯绘制函数，输入与命中由页面层负责。
 * 主要函数：DrawButton、DrawNavItem、DrawToggle、DrawInputFrame。
 * 生命周期：只使用调用方传入的 Canvas/Palette，不持有窗口资源。
 */
#include "ui/controls.h"

#include <algorithm>
#include <cmath>

namespace dw::ui {
namespace {

Color ButtonFill(const Palette& palette, ButtonKind kind, const ControlState& state) {
  if (state.disabled) return WithAlpha(palette.control, 0.55f);
  if (kind == ButtonKind::kPrimary) {
    if (state.pressed) return Mix(palette.accent, Color{0.0f, 0.0f, 0.0f, 1.0f}, 0.20f);
    if (state.hover) return Mix(palette.accent, Color{1.0f, 1.0f, 1.0f, 1.0f}, 0.10f);
    return palette.accent;
  }
  if (kind == ButtonKind::kDanger) {
    if (state.pressed) return Mix(palette.error, Color{0.0f, 0.0f, 0.0f, 1.0f}, 0.18f);
    if (state.selected) return palette.error;
    if (state.hover) return Mix(palette.error, Color{1.0f, 1.0f, 1.0f, 1.0f}, 0.08f);
    return WithAlpha(palette.error, 0.14f);
  }
  if (kind == ButtonKind::kQuiet) {
    if (state.pressed) return palette.pressed;
    if (state.hover) return palette.hover;
    return WithAlpha(palette.control, 0.0f);
  }
  if (state.pressed) return palette.pressed;
  if (state.hover) return palette.hover;
  if (state.selected) return WithAlpha(palette.accent, 0.22f);
  return palette.control;
}

Color ButtonText(const Palette& palette, ButtonKind kind, const ControlState& state) {
  if (state.disabled) return palette.disabled;
  if (kind == ButtonKind::kPrimary) return palette.white;
  if (kind == ButtonKind::kDanger)
    return state.hover || state.pressed || state.selected ? palette.white : palette.error;
  return palette.text;
}

}  // namespace

void DrawButton(Canvas& canvas, const Palette& palette, const RectF& rect,
                const std::wstring& label, const ControlState& state, ButtonKind kind,
                float radius) {
  // 按下时填充和边框共用轮廓，避免相差一个 DIP 的两条边。
  canvas.FillRoundRect(rect, radius, ButtonFill(palette, kind, state));
  if (kind == ButtonKind::kSecondary || kind == ButtonKind::kQuiet ||
      kind == ButtonKind::kDanger) {
    Color border = state.disabled ? WithAlpha(palette.border, 0.4f) : palette.border;
    if (kind == ButtonKind::kDanger) {
      border = WithAlpha(palette.error, state.disabled ? 0.35f : 0.7f);
    }
    canvas.StrokeRoundRect(rect, radius, border, 1.0f);
  }
  TextStyle style = BodyStyle(canvas.tokens());
  style.weight = 600;
  style.align = TextAlign::kCenter;
  canvas.DrawText(label,
                  RectF{rect.left + 8.0f, rect.top, rect.right - 8.0f, rect.bottom}, style,
                  ButtonText(palette, kind, state));
  if (state.focused) {
    canvas.DrawFocusRing(rect.Inset(-2.0f), radius + 2.0f, palette.focus, 2.0f);
  }
}

void DrawIconButton(Canvas& canvas, const Palette& palette, const RectF& rect, wchar_t glyph,
                    const ControlState& state) {
  Color fill = WithAlpha(palette.control, 0.0f);
  if (!state.disabled) {
    if (state.pressed) fill = palette.pressed;
    else if (state.hover) fill = palette.hover;
  }
  if (fill.a > 0.0f) canvas.FillRoundRect(rect, 7.0f, fill);
  const Color color = state.disabled ? palette.disabled : palette.text;
  canvas.DrawGlyph(glyph, rect, 14.0f, color);
  if (state.focused) canvas.DrawFocusRing(rect.Inset(1.0f), 7.0f, palette.focus, 2.0f);
}

void DrawNavItem(Canvas& canvas, const Palette& palette, const RectF& rect, wchar_t glyph,
                 const std::wstring& label, const ControlState& state, float radius) {
  if (state.selected) {
    canvas.FillRoundRect(rect, radius, palette.selected);
    canvas.StrokeRoundRect(rect, radius, WithAlpha(palette.accent, 0.85f), 1.5f);
  } else if (state.hover) {
    canvas.FillRoundRect(rect, radius, palette.hover);
  }
  if (state.focused && !state.selected) canvas.DrawFocusRing(rect.Inset(1.0f), radius, palette.focus, 2.0f);
  const Color color = state.disabled ? palette.disabled
                                     : (state.selected ? palette.accent : palette.secondary);
  const RectF icon_rect{rect.left + 12.0f, rect.Center().y - 9.0f, rect.left + 30.0f,
                        rect.Center().y + 9.0f};
  canvas.DrawGlyph(glyph, icon_rect, 15.0f, color);
  TextStyle style = BodyStyle(canvas.tokens());
  style.weight = state.selected ? 600 : 400;
  style.valign = TextVAlign::kCenter;
  canvas.DrawText(label, RectF{rect.left + 38.0f, rect.top, rect.right - 10.0f, rect.bottom},
                  style, color);
}

void DrawTab(Canvas& canvas, const Palette& palette, const RectF& rect,
             const std::wstring& label, const ControlState& state, float radius) {
  if (state.selected) {
    canvas.FillRoundRect(rect, radius, palette.card);
    canvas.StrokeRoundRect(rect, radius, WithAlpha(palette.border, 0.55f), 1.0f);
  } else if (state.hover) {
    canvas.FillRoundRect(rect, radius, palette.hover);
  }
  if (state.focused) canvas.DrawFocusRing(rect.Inset(1.0f), radius, palette.focus, 2.0f);
  TextStyle style = BodyStyle(canvas.tokens());
  style.weight = state.selected ? 600 : 400;
  style.align = TextAlign::kCenter;
  canvas.DrawText(label,
                  RectF{rect.left + 10.0f, rect.top, rect.right - 10.0f, rect.bottom}, style,
                  state.disabled ? palette.disabled
                                 : (state.selected ? palette.text : palette.secondary));
}

void DrawToggle(Canvas& canvas, const Palette& palette, const RectF& rect, bool on,
                const ControlState& state) {
  const float height = std::min(rect.Height(), 20.0f);
  const float width = std::min(rect.Width(), 44.0f);
  const RectF track{rect.left, rect.Center().y - height * 0.5f, rect.left + width,
                    rect.Center().y + height * 0.5f};
  const Color fill = state.disabled ? WithAlpha(palette.control, 0.55f)
                                    : (on ? palette.accent : palette.control);
  canvas.FillRoundRect(track, height * 0.5f, fill);
  if (!on) canvas.StrokeRoundRect(track, height * 0.5f, palette.border, 1.0f);
  const float knob = height - 4.0f;
  const float length=std::min(knob*1.55f,width*.6f);
  const float left=on ? track.right-length-2 : track.left+2;
  canvas.FillRoundRect({left,track.top+2,left+length,track.bottom-2},knob*.5f,
                       state.disabled ? palette.disabled : palette.white);
  if (state.focused) canvas.DrawFocusRing(track.Inset(-2.0f), height * 0.5f + 2.0f,
                                          palette.focus, 2.0f);
}

void DrawCheckbox(Canvas& canvas, const Palette& palette, const RectF& rect, bool checked,
                  const ControlState& state) {
  const float size = std::min(rect.Width(), rect.Height());
  const RectF box{rect.left, rect.Center().y - size * 0.5f, rect.left + size,
                  rect.Center().y + size * 0.5f};
  if (checked) {
    canvas.FillRoundRect(box, 5.0f,
                         state.disabled ? WithAlpha(palette.accent, 0.45f) : palette.accent);
    canvas.DrawCheck(box.Inset(size * 0.20f), palette.white, 2.0f);
  } else {
    canvas.FillRoundRect(box, 5.0f, palette.control);
    canvas.StrokeRoundRect(box, 5.0f, state.disabled ? palette.disabled : palette.border, 1.25f);
  }
  if (state.focused) canvas.DrawFocusRing(box.Inset(-2.0f), 7.0f, palette.focus, 2.0f);
}

void DrawRadio(Canvas& canvas, const Palette& palette, const RectF& rect, bool selected,
               const ControlState& state) {
  const float size = std::min(rect.Width(), rect.Height());
  const float radius = size * 0.5f;
  const D2D1_POINT_2F center = D2D1::Point2F(rect.left + radius, rect.Center().y);
  canvas.FillCircle(center.x, center.y, radius, palette.control);
  canvas.FillCircle(center.x, center.y, radius - 1.0f, palette.card);
  const Color border = state.disabled ? palette.disabled : palette.border;
  // 用等宽等高的矩形圆角路径绘制圆形边框，半径取短边一半。
  canvas.StrokeRoundRect(RectF{rect.left, center.y - radius, rect.left + size, center.y + radius},
                         radius, border, 1.25f);
  if (selected) {
    canvas.FillCircle(center.x, center.y, radius * 0.48f,
                      state.disabled ? palette.disabled : palette.accent);
  }
  if (state.focused) canvas.DrawFocusRing(rect.Inset(-2.0f), radius + 2.0f, palette.focus, 2.0f);
}

void DrawCard(Canvas& canvas, const Palette& palette, const RectF& rect, float radius,
              bool hover) {
  // 卡片共享层只保留填充和细边框；底部投影会遮挡滚动内容，统一删除。
  canvas.FillRoundRect(rect, radius, hover ? palette.card_hover : palette.card);
  canvas.StrokeRoundRect(rect, radius, palette.divider, 1.0f);
}

void DrawChip(Canvas& canvas, const Palette& palette, const RectF& rect,
              const std::wstring& label, const Color& fill, const Color& text, float radius) {
  (void)palette;
  canvas.FillRoundRect(rect, radius, fill);
  TextStyle style = CaptionStyle(canvas.tokens());
  style.align = TextAlign::kCenter;
  style.weight = 600;
  canvas.DrawText(label,
                  RectF{rect.left + 6.0f, rect.top, rect.right - 6.0f, rect.bottom}, style,
                  text);
}

void DrawInputFrame(Canvas& canvas, const Palette& palette, const RectF& rect,
                    const ControlState& state, float radius) {
  canvas.FillRoundRect(rect, radius,
                       state.disabled ? WithAlpha(palette.control, 0.55f) : palette.control);
  const Color border = state.error ? palette.error
                                   : (state.focused ? palette.focus : palette.border);
  const float stroke=state.focused || state.error ? 1.75f : 1.f;
  canvas.StrokeRoundRect(rect.Inset(stroke/2),std::max(0.f,radius-stroke/2),border,stroke);
}

void DrawDropdownFrame(Canvas& canvas, const Palette& palette, const RectF& rect,
                       const std::wstring& value, const ControlState& state, float radius) {
  DrawInputFrame(canvas, palette, rect, state, radius);
  TextStyle style = BodyStyle(canvas.tokens());
  canvas.DrawText(value, RectF{rect.left + 10.0f, rect.top, rect.right - 30.0f, rect.bottom},
                  style, state.disabled ? palette.disabled : palette.text);
  const RectF chevron{rect.right - 24.0f, rect.Center().y - 8.0f, rect.right - 8.0f,
                      rect.Center().y + 8.0f};
  const auto c=chevron.Center();
  const auto ink=state.disabled ? palette.disabled : palette.secondary;
  canvas.FillCircle(c.x,c.y,10,palette.hover);
  for (int direction : {-1,1}) {
    canvas.DrawLine(c.x-3,c.y+direction,c.x,c.y+4*direction,ink,1.3f);
    canvas.DrawLine(c.x,c.y+4*direction,c.x+3,c.y+direction,ink,1.3f);
  }
}

void DrawScrollbar(Canvas& canvas, const Palette& palette, const RectF& track, float position,
                   float visible_fraction) {
  const float fraction = std::clamp(visible_fraction, 0.08f, 1.0f);
  const float thumb_height = std::max(24.0f, track.Height() * fraction);
  const float travel = std::max(0.0f, track.Height() - thumb_height);
  const float top = track.top + travel * std::clamp(position, 0.0f, 1.0f);
  canvas.FillRoundRect(RectF{track.left, track.top, track.right, track.bottom},
                       track.Width() * 0.5f, WithAlpha(palette.control, 0.55f));
  canvas.FillRoundRect(RectF{track.left, top, track.right, top + thumb_height},
                       track.Width() * 0.5f, palette.border);
}

void DrawProgressBar(Canvas& canvas, const Palette& palette, const RectF& rect, float fraction) {
  canvas.FillRoundRect(rect, rect.Height() * 0.5f, palette.control);
  const float width = rect.Width() * std::clamp(fraction, 0.0f, 1.0f);
  if (width > 0.0f) {
    canvas.FillRoundRect(RectF{rect.left, rect.top, rect.left + width, rect.bottom},
                         rect.Height() * 0.5f, palette.accent);
  }
}

void DrawDivider(Canvas& canvas, const Palette& palette, float x1, float x2, float y) {
  canvas.DrawLine(x1, y, x2, y, palette.divider, 1.0f);
}

}  // namespace dw::ui
