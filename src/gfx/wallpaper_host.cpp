/*
 * 功能：动态壁纸宿主发现、Windows.Graphics.Capture 持续抓取与 CPU 降采样。
 * 结构：只抓取桌面外壳下与监视器同尺寸的壁纸渲染窗口，不抓整屏、不抓桌面
 * 图标和其他应用；抓取结果供原生玻璃材质采样。
 * 主要函数：FindWallpaperHosts、WallpaperFrameCapturer::Poll、
 *           WallpaperFrameDownsampler::Capture。
 * 线程：发现、抓取与读回都在拥有 D3D11 设备的 UI 线程调用；抓取会话不跨线程
 * 持有，帧池使用 free-threaded 模式但只在调用线程取帧。
 * 许可：Windows.Graphics.Capture 为系统 API，不包含第三方源码。
 */
#include "gfx/wallpaper_host.h"

#include <windows.foundation.h>
#include <dxgi1_2.h>
#include <d3d11_4.h>
#include <windows.graphics.capture.interop.h>
#include <windows.graphics.directx.direct3d11.h>
#include <windows.graphics.directx.direct3d11.interop.h>
#include <windows.graphics.directx.h>
#include <wrl/wrappers/corewrappers.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <cwctype>
#include <mutex>
#include <thread>
#include <condition_variable>
#include <chrono>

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
    if (error) *error = "QueryInterface(IDXGIDevice) failed";
    return false;
  }
  ComPtr<IInspectable> inspectable;
  hr = CreateDirect3D11DeviceFromDXGIDevice(dxgi.Get(), &inspectable);
  if (FAILED(hr)) {
    if (error) *error = "CreateDirect3D11DeviceFromDXGIDevice failed";
    return false;
  }
  hr = inspectable.As(direct_device);
  if (FAILED(hr)) {
    if (error) *error = "IDirect3DDevice cast failed";
    return false;
  }
  return true;
}

std::wstring WindowClass(HWND window) {
  wchar_t buffer[256] = {};
  const int length = GetClassNameW(window, buffer, 255);
  return std::wstring(buffer, static_cast<size_t>(std::max(0, length)));
}

std::wstring WindowTitle(HWND window) {
  wchar_t buffer[256] = {};
  const int length = GetWindowTextW(window, buffer, 255);
  return std::wstring(buffer, static_cast<size_t>(std::max(0, length)));
}

bool ContainsInsensitive(const std::wstring& text, const wchar_t* needle) {
  if (text.empty() || !needle || !*needle) return false;
  std::wstring lower = text;
  std::transform(lower.begin(), lower.end(), lower.begin(),
                 [](wchar_t c) { return static_cast<wchar_t>(towlower(c)); });
  std::wstring target = needle;
  std::transform(target.begin(), target.end(), target.begin(),
                 [](wchar_t c) { return static_cast<wchar_t>(towlower(c)); });
  return lower.find(target) != std::wstring::npos;
}

// 功能：识别壁纸渲染窗口的类名或标题。只匹配已知的壁纸程序命名，避免把
// 普通全屏应用误当成壁纸来源。
bool LooksLikeWallpaperWindow(const std::wstring& class_name, const std::wstring& title) {
  if(class_name==L"WPEUI"||title==L"Wallpaper UI")return false;
  static const wchar_t* kKeywords[] = {L"wpedesktop", L"wallpaper", L"lively",
                                       L"dynamicdesktop"};
  for (const wchar_t* keyword : kKeywords) {
    if (ContainsInsensitive(class_name, keyword) || ContainsInsensitive(title, keyword)) {
      return true;
    }
  }
  return false;
}

bool SubtreeHasDesktopIcons(HWND root) {
  if (!root) return false;
  bool found = false;
  EnumChildWindows(
      root,
      [](HWND child, LPARAM context) -> BOOL {
        const std::wstring class_name = WindowClass(child);
        if (class_name == L"SHELLDLL_DefView" || class_name == L"SysListView32") {
          *reinterpret_cast<bool*>(context) = true;
          return FALSE;
        }
        return TRUE;
      },
      reinterpret_cast<LPARAM>(&found));
  return found;
}

}  // namespace

