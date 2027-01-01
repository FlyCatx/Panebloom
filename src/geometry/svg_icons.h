#pragma once

#include <d2d1.h>
#include <wrl/client.h>

#include <map>
#include <string_view>

namespace dw::ui {

// 功能：将内置 SVG 路径转换为设备无关几何。缓存归绘制者所有，只在 UI 线程访问。
class SvgIconCache {
 public:
  void Draw(ID2D1RenderTarget* target, std::string_view icon, D2D1_RECT_F rect,
            ID2D1Brush* brush);

 private:
  Microsoft::WRL::ComPtr<ID2D1StrokeStyle> stroke_;
  std::map<std::string_view, Microsoft::WRL::ComPtr<ID2D1PathGeometry>> paths_;
};

std::string_view SvgIconForLegacyGlyph(wchar_t glyph);

}  // namespace dw::ui
