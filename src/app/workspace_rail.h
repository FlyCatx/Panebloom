#pragma once
#include "ui/canvas.h"
#include "ui/workspace_tokens.h"

namespace dw::app {
inline void PaintRail(ui::Canvas& canvas, ui::RectF rail, const ui::WorkspaceTokens::Palette& ws) {
  if (rail.Width() <= 0) return;
  rail.top = rail.left;
  canvas.PushRoundClip(rail, 16);
  for (int i = 0; i < 40; ++i) {
    const float y = rail.top + rail.Height() * i / 40;
    canvas.FillRect({rail.left, y, rail.right, y + rail.Height()/40 + 1},
                    ui::Mix(ws.rail_top, ws.rail_bottom, (i + .5f)/40));
  }
  canvas.PopRoundClip();
  canvas.StrokeRoundRect(rail, 16, ui::Mix(ws.rail_top, ws.event_accent, .24f), .75f);
}
}  // namespace dw::app
