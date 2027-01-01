// Direct3D 与 Direct2D 设备初始化和恢复。主要接口为 RenderDevice::Initialize、RenderDevice::Rebuild、RenderDevice::CreateDevice。
#include "gfx/render_device.h"

#include <d3d11.h>
#include <d3d11_1.h>
#include <d2d1_1helper.h>

#include <vector>

#include "common/log.h"
#include "common/strings.h"
#include "gfx/surface.h"

namespace dw::gfx {

RenderDevice::RenderDevice() = default;

RenderDevice::~RenderDevice() { Shutdown(); }

bool RenderDevice::Initialize(std::string* error) {
  Shutdown();
  if (!CreateDevice(error)) return false;
  ++generation_;
  return true;
}

bool RenderDevice::Rebuild(std::string* error) {
  LogInfo("gfx.device.rebuild.begin", {{"generation", std::to_string(generation_)}});
  Shutdown();
  if (!CreateDevice(error)) return false;
  ++generation_;
  LogInfo("gfx.device.rebuild.done", {{"generation", std::to_string(generation_)}});
  return true;
}

bool RenderDevice::CreateDevice(std::string* error) {
  const D3D_FEATURE_LEVEL requested[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0,
                                         D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0};
  UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
  HRESULT hr = E_FAIL;
  for (int attempt = 0; attempt < 2 && FAILED(hr); ++attempt) {
    const D3D_DRIVER_TYPE driver = attempt == 0 ? D3D_DRIVER_TYPE_HARDWARE : D3D_DRIVER_TYPE_WARP;
    hr = D3D11CreateDevice(nullptr, driver, nullptr, flags, requested,
                           static_cast<UINT>(sizeof(requested) / sizeof(requested[0])),
                           D3D11_SDK_VERSION, &d3d_device_, &feature_level_,
                           &immediate_context_);
    if (FAILED(hr)) {
      d3d_device_.Reset();
      immediate_context_.Reset();
    } else {
      warp_ = attempt == 1;
    }
  }
  if (FAILED(hr)) {
    if (error) *error = "D3D11CreateDevice failed: " + HresultText(static_cast<long>(hr));
    return false;
  }
  hr = d3d_device_.As(&dxgi_device_);
  if (FAILED(hr)) {
    if (error) *error = "ID3D11Device::QueryInterface(IDXGIDevice) failed: " + HresultText(static_cast<long>(hr));
    Shutdown();
    return false;
  }
  Microsoft::WRL::ComPtr<IDXGIAdapter> adapter;
  if (SUCCEEDED(dxgi_device_->GetAdapter(&adapter)) && adapter) {
    DXGI_ADAPTER_DESC desc{};
    if (SUCCEEDED(adapter->GetDesc(&desc))) {
      adapter_name_ = desc.Description;
      driver_version_ = Format("%u.%u", desc.VendorId, desc.DeviceId);
    }
  }
  Microsoft::WRL::ComPtr<ID2D1Factory> base_factory;
  ID2D1Factory* raw_factory = nullptr;
  hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &raw_factory);
  if (SUCCEEDED(hr)) base_factory.Attach(raw_factory);
  if (SUCCEEDED(hr)) hr = base_factory.As(&d2d_factory_);
  if (FAILED(hr)) {
    if (error) *error = "D2D1CreateFactory failed: " + HresultText(static_cast<long>(hr));
    Shutdown();
    return false;
  }
  hr = d2d_factory_->CreateDevice(dxgi_device_.Get(), &d2d_device_);
  if (FAILED(hr)) {
    if (error) *error = "CreateDevice(D2D) failed: " + HresultText(static_cast<long>(hr));
    Shutdown();
    return false;
  }
  hr = DCompositionCreateDevice(dxgi_device_.Get(), IID_PPV_ARGS(&dcomp_device_));
  if (FAILED(hr)) {
    if (error) *error = "DCompositionCreateDevice failed: " + HresultText(static_cast<long>(hr));
    Shutdown();
    return false;
  }
  hr = DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                           reinterpret_cast<IUnknown**>(dwrite_factory_.GetAddressOf()));
  if (FAILED(hr)) {
    if (error) *error = "DWriteCreateFactory failed: " + HresultText(static_cast<long>(hr));
    Shutdown();
    return false;
  }
  hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                        IID_PPV_ARGS(&wic_factory_));
  if (FAILED(hr)) {
    if (error) *error = "WIC imaging factory creation failed: " + HresultText(static_cast<long>(hr));
    Shutdown();
    return false;
  }
  LogInfo("gfx.device.created",
          {{"adapter", Utf16ToUtf8(adapter_name_)},
           {"warp", warp_ ? "true" : "false"},
           {"feature_level", std::to_string(static_cast<int>(feature_level_))}});
  return true;
}

void RenderDevice::Shutdown() {
  dcomp_device_.Reset();
  d2d_device_.Reset();
  d2d_factory_.Reset();
  if (immediate_context_) immediate_context_->ClearState();
  immediate_context_.Reset();
  dxgi_device_.Reset();
  d3d_device_.Reset();
  dwrite_factory_.Reset();
  wic_factory_.Reset();
}

bool RenderDevice::CreateSurface(HWND hwnd, bool composition, UINT width_px, UINT height_px,
                                 float dpi, std::unique_ptr<Surface>* surface,
                                 std::string* error) {
  if (!surface) {
    if (error) *error = "internal: null surface output";
    return false;
  }
  if (!hwnd || width_px == 0 || height_px == 0 || dpi <= 0) {
    if (error) *error = "invalid surface geometry";
    return false;
  }
  std::unique_ptr<Surface> created =
      composition ? CreateCompositionSurface(*this, hwnd, width_px, height_px, dpi, error)
                  : CreateLayeredSurface(*this, hwnd, width_px, height_px, dpi, error);
  if (!created) return false;
  *surface = std::move(created);
  return true;
}

}  // namespace dw::gfx
