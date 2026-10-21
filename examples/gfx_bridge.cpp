// Key-path example only. No window loop, scheduler, device-loss coordinator,
// plugin IPC, text, image, desktop embedding or click-through implementation.
// C++ is intentionally permitted in rendering under the revised requirements.
#include "gfx_bridge.h"
#include <d3d11.h>
#include <dxgi1_2.h>
#include <d2d1_1.h>
#include <dcomp.h>
#include <wrl/client.h>
#include <new>
#include <cmath>
using Microsoft::WRL::ComPtr;

struct Gfx {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> immediate;
    ComPtr<IDXGIDevice> dxgi;
    ComPtr<IDXGISwapChain1> swap;
    ComPtr<ID2D1Device> d2d_device;
    ComPtr<ID2D1DeviceContext> d2d;
    ComPtr<ID2D1Bitmap1> target_bitmap;
    ComPtr<ID2D1SolidColorBrush> brush;
    ComPtr<IDCompositionDevice> composition;
    ComPtr<IDCompositionTarget> target;
    ComPtr<IDCompositionVisual> visual;
    UINT width=0, height=0;
    float dpi=96;
    bool ready=false;
    ~Gfx() noexcept {
        if (target) target->SetRoot(nullptr);
        if (visual) visual->SetContent(nullptr);
        if (composition) composition->Commit();
        if (d2d) d2d->SetTarget(nullptr);
        if (immediate) immediate->ClearState();
    }
};

static HRESULT make_target(Gfx *g) noexcept {
    ComPtr<IDXGISurface> surface;
    HRESULT hr=g->swap->GetBuffer(0,IID_PPV_ARGS(&surface));
    if (FAILED(hr)) return hr;
    D2D1_BITMAP_PROPERTIES1 p={};
    p.pixelFormat={DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED};
    p.dpiX=p.dpiY=g->dpi;
    p.bitmapOptions=D2D1_BITMAP_OPTIONS_TARGET|D2D1_BITMAP_OPTIONS_CANNOT_DRAW;
    hr=g->d2d->CreateBitmapFromDxgiSurface(surface.Get(),&p,&g->target_bitmap);
    if (SUCCEEDED(hr)) {
        g->d2d->SetTarget(g->target_bitmap.Get());
        g->d2d->SetDpi(g->dpi,g->dpi);
        g->ready=true;
    }
    return hr;
}

static HRESULT initialize(Gfx *g, HWND hwnd) noexcept {
    HRESULT hr=D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,
        D3D11_CREATE_DEVICE_BGRA_SUPPORT,nullptr,0,D3D11_SDK_VERSION,
        &g->device,nullptr,&g->immediate);
    if (FAILED(hr)) return hr;
    hr=g->device.As(&g->dxgi);
    if (FAILED(hr)) return hr;
    ComPtr<IDXGIAdapter> adapter;
    ComPtr<IDXGIFactory2> factory;
    hr=g->dxgi->GetAdapter(&adapter);
    if (FAILED(hr)) return hr;
    hr=adapter->GetParent(IID_PPV_ARGS(&factory));
    if (FAILED(hr)) return hr;
    DXGI_SWAP_CHAIN_DESC1 d={};
    d.Width=g->width; d.Height=g->height;
    d.Format=DXGI_FORMAT_B8G8R8A8_UNORM;
    d.SampleDesc.Count=1;
    d.BufferUsage=DXGI_USAGE_RENDER_TARGET_OUTPUT;
    d.BufferCount=2;
    d.SwapEffect=DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    d.Scaling=DXGI_SCALING_STRETCH;
    d.AlphaMode=DXGI_ALPHA_MODE_PREMULTIPLIED;
    hr=factory->CreateSwapChainForComposition(g->device.Get(),&d,nullptr,&g->swap);
    if (FAILED(hr)) return hr;
    hr=D2D1CreateDevice(g->dxgi.Get(),nullptr,&g->d2d_device);
    if (FAILED(hr)) return hr;
    hr=g->d2d_device->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE,&g->d2d);
    if (FAILED(hr)) return hr;
    hr=make_target(g);
    if (FAILED(hr)) return hr;
    const D2D1_COLOR_F color={0.2f,0.6f,1.0f,0.5f}; // straight RGBA input
    hr=g->d2d->CreateSolidColorBrush(&color,nullptr,&g->brush);
    if (FAILED(hr)) return hr;
    hr=DCompositionCreateDevice(g->dxgi.Get(),IID_PPV_ARGS(&g->composition));
    if (FAILED(hr)) return hr;
    // TRUE means the DComp layer position inside this HWND, not HWND_TOPMOST.
    hr=g->composition->CreateTargetForHwnd(hwnd,TRUE,&g->target);
    if (FAILED(hr)) return hr;
    hr=g->composition->CreateVisual(&g->visual);
    if (FAILED(hr)) return hr;
    hr=g->visual->SetContent(g->swap.Get());
    if (FAILED(hr)) return hr;
    hr=g->target->SetRoot(g->visual.Get());
    if (FAILED(hr)) return hr;
    return g->composition->Commit();
}

extern "C" HRESULT gfx_create(HWND hwnd,UINT w,UINT h,float dpi,Gfx **out) noexcept {
    if (!out) return E_POINTER;
    *out=nullptr;
    if (!hwnd || !w || !h || !std::isfinite(dpi) || dpi<=0) return E_INVALIDARG;
    Gfx *g=new(std::nothrow) Gfx;
    if (!g) return E_OUTOFMEMORY;
    g->width=w; g->height=h; g->dpi=dpi;
    HRESULT hr=initialize(g,hwnd);
    if (FAILED(hr)) { delete g; return hr; }
    *out=g;
    return S_OK;
}
extern "C" void gfx_destroy(Gfx *g) noexcept { delete g; }

extern "C" HRESULT gfx_resize(Gfx *g,UINT w,UINT h,float dpi) noexcept {
    if (!g || !w || !h || !std::isfinite(dpi) || dpi<=0) return E_INVALIDARG;
    g->ready=false;
    g->d2d->SetTarget(nullptr);
    g->target_bitmap.Reset();
    g->immediate->ClearState();
    HRESULT hr=g->swap->ResizeBuffers(0,w,h,DXGI_FORMAT_UNKNOWN,0);
    if (FAILED(hr)) return hr;
    g->width=w; g->height=h; g->dpi=dpi;
    return make_target(g);
}

extern "C" HRESULT gfx_draw_example(Gfx *g) noexcept {
    if (!g || !g->ready) return E_UNEXPECTED;
    const D2D1_COLOR_F clear={0,0,0,0};
    const D2D1_MATRIX_3X2_F identity={1,0,0,1,0,0};
    const D2D1_RECT_F rect={16,16,
        static_cast<float>(g->width)*96/g->dpi-16,
        static_cast<float>(g->height)*96/g->dpi-16};
    g->d2d->BeginDraw();
    g->d2d->SetTransform(&identity);
    g->d2d->Clear(&clear);
    if (rect.right>rect.left && rect.bottom>rect.top)
        g->d2d->FillRectangle(&rect,g->brush.Get());
    HRESULT hr=g->d2d->EndDraw();
    if (SUCCEEDED(hr)) hr=g->swap->Present(1,0);
    if (FAILED(hr)) g->ready=false;
    // Caller must classify HRESULT and coordinate device-domain recovery.
    // Do not call Commit every frame when the visual tree is unchanged.
    return hr;
}