std::vector<WallpaperHost> FindWallpaperHosts() {
  std::vector<WallpaperHost> hosts;
  struct Context {
    std::vector<WallpaperHost>* hosts = nullptr;
    std::vector<HWND> matches;
  } context;
  context.hosts = &hosts;

  EnumWindows(
      [](HWND top, LPARAM param) -> BOOL {
        auto* found = reinterpret_cast<Context*>(param);
        found->matches.clear();
        const std::wstring top_class = WindowClass(top);
        if (LooksLikeWallpaperWindow(top_class, WindowTitle(top))) {
          found->matches.push_back(top);
        }
        EnumChildWindows(
            top,
            [](HWND child, LPARAM child_param) -> BOOL {
              auto* inner = reinterpret_cast<Context*>(child_param);
              if (LooksLikeWallpaperWindow(WindowClass(child), WindowTitle(child))) {
                inner->matches.push_back(child);
              }
              return TRUE;
            },
            param);
        for (HWND content : found->matches) {
          if (!IsWindow(content) || !IsWindowVisible(content)) continue;
          RECT rect{};
          if (!GetWindowRect(content, &rect)) continue;
          const LONG width = rect.right - rect.left;
          const LONG height = rect.bottom - rect.top;
          if (width < 64 || height < 64) continue;
          const HMONITOR monitor = MonitorFromWindow(content, MONITOR_DEFAULTTONEAREST);
          if (!monitor) continue;
          MONITORINFO info{};
          info.cbSize = sizeof(info);
          if (!GetMonitorInfoW(monitor, &info)) continue;
          const LONG monitor_width = info.rcMonitor.right - info.rcMonitor.left;
          const LONG monitor_height = info.rcMonitor.bottom - info.rcMonitor.top;
          // 壁纸窗口通常与显示器同尺寸；明显更小的窗口可能是托盘/设置窗口。
          if (width * 2 < monitor_width || height * 2 < monitor_height) continue;
          HWND capture = GetAncestor(content, GA_ROOT);
          if (!capture) capture = content;
          uint32_t process_id = 0;
          DWORD window_process_id = 0;
          GetWindowThreadProcessId(content, &window_process_id);
          process_id = static_cast<uint32_t>(window_process_id);
          if (process_id == GetCurrentProcessId()) continue;
          // 部分桌面外壳把图标与壁纸放在同一根窗口下。只保留经进程校验的
          // 渲染子树，禁止向上尝试包含桌面图标的父窗口。
          if (SubtreeHasDesktopIcons(content)) continue;
          const bool shares_desktop = capture != content && SubtreeHasDesktopIcons(capture);
          if (shares_desktop) capture = content;
          bool duplicate = false;
          for (const WallpaperHost& existing : *found->hosts) {
            if (existing.capture == capture && existing.content == content) {
              duplicate = true;
              break;
            }
          }
          if (duplicate) continue;
          WallpaperHost host;
          host.capture = capture;
          host.content = content;
          host.rect = rect;
          host.class_name = WindowClass(content);
          host.title = WindowTitle(content);
          host.process_id = process_id;
          if (shares_desktop && !IsWallpaperEngineRenderer(host)) continue;
          found->hosts->push_back(std::move(host));
        }
        return TRUE;
      },
      reinterpret_cast<LPARAM>(&context));
  return hosts;
}

bool IsWallpaperEngineRenderer(const WallpaperHost& host) {
  const bool scene = host.class_name == L"WPEDesktopDX11Window";
  if (!host.content || (!scene && host.class_name != L"WPEVideoWallpaper")) return false;
  const auto root = WindowClass(GetAncestor(host.content, GA_ROOT));
  if (root != L"WorkerW" && root != L"Progman" &&
      !(scene && host.title == L"WPELiveWallpaper")) return false;
  HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, host.process_id);
  if (!process) return false;
  wchar_t path[MAX_PATH]{};
  DWORD length = MAX_PATH;
  const bool queried = QueryFullProcessImageNameW(process, 0, path, &length) != FALSE;
  CloseHandle(process);
  if (!queried) return false;
  const std::wstring full_path(path, length);
  const std::wstring name = full_path.substr(full_path.find_last_of(L'\\') + 1);
  return _wcsicmp(name.c_str(), L"wallpaper64.exe") == 0 ||
         _wcsicmp(name.c_str(), L"wallpaper32.exe") == 0;
}

