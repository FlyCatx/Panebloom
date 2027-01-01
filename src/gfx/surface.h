// 交换链尺寸、渲染目标和帧提交。主要接口为 Resize、Draw、DrawWithBackground。
#pragma once

#include <windows.h>
#include <d2d1.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "scene/scene.h"

namespace dw::gfx {

class RenderDevice;

class Surface {
 public:
  using DrawCallback = std::function<bool(ID2D1RenderTarget*, std::string*)>;

  virtual ~Surface() = default;
  virtual bool Resize(UINT width_px, UINT height_px, float dpi, std::string* error) = 0;
  virtual bool Draw(const scene::Scene& scene_value, std::string* error) = 0;
  // 功能：在同一帧先绘制背景回调，再绘制场景；用于壁纸模糊背景。
  virtual bool DrawWithBackground(const DrawCallback& background,
                                  const scene::Scene& scene_value,
                                  std::string* error) = 0;
  // 功能：在同一圆角几何遮罩内绘制背景和前景场景；用于桌面组件的
  // 模糊壁纸和蒙层，保证透明角不出现矩形溢出。
  virtual bool DrawWithMaskedBackground(const scene::Scene& scene_value,
                                        const scene::Scene& background, float width,
                                        float height, float radius,
                                        std::string* error) = 0;
  // 功能：在同一圆角遮罩内执行背景回调（已准备好的壁纸位图）并绘制前景。
  virtual bool DrawWithMaskedBackground(const DrawCallback& background,
                                        const scene::Scene& scene_value, float width,
                                        float height, float radius,
                                        std::string* error) = 0;

  // 功能：在交换链或 DIB 上执行自定义 D2D 绘制，供非场景界面复用同一后端。
  // 线程：只在拥有窗口的 UI 线程调用；回调不得保留 target 引用。
  virtual bool DrawCallbackFrame(const DrawCallback& draw, std::string* error) = 0;

  // 功能：绘制一帧并读取 BGRA 像素，用于验收截图；成功后推进显示。
  virtual bool DrawCallbackAndCapture(const DrawCallback& draw, std::vector<uint8_t>* pixels,
                                      UINT* width, UINT* height, std::string* error) {
    if (!DrawCallbackFrame(draw, error)) return false;
    return CaptureBgra(pixels, width, height, error);
  }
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
