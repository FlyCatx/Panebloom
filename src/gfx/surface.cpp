/*
 * 功能：DirectComposition 与 layered 两种窗口表面的创建、绘制、捕获和呈现。
 * 主要函数：CreateCompositionSurface、CreateLayeredSurface、DrawCallbackFrame。
 * 生命周期：Surface 借用 RenderDevice；交换链、D2D 目标和 DComp visual 由本文件释放。
 */
#include "gfx/surface.h"

#include <d2d1_1.h>
#include <d2d1_1helper.h>
#include <d3d11.h>
#include <dcomp.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

#include <algorithm>
#include <cstdio>
#include <cstring>

#include "common/log.h"
#include "common/strings.h"
#include "gfx/render_device.h"
#include "gfx/scene_painter.h"

namespace dw::gfx {
namespace {

using Microsoft::WRL::ComPtr;

D2D1_BITMAP_PROPERTIES1 TargetBitmapProperties(float dpi) {
  return D2D1::BitmapProperties1(
      D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
      D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), dpi, dpi);
}

class CompositionSurface final : public Surface {
 public:
  CompositionSurface(RenderDevice& device, HWND hwnd, UINT width, UINT height, float dpi)
      : device_(device), hwnd_(hwnd), width_(width), height_(height), dpi_(dpi) {}

  ~CompositionSurface() override {
    if (context_) context_->SetTarget(nullptr);
    target_bitmap_.Reset();
    painter_.reset();
    if (visual_) visual_->SetContent(nullptr);
    if (dcomp_target_ && visual_) dcomp_target_->SetRoot(nullptr);
    if (device_.dcomp_device()) device_.dcomp_device()->Commit();
    visual_.Reset();
    dcomp_target_.Reset();
    context_.Reset();
    swap_.Reset();
  }

  bool Initialize(std::string* error) {
    ComPtr<IDXGIAdapter> adapter;
    HRESULT hr = device_.dxgi_device()->GetAdapter(&adapter);
    if (FAILED(hr)) {
      if (error) *error = "GetAdapter failed: " + HresultText(static_cast<long>(hr));
      return false;
    }
    ComPtr<IDXGIFactory2> factory;
    hr = adapter->GetParent(IID_PPV_ARGS(&factory));
    if (FAILED(hr)) {
      if (error) *error = "GetParent(IDXGIFactory2) failed: " + HresultText(static_cast<long>(hr));
      return false;
    }
    DXGI_SWAP_CHAIN_DESC1 desc{};
    desc.Width = width_;
    desc.Height = height_;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.Stereo = FALSE;
    desc.SampleDesc.Count = 1;
    desc.SampleDesc.Quality = 0;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = 2;
    desc.Scaling = DXGI_SCALING_STRETCH;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    desc.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
    desc.Flags = 0;
    hr = factory->CreateSwapChainForComposition(device_.d3d_device(), &desc, nullptr, &swap_);
    if (FAILED(hr)) {
      if (error) *error = "CreateSwapChainForComposition failed: " + HresultText(static_cast<long>(hr));
      return false;
    }
    hr = device_.d2d_device()->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &context_);
    if (FAILED(hr)) {
      if (error) *error = "CreateDeviceContext failed: " + HresultText(static_cast<long>(hr));
      return false;
    }
    if (!CreateTargetBitmap(error)) return false;
    painter_ = std::make_unique<ScenePainter>(device_, context_.Get(), device_.asset_root(), dpi_);
    // 带原生编辑控件的工作区将合成树置于子窗口下方。
    const BOOL above_children=(GetWindowLongPtrW(hwnd_,GWL_STYLE)&WS_CLIPCHILDREN)==0;
    hr = device_.dcomp_device()->CreateTargetForHwnd(hwnd_, above_children, &dcomp_target_);
    if (FAILED(hr)) {
      if (error) *error = "CreateTargetForHwnd failed: " + HresultText(static_cast<long>(hr));
      return false;
    }
    hr = device_.dcomp_device()->CreateVisual(&visual_);
    if (FAILED(hr)) {
      if (error) *error = "CreateVisual failed: " + HresultText(static_cast<long>(hr));
      return false;
    }
    hr = visual_->SetContent(swap_.Get());
    if (FAILED(hr)) {
      if (error) *error = "Visual::SetContent failed: " + HresultText(static_cast<long>(hr));
      return false;
    }
    hr = dcomp_target_->SetRoot(visual_.Get());
    if (FAILED(hr)) {
      if (error) *error = "Target::SetRoot failed: " + HresultText(static_cast<long>(hr));
      return false;
    }
    hr = device_.dcomp_device()->Commit();
    if (FAILED(hr)) {
      if (error) *error = "DirectComposition Commit failed: " + HresultText(static_cast<long>(hr));
      return false;
    }
    return true;
  }