// 子 HWND 不支持 WGC 时直接绘到 GDI 兼容的 DXGI 表面。
// 工作线程在 Request 之前不再写入；主线程只排队一次 GPU 拷贝。
struct RendererSurface {
  ComPtr<ID3D11Texture2D> texture;
  ComPtr<IDXGISurface1> surface;
  bool disabled=false;
  UINT active_width=0,active_height=0;
  bool Draw(ID3D11Device* device, HWND content, UINT width, UINT height) {
    if(disabled)return false;
    if(width!=active_width||height!=active_height){
      surface.Reset();texture.Reset();active_width=width;active_height=height;
    }
    if(!texture){
      ComPtr<ID3D11Multithread> guard;
      if(FAILED(device->QueryInterface(IID_PPV_ARGS(&guard))))return false;
      guard->SetMultithreadProtected(TRUE);
      D3D11_TEXTURE2D_DESC desc{};
      desc.Width=width;desc.Height=height;
      desc.ArraySize=desc.MipLevels=desc.SampleDesc.Count=1;
      desc.Format=DXGI_FORMAT_B8G8R8A8_UNORM;
      desc.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;
      desc.MiscFlags=D3D11_RESOURCE_MISC_GDI_COMPATIBLE;
      if(FAILED(device->CreateTexture2D(&desc,nullptr,&texture)) ||
         FAILED(texture.As(&surface)))return false;
    }
    HDC dc=nullptr;
    if(FAILED(surface->GetDC(TRUE,&dc)))return false;
    const bool ok=PrintWindow(content,dc,2u)!=FALSE;
    return SUCCEEDED(surface->ReleaseDC(nullptr)) && ok;
  }
};

static PrintedWallpaperFrame PrintWallpaperFrame(HWND content, ID3D11Device* device,RendererSurface& gpu) {
  // 异步任务运行时窗口句柄可能已被复用，再次校验渲染窗口和进程。
  WallpaperHost host{};
  host.content = content;
  host.class_name = WindowClass(content);
  host.title = WindowTitle(content);
  DWORD pid = 0;
  GetWindowThreadProcessId(content, &pid);
  host.process_id = pid;
  if (!IsWindowVisible(content) || !IsWallpaperEngineRenderer(host) ||
      SubtreeHasDesktopIcons(content)) return {};
  RECT rect{};
  if (!GetWindowRect(content, &rect)) return {};
  const LONG width = rect.right - rect.left;
  const LONG height = rect.bottom - rect.top;
  if (width < 1 || height < 1 || static_cast<int64_t>(width) * height > 33554432) return {};
  if(gpu.Draw(device,content,width,height))
    return {nullptr,0,static_cast<UINT>(width),static_cast<UINT>(height),gpu.texture.Get()};
  gpu.disabled=true;
  const double scale = std::min({1.0, 2560.0 / width, 1600.0 / height});
  const UINT out_width = std::max(1u, static_cast<UINT>(width * scale));
  const UINT out_height = std::max(1u, static_cast<UINT>(height * scale));

  struct Dib {
    HDC dc = CreateCompatibleDC(nullptr);
    HBITMAP bitmap = nullptr;
    HGDIOBJ original = nullptr;
    void* pixels = nullptr;
    LONG width=0,height=0;
    bool Create(LONG w, LONG h) {
      if(bitmap && width==w && height==h)return true;
      if(bitmap){
        if(original && original!=HGDI_ERROR)SelectObject(dc,original);
        DeleteObject(bitmap);bitmap=nullptr;
        original=nullptr;pixels=nullptr;width=height=0;
      }
      if (!dc) return false;
      BITMAPINFO info{};
      info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
      info.bmiHeader.biWidth = w;
      info.bmiHeader.biHeight = -h;
      info.bmiHeader.biPlanes = 1;
      info.bmiHeader.biBitCount = 32;
      info.bmiHeader.biCompression = BI_RGB;
      bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
      if (!bitmap || !pixels) return false;
      original = SelectObject(dc, bitmap);
      if(!original||original==HGDI_ERROR)return false;
      width=w;height=h;
      return true;
    }
    ~Dib() {
      if (original && original != HGDI_ERROR) SelectObject(dc, original);
      if (bitmap) DeleteObject(bitmap);
      if (dc) DeleteDC(dc);
    }
  };
  static thread_local Dib source,output;
  if (!source.Create(width, height) || !PrintWindow(content, source.dc, 2u)) return {};
  if (scale < 1.0) {
    if (!output.Create(static_cast<LONG>(out_width), static_cast<LONG>(out_height))) return {};
    SetStretchBltMode(output.dc, HALFTONE);
    SetBrushOrgEx(output.dc, 0, 0, nullptr);
    if (!StretchBlt(output.dc, 0, 0, static_cast<int>(out_width), static_cast<int>(out_height),
                    source.dc, 0, 0, width, height, SRCCOPY)) return {};
  }
  if (!GdiFlush()) return {};
  auto* pixels=static_cast<uint32_t*>(scale<1.0?output.pixels:source.pixels);
  const size_t count=static_cast<size_t>(out_width)*out_height;
  const auto first=pixels[0]&0xffffffu;
  size_t n=1;
  while(n<count && (pixels[n]&0xffffffu)==first)++n;
  if(n==count)return {};
  // 回退 DIB 保持 Build024 材质输入的不透明 BGRA 契约。
  for(size_t i=0;i<count;++i)pixels[i]|=0xff000000u;
  const auto* bytes=reinterpret_cast<const uint8_t*>(pixels);
  return {bytes,FrameFingerprint({bytes,count*4},out_width,out_height,out_width*4),out_width,out_height};
}

