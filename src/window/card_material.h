// 在已构建的本帧场景上切换材质，不更改命中区或持久化设置。
#pragma once
#include "scene/scene.h"
namespace dw::window {
inline bool UseFocusGlass(bool away, bool enabled, bool busy, bool hover, bool focused) {
  return away && enabled && !busy && !hover && !focused;
}
inline void ApplyFocusGlass(scene::Scene& built,double width_dip,double height_dip,
                            bool light_mode_,bool glass_drawn,bool plain=false) {
  built.clear = {0, 0, 0, 0};
  const float ink = light_mode_ ? 0.075f : 1.0f;
  for (auto& cmd : built.commands) {
    using Op = scene::Op;
    const bool rect = cmd.op == Op::kRect || cmd.op == Op::kRoundRect;
    const bool full = rect && cmd.width >= width_dip - 1 && cmd.height >= height_dip - 1;
    if (!cmd.chart_points.empty()) {
      cmd.color={ink,ink,ink,.32f};
      continue;
    }
    const bool surface = (rect && cmd.height > 6 && cmd.width > 6) ||
        (cmd.op == Op::kCircle && cmd.ring_fraction < 0 && cmd.radius > 9);
    if (cmd.op == Op::kImage) {
      cmd.monochrome = true;
      cmd.opacity *= .58;
    }
    // 保留照片上的局部遮光层，去掉底板和专属配色。
    if (rect && cmd.gradient && cmd.color.a == 0) {
      const float shade = light_mode_ ? 1.f : 0.f;
      cmd.gradient_end = {shade, shade, shade, .58f};
      continue;
    }
    cmd.gradient = false;
    const float tone = cmd.reverse_ink ? 1.f - ink : ink;
    const float strength = cmd.emphasis || cmd.reverse_ink ? 1.f :
                           surface ? .15f : cmd.op == Op::kText ? .87f : .81f;
    cmd.color = {tone, tone, tone, full ? 0.f : cmd.color.a * strength};
  }
  scene::Command wash;
  wash.op = scene::Op::kRect;
  wash.width = width_dip;
  wash.height = height_dip;
  float base = light_mode_ ? 1.f : .035f;
  wash.color = {base, base, base, glass_drawn ? (plain ? .38f : .22f) : .83f};
  built.commands.insert(built.commands.begin(), wash);
}
}