  bool CreateTargetBitmap(std::string* error) {
    ComPtr<IDXGISurface> surface;
    HRESULT hr = swap_->GetBuffer(0, IID_PPV_ARGS(&surface));
    if (FAILED(hr)) {
      if (error) *error = "SwapChain::GetBuffer failed: " + HresultText(static_cast<long>(hr));
      return false;
    }
    const D2D1_BITMAP_PROPERTIES1 properties = TargetBitmapProperties(dpi_);
    hr = context_->CreateBitmapFromDxgiSurface(surface.Get(), &properties, &target_bitmap_);
    if (FAILED(hr)) {
      if (error) *error = "CreateBitmapFromDxgiSurface failed: " + HresultText(static_cast<long>(hr));
      return false;
    }
    context_->SetTarget(target_bitmap_.Get());
    context_->SetDpi(dpi_, dpi_);
    return true;
  }

  bool Resize(UINT width, UINT height, float dpi, std::string* error) override {
    if (width == 0 || height == 0) {
      width_ = width;
      height_ = height;
      dpi_ = dpi;
      return true;
    }
    if (context_) context_->SetTarget(nullptr);
    target_bitmap_.Reset();
    if (device_.immediate_context()) device_.immediate_context()->ClearState();
    HRESULT hr = swap_->ResizeBuffers(0, width, height, DXGI_FORMAT_UNKNOWN, 0);
    if (FAILED(hr)) {
      if (error) *error = "ResizeBuffers failed: " + HresultText(static_cast<long>(hr));
      return false;
    }
    width_ = width;
    height_ = height;
    dpi_ = dpi;
    painter_.reset();
    if (!CreateTargetBitmap(error)) return false;
    painter_ = std::make_unique<ScenePainter>(device_, context_.Get(), device_.asset_root(), dpi_);
    return true;
  }

  bool RenderFrame(const scene::Scene& scene_value, std::string* error) {
    if (width_ == 0 || height_ == 0 || !context_ || !target_bitmap_) return true;
    context_->SetTarget(target_bitmap_.Get());
    context_->SetDpi(dpi_, dpi_);
    context_->BeginDraw();
    const bool painted = painter_->Draw(scene_value, error);
    const HRESULT end = context_->EndDraw();
    last_hresult_ = static_cast<long>(end);
    if (FAILED(end)) {
      last_ok_ = false;
      if (error) *error = "D2D EndDraw failed: " + HresultText(static_cast<long>(end));
      return false;
    }
    if (!painted) {
      last_ok_ = false;
      return false;
    }
    ++frames_;
    return true;
  }

  bool RenderCallbackFrame(const DrawCallback& draw, std::string* error) {
    if (width_ == 0 || height_ == 0 || !context_ || !target_bitmap_) return true;
    if (!draw) {
      if (error) *error = "draw callback is empty";
      return false;
    }
    context_->SetTarget(target_bitmap_.Get());
    context_->SetDpi(dpi_, dpi_);
    context_->BeginDraw();
    const bool painted = draw(context_.Get(), error);
    const HRESULT end = context_->EndDraw();
    last_hresult_ = static_cast<long>(end);
    if (FAILED(end)) {
      last_ok_ = false;
      if (error) *error = "D2D EndDraw failed: " + HresultText(static_cast<long>(end));
      return false;
    }
    if (!painted) {
      last_ok_ = false;
      return false;
    }
    ++frames_;
    return true;
  }

