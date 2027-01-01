// Direct3D 与 Direct2D 设备初始化和恢复。主要接口为 Initialize、Rebuild、Shutdown。
#pragma once

#include <windows.h>
#include <d2d1_1.h>
#include <d3d11.h>
#include <dcomp.h>
#include <dwrite.h>
#include <dxgi1_2.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>

namespace dw::gfx {

class Surface;

class RenderDevice {
 public:
  RenderDevice();
  ~RenderDevice();
  RenderDevice(const RenderDevice&) = delete;
  RenderDevice& operator=(const RenderDevice&) = delete;

  bool Initialize(std::string* error);
  // Destroys the device domain and creates a new one. GPU-backed surfaces must
  // be recreated by the caller; CPU configuration and scene data stay intact.
  bool Rebuild(std::string* error);
  void Shutdown();

  bool CreateSurface(HWND hwnd, bool composition, UINT width_px, UINT height_px, float dpi,
                     std::unique_ptr<Surface>* surface, std::string* error);
  void SetAssetRoot(const std::filesystem::path& asset_root) { asset_root_ = asset_root; }
  const std::filesystem::path& asset_root() const { return asset_root_; }
  // 功能：运行期缓存根（壁纸模糊 PNG）；与只读配置资源根分离。
  void SetCacheRoot(const std::filesystem::path& cache_root) { cache_root_ = cache_root; }
  const std::filesystem::path& cache_root() const { return cache_root_; }

  ID3D11Device* d3d_device() const { return d3d_device_.Get(); }
  ID3D11DeviceContext* immediate_context() const { return immediate_context_.Get(); }
  IDXGIDevice* dxgi_device() const { return dxgi_device_.Get(); }
  ID2D1Device* d2d_device() const { return d2d_device_.Get(); }
  ID2D1Factory1* d2d_factory() const { return d2d_factory_.Get(); }
  IDCompositionDevice* dcomp_device() const { return dcomp_device_.Get(); }
  IDWriteFactory* dwrite_factory() const { return dwrite_factory_.Get(); }
  IWICImagingFactory* wic_factory() const { return wic_factory_.Get(); }
  uint64_t generation() const { return generation_; }
  const std::wstring& adapter_name() const { return adapter_name_; }
  const std::string& driver_version() const { return driver_version_; }
  bool warp() const { return warp_; }
  D3D_FEATURE_LEVEL feature_level() const { return feature_level_; }

 private:
  bool CreateDevice(std::string* error);

  Microsoft::WRL::ComPtr<ID3D11Device> d3d_device_;
  Microsoft::WRL::ComPtr<ID3D11DeviceContext> immediate_context_;
  Microsoft::WRL::ComPtr<IDXGIDevice> dxgi_device_;
  Microsoft::WRL::ComPtr<ID2D1Factory1> d2d_factory_;
  Microsoft::WRL::ComPtr<ID2D1Device> d2d_device_;
  Microsoft::WRL::ComPtr<IDCompositionDevice> dcomp_device_;
  Microsoft::WRL::ComPtr<IDWriteFactory> dwrite_factory_;
  Microsoft::WRL::ComPtr<IWICImagingFactory> wic_factory_;
  std::wstring adapter_name_ = L"unknown";
  std::string driver_version_ = "unknown";
  std::filesystem::path asset_root_;
  std::filesystem::path cache_root_;
  uint64_t generation_ = 0;
  bool warp_ = false;
  D3D_FEATURE_LEVEL feature_level_ = D3D_FEATURE_LEVEL_11_0;
};

}  // namespace dw::gfx
