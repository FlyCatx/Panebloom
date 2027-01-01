// 外观设置页的样张和折射层。渲染设备拥有资源，仅供同一设备的 UI 线程使用。
#pragma once
#include <d2d1_1.h>
#include <wrl/client.h>

namespace dw::gfx {
enum class GlassPreviewPattern { Text, Stripes, Diagonals };

// 位置相对样张左上角，以 DIP 计。由窗口直接合成两张位图，不回读像素。
struct GlassPreviewFrame {
  Microsoft::WRL::ComPtr<ID2D1Bitmap1> backdrop, pane;
  D2D1_RECT_F rect{};
  float radius=0;
  float opacity=1;
};
}  // namespace dw::gfx