  bool PresentFrame(std::string* error) {
    const HRESULT present = swap_->Present(0, 0);
    last_hresult_ = static_cast<long>(present);
    if (FAILED(present)) {
      last_ok_ = false;
      if (error) *error = "Present failed: " + HresultText(static_cast<long>(present));
      return false;
    }
    ++presents_;
    last_ok_ = true;
    return true;
  }

  bool Draw(const scene::Scene& scene_value, std::string* error) override {
    if (!RenderFrame(scene_value, error)) return false;
    return PresentFrame(error);
  }

  bool RenderFrameWithBackground(const DrawCallback& background,
                                 const scene::Scene& scene_value, std::string* error) {
    if (width_ == 0 || height_ == 0 || !context_ || !target_bitmap_) return true;
    context_->SetTarget(target_bitmap_.Get());
    context_->SetDpi(dpi_, dpi_);
    context_->BeginDraw();
    const bool painted = painter_->DrawWithBackground(scene_value, background, error);
    const HRESULT end = context_->EndDraw();
    last_hresult_ = static_cast<long>(end);
    if (FAILED(end)) {
      last_ok_ = false;
      if (error) *error = "D2D EndDraw failed: " + HresultText(static_cast<long>(end));
      return false;
    }
    if (!painted) {
      last_ok_ = false;
      return false;
    }
    ++frames_;
    return true;
  }

  bool DrawWithBackground(const DrawCallback& background, const scene::Scene& scene_value,
                          std::string* error) override {
    if (!RenderFrameWithBackground(background, scene_value, error)) return false;
    return PresentFrame(error);
  }

  bool DrawWithMaskedBackground(const scene::Scene& scene_value,
                                const scene::Scene& background, float width, float height,
                                float radius, std::string* error) override {
    if (width_ == 0 || height_ == 0 || !context_ || !target_bitmap_) return true;
    context_->SetTarget(target_bitmap_.Get());
    context_->SetDpi(dpi_, dpi_);
    context_->BeginDraw();
    const bool painted =
        painter_->DrawWithMaskedBackground(scene_value, background, width, height, radius,
                                           error);
    const HRESULT end = context_->EndDraw();
    last_hresult_ = static_cast<long>(end);
    if (FAILED(end)) {
      last_ok_ = false;
      if (error) *error = "D2D EndDraw failed: " + HresultText(static_cast<long>(end));
      return false;
    }
    if (!painted) {
      last_ok_ = false;
      return false;
    }
    ++frames_;
    return PresentFrame(error);
  }

  bool DrawWithMaskedBackground(const DrawCallback& background,
                                const scene::Scene& scene_value, float width, float height,
                                float radius, std::string* error) override {
    if (width_ == 0 || height_ == 0 || !context_ || !target_bitmap_) return true;
    context_->SetTarget(target_bitmap_.Get());
    context_->SetDpi(dpi_, dpi_);
    context_->BeginDraw();
    const bool painted = painter_->DrawWithMaskedBackground(background, scene_value, width,
                                                            height, radius, error);
    const HRESULT end = context_->EndDraw();
    last_hresult_ = static_cast<long>(end);
    if (FAILED(end)) {
      last_ok_ = false;
      if (error) *error = "D2D EndDraw failed: " + HresultText(static_cast<long>(end));
      return false;
    }
    if (!painted) {
      last_ok_ = false;
      return false;
    }
    ++frames_;
    return PresentFrame(error);
  }

  bool DrawCallbackFrame(const DrawCallback& draw, std::string* error) override {
    if (!RenderCallbackFrame(draw, error)) return false;
    return PresentFrame(error);
  }

  bool DrawCallbackAndCapture(const DrawCallback& draw, std::vector<uint8_t>* pixels,
                              UINT* width, UINT* height, std::string* error) override {
    if (!RenderCallbackFrame(draw, error)) return false;
    if (!CaptureBackBuffer(pixels, width, height, error)) return false;
    return PresentFrame(error);
  }

  bool DrawAndCapture(const scene::Scene& scene_value, std::vector<uint8_t>* pixels,
                      UINT* width, UINT* height, std::string* error) override {
    if (!RenderFrame(scene_value, error)) return false;
    if (!CaptureBackBuffer(pixels, width, height, error)) return false;
    return PresentFrame(error);
  }

