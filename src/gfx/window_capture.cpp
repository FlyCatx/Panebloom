/*
 * 功能：Windows.Graphics.Capture 窗口抓取与 BGRA/PNG 输出。
 * 结构：IGraphicsCaptureItemInterop 创建窗口项，free-threaded 帧池轮询首帧，
 * IDirect3DDxgiInterfaceAccess 取得 D3D11 纹理后再复制，避免帧池回收竞态。
 * 线程：捕获与复制在调用线程同步执行；帧池本身 free-threaded，不跨帧持有。
 */
#include "gfx/window_capture.h"

#include <windows.foundation.h>
#include <windows.graphics.capture.h>
#include <windows.graphics.capture.interop.h>
#include <windows.graphics.directx.direct3d11.h>
#include <windows.graphics.directx.direct3d11.interop.h>
#include <windows.graphics.directx.h>
#include <wincodec.h>
#include <wrl/wrappers/corewrappers.h>

#include <chrono>
#include <cstring>
#include <mutex>
#include <thread>

#include "common/strings.h"

namespace dw::gfx {
namespace {

using Microsoft::WRL::ComPtr;
namespace WGC = ABI::Windows::Graphics::Capture;
namespace WGD = ABI::Windows::Graphics::DirectX;
namespace WGD3 = ABI::Windows::Graphics::DirectX::Direct3D11;
using Microsoft::WRL::Wrappers::HStringReference;

std::once_flag g_ro_once;

void EnsureRuntimeInitialized() {
  std::call_once(g_ro_once, [] {
    const HRESULT hr = RoInitialize(RO_INIT_SINGLETHREADED);
    (void)hr;  // 已初始化或已处于其它单元时继续尝试激活工厂。
  });
}

bool CreateDirect3DDevice(ID3D11Device* device,
                          ComPtr<WGD3::IDirect3DDevice>* direct_device,
                          std::string* error) {
  ComPtr<IDXGIDevice> dxgi;
  HRESULT hr = device->QueryInterface(IID_PPV_ARGS(&dxgi));
  if (FAILED(hr)) {
    if (error) *error = "QueryInterface(IDXGIDevice) failed: " + HresultText(static_cast<long>(hr));
    return false;
  }
  ComPtr<IInspectable> inspectable;
  hr = CreateDirect3D11DeviceFromDXGIDevice(dxgi.Get(), &inspectable);
  if (FAILED(hr)) {
    if (error) {
      *error = "CreateDirect3D11DeviceFromDXGIDevice failed: " +
               HresultText(static_cast<long>(hr));
    }
    return false;
  }
  hr = inspectable.As(direct_device);
  if (FAILED(hr)) {
    if (error) *error = "IDirect3DDevice cast failed: " + HresultText(static_cast<long>(hr));
    return false;
  }
  return true;
}

}  // namespace

bool CaptureWindowFrame(HWND hwnd, ID3D11Device* device, CapturedWindowFrame* frame,
                        std::string* error) {
  if (!hwnd || !IsWindow(hwnd) || !device || !frame) {
    if (error) *error = "invalid window capture arguments";
    return false;
  }
  EnsureRuntimeInitialized();
  ComPtr<WGD3::IDirect3DDevice> direct_device;
  if (!CreateDirect3DDevice(device, &direct_device, error)) return false;

  HStringReference item_class(RuntimeClass_Windows_Graphics_Capture_GraphicsCaptureItem);
  ComPtr<IGraphicsCaptureItemInterop> interop;
  HRESULT hr = RoGetActivationFactory(item_class.Get(), IID_PPV_ARGS(&interop));
  if (FAILED(hr)) {
    if (error) *error = "GraphicsCaptureItem interop failed: " + HresultText(static_cast<long>(hr));
    return false;
  }
  ComPtr<WGC::IGraphicsCaptureItem> item;
  hr = interop->CreateForWindow(hwnd, IID_PPV_ARGS(&item));
  if (FAILED(hr)) {
    if (error) *error = "CreateForWindow failed: " + HresultText(static_cast<long>(hr));
    return false;
  }
  ABI::Windows::Graphics::SizeInt32 size{};
  hr = item->get_Size(&size);
  if (FAILED(hr) || size.Width <= 0 || size.Height <= 0) {
    if (error) *error = "GraphicsCaptureItem size is invalid";
    return false;
  }

  HStringReference pool_class(RuntimeClass_Windows_Graphics_Capture_Direct3D11CaptureFramePool);
  ComPtr<WGC::IDirect3D11CaptureFramePoolStatics2> pool_statics;
  hr = RoGetActivationFactory(pool_class.Get(), IID_PPV_ARGS(&pool_statics));
  if (FAILED(hr)) {
    if (error) *error = "CaptureFramePool activation failed: " + HresultText(static_cast<long>(hr));
    return false;
  }
  ComPtr<WGC::IDirect3D11CaptureFramePool> pool;
  hr = pool_statics->CreateFreeThreaded(direct_device.Get(), WGD::DirectXPixelFormat_B8G8R8A8UIntNormalized,
                                        2, size, &pool);
  if (FAILED(hr)) {
    if (error) *error = "CreateFreeThreaded failed: " + HresultText(static_cast<long>(hr));
    return false;
  }
  ComPtr<WGC::IGraphicsCaptureSession> session;
  hr = pool->CreateCaptureSession(item.Get(), &session);
  if (FAILED(hr)) {
    if (error) *error = "CreateCaptureSession failed: " + HresultText(static_cast<long>(hr));
    return false;
  }
  hr = session->StartCapture();
  if (FAILED(hr)) {
    if (error) *error = "StartCapture failed: " + HresultText(static_cast<long>(hr));
    return false;
  }
  ComPtr<WGC::IDirect3D11CaptureFrame> captured;
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
  while (std::chrono::steady_clock::now() < deadline && !captured) {
    hr = pool->TryGetNextFrame(&captured);
    if (FAILED(hr)) break;
    if (!captured) std::this_thread::sleep_for(std::chrono::milliseconds(40));
  }
  if (!captured) {
    if (error) *error = "capture frame timeout";
    ComPtr<ABI::Windows::Foundation::IClosable> closable;
    if (SUCCEEDED(session.As(&closable))) closable->Close();
    if (SUCCEEDED(pool.As(&closable))) closable->Close();
    return false;
  }
  ComPtr<WGD3::IDirect3DSurface> surface;
  hr = captured->get_Surface(&surface);
  if (FAILED(hr)) {
    if (error) *error = "CaptureFrame::get_Surface failed: " + HresultText(static_cast<long>(hr));
    return false;
  }
  ComPtr<Windows::Graphics::DirectX::Direct3D11::IDirect3DDxgiInterfaceAccess> access;
  hr = surface.As(&access);
  if (FAILED(hr)) {
    if (error) *error = "DxgiInterfaceAccess failed: " + HresultText(static_cast<long>(hr));
    return false;
  }
  ComPtr<ID3D11Texture2D> source;
  hr = access->GetInterface(IID_PPV_ARGS(&source));
  if (FAILED(hr)) {
    if (error) *error = "GetInterface(ID3D11Texture2D) failed: " + HresultText(static_cast<long>(hr));
    return false;
  }
  D3D11_TEXTURE2D_DESC desc{};
  source->GetDesc(&desc);
  D3D11_TEXTURE2D_DESC copy_desc = desc;
  copy_desc.Usage = D3D11_USAGE_DEFAULT;
  copy_desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
  copy_desc.CPUAccessFlags = 0;
  copy_desc.MiscFlags = 0;
  ComPtr<ID3D11Texture2D> copy;
  hr = device->CreateTexture2D(&copy_desc, nullptr, &copy);
  if (FAILED(hr)) {
    if (error) *error = "CreateTexture2D(copy) failed: " + HresultText(static_cast<long>(hr));
    return false;
  }
  ComPtr<ID3D11DeviceContext> context;
  device->GetImmediateContext(&context);
  context->CopyResource(copy.Get(), source.Get());
  frame->texture = copy;
  frame->width = desc.Width;
  frame->height = desc.Height;

  ComPtr<ABI::Windows::Foundation::IClosable> closable;
  if (SUCCEEDED(session.As(&closable))) closable->Close();
  if (SUCCEEDED(pool.As(&closable))) closable->Close();
  return true;
}

bool CaptureWindowBgra(HWND hwnd, ID3D11Device* device, ID3D11DeviceContext* context,
                       std::vector<uint8_t>* pixels, UINT* width, UINT* height,
                       std::string* error) {
  if (!pixels || !width || !height) {
    if (error) *error = "invalid BGRA output";
    return false;
  }
  CapturedWindowFrame frame;
  if (!CaptureWindowFrame(hwnd, device, &frame, error)) return false;
  D3D11_TEXTURE2D_DESC desc{};
  frame.texture->GetDesc(&desc);
  D3D11_TEXTURE2D_DESC staging = desc;
  staging.Usage = D3D11_USAGE_STAGING;
  staging.BindFlags = 0;
  staging.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
  staging.MiscFlags = 0;
  ComPtr<ID3D11Texture2D> copy;
  HRESULT hr = device->CreateTexture2D(&staging, nullptr, &copy);
  if (FAILED(hr)) {
    if (error) *error = "staging texture failed: " + HresultText(static_cast<long>(hr));
    return false;
  }
  context->CopyResource(copy.Get(), frame.texture.Get());
  D3D11_MAPPED_SUBRESOURCE mapped{};
  hr = context->Map(copy.Get(), 0, D3D11_MAP_READ, 0, &mapped);
  if (FAILED(hr)) {
    if (error) *error = "Map staging texture failed: " + HresultText(static_cast<long>(hr));
    return false;
  }
  pixels->resize(static_cast<size_t>(desc.Width) * desc.Height * 4);
  for (UINT row = 0; row < desc.Height; ++row) {
    std::memcpy(pixels->data() + static_cast<size_t>(row) * desc.Width * 4,
                static_cast<const uint8_t*>(mapped.pData) +
                    static_cast<size_t>(row) * mapped.RowPitch,
                static_cast<size_t>(desc.Width) * 4);
  }
  context->Unmap(copy.Get(), 0);
  *width = desc.Width;
  *height = desc.Height;
  return true;
}

bool CaptureMonitorBgra(HMONITOR monitor, ID3D11Device* device,
                        ID3D11DeviceContext* context, std::vector<uint8_t>* pixels,
                        UINT* width, UINT* height, std::string* error) {
  if (!monitor || !device || !context || !pixels || !width || !height) {
    if (error) *error = "invalid monitor capture arguments";
    return false;
  }
  EnsureRuntimeInitialized();
  ComPtr<WGD3::IDirect3DDevice> direct_device;
  if (!CreateDirect3DDevice(device, &direct_device, error)) return false;
  HStringReference item_class(RuntimeClass_Windows_Graphics_Capture_GraphicsCaptureItem);
  ComPtr<IGraphicsCaptureItemInterop> interop;
  HRESULT hr = RoGetActivationFactory(item_class.Get(), IID_PPV_ARGS(&interop));
  if (FAILED(hr)) {
    if (error) *error = "GraphicsCaptureItem interop failed";
    return false;
  }
  ComPtr<WGC::IGraphicsCaptureItem> item;
  hr = interop->CreateForMonitor(monitor, IID_PPV_ARGS(&item));
  if (FAILED(hr)) {
    if (error) *error = "CreateForMonitor failed: " + HresultText(static_cast<long>(hr));
    return false;
  }
  ABI::Windows::Graphics::SizeInt32 size{};
  hr = item->get_Size(&size);
  if (FAILED(hr) || size.Width <= 0 || size.Height <= 0) {
    if (error) *error = "monitor capture size is invalid";
    return false;
  }
  HStringReference pool_class(RuntimeClass_Windows_Graphics_Capture_Direct3D11CaptureFramePool);
  ComPtr<WGC::IDirect3D11CaptureFramePoolStatics2> pool_statics;
  hr = RoGetActivationFactory(pool_class.Get(), IID_PPV_ARGS(&pool_statics));
  if (FAILED(hr)) {
    if (error) *error = "CaptureFramePool activation failed";
    return false;
  }
  ComPtr<WGC::IDirect3D11CaptureFramePool> pool;
  hr = pool_statics->CreateFreeThreaded(direct_device.Get(),
                                        WGD::DirectXPixelFormat_B8G8R8A8UIntNormalized, 2,
                                        size, &pool);
  if (FAILED(hr)) {
    if (error) *error = "CreateFreeThreaded failed";
    return false;
  }
  ComPtr<WGC::IGraphicsCaptureSession> session;
  hr = pool->CreateCaptureSession(item.Get(), &session);
  if (FAILED(hr)) {
    if (error) *error = "CreateCaptureSession failed";
    return false;
  }
  hr = session->StartCapture();
  if (FAILED(hr)) {
    if (error) *error = "StartCapture failed";
    return false;
  }
  ComPtr<WGC::IDirect3D11CaptureFrame> captured;
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
  while (std::chrono::steady_clock::now() < deadline && !captured) {
    hr = pool->TryGetNextFrame(&captured);
    if (FAILED(hr)) break;
    if (!captured) std::this_thread::sleep_for(std::chrono::milliseconds(40));
  }
  ComPtr<ABI::Windows::Foundation::IClosable> closable;
  if (!captured) {
    if (error) *error = "monitor capture frame timeout";
    if (SUCCEEDED(session.As(&closable))) closable->Close();
    if (SUCCEEDED(pool.As(&closable))) closable->Close();
    return false;
  }
  ComPtr<WGD3::IDirect3DSurface> surface;
  hr = captured->get_Surface(&surface);
  if (FAILED(hr)) {
    if (error) *error = "CaptureFrame::get_Surface failed";
    return false;
  }
  ComPtr<Windows::Graphics::DirectX::Direct3D11::IDirect3DDxgiInterfaceAccess> access;
  hr = surface.As(&access);
  if (FAILED(hr)) {
    if (error) *error = "DxgiInterfaceAccess failed";
    return false;
  }
  ComPtr<ID3D11Texture2D> source;
  hr = access->GetInterface(IID_PPV_ARGS(&source));
  if (FAILED(hr)) {
    if (error) *error = "GetInterface(ID3D11Texture2D) failed";
    return false;
  }
  D3D11_TEXTURE2D_DESC desc{};
  source->GetDesc(&desc);
  D3D11_TEXTURE2D_DESC staging = desc;
  staging.Usage = D3D11_USAGE_STAGING;
  staging.BindFlags = 0;
  staging.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
  staging.MiscFlags = 0;
  ComPtr<ID3D11Texture2D> copy;
  hr = device->CreateTexture2D(&staging, nullptr, &copy);
  if (FAILED(hr)) {
    if (error) *error = "staging texture failed";
    return false;
  }
  context->CopyResource(copy.Get(), source.Get());
  D3D11_MAPPED_SUBRESOURCE mapped{};
  hr = context->Map(copy.Get(), 0, D3D11_MAP_READ, 0, &mapped);
  if (FAILED(hr)) {
    if (error) *error = "Map staging texture failed";
    return false;
  }
  pixels->resize(static_cast<size_t>(desc.Width) * desc.Height * 4);
  for (UINT row = 0; row < desc.Height; ++row) {
    std::memcpy(pixels->data() + static_cast<size_t>(row) * desc.Width * 4,
                static_cast<const uint8_t*>(mapped.pData) +
                    static_cast<size_t>(row) * mapped.RowPitch,
                static_cast<size_t>(desc.Width) * 4);
  }
  context->Unmap(copy.Get(), 0);
  *width = desc.Width;
  *height = desc.Height;
  if (SUCCEEDED(session.As(&closable))) closable->Close();
  if (SUCCEEDED(pool.As(&closable))) closable->Close();
  return true;
}

bool EncodeBgraPng(const std::vector<uint8_t>& pixels, UINT width, UINT height,
                   const std::wstring& path, std::string* error) {
  if (pixels.size() < static_cast<size_t>(width) * height * 4) {
    if (error) *error = "BGRA buffer is smaller than the image";
    return false;
  }
  ComPtr<IWICImagingFactory> wic;
  HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&wic));
  if (FAILED(hr)) {
    if (error) *error = "WIC factory failed";
    return false;
  }
  ComPtr<IWICBitmap> bitmap;
  hr = wic->CreateBitmapFromMemory(width, height, GUID_WICPixelFormat32bppBGRA, width * 4,
                                   static_cast<UINT>(pixels.size()),
                                   const_cast<BYTE*>(pixels.data()), &bitmap);
  if (FAILED(hr)) {
    if (error) *error = "WIC bitmap failed";
    return false;
  }
  ComPtr<IWICStream> stream;
  if (SUCCEEDED(hr)) hr = wic->CreateStream(&stream);
  if (SUCCEEDED(hr)) hr = stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE);
  ComPtr<IWICBitmapEncoder> encoder;
  if (SUCCEEDED(hr)) hr = wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder);
  if (SUCCEEDED(hr)) hr = encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache);
  ComPtr<IWICBitmapFrameEncode> frame;
  if (SUCCEEDED(hr)) hr = encoder->CreateNewFrame(&frame, nullptr);
  if (SUCCEEDED(hr)) hr = frame->Initialize(nullptr);
  if (SUCCEEDED(hr)) hr = frame->SetSize(width, height);
  if (SUCCEEDED(hr)) hr = frame->WriteSource(bitmap.Get(), nullptr);
  if (SUCCEEDED(hr)) hr = frame->Commit();
  if (SUCCEEDED(hr)) hr = encoder->Commit();
  if (FAILED(hr)) {
    if (error) *error = "PNG encode failed: " + HresultText(static_cast<long>(hr));
    return false;
  }
  return true;
}

}  // namespace dw::gfx
