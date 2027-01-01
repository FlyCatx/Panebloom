// 功能：液态玻璃的设置输入、范围收敛与缓存哈希。
// 主要函数：ClampGlassParams、HashGlassParams。
// 所有权：全部为值类型；绘制线程只读已校验参数，不在这里解析配置或访问文件。
// 约束：具体材质实现见 gfx/liquid_glass.h；本头文件只保留 UI/组件设置契约。
#pragma once

#include <d2d1_1.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>

namespace dw::gfx {

// 功能：用户可调的玻璃参数。字段由组件/设置页写入，材质入口再映射为
// LiquidGlassPreset；旧字段保留原语义，避免配置和测试契约变化。
struct GlassParams {
  float blur = 5.0f;
  float band_dip = 18.0f;
  float refraction = 20.0f;
  float dispersion = 1.0f;
  float tint = 0.18f;
  float highlight = 0.5f;
  float light_angle = 30.0f;
  float ior = 1.7f;
  float fresnel = 0.5f;
  float glare = 0.5f;
  float exposure = 0.0f;
  // 0 = 完全透明，1 = 完全覆盖壁纸；与 tint 的染色强度独立。
  float background_opacity = 1.0f;
  bool light_mode = false;
  bool plain = false;
};

// 功能：把外部输入收敛到着色器可安全使用的范围，并补齐模式语义。
// 失败：不返回失败；非法值收敛到默认值，由调用方决定是否记录一次。
inline GlassParams ClampGlassParams(GlassParams p) {
  const auto finite = [](float v, float fallback) {
    return std::isfinite(v) ? v : fallback;
  };
  p.blur = std::clamp(finite(p.blur, 5.0f), 0.0f, 48.0f);
  p.band_dip = std::clamp(finite(p.band_dip,18.f),16.f,20.f);
  p.refraction = std::clamp(finite(p.refraction, 20.0f), 0.0f, 48.0f);
  p.dispersion = std::clamp(finite(p.dispersion, 1.0f), 0.0f, 8.0f);
  p.tint = std::clamp(finite(p.tint, 0.18f), 0.0f, 0.9f);
  p.highlight = std::clamp(finite(p.highlight, 0.5f), 0.0f, 1.0f);
  p.light_angle = std::clamp(finite(p.light_angle, 30.0f), 0.0f, 360.0f);
  p.ior = std::clamp(finite(p.ior, 1.7f), 1.0f, 2.0f);
  p.fresnel = std::clamp(finite(p.fresnel, 0.5f), 0.0f, 1.0f);
  p.glare = std::clamp(finite(p.glare, p.highlight), 0.0f, 1.0f);
  p.exposure = std::clamp(finite(p.exposure, 0.0f), -1.0f, 1.0f);
  p.background_opacity = std::clamp(finite(p.background_opacity, 1.0f), 0.0f, 1.0f);
  if (p.plain) {
    p.refraction = 0.0f;
    p.dispersion = 0.0f;
    p.highlight = 0.0f;
    p.glare = 0.0f;
    p.fresnel = 0.0f;
  }
  return p;
}

inline uint64_t HashGlassParams(const GlassParams& input) {
  const GlassParams p = ClampGlassParams(input);
  uint64_t hash = 1469598103934665603ull;
  const auto mix = [&hash](float value) {
    uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    hash ^= bits;
    hash *= 1099511628211ull;
  };
  mix(p.blur);
  mix(p.band_dip);
  mix(p.refraction);
  mix(p.dispersion);
  mix(p.tint);
  mix(p.highlight);
  mix(p.light_angle);
  mix(p.ior);
  mix(p.fresnel);
  mix(p.glare);
  mix(p.exposure);
  mix(p.background_opacity);
  hash ^= p.light_mode ? 0x9e3779b97f4a7c15ull : 0ull;
  hash *= 1099511628211ull;
  hash ^= p.plain ? 0x85ebca6bull : 0ull;
  hash *= 1099511628211ull;
  return hash;
}

}  // namespace dw::gfx