  bool CaptureBgra(std::vector<uint8_t>* pixels, UINT* width, UINT* height,
                   std::string* error) override {
    return CaptureBackBuffer(pixels, width, height, error);
  }

  bool CaptureBackBuffer(std::vector<uint8_t>* pixels, UINT* width, UINT* height,
                         std::string* error) {
    if (!pixels || !width || !height) {
      if (error) *error = "invalid capture output";
      return false;
    }
    ComPtr<ID3D11Texture2D> back;
    HRESULT hr = swap_->GetBuffer(0, IID_PPV_ARGS(&back));
    if (FAILED(hr)) {
      if (error) *error = "capture GetBuffer failed: " + HresultText(static_cast<long>(hr));
      return false;
    }
    D3D11_TEXTURE2D_DESC desc{};
    back->GetDesc(&desc);
    D3D11_TEXTURE2D_DESC staging = desc;
    staging.Usage = D3D11_USAGE_STAGING;
    staging.BindFlags = 0;
    staging.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    staging.MiscFlags = 0;
    ComPtr<ID3D11Texture2D> copy;
    hr = device_.d3d_device()->CreateTexture2D(&staging, nullptr, &copy);
    if (FAILED(hr)) {
      if (error) *error = "capture staging texture failed: " + HresultText(static_cast<long>(hr));
      return false;
    }
    device_.immediate_context()->CopyResource(copy.Get(), back.Get());
    D3D11_MAPPED_SUBRESOURCE mapped{};
    hr = device_.immediate_context()->Map(copy.Get(), 0, D3D11_MAP_READ, 0, &mapped);
    if (FAILED(hr)) {
      if (error) *error = "capture Map failed: " + HresultText(static_cast<long>(hr));
      return false;
    }
    pixels->resize(static_cast<size_t>(desc.Width) * desc.Height * 4);
    for (UINT row = 0; row < desc.Height; ++row) {
      std::memcpy(pixels->data() + static_cast<size_t>(row) * desc.Width * 4,
                  static_cast<const uint8_t*>(mapped.pData) + static_cast<size_t>(row) * mapped.RowPitch,
                  static_cast<size_t>(desc.Width) * 4);
    }
    device_.immediate_context()->Unmap(copy.Get(), 0);
    *width = desc.Width;
    *height = desc.Height;
    return true;
  }

  bool uses_composition() const override { return true; }
  uint64_t present_count() const override { return presents_; }
  uint64_t frame_count() const override { return frames_; }
  bool last_draw_succeeded() const override { return last_ok_; }
  long last_hresult() const override { return last_hresult_; }
  const char* backend_name() const override { return "directcomposition"; }

 private:
  RenderDevice& device_;
  HWND hwnd_ = nullptr;
  UINT width_ = 0;
  UINT height_ = 0;
  float dpi_ = 96;
  ComPtr<IDXGISwapChain1> swap_;
  ComPtr<ID2D1DeviceContext> context_;
  ComPtr<ID2D1Bitmap1> target_bitmap_;
  ComPtr<IDCompositionTarget> dcomp_target_;
  ComPtr<IDCompositionVisual> visual_;
  std::unique_ptr<ScenePainter> painter_;
  uint64_t frames_ = 0;
  uint64_t presents_ = 0;
  bool last_ok_ = true;
  long last_hresult_ = 0;
};

class LayeredSurface final : public Surface {
 public:
  LayeredSurface(RenderDevice& device, HWND hwnd, UINT width, UINT height, float dpi)
      : device_(device), hwnd_(hwnd), width_(width), height_(height), dpi_(dpi) {}

  ~LayeredSurface() override {
    painter_.reset();
    ReleaseDib();
    render_target_.Reset();
  }