struct WallpaperPrintStream::State {
  std::mutex mutex;
  std::condition_variable wake;
  bool stop=false,ready=false;
  PrintedWallpaperFrame frame;
};

WallpaperPrintStream::WallpaperPrintStream(HWND content,ID3D11Device* device,std::function<void()> notify):state_(std::make_shared<State>()){
  // 捕获线程持有自己的设备引用，不引用 UI 对象。外部窗口卡住时不阻塞 UI。
  std::thread([state=state_,content,device=ComPtr<ID3D11Device>(device),notify=std::move(notify)]{
    RendererSurface gpu;
    for(;;){
      PrintedWallpaperFrame frame{};
      try{frame=PrintWallpaperFrame(content,device.Get(),gpu);}catch(...){}
      std::unique_lock lock(state->mutex);
      if(state->stop)return;
      state->frame=frame;
      state->ready=true;
      // 只投递异步消息。与析构互斥，上一帧未消费时不排队更多帧。
      if(notify)notify();
      state->wake.wait(lock,[&]{return state->stop||!state->ready;});
      if(state->stop)return;

    }
  }).detach();
}

WallpaperPrintStream::~WallpaperPrintStream(){
  std::lock_guard lock(state_->mutex);
  state_->stop=true;
  state_->wake.notify_one();
}

bool WallpaperPrintStream::Poll(PrintedWallpaperFrame* frame){
  std::lock_guard lock(state_->mutex);
  if(!state_->ready)return false;
  *frame=state_->frame;
  return true;
}

void WallpaperPrintStream::Request(){
  std::lock_guard lock(state_->mutex);
  state_->ready=false;
  state_->wake.notify_one();
}

std::vector<HWND> WallpaperCaptureCandidates(const WallpaperHost& host) {
  std::vector<HWND> candidates;
  auto add = [&](HWND window) {
    if (!window || !IsWindow(window) || SubtreeHasDesktopIcons(window)) return;
    if (std::find(candidates.begin(), candidates.end(), window) != candidates.end()) return;
    candidates.push_back(window);
  };
  add(host.content);
  if (host.capture == host.content) return candidates;
  HWND current = host.content;
  for (int depth = 0; depth < 8 && current; ++depth) {
    current = GetParent(current);
    if (!current) break;
    add(current);
  }
  add(host.capture);
  return candidates;
}

