#pragma once

#include <windows.h>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "scene/scene.h"

namespace dw::gfx {

class RenderDevice;

class Surface {
 public:
  virtual ~Surface() = default;
  virtual bool Resize(UINT width_px, UINT height_px, float dpi, std::string* error) = 0;
  virtual bool Draw(const scene::Scene& scene_value, std::string* error) = 0;
  virtual bool DrawAndCapture(const scene::Scene& scene_value, std::vector<uint8_t>* pixels,
                              UINT* width, UINT* height, std::string* error) {
    if (!Draw(scene_value, error)) return false;
    return CaptureBgra(pixels, width, height, error);
  }
  virtual bool CaptureBgra(std::vector<uint8_t>* pixels, UINT* width, UINT* height,
                           std::string* error) {
    (void)pixels;
    (void)width;
    (void)height;
    if (error) *error = "capture is not supported by this surface";
    return false;
  }
  virtual bool uses_composition() const = 0;
  virtual uint64_t present_count() const = 0;
  virtual uint64_t frame_count() const = 0;
  virtual bool last_draw_succeeded() const = 0;
  virtual long last_hresult() const = 0;
  virtual const char* backend_name() const = 0;
};

std::unique_ptr<Surface> CreateCompositionSurface(RenderDevice& device, HWND hwnd,
                                                  UINT width_px, UINT height_px, float dpi,
                                                  std::string* error);
std::unique_ptr<Surface> CreateLayeredSurface(RenderDevice& device, HWND hwnd,
                                              UINT width_px, UINT height_px, float dpi,
                                              std::string* error);

}  // namespace dw::gfx
