#pragma once

#include <windows.h>
#include <d2d1_1.h>
#include <dwrite.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <filesystem>
#include <map>
#include <string>
#include <unordered_map>

#include "scene/scene.h"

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
  void InvalidateCaches();

 private:
  Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> Brush(const scene::Color& color);
  Microsoft::WRL::ComPtr<IDWriteTextFormat> Format(const std::string& family, float size,
                                                   int weight);
  Microsoft::WRL::ComPtr<IDWriteTextLayout> Layout(const scene::Command& command);
  Microsoft::WRL::ComPtr<ID2D1Bitmap> Image(const std::string& relative_path,
                                            std::string* error);

  RenderDevice& device_;
  ID2D1RenderTarget* target_ = nullptr;
  std::filesystem::path asset_root_;
  float dpi_ = 96;
  std::map<uint32_t, Microsoft::WRL::ComPtr<ID2D1SolidColorBrush>> brushes_;
  std::map<std::string, Microsoft::WRL::ComPtr<IDWriteTextFormat>> formats_;
  std::map<std::string, Microsoft::WRL::ComPtr<IDWriteTextLayout>> layouts_;
  std::map<std::string, Microsoft::WRL::ComPtr<ID2D1Bitmap>> images_;
};

}  // namespace dw::gfx