bool QueryGraphicsCaptureSupported(bool* supported) {
  if (!supported) return false;
  EnsureRuntimeInitialized();
  HStringReference class_name(RuntimeClass_Windows_Graphics_Capture_GraphicsCaptureSession);
  ComPtr<WGC::IGraphicsCaptureSessionStatics> statics;
  if (FAILED(RoGetActivationFactory(class_name.Get(), IID_PPV_ARGS(&statics))) || !statics) {
    return false;
  }
  boolean value = 0;
  if (FAILED(statics->IsSupported(&value))) return false;
  *supported = value != 0;
  return true;
}

WallpaperFrameCapturer::WallpaperFrameCapturer() = default;

WallpaperFrameCapturer::~WallpaperFrameCapturer() { Close(); }

bool WallpaperFrameCapturer::Open(HWND window, ID3D11Device* device, std::string* error) {
  Close();
  if (!window || !IsWindow(window)) {
    if (error) *error = "wallpaper host window is invalid";
    return false;
  }
  if (!device) {
    if (error) *error = "no D3D11 device for wallpaper capture";
    return false;
  }
  EnsureRuntimeInitialized();
  ComPtr<WGD3::IDirect3DDevice> direct_device;
  if (!CreateDirect3DDevice(device, &direct_device, error)) return false;

  HStringReference item_class(RuntimeClass_Windows_Graphics_Capture_GraphicsCaptureItem);
  ComPtr<IGraphicsCaptureItemInterop> interop;
  HRESULT hr = RoGetActivationFactory(item_class.Get(), IID_PPV_ARGS(&interop));
  if (FAILED(hr)) {
    if (error) *error = "GraphicsCaptureItem interop failed: " +
                        HresultText(static_cast<long>(hr));
    return false;
  }
  ComPtr<WGC::IGraphicsCaptureItem> item;
  hr = interop->CreateForWindow(window, IID_PPV_ARGS(&item));
  if (FAILED(hr)) {
    if (error) *error = "CreateForWindow failed: " + HresultText(static_cast<long>(hr));
    return false;
  }
  ABI::Windows::Graphics::SizeInt32 size{};
  hr = item->get_Size(&size);
  if (FAILED(hr) || size.Width <= 0 || size.Height <= 0) {
    if (error) *error = "capture item size is invalid";
    return false;
  }
  HStringReference pool_class(RuntimeClass_Windows_Graphics_Capture_Direct3D11CaptureFramePool);
  ComPtr<WGC::IDirect3D11CaptureFramePoolStatics2> pool_statics;
  hr = RoGetActivationFactory(pool_class.Get(), IID_PPV_ARGS(&pool_statics));
  if (FAILED(hr)) {
    if (error) *error = "CaptureFramePool activation failed: " +
                        HresultText(static_cast<long>(hr));
    return false;
  }
  ComPtr<WGC::IDirect3D11CaptureFramePool> pool;
  hr = pool_statics->CreateFreeThreaded(direct_device.Get(),
                                        WGD::DirectXPixelFormat_B8G8R8A8UIntNormalized, 2,
                                        size, &pool);
  if (FAILED(hr) || !pool) {
    if (error) *error = "CreateFreeThreaded failed: " + HresultText(static_cast<long>(hr));
    return false;
  }
  ComPtr<WGC::IGraphicsCaptureSession> session;
  hr = pool->CreateCaptureSession(item.Get(), &session);
  if (FAILED(hr) || !session) {
    if (error) *error = "CreateCaptureSession failed: " + HresultText(static_cast<long>(hr));
    return false;
  }
  hr = session->StartCapture();
  if (FAILED(hr)) {
    if (error) *error = "StartCapture failed: " + HresultText(static_cast<long>(hr));
    return false;
  }
  window_ = window;
  width_ = static_cast<UINT>(size.Width);
  height_ = static_cast<UINT>(size.Height);
  pool_ = pool;
  session_ = session;
  frame_count_ = 0;
  return true;
}

