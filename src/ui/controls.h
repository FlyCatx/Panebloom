#pragma once

#include <string>

#include "ui/canvas.h"
#include "ui/tokens.h"
#include "ui/types.h"

namespace dw::ui {

// 功能：控件的瞬时与持久状态。窗口 inactive 不等于 disabled。
struct ControlState {
  bool hover = false;
  bool pressed = false;
  bool focused = false;
  bool disabled = false;
  bool selected = false;
  bool error = false;
};

enum class ButtonKind { kPrimary, kSecondary, kQuiet, kDanger };

// 功能：绘制一个可点击按钮。调用方负责命中区、光标和输入分发。
void DrawButton(Canvas& canvas, const Palette& palette, const RectF& rect,
                const std::wstring& label, const ControlState& state, ButtonKind kind,
                float radius);

// 功能：绘制 28×28 图标按钮；glyph 使用 Segoe MDL2 Assets。
void DrawIconButton(Canvas& canvas, const Palette& palette, const RectF& rect, wchar_t glyph,
                    const ControlState& state);

void DrawNavItem(Canvas& canvas, const Palette& palette, const RectF& rect, wchar_t glyph,
                 const std::wstring& label, const ControlState& state, float radius);

void DrawTab(Canvas& canvas, const Palette& palette, const RectF& rect,
             const std::wstring& label, const ControlState& state, float radius);

void DrawToggle(Canvas& canvas, const Palette& palette, const RectF& rect, bool on,
                const ControlState& state);

void DrawCheckbox(Canvas& canvas, const Palette& palette, const RectF& rect, bool checked,
                  const ControlState& state);

void DrawRadio(Canvas& canvas, const Palette& palette, const RectF& rect, bool selected,
               const ControlState& state);

void DrawCard(Canvas& canvas, const Palette& palette, const RectF& rect, float radius,
              bool hover);

void DrawChip(Canvas& canvas, const Palette& palette, const RectF& rect,
              const std::wstring& label, const Color& fill, const Color& text, float radius);

void DrawInputFrame(Canvas& canvas, const Palette& palette, const RectF& rect,
                    const ControlState& state, float radius);

void DrawDropdownFrame(Canvas& canvas, const Palette& palette, const RectF& rect,
                       const std::wstring& value, const ControlState& state, float radius);

void DrawScrollbar(Canvas& canvas, const Palette& palette, const RectF& track, float position,
                   float visible_fraction);

void DrawProgressBar(Canvas& canvas, const Palette& palette, const RectF& rect, float fraction);

void DrawDivider(Canvas& canvas, const Palette& palette, float x1, float x2, float y);

}  // namespace dw::ui