  bool Initialize(std::string* error) {
    const D2D1_RENDER_TARGET_PROPERTIES properties = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_DEFAULT,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), dpi_,
        dpi_, D2D1_RENDER_TARGET_USAGE_NONE, D2D1_FEATURE_LEVEL_DEFAULT);
    HRESULT hr = device_.d2d_factory()->CreateDCRenderTarget(&properties, &render_target_);
    if (FAILED(hr)) {
      if (error) *error = "CreateDCRenderTarget failed: " + HresultText(static_cast<long>(hr));
      return false;
    }
    if (!CreateDib(error)) return false;
    painter_ = std::make_unique<ScenePainter>(device_, render_target_.Get(),
                                              device_.asset_root(), dpi_);
    return true;
  }

  bool CreateDib(std::string* error) {
    ReleaseDib();
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = static_cast<LONG>(width_);
    info.bmiHeader.biHeight = -static_cast<LONG>(height_);
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    dib_ = CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!dib_ || !bits) {
      if (error) *error = "CreateDIBSection failed: " + Win32ErrorText(GetLastError());
      return false;
    }
    pixels_ = static_cast<uint8_t*>(bits);
    dc_ = CreateCompatibleDC(nullptr);
    if (!dc_) {
      if (error) *error = "CreateCompatibleDC failed";
      return false;
    }
    old_bitmap_ = SelectObject(dc_, dib_);
    RECT rect{0, 0, static_cast<LONG>(width_), static_cast<LONG>(height_)};
    HRESULT hr = render_target_->BindDC(dc_, &rect);
    if (FAILED(hr)) {
      if (error) *error = "BindDC failed: " + HresultText(static_cast<long>(hr));
      return false;
    }
    return true;
  }

  void ReleaseDib() {
    if (dc_) {
      if (old_bitmap_) SelectObject(dc_, old_bitmap_);
      DeleteDC(dc_);
      dc_ = nullptr;
      old_bitmap_ = nullptr;
    }
    if (dib_) {
      DeleteObject(dib_);
      dib_ = nullptr;
    }
    pixels_ = nullptr;
  }

  bool Resize(UINT width, UINT height, float dpi, std::string* error) override {
    if (width == 0 || height == 0) {
      width_ = width;
      height_ = height;
      dpi_ = dpi;
      return true;
    }
    width_ = width;
    height_ = height;
    dpi_ = dpi;
    render_target_->SetDpi(dpi_, dpi_);
    if (!CreateDib(error)) return false;
    painter_ = std::make_unique<ScenePainter>(device_, render_target_.Get(),
                                              device_.asset_root(), dpi_);
    return true;
  }

  bool Draw(const scene::Scene& scene_value, std::string* error) override {
    return DrawCallbackFrame(
        [this, &scene_value](ID2D1RenderTarget*, std::string* draw_error) {
          return painter_->Draw(scene_value, draw_error);
        },
        error);
  }

  bool DrawWithBackground(const DrawCallback& background, const scene::Scene& scene_value,
                          std::string* error) override {
    return DrawCallbackFrame(
        [this, &scene_value, &background](ID2D1RenderTarget* target,
                                          std::string* draw_error) {
          (void)target;
          return painter_->DrawWithBackground(scene_value, background, draw_error);
        },
        error);
  }

  bool DrawWithMaskedBackground(const scene::Scene& scene_value,
                                const scene::Scene& background, float width, float height,
                                float radius, std::string* error) override {
    return DrawCallbackFrame(
        [this, &scene_value, &background, width, height,
         radius](ID2D1RenderTarget* target, std::string* draw_error) {
          (void)target;
          return painter_->DrawWithMaskedBackground(scene_value, background, width, height,
                                                    radius, draw_error);
        },
        error);
  }

  bool DrawWithMaskedBackground(const DrawCallback& background,
                                const scene::Scene& scene_value, float width, float height,
                                float radius, std::string* error) override {
    return DrawCallbackFrame(
        [this, &scene_value, &background, width, height,
         radius](ID2D1RenderTarget* target, std::string* draw_error) {
          (void)target;
          return painter_->DrawWithMaskedBackground(background, scene_value, width, height,
                                                    radius, draw_error);
        },
        error);
  }

  bool DrawCallbackFrame(const DrawCallback& draw, std::string* error) override {
    if (width_ == 0 || height_ == 0 || !render_target_ || !dc_) return true;
    if (!draw) {
      if (error) *error = "draw callback is empty";
      return false;
    }
    RECT rect{0, 0, static_cast<LONG>(width_), static_cast<LONG>(height_)};
    HRESULT hr = render_target_->BindDC(dc_, &rect);
    if (FAILED(hr)) {
      last_ok_ = false;
      if (error) *error = "BindDC failed: " + HresultText(static_cast<long>(hr));
      return false;
    }
    render_target_->SetDpi(dpi_, dpi_);
    render_target_->BeginDraw();
    const bool painted = draw(render_target_.Get(), error);
    const HRESULT end = render_target_->EndDraw();
    last_hresult_ = static_cast<long>(end);
    if (FAILED(end)) {
      last_ok_ = false;
      if (error) *error = "D2D EndDraw failed: " + HresultText(static_cast<long>(end));
      return false;
    }
    if (!painted) {
      last_ok_ = false;
      return false;
    }
    return PresentLayered(error);
  }

  bool PresentLayered(std::string* error) {
    RECT window_rect{};
    GetWindowRect(hwnd_, &window_rect);
    POINT destination{window_rect.left, window_rect.top};
    SIZE size{static_cast<LONG>(width_), static_cast<LONG>(height_)};
    POINT source{0, 0};
    BLENDFUNCTION blend{};
    blend.BlendOp = AC_SRC_OVER;
    blend.BlendFlags = 0;
    blend.SourceConstantAlpha = 255;
    blend.AlphaFormat = AC_SRC_ALPHA;
    HDC screen = GetDC(nullptr);
    if (!screen) {
      last_ok_ = false;
      if (error) *error = "GetDC failed";
      return false;
    }
    const BOOL updated = UpdateLayeredWindow(hwnd_, screen, &destination, &size, dc_, &source, 0,
                                             &blend, ULW_ALPHA);
    const DWORD update_error = updated ? 0 : GetLastError();
    ReleaseDC(nullptr, screen);
    if (!updated) {
      last_ok_ = false;
      if (error) *error = "UpdateLayeredWindow failed: " + Win32ErrorText(update_error);
      return false;
    }
    ++frames_;
    ++presents_;
    last_ok_ = true;
    return true;
  }

  bool CaptureBgra(std::vector<uint8_t>* pixels, UINT* width, UINT* height,
                   std::string* error) override {
    if (!pixels || !pixels_ || !width || !height) {
      if (error) *error = "layered capture unavailable";
      return false;
    }
    pixels->assign(pixels_, pixels_ + static_cast<size_t>(width_) * height_ * 4);
    *width = width_;
    *height = height_;
    return true;
  }

  bool uses_composition() const override { return false; }
  uint64_t present_count() const override { return presents_; }
  uint64_t frame_count() const override { return frames_; }
  bool last_draw_succeeded() const override { return last_ok_; }
  long last_hresult() const override { return last_hresult_; }
  const char* backend_name() const override { return "layered-updatelayeredwindow"; }

 private:
  RenderDevice& device_;
  HWND hwnd_ = nullptr;
  UINT width_ = 0;
  UINT height_ = 0;
  float dpi_ = 96;
  ComPtr<ID2D1DCRenderTarget> render_target_;
  std::unique_ptr<ScenePainter> painter_;
  HBITMAP dib_ = nullptr;
  HGDIOBJ old_bitmap_ = nullptr;
  HDC dc_ = nullptr;
  uint8_t* pixels_ = nullptr;
  uint64_t frames_ = 0;
  uint64_t presents_ = 0;
  bool last_ok_ = true;
  long last_hresult_ = 0;
};

}  // namespace

std::unique_ptr<Surface> CreateCompositionSurface(RenderDevice& device, HWND hwnd,
                                                  UINT width_px, UINT height_px, float dpi,
                                                  std::string* error) {
  auto surface = std::make_unique<CompositionSurface>(device, hwnd, width_px, height_px, dpi);
  if (!surface->Initialize(error)) return nullptr;
  return surface;
}

std::unique_ptr<Surface> CreateLayeredSurface(RenderDevice& device, HWND hwnd, UINT width_px,
                                              UINT height_px, float dpi, std::string* error) {
  auto surface = std::make_unique<LayeredSurface>(device, hwnd, width_px, height_px, dpi);
  if (!surface->Initialize(error)) return nullptr;
  return surface;
}

}  // namespace dw::gfx