void WallpaperFrameCapturer::Close() {
  if (session_) {
    ComPtr<ABI::Windows::Foundation::IClosable> closable;
    if (SUCCEEDED(session_.As(&closable))) closable->Close();
  }
  if (pool_) {
    ComPtr<ABI::Windows::Foundation::IClosable> closable;
    if (SUCCEEDED(pool_.As(&closable))) closable->Close();
  }
  session_.Reset();
  pool_.Reset();
  copy_.Reset();
  window_ = nullptr;
  width_ = 0;
  height_ = 0;
}

bool WallpaperFrameCapturer::Poll(ID3D11DeviceContext* context, ID3D11Texture2D** texture,
                                  UINT* width, UINT* height, bool* updated,
                                  std::string* error) {
  if (!context || !texture || !width || !height) {
    if (error) *error = "invalid wallpaper capture arguments";
    return false;
  }
  if (updated) *updated = false;
  if (!session_ || !pool_) {
    if (error) *error = "capture session is not open";
    return false;
  }
  ComPtr<WGC::IDirect3D11CaptureFrame> frame;
  HRESULT hr = pool_->TryGetNextFrame(&frame);
  if (FAILED(hr)) {
    if (error) *error = "TryGetNextFrame failed: " + HresultText(static_cast<long>(hr));
    return false;
  }
  if (!frame) return true;
  ABI::Windows::Graphics::SizeInt32 frame_size{};
  if (FAILED(frame->get_ContentSize(&frame_size)) || frame_size.Width <= 0 ||
      frame_size.Height <= 0) {
    if (error) *error = "capture frame size is invalid";
    return false;
  }
  if (static_cast<UINT>(frame_size.Width) != width_ ||
      static_cast<UINT>(frame_size.Height) != height_) {
    if (error) *error = "capture size changed";
    return false;
  }
  ComPtr<WGD3::IDirect3DSurface> surface;
  hr = frame->get_Surface(&surface);
  if (FAILED(hr) || !surface) {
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
  if (FAILED(hr) || !source) {
    if (error) *error = "GetInterface(ID3D11Texture2D) failed";
    return false;
  }
  if (!copy_) {
    D3D11_TEXTURE2D_DESC desc{};
    source->GetDesc(&desc);
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    desc.CPUAccessFlags = 0;
    desc.MiscFlags = 0;
    ComPtr<ID3D11Device> device;
    context->GetDevice(&device);
    if (!device || FAILED(device->CreateTexture2D(&desc, nullptr, &copy_)) || !copy_) {
      if (error) *error = "CreateTexture2D(copy) failed";
      return false;
    }
  }
  context->CopyResource(copy_.Get(), source.Get());
  ++frame_count_;
  copy_.CopyTo(texture);  // 调用方持有独立引用，采集器继续复用纹理。
  *width = width_;
  *height = height_;
  if (updated) *updated = true;
  return true;
}

bool WallpaperFrameDownsampler::Capture(ID3D11Device* device, ID3D11DeviceContext* context,
                                        ID3D11Texture2D* texture, UINT max_width,
                                        UINT max_height, std::vector<uint8_t>* pixels,
                                        UINT* width, UINT* height, std::string* error) {
  if (!device || !context || !texture || !pixels || !width || !height) {
    if (error) *error = "invalid downsampler arguments";
    return false;
  }
  D3D11_TEXTURE2D_DESC desc{};
  texture->GetDesc(&desc);
  if (desc.Width == 0 || desc.Height == 0 || desc.Format != DXGI_FORMAT_B8G8R8A8_UNORM) {
    if (error) *error = "unsupported capture texture format";
    return false;
  }
  const UINT source_width = desc.Width;
  const UINT source_height = desc.Height;
  if (!staging_ || staging_width_ != source_width || staging_height_ != source_height) {
    D3D11_TEXTURE2D_DESC staging_desc = desc;
    staging_desc.Usage = D3D11_USAGE_STAGING;
    staging_desc.BindFlags = 0;
    staging_desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    staging_desc.MiscFlags = 0;
    staging_.Reset();
    if (FAILED(device->CreateTexture2D(&staging_desc, nullptr, &staging_)) || !staging_) {
      if (error) *error = "staging texture failed";
      return false;
    }
    staging_width_ = source_width;
    staging_height_ = source_height;
  }
  context->CopyResource(staging_.Get(), texture);
  D3D11_MAPPED_SUBRESOURCE mapped{};
  if (FAILED(context->Map(staging_.Get(), 0, D3D11_MAP_READ, 0, &mapped))) {
    if (error) *error = "Map staging texture failed";
    return false;
  }
  const UINT limit_w = std::max<UINT>(1, max_width);
  const UINT limit_h = std::max<UINT>(1, max_height);
  double scale = 1.0;
  if (source_width > limit_w) scale = std::min(scale, static_cast<double>(limit_w) / source_width);
  if (source_height > limit_h) {
    scale = std::min(scale, static_cast<double>(limit_h) / source_height);
  }
  const UINT out_w = std::max<UINT>(1, static_cast<UINT>(std::lround(source_width * scale)));
  const UINT out_h = std::max<UINT>(1, static_cast<UINT>(std::lround(source_height * scale)));
  pixels->resize(static_cast<size_t>(out_w) * out_h * 4);
  const auto* source_pixels = static_cast<const uint8_t*>(mapped.pData);
  for (UINT y = 0; y < out_h; ++y) {
    const UINT y0 = static_cast<UINT>(static_cast<uint64_t>(y) * source_height / out_h);
    const UINT y1 = std::max<UINT>(
        y0 + 1, static_cast<UINT>(static_cast<uint64_t>(y + 1) * source_height / out_h));
    for (UINT x = 0; x < out_w; ++x) {
      const UINT x0 = static_cast<UINT>(static_cast<uint64_t>(x) * source_width / out_w);
      const UINT x1 = std::max<UINT>(
          x0 + 1, static_cast<UINT>(static_cast<uint64_t>(x + 1) * source_width / out_w));
      uint32_t blue = 0, green = 0, red = 0, alpha = 0;
      uint32_t count = 0;
      for (UINT sy = y0; sy < y1; ++sy) {
        const uint8_t* row = source_pixels + static_cast<size_t>(sy) * mapped.RowPitch;
        for (UINT sx = x0; sx < x1; ++sx) {
          const uint8_t* pixel = row + static_cast<size_t>(sx) * 4;
          blue += pixel[0];
          green += pixel[1];
          red += pixel[2];
          alpha += pixel[3];
          ++count;
        }
      }
      if (count == 0) count = 1;
      uint8_t* target = pixels->data() + (static_cast<size_t>(y) * out_w + x) * 4;
      target[0] = static_cast<uint8_t>(blue / count);
      target[1] = static_cast<uint8_t>(green / count);
      target[2] = static_cast<uint8_t>(red / count);
      target[3] = static_cast<uint8_t>(alpha / count);
    }
  }
  context->Unmap(staging_.Get(), 0);
  *width = out_w;
  *height = out_h;
  return true;
}

uint64_t FrameFingerprint(std::span<const uint8_t> pixels, UINT width, UINT height,
                          UINT pitch) {
  if (pixels.empty() || width == 0 || height == 0 || pitch < width * 4) return 0;
  uint64_t hash = 1469598103934665603ull;
  const UINT grid_x = std::min<UINT>(32, width);
  const UINT grid_y = std::min<UINT>(32, height);
  for (UINT gy = 0; gy < grid_y; ++gy) {
    const UINT y = grid_y <= 1 ? 0 : gy * (height - 1) / (grid_y - 1);
    for (UINT gx = 0; gx < grid_x; ++gx) {
      const UINT x = grid_x <= 1 ? 0 : gx * (width - 1) / (grid_x - 1);
      const size_t index = static_cast<size_t>(y) * pitch + static_cast<size_t>(x) * 4;
      if (index + 2 >= pixels.size()) continue;
      hash ^= pixels[index];
      hash *= 1099511628211ull;
      hash ^= pixels[index + 1];
      hash *= 1099511628211ull;
      hash ^= pixels[index + 2];
      hash *= 1099511628211ull;
    }
  }
  return hash;
}

}  // namespace dw::gfx
