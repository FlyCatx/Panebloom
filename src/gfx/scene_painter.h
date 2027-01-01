// 场景指令到 Direct2D 图元的绘制。主要接口为 Draw、DrawWithBackground、DrawWithMaskedBackground。
#pragma once

#include <windows.h>
#include <d2d1_1.h>
#include <dwrite.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <unordered_map>

#include "scene/scene.h"
#include "geometry/geometry.h"
#include "geometry/text_cache.h"
#include "geometry/svg_icons.h"

namespace dw::gfx {

class RenderDevice;

// Device-target-bound painter. All coordinates are DIP; the target DPI performs
// the DIP-to-pixel mapping. Brushes, text formats, text layouts and decoded
// images are cached for the lifetime of the target.
class ScenePainter {
 public:
  ScenePainter(RenderDevice& device, ID2D1RenderTarget* target,
               std::filesystem::path asset_root, float dpi);
  ~ScenePainter();
  ScenePainter(const ScenePainter&) = delete;
  ScenePainter& operator=(const ScenePainter&) = delete;

  bool Draw(const scene::Scene& scene_value, std::string* error);
  // 功能：清除目标后先绘制背景，再绘制场景命令；背景不参与场景缓存。
  using BackgroundDraw = std::function<bool(ID2D1RenderTarget*, std::string*)>;
  bool DrawWithBackground(const scene::Scene& scene_value, const BackgroundDraw& background,
                          std::string* error);
  // 功能：在贝塞尔圆角几何遮罩内绘制背景场景，再绘制前景场景；背景像素和
  // 蒙层都被同一遮罩裁切，透明角不会留下矩形壁纸。坐标均为 DIP。
  bool DrawWithMaskedBackground(const scene::Scene& scene_value,
                                const scene::Scene& background, float width, float height,
                                float radius, std::string* error);
  // 功能：在贝塞尔遮罩内直接调用背景绘制回调（壁纸 GPU 位图），再绘制前景。
  // 线程：拥有 target 的 UI 线程；回调不得保留 target 引用。
  bool DrawWithMaskedBackground(const BackgroundDraw& background,
                                const scene::Scene& scene_value, float width, float height,
                                float radius, std::string* error);
  void InvalidateCaches();
  // 功能：在调用方已有的绘制事务里绘制场景命令，保留调用方的坐标变换。
  bool DrawCommands(const scene::Scene& scene_value, std::string* error);

 private:
  Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> Brush(const scene::Color& color);
  Microsoft::WRL::ComPtr<IDWriteTextFormat> Format(const std::string& family, float size,
                                                   int weight);
  Microsoft::WRL::ComPtr<IDWriteTextLayout> Layout(const scene::Command& command);
  Microsoft::WRL::ComPtr<ID2D1Bitmap> Image(const scene::Command& command,
                                            std::string* error);
  Microsoft::WRL::ComPtr<ID2D1Bitmap> UploadHostImage(const scene::HostImage& image,
                                                     std::string* error);

  RenderDevice& device_;
  ID2D1RenderTarget* target_ = nullptr;
  std::filesystem::path asset_root_;
  float dpi_ = 96;
  std::map<uint32_t, Microsoft::WRL::ComPtr<ID2D1SolidColorBrush>> brushes_;
  ui::GeometryCache geometry_cache_;
  ui::SvgIconCache svg_icons_;
  using FormatKey = std::tuple<std::string, float, int>;
  using LayoutKey = std::tuple<FormatKey, double, double, std::string, bool, bool, bool, std::string>;
  std::map<FormatKey, Microsoft::WRL::ComPtr<IDWriteTextFormat>> formats_;
  ui::TextCache<LayoutKey, 256> layouts_;
  std::map<std::string, Microsoft::WRL::ComPtr<ID2D1Bitmap>> images_;
  std::unordered_map<uint64_t, Microsoft::WRL::ComPtr<ID2D1Bitmap>> host_images_;
  Microsoft::WRL::ComPtr<ID2D1Layer> mask_layer_;
};

}  // namespace dw::gfx
