#include "support/test_harness.h"

#include <windows.h>
#include <d2d1.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <vector>

#include "common/path.h"
#include "common/strings.h"
#include "gfx/host_image_cache.h"
#include "gfx/liquid_glass.h"
#include "geometry/geometry.h"
#include "gfx/image_decode.h"
#include "gfx/render_device.h"
#include "gfx/surface.h"
#include "gfx/wallpaper.h"
#include "gfx/wallpaper_host.h"
#include "scene/scene.h"

using namespace dw;
using namespace test;

namespace {

// 把 BGRA 结果写成 32 位 BMP，供人工核对玻璃顺序与边缘；只在测试工作目录使用。
void SaveBgraBmp(const std::filesystem::path& path, const std::vector<uint8_t>& pixels,
                 UINT width, UINT height) {
  if (pixels.size() < static_cast<size_t>(width) * height * 4) return;
  const uint32_t image_size = width * height * 4;
  const uint32_t file_size = 54 + image_size;
  std::ofstream out(path, std::ios::binary);
  if (!out) return;
  uint8_t header[54] = {};
  header[0] = 'B';
  header[1] = 'M';
  std::memcpy(header + 2, &file_size, 4);
  header[10] = 54;
  header[14] = 40;
  std::memcpy(header + 18, &width, 4);
  std::memcpy(header + 22, &height, 4);
  header[26] = 1;
  header[28] = 32;
  std::memcpy(header + 34, &image_size, 4);
  out.write(reinterpret_cast<const char*>(header), sizeof(header));
  out.write(reinterpret_cast<const char*>(pixels.data()), pixels.size());
}

constexpr wchar_t kTestWindowClass[] = L"DesktopWidget.GfxTestWindow";

LRESULT CALLBACK TestWindowProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
  if (message == WM_NCHITTEST) return HTCLIENT;
  return DefWindowProcW(hwnd, message, wparam, lparam);
}

void RegisterTestWindow() {
  static bool registered = false;
  if (registered) return;
  WNDCLASSEXW window_class{};
  window_class.cbSize = sizeof(window_class);
  window_class.lpfnWndProc = TestWindowProc;
  window_class.hInstance = GetModuleHandleW(nullptr);
  window_class.lpszClassName = kTestWindowClass;
  RegisterClassExW(&window_class);
  registered = true;
}

HWND CreateTestWindow(bool layered, int width, int height) {
  RegisterTestWindow();
  DWORD ex_style = WS_EX_TOOLWINDOW;
  if (layered) ex_style |= WS_EX_LAYERED;
  else ex_style |= WS_EX_NOREDIRECTIONBITMAP;
  HWND hwnd = CreateWindowExW(ex_style, kTestWindowClass, L"", WS_POPUP, 0, 0, width,
                              height, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
  if (hwnd) ShowWindow(hwnd, SW_SHOWNOACTIVATE);
  return hwnd;
}

scene::Scene AlphaScene() {
  scene::Scene output;
  output.clear = scene::Color{0, 0, 0, 0};
  scene::Command rect;
  rect.op = scene::Op::kRoundRect;
  rect.x = 8;
  rect.y = 8;
  rect.width = 48;
  rect.height = 48;
  rect.radius = 8;
  rect.color = scene::Color{1.0f, 0.0f, 0.0f, 0.5f};
  output.commands.push_back(rect);
  return output;
}

uint8_t Channel(const std::vector<uint8_t>& pixels, UINT width, UINT x, UINT y, int channel) {
  const size_t offset = (static_cast<size_t>(y) * width + x) * 4;
  CHECK(offset + 3 < pixels.size());
  return pixels[offset + static_cast<size_t>(channel)];
}

}  // namespace

TEST_CASE(CompositionSurfacePremultipliedAlphaAndTransparentCorner) {
  CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  gfx::RenderDevice device;
  std::string error;
  CHECK(device.Initialize(&error));
  HWND hwnd = CreateTestWindow(false, 64, 64);
  CHECK(hwnd != nullptr);
  std::unique_ptr<gfx::Surface> surface;
  CHECK(device.CreateSurface(hwnd, true, 64, 64, 96.0f, &surface, &error));
  CHECK(surface->uses_composition());
  std::vector<uint8_t> pixels;
  UINT width = 0;
  UINT height = 0;
  CHECK(surface->DrawAndCapture(AlphaScene(), &pixels, &width, &height, &error));
  CHECK_EQ(width, 64u);
  CHECK_EQ(height, 64u);
  CHECK_EQ(static_cast<int>(Channel(pixels, width, 0, 0, 3)), 0);
  const int red = Channel(pixels, width, 32, 32, 2);
  const int green = Channel(pixels, width, 32, 32, 1);
  const int blue = Channel(pixels, width, 32, 32, 0);
  const int alpha = Channel(pixels, width, 32, 32, 3);
  CHECK_NEAR(alpha, 128, 4);
  CHECK_NEAR(red, 128, 4);
  CHECK_NEAR(green, 0, 4);
  CHECK_NEAR(blue, 0, 4);
  CHECK_EQ(surface->present_count() >= 1, true);
  surface.reset();
  device.Shutdown();
  DestroyWindow(hwnd);
  CoUninitialize();
}

TEST_CASE(CompositionSurfaceResizeAndZeroSize) {
  CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  gfx::RenderDevice device;
  std::string error;
  CHECK(device.Initialize(&error));
  HWND hwnd = CreateTestWindow(false, 64, 64);
  CHECK(hwnd != nullptr);
  std::unique_ptr<gfx::Surface> surface;
  CHECK(device.CreateSurface(hwnd, true, 64, 64, 96.0f, &surface, &error));
  CHECK(surface->Draw(AlphaScene(), &error));
  CHECK(surface->Resize(0, 0, 96.0f, &error));
  CHECK(surface->Resize(128, 96, 144.0f, &error));
  std::vector<uint8_t> pixels;
  UINT width = 0;
  UINT height = 0;
  CHECK(surface->DrawAndCapture(AlphaScene(), &pixels, &width, &height, &error));
  CHECK_EQ(width, 128u);
  CHECK_EQ(height, 96u);
  CHECK_EQ(static_cast<int>(Channel(pixels, width, 0, 0, 3)), 0);
  CHECK(Channel(pixels, width, 20, 20, 3) > 0);
  surface.reset();
  device.Shutdown();
  DestroyWindow(hwnd);
  CoUninitialize();
}

TEST_CASE(LayeredSurfacePremultipliedAlpha) {
  CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  gfx::RenderDevice device;
  std::string error;
  CHECK(device.Initialize(&error));
  HWND hwnd = CreateTestWindow(true, 64, 64);
  CHECK(hwnd != nullptr);
  std::unique_ptr<gfx::Surface> surface;
  CHECK(device.CreateSurface(hwnd, false, 64, 64, 96.0f, &surface, &error));
  CHECK(!surface->uses_composition());
  CHECK(surface->Draw(AlphaScene(), &error));
  std::vector<uint8_t> pixels;
  UINT width = 0;
  UINT height = 0;
  CHECK(surface->CaptureBgra(&pixels, &width, &height, &error));
  CHECK_EQ(width, 64u);
  CHECK_EQ(height, 64u);
  CHECK_EQ(static_cast<int>(Channel(pixels, width, 0, 0, 3)), 0);
  CHECK_NEAR(Channel(pixels, width, 32, 32, 3), 128, 4);
  CHECK_NEAR(Channel(pixels, width, 32, 32, 2), 128, 4);
  surface.reset();
  device.Shutdown();
  DestroyWindow(hwnd);
  CoUninitialize();
}

TEST_CASE(ImageDecodingRespectsAlphaAndAssetRoot) {
  CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  gfx::RenderDevice device;
  std::string error;
  CHECK(device.Initialize(&error));
  device.SetAssetRoot(SourceDir() / L"tests" / L"fixtures" / L"assets");
  HWND hwnd = CreateTestWindow(false, 64, 64);
  CHECK(hwnd != nullptr);
  std::unique_ptr<gfx::Surface> surface;
  CHECK(device.CreateSurface(hwnd, true, 64, 64, 96.0f, &surface, &error));
  scene::Scene scene_value;
  scene_value.clear = scene::Color{0, 0, 0, 0};
  scene::Command image;
  image.op = scene::Op::kImage;
  image.x = 0;
  image.y = 0;
  image.width = 16;
  image.height = 16;
  image.image = "pixel.png";
  image.opacity = 1.0;
  scene_value.commands.push_back(image);
  std::vector<uint8_t> pixels;
  UINT width = 0;
  UINT height = 0;
  CHECK(surface->DrawAndCapture(scene_value, &pixels, &width, &height, &error));
  CHECK_EQ(static_cast<int>(Channel(pixels, width, 4, 4, 2)), 255);
  CHECK_EQ(static_cast<int>(Channel(pixels, width, 4, 4, 3)), 255);
  CHECK_EQ(static_cast<int>(Channel(pixels, width, 12, 4, 3)), 0);
  surface.reset();
  device.Shutdown();
  DestroyWindow(hwnd);
  CoUninitialize();
}

// 功能：后台壁纸来源的 CPU 解码必须限制尺寸；超预算时降采样而不是无限分配。
TEST_CASE(BackgroundDecodeScalesWithinBudget) {
  CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  Microsoft::WRL::ComPtr<IWICImagingFactory> wic;
  CHECK(SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                  IID_PPV_ARGS(&wic))));
  const std::filesystem::path path =
      SourceDir() / L"tests" / L"fixtures" / L"assets" / L"pixel.png";
  gfx::DecodedPixels pixels;
  std::string error;
  CHECK(gfx::DecodeImageToBgra(wic.Get(), path, 8192, 64ull * 1024 * 1024, &pixels, &error));
  CHECK_EQ(pixels.width, 16u);
  CHECK_EQ(pixels.height, 16u);
  CHECK_EQ(pixels.pitch, 64u);
  CHECK_EQ(pixels.bgra.size(), static_cast<size_t>(pixels.pitch * 16));

  gfx::DecodedPixels scaled;
  CHECK(gfx::DecodeImageToBgraScaled(wic.Get(), path, 8, 64, &scaled, &error));
  CHECK_EQ(scaled.width, 8u);
  CHECK_EQ(scaled.height, 8u);
  CHECK_EQ(scaled.pitch, 32u);
  CHECK_EQ(scaled.bgra.size(), static_cast<size_t>(scaled.pitch * 8));

  // 预算充足时保持原始尺寸，不无条件缩小。
  gfx::DecodedPixels unchanged;
  CHECK(gfx::DecodeImageToBgraScaled(wic.Get(), path, 1024, 1024 * 1024, &unchanged, &error));
  CHECK_EQ(unchanged.width, 16u);
  // 先释放 WIC 接口再结束 COM，避免进程内服务器卸载后再 Release。
  wic.Reset();
  CoUninitialize();
}

// 功能：壁纸按来源内容键复用 GPU 位图；查询序号变化不重建，来源/设备变化才重建。
TEST_CASE(WallpaperCacheReusesContentKeyAndRebuildsOnChange) {
  CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  gfx::RenderDevice device;
  std::string error;
  CHECK(device.Initialize(&error));
  gfx::WallpaperBackdrop backdrop;
  backdrop.Initialize(&device);
  auto image = std::make_shared<gfx::WallpaperImage>();
  image->path = L"fake-wallpaper.png";
  image->width = 16;
  image->height = 16;
  image->pitch = 64;
  image->bgra.assign(64 * 16, 0);
  for (size_t i = 0; i + 3 < image->bgra.size(); i += 4) {
    image->bgra[i] = 255;  // BGRA: 纯蓝
    image->bgra[i + 3] = 255;
  }
  gfx::WallpaperMonitor monitor;
  monitor.rect = RECT{0, 0, 64, 64};
  monitor.dpi = 96;
  monitor.wallpaper = L"fake-wallpaper.png";
  monitor.position = 2;  // STRETCH
  monitor.key = L"content-a";
  gfx::WallpaperSource source;
  source.request_id = 1;
  source.ok = true;
  source.monitors.push_back(monitor);
  source.images.push_back(image);
  backdrop.SetSourceForTesting(source);
  CHECK(backdrop.Prepare());
  CHECK_EQ(backdrop.build_count(), static_cast<uint64_t>(1));
  CHECK(backdrop.available());
  CHECK_EQ(backdrop.resident_bytes(), static_cast<uint64_t>(64 * 64 * 4 * 2));

  // 相同内容键、不同查询序号：不重传、不重模糊。
  gfx::WallpaperSource repeated = source;
  repeated.request_id = 2;
  backdrop.SetSourceForTesting(repeated);
  // 查询序号变化不应重绘静态卡片，也不应重建纹理。
  CHECK(!backdrop.Prepare());
  CHECK_EQ(backdrop.build_count(), static_cast<uint64_t>(1));
  CHECK_EQ(backdrop.resident_bytes(), static_cast<uint64_t>(64 * 64 * 4 * 2));

  // 来源内容变化（监视器几何进入 key）：只构建新键。
  gfx::WallpaperSource changed = source;
  changed.request_id = 3;
  changed.monitors[0].rect = RECT{0, 0, 96, 96};
  changed.monitors[0].key = L"content-b";
  backdrop.SetSourceForTesting(changed);
  CHECK(backdrop.Prepare());
  CHECK_EQ(backdrop.build_count(), static_cast<uint64_t>(2));
  CHECK_EQ(backdrop.resident_bytes(), static_cast<uint64_t>(96 * 96 * 4 * 2));

  // 设备代次变化必须失效 GPU 位图并重建。
  CHECK(device.Rebuild(&error));
  backdrop.OnDeviceChanged();
  backdrop.SetSourceForTesting(changed);
  CHECK(backdrop.Prepare());
  CHECK_EQ(backdrop.build_count(), static_cast<uint64_t>(3));
  backdrop.Shutdown();
  device.Shutdown();
  CoUninitialize();
}

TEST_CASE(HostImageCacheDecodesOffThreadAndReusesResult) {
  gfx::HostImageCache cache;
  std::mutex mutex;
  std::condition_variable condition;
  bool done = false;
  std::string error;
  CHECK(cache.Start(
      [&] {
        std::lock_guard<std::mutex> lock(mutex);
        done = true;
        condition.notify_all();
      },
      &error));
  const std::filesystem::path file = SourceDir() / L"tests" / L"fixtures" / L"assets" / L"pixel.png";
  const std::string path = Utf16ToUtf8(file.wstring());
  cache.Request(path);
  {
    std::unique_lock<std::mutex> lock(mutex);
    CHECK(condition.wait_for(lock, std::chrono::seconds(3), [&] { return done; }));
  }
  const auto image = cache.Get(path);
  CHECK(image != nullptr);
  if (image) {
    CHECK(image->width > 0);
    CHECK(image->height > 0);
    CHECK(image->id > 0);
    CHECK(image->bgra.size() >= static_cast<size_t>(image->pitch) * image->height);
  }
  cache.Stop();
}

// 同一逻辑卡片在五种 DPI 下只转换一次。短边、曲率和绝对宽度分别约束。
TEST_CASE(GlassBandIsIndependentOfDpi) {
  for (float scale : {1.f, 1.25f, 1.5f, 1.75f, 2.f}) {
    CHECK(std::abs(gfx::GlassBandPx(126*scale, 26*scale, scale)/scale - 18.f) < .001f);
    CHECK(std::abs(gfx::GlassBandPx(260*scale, 26*scale, scale)/scale - 18.f) < .001f);
    CHECK(std::abs(gfx::GlassBandPx(60*scale,26*scale,scale)/scale-8.7f)<.001f);
    CHECK(gfx::GlassBandPx(800*scale, 90*scale, scale) == 18.f*scale);
    for (float dip : {16.f,18.f,20.f})
      CHECK_NEAR(gfx::GlassBandPx(260*scale,26*scale,scale,dip)/scale,dip,.001f);
  }
}

// 固定灰底验证小组件和菜单共用的边光。换底色时命中正确的材质缓存。
TEST_CASE(Build032MenuGlassDirections) {
  const HRESULT hr=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
  struct Scope {bool owns; ~Scope(){if(owns)CoUninitialize();}} scope{SUCCEEDED(hr)};
  gfx::RenderDevice device;
  std::string error;
  CHECK(device.Initialize(&error));
  gfx::LiquidGlassMaterial glass;
  CHECK(glass.Initialize(&device,&error));
  constexpr int n=200;
  std::vector<uint8_t> input(n*n*4,255);
  for(size_t k=0;k<input.size();k+=4)input[k]=input[k+1]=input[k+2]=100;
  gfx::LiquidGlassSource source;
  source.bgra=input.data(); source.bytes=input.size(); source.width=n; source.height=n;
  source.draw_width=n; source.draw_height=n; source.pitch=n*4; source.stamp=32;
  gfx::LiquidGlassPreset preset;
  for(float alpha:{0.f,.6f}){
    preset.fill={.1f,.1f,.1f,alpha};
    Microsoft::WRL::ComPtr<ID2D1Bitmap1> bitmap;
    CHECK(glass.BakeToBitmap({0,0,n,n},{0,0,n,n},96,n,n,26,source,preset,&bitmap,nullptr,&error));
    UINT w=0,h=0;
    std::vector<uint8_t> pixels;
    CHECK(glass.ReadbackBitmap(bitmap.Get(),&pixels,&w,&h,&error));
    CHECK(w==n && h==n);
    auto sample=[&](int x,int y){return int(pixels[(y*n+x)*4]);};
    const int center=sample(n/2,n/2);
    CHECK_NEAR(center,100*(1-alpha)+25.5*alpha,1);
    CHECK(sample(0,n/2)<center && sample(n-1,n/2)<center);
    CHECK(sample(n/2,0)>center && sample(n/2,n-1)>center);
    CHECK_NEAR(sample(5,5),center,1);
  }
  glass.Shutdown();
  device.Shutdown();
}

// 用合成网格和纯灰分别测试 UV 位移、外围采样、无色偏及圆角过渡，不改用户壁纸。
TEST_CASE(GlassOpticsStayOnBezierRim) {
  CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  gfx::RenderDevice device;
  std::string error;
  CHECK(device.Initialize(&error));
  gfx::LiquidGlassMaterial glass;
  CHECK(glass.Initialize(&device, &error));
  constexpr int n = 390, margin = 70, w = n + margin*2;
  std::vector<uint8_t> data(w*w*4, 255);
  for (int y=0; y<w; ++y) for (int x=0; x<w; ++x) {
    auto* px = &data[(y*w+x)*4];
    const bool line = x%19<2 || y%19<2;
    px[0] = line ? 245 : 40;
    px[1] = line ? 245 : static_cast<uint8_t>((x%32)*7);
    px[2] = line ? 245 : static_cast<uint8_t>(y/3);
  }
  gfx::LiquidGlassSource source;
  source.bgra=data.data(); source.bytes=data.size(); source.width=w; source.height=w;
  source.draw_width=w; source.draw_height=w; source.pitch=w*4; source.stamp=42;
  gfx::LiquidGlassPreset preset;
  preset.glare=0; preset.fresnel=0; preset.dispersion=0;
  auto render = [&](std::vector<uint8_t>& pixels) {
    Microsoft::WRL::ComPtr<ID2D1Bitmap1> bitmap;
    UINT width=0, height=0;
    return glass.BakeToBitmap({0,0,w,w}, {margin,margin,n+margin,n+margin},144,
        260,260,26,source,preset,&bitmap,nullptr,&error) &&
        glass.ReadbackBitmap(bitmap.Get(),&pixels,&width,&height,&error) &&
        width==n && height==n;
  };
  for (float sigma : {0.f, 1.5f, 5.f, 18.f}) {
    std::vector<uint8_t> base, lens;
    preset.blur=sigma; preset.refraction=0;
    CHECK(render(base));
    preset.refraction=20;
    CHECK(render(lens));
    if (base.size()!=n*n*4 || lens.size()!=base.size()) break;
    unsigned changed[4]{};
    const int band = static_cast<int>(std::ceil(gfx::GlassBandPx(n,39,1.5f)));
    int beyond_old_band=0;
    int center=0, zero=0;
    for (int y=0; y<n; ++y) for (int x=0; x<n; ++x) {
      const int k=(y*n+x)*4;
      if (sigma==0) zero=std::max(zero,std::abs(base[k]-data[((y+margin)*w+x+margin)*4]));
      const int diff=std::max(std::abs(lens[k]-base[k]),std::abs(lens[k+1]-base[k+1]));
      if (x>=39 && x<n-39 && y>=39 && y<n-39) center=std::max(center,diff);
      if (diff>1 && y>=39 && y<n-39) {
        if (x>=15 && x<band) ++beyond_old_band;
        if (x<band) ++changed[0];
        if (x>=n-band) ++changed[1];
        if (x>=band && x<n-band) center=std::max(center,diff);
      }
      if (diff>1 && x>=39 && x<n-39) {
        if (y<band) ++changed[2];
        if (y>=n-band) ++changed[3];
        if (y>=band && y<n-band) center=std::max(center,diff);
      }
    }
    CHECK(zero<=1);
    if (sigma==0) CHECK(beyond_old_band>100);
    CHECK(center==0);
    if (sigma<2) for (auto count : changed) CHECK(count>100);
    if (sigma==1.5f) {
      SaveBgraBmp(WorkDir()/L"grid-reference.bmp",base,n,n);
      SaveBgraBmp(WorkDir()/L"grid-glass.bmp",lens,n,n);
    }
  }
  // 背景坐标用两个独立通道编码。四个角在同一深度应连续跨过角平分线，
  // 且不能将远处条纹突然挤回边缘。另存一张彩带用于复核。
  for (int y=0;y<w;++y) for (int x=0;x<w;++x) {
    const int k=(y*w+x)*4;
    data[k]=static_cast<uint8_t>(std::clamp(std::min(x-margin,margin+n-1-x),0,255));
    data[k+1]=static_cast<uint8_t>(std::clamp(std::min(y-margin,margin+n-1-y),0,255));
    data[k+2]=0;
  }
  ++source.stamp;
  preset.blur=0;
  std::vector<uint8_t> coords;
  CHECK(render(coords));
  if (coords.size()==n*n*4) for(int c=0;c<4;++c) {
    auto at=[&](int x,int y,int ch) {
      return int(coords[((c&2?n-1-y:y)*n+(c&1?n-1-x:x))*4+ch]);
    };
    CHECK(at(11,11,0)>45 && at(11,11,1)>45);
    CHECK(std::abs(at(11,11,0)-at(11,11,1))<=1);
    for(int i=-3;i<3;++i) {
      const int a=at(11+i,11-i,0)-at(11+i,11-i,1);
      const int b=at(12+i,10-i,0)-at(12+i,10-i,1);
      CHECK(a<=b && b-a<6);
    }
    CHECK(std::abs(at(90,70,0)-90)<=1);
  }
  // 4×2 卡片。亮度随深度线性增加，四条边的倒影应先反向，再回到原始梯度。
  constexpr int h=189;
  for (int y=0;y<w;++y) for (int x=0;x<w;++x) {
    const int depth=std::min({x-margin,y-margin,margin+n-1-x,margin+h-1-y});
    const int k=(y*w+x)*4;
    data[k]=data[k+1]=data[k+2]=static_cast<uint8_t>(std::clamp(64+depth,0,255));
  }
  ++source.stamp;
  preset.blur=5;
  for (bool plain : {false,true}) {
    preset.plain=plain;
    Microsoft::WRL::ComPtr<ID2D1Bitmap1> bitmap;
    std::vector<uint8_t> ramp;
    UINT width=0,height=0;
    CHECK(glass.BakeToBitmap({0,0,w,w},{margin,margin,margin+n,margin+h},144,
        260,126,26,source,preset,&bitmap,nullptr,&error));
    CHECK(glass.ReadbackBitmap(bitmap.Get(),&ramp,&width,&height,&error));
    CHECK(width==n && height==h);
    if (ramp.size()!=n*h*4) break;
    for (int side=0;side<4;++side) {
      auto sample=[&](int d) {
        const int x=side==0 ? d : side==1 ? n-1-d : n/2;
        const int y=side==2 ? d : side==3 ? h-1-d : h/2;
        return int(ramp[(y*n+x)*4])-64;
      };
      if (plain) CHECK(sample(1)<sample(10));
      else CHECK(sample(1)>sample(10)+15);
      if (!plain) {
        // 同等深度变化在外沿跨过更多背景，倒影由内向外逐渐贴边。
        CHECK(sample(1)-sample(5) > sample(5)-sample(9));
        CHECK(sample(5)-sample(9) > sample(9)-sample(13));
        CHECK(sample(1)>47);
      }
      CHECK(std::abs(sample(28)-28)<=1);
      CHECK(std::abs(sample(35)-35)<=1);
    }
  }
  preset.plain=false;
  for (size_t k=0;k<data.size();k+=4) data[k]=data[k+1]=data[k+2]=100;
  ++source.stamp;
  preset.fresnel=.5f; preset.glare=.5f;
  std::vector<uint8_t> gray;
  CHECK(render(gray));
  int chroma=0, jump=0;
  if (gray.size()==n*n*4) {
    for (int y=0;y<n;++y) for (int x=0;x<n;++x) {
      const int k=(y*n+x)*4;
      chroma=std::max({chroma,std::abs(gray[k]-gray[k+1]),std::abs(gray[k]-gray[k+2])});
      if (x>=37 && x<=41 && y<14) jump=std::max(jump,std::abs(gray[k]-gray[k-4]));
    }
    CHECK(std::abs(gray[(n/2*n+n/2)*4]-100)<=1);
    CHECK(chroma==0);
    auto glow=[&](int y) { return int(gray[(y*n+n/2)*4])-100; };
    CHECK(glow(0)>glow(2) && glow(0)<55);
    CHECK(glow(2)>glow(5) && glow(5)>=0 && glow(8)==0);
    CHECK(glow(n-1)>glow(n-3) && glow(n-1)<55);
    CHECK(jump<=5);
    SaveBgraBmp(WorkDir()/L"neutral-glass.bmp",gray,n,n);
  }
  glass.Shutdown();
  device.Shutdown();
  CoUninitialize();
}

// 切换样张时比较真实 GPU 结果，返回文字图时应恢复相同内容。
TEST_CASE(GlassPreviewSwitchesSourceWithoutStaleTiles) {
  CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  gfx::RenderDevice device;
  std::string error;
  CHECK(device.Initialize(&error));
  gfx::WallpaperBackdrop backdrop;
  backdrop.Initialize(&device);
  gfx::GlassParams params;
  params.blur=1.f;
  Microsoft::WRL::ComPtr<ID2D1DeviceContext> dc;
  CHECK(SUCCEEDED(device.d2d_device()->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE,&dc)));
  auto read=[&](ID2D1Bitmap1* bitmap) {
    std::vector<uint8_t> result;
    if (!bitmap) return result;
    auto size=bitmap->GetPixelSize();
    auto props=D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_CPU_READ|D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
                                        bitmap->GetPixelFormat());
    Microsoft::WRL::ComPtr<ID2D1Bitmap1> copy;
    if (FAILED(dc->CreateBitmap(size,nullptr,0,props,&copy)) ||
        FAILED(copy->CopyFromBitmap(nullptr,bitmap,nullptr))) return result;
    D2D1_MAPPED_RECT map{};
    if(FAILED(copy->Map(D2D1_MAP_OPTIONS_READ,&map))) return result;
    for(UINT y=0;y<size.height;++y)
      result.insert(result.end(),map.bits+map.pitch*y,map.bits+map.pitch*y+size.width*4);
    copy->Unmap();
    return result;
  };
  using Sample=gfx::GlassPreviewPattern;
  std::vector<uint8_t> first,previous,prior_base;
  int index=0;
  for(auto pattern:{Sample::Text,Sample::Stripes,Sample::Diagonals,Sample::Text}) {
    gfx::GlassPreviewFrame sample;
    CHECK(backdrop.RenderGlassPreview(360,264,26,144,pattern,params,&sample,&error));
    CHECK(sample.backdrop && sample.pane);
    if(!sample.pane || !sample.backdrop) break;
    const auto pixels=read(sample.pane.Get());
    const auto base=read(sample.backdrop.Get());
    CHECK(pixels.size()==273*211*4 && pixels!=previous);
    CHECK(base.size()==360*264*4 && base!=prior_base);
    if(index==0) first=pixels;
    if(index==3) CHECK(first==pixels);
    SaveBgraBmp(WorkDir()/(L"preview-"+std::to_wstring(index)+L".bmp"),pixels,273,211);
    previous=pixels;
    prior_base=base;
    ++index;
  }
  gfx::GlassPreviewFrame narrow,wide;
  params.band_dip=16;
  CHECK(backdrop.RenderGlassPreview(360,264,26,144,Sample::Diagonals,params,&narrow,&error));
  params.band_dip=20;
  CHECK(backdrop.RenderGlassPreview(360,264,26,144,Sample::Diagonals,params,&wide,&error));
  CHECK(read(narrow.pane.Get())!=read(wide.pane.Get()));
  CHECK(narrow.backdrop==wide.backdrop);
  backdrop.Shutdown();
  dc.Reset();
  device.Shutdown();
  CoUninitialize();
}

TEST_CASE(GlassMaterialBlursBeforeOpticalRefractionAndAddsHighlight) {
  CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  gfx::RenderDevice device;
  std::string error;
  CHECK(device.Initialize(&error));
  gfx::WallpaperBackdrop backdrop;
  backdrop.Initialize(&device);
  auto image = std::make_shared<gfx::WallpaperImage>();
  image->path = L"glass-wallpaper.png";
  image->width = 64;
  image->height = 64;
  image->pitch = 64 * 4;
  image->bgra.assign(static_cast<size_t>(image->pitch) * image->height, 0);
  for (UINT y = 0; y < image->height; ++y) {
    for (UINT x = 0; x < image->width; ++x) {
      uint8_t* pixel = image->bgra.data() + y * image->pitch + x * 4;
      pixel[0] = static_cast<uint8_t>((x / 3 % 2) * 255);  // B
      pixel[1] = static_cast<uint8_t>(x * 2);        // G
      pixel[2] = static_cast<uint8_t>(x * 4);        // R
      pixel[3] = 255;
    }
  }
  gfx::WallpaperMonitor monitor;
  monitor.rect = RECT{0, 0, 64, 64};
  monitor.dpi = 96;
  monitor.wallpaper = L"glass-wallpaper.png";
  monitor.position = 2;
  monitor.key = L"glass-content";
  gfx::WallpaperSource source;
  source.request_id = 1;
  source.ok = true;
  source.monitors.push_back(monitor);
  source.images.push_back(image);
  backdrop.SetSourceForTesting(source);
  CHECK(backdrop.Prepare());
  HWND hwnd = CreateTestWindow(false, 64, 64);
  CHECK(hwnd != nullptr);
  std::unique_ptr<gfx::Surface> surface;
  CHECK(device.CreateSurface(hwnd, true, 64, 64, 96.0f, &surface, &error));
  gfx::WallpaperBackdrop::GlassParams params;
  const auto render_glass = [&](float dispersion, std::vector<uint8_t>* output, UINT* width_out,
                                UINT* height_out, std::string* render_error) {
    gfx::WallpaperBackdrop::GlassParams local = params;
    local.dispersion = dispersion;
    return surface->DrawCallbackAndCapture(
        [&](ID2D1RenderTarget* target, std::string* draw_error) {
          return backdrop.DrawGlass(target, RECT{0, 0, 64, 64}, 96.0f, 64.0f, 64.0f, 12.0f,
                                    local, draw_error);
        },
        output, width_out, height_out, render_error);
  };
  std::vector<uint8_t> pixels;
  UINT width = 0;
  UINT height = 0;
  // 先关闭光学参数建立同位置对照；原生路径应在高斯之后做光学着色。
  params.refraction = 0;
  params.tint = 0;
  params.highlight = 0;
  params.fresnel = 0;
  params.glare = 0;
  params.blur = 0;
  const bool drawn = render_glass(0.0f, &pixels, &width, &height, &error);
  CHECK(drawn);
  CHECK(backdrop.glass_supported());
  CHECK(backdrop.glass_native_used());
  CHECK_EQ(std::string(backdrop.glass_backend()), std::string("d2d-effect"));
  CHECK_EQ(width, 64u);
  CHECK_EQ(height, 64u);
  bool has_visible = false;
  for (size_t i = 0; i + 3 < pixels.size(); i += 4) {
    if (pixels[i + 3] != 0) has_visible = true;
  }
  CHECK(has_visible);
  SaveBgraBmp(WorkDir() / L"glass-base.bmp", pixels, width, height);
  std::vector<uint8_t> softened;
  params.blur = 6;
  CHECK(render_glass(0.0f, &softened, &width, &height, &error));
  size_t blur_diff = 0;
  for (size_t i = 0; i + 3 < softened.size() && i + 3 < pixels.size(); i += 4) {
    if (std::abs(static_cast<int>(softened[i]) - static_cast<int>(pixels[i])) > 2) ++blur_diff;
  }
  CHECK(blur_diff > 20);

  params.blur = 0;
  params.refraction = 10;
  std::vector<uint8_t> refracted;
  CHECK(render_glass(0.0f, &refracted, &width, &height, &error));
  SaveBgraBmp(WorkDir() / L"glass-refracted.bmp", refracted, width, height);
  size_t refraction_diff = 0;
  for (size_t i = 0; i < pixels.size() && i < refracted.size(); ++i) {
    if (pixels[i] != refracted[i]) ++refraction_diff;
  }
  CHECK(refraction_diff > 0);

  params.highlight = 1;
  params.glare = 1;
  params.fresnel = 1;
  std::vector<uint8_t> lit;
  CHECK(render_glass(0.0f, &lit, &width, &height, &error));
  SaveBgraBmp(WorkDir() / L"glass-lit.bmp", lit, width, height);
  int highlight_diff = 0;
  for (size_t i = 0; i < refracted.size() && i < lit.size(); ++i) {
    highlight_diff = std::max(highlight_diff,
                              std::abs(static_cast<int>(lit[i]) - static_cast<int>(refracted[i])));
  }
  CHECK(highlight_diff > 2);

  params.highlight = 0;
  params.glare = 0;
  params.fresnel = 0;
  std::vector<uint8_t> dispersed;
  UINT dispersed_width = 0;
  UINT dispersed_height = 0;
  CHECK(render_glass(48.0f, &dispersed, &dispersed_width, &dispersed_height, &error));
  CHECK_EQ(dispersed.size(), refracted.size());
  surface.reset();
  DestroyWindow(hwnd);
  backdrop.Shutdown();
  device.Shutdown();
  CoUninitialize();
}

TEST_CASE(ImageContainPreservesAspectAndCenters) {
  CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  gfx::RenderDevice device;
  std::string error;
  CHECK(device.Initialize(&error));
  device.SetAssetRoot(SourceDir() / L"tests" / L"fixtures" / L"assets");
  HWND hwnd = CreateTestWindow(false, 64, 64);
  CHECK(hwnd != nullptr);
  std::unique_ptr<gfx::Surface> surface;
  CHECK(device.CreateSurface(hwnd, true, 64, 64, 96.0f, &surface, &error));
  scene::Scene scene_value;
  scene_value.clear = scene::Color{0, 0, 0, 0};
  scene::Command image;
  image.op = scene::Op::kImage;
  image.x = 0;
  image.y = 0;
  image.width = 32;
  image.height = 16;
  image.image = "pixel.png";
  image.fit = "contain";
  scene_value.commands.push_back(image);
  std::vector<uint8_t> pixels;
  UINT width = 0;
  UINT height = 0;
  CHECK(surface->DrawAndCapture(scene_value, &pixels, &width, &height, &error));
  // A 16x16 source in a 32x16 box becomes 16x16 centered at x=8..24.
  CHECK_EQ(static_cast<int>(Channel(pixels, width, 2, 8, 3)), 0);
  CHECK_EQ(static_cast<int>(Channel(pixels, width, 29, 8, 3)), 0);
  CHECK_EQ(static_cast<int>(Channel(pixels, width, 12, 8, 3)), 255);
  surface.reset();
  device.Shutdown();
  DestroyWindow(hwnd);
  CoUninitialize();
}

TEST_CASE(SurfaceCreateDestroyStressStaysBounded) {
  CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  gfx::RenderDevice device;
  std::string error;
  CHECK(device.Initialize(&error));
  HWND hwnd = CreateTestWindow(false, 64, 64);
  CHECK(hwnd != nullptr);
  const DWORD gdi_before = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
  const DWORD user_before = GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS);
  for (int i = 0; i < 100; ++i) {
    std::unique_ptr<gfx::Surface> surface;
    CHECK(device.CreateSurface(hwnd, true, 64, 64, 96.0f, &surface, &error));
    if (i % 10 == 0) CHECK(surface->Draw(AlphaScene(), &error));
    CHECK(surface->Resize(80, 48, 96.0f, &error));
    surface.reset();
  }
  const DWORD gdi_after = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
  const DWORD user_after = GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS);
  CHECK(gdi_after <= gdi_before + 80);
  CHECK(user_after <= user_before + 20);
  device.Shutdown();
  DestroyWindow(hwnd);
  CoUninitialize();
}

TEST_CASE(TextRenderingProducesVisiblePixels) {  CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  gfx::RenderDevice device;
  std::string error;
  CHECK(device.Initialize(&error));
  HWND hwnd = CreateTestWindow(false, 200, 60);
  CHECK(hwnd != nullptr);
  std::unique_ptr<gfx::Surface> surface;
  CHECK(device.CreateSurface(hwnd, true, 200, 60, 96.0f, &surface, &error));
  scene::Scene scene_value;
  scene_value.clear = scene::Color{0, 0, 0, 0};
  scene::Command text;
  text.op = scene::Op::kText;
  text.x = 4;
  text.y = 4;
  text.width = 192;
  text.height = 52;
  text.text = "Hello 0.0.0";
  text.font_family = "Segoe UI";
  text.font_size = 24;
  text.font_weight = 600;
  text.align = "center";
  text.color = scene::Color{1, 1, 1, 1};
  scene_value.commands.push_back(text);
  std::vector<uint8_t> pixels;
  UINT width = 0;
  UINT height = 0;
  CHECK(surface->DrawAndCapture(scene_value, &pixels, &width, &height, &error));
  size_t opaque = 0;
  for (size_t i = 3; i < pixels.size(); i += 4) {
    if (pixels[i] > 8) ++opaque;
  }
  CHECK(opaque > 50);
  surface.reset();
  device.Shutdown();
  DestroyWindow(hwnd);
  CoUninitialize();
}

TEST_CASE(ControlledDeviceDomainRebuildRestoresRendering) {
  CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  gfx::RenderDevice device;
  std::string error;
  CHECK(device.Initialize(&error));
  CHECK_EQ(device.generation(), static_cast<uint64_t>(1));
  HWND hwnd = CreateTestWindow(false, 64, 64);
  CHECK(hwnd != nullptr);
  std::unique_ptr<gfx::Surface> surface;
  CHECK(device.CreateSurface(hwnd, true, 64, 64, 96.0f, &surface, &error));
  CHECK(surface->Draw(AlphaScene(), &error));
  surface.reset();
  CHECK(device.Rebuild(&error));
  CHECK_EQ(device.generation(), static_cast<uint64_t>(2));
  CHECK(device.CreateSurface(hwnd, true, 64, 64, 96.0f, &surface, &error));
  std::vector<uint8_t> pixels;
  UINT width = 0;
  UINT height = 0;
  CHECK(surface->DrawAndCapture(AlphaScene(), &pixels, &width, &height, &error));
  CHECK_NEAR(Channel(pixels, width, 32, 32, 3), 128, 4);
  surface.reset();
  device.Shutdown();
  DestroyWindow(hwnd);
  CoUninitialize();
}

TEST_CASE(WallpaperFrameFingerprintDetectsContentChange) {
  std::vector<uint8_t> first(64 * 64 * 4, 0);
  for (size_t index = 0; index < first.size(); index += 4) {
    first[index] = static_cast<uint8_t>((index / 4) * 3);
  }
  const uint64_t baseline = gfx::FrameFingerprint(first, 64, 64, 64 * 4);
  CHECK(baseline != 0);
  CHECK_EQ(baseline, gfx::FrameFingerprint(first, 64, 64, 64 * 4));
  std::vector<uint8_t> second = first;
  second[0] = static_cast<uint8_t>(second[0] + 200);
  CHECK(gfx::FrameFingerprint(second, 64, 64, 64 * 4) != baseline);
  // 空帧或非法 pitch 返回 0，调用方据此跳过重复帧比较。
  CHECK_EQ(gfx::FrameFingerprint({}, 0, 0, 0), static_cast<uint64_t>(0));
  CHECK_EQ(gfx::FrameFingerprint(first, 64, 64, 4), static_cast<uint64_t>(0));
}

TEST_CASE(LiveWallpaperInjectedFramesFeedGlassSampling) {
  CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  gfx::RenderDevice device;
  std::string error;
  CHECK(device.Initialize(&error));
  gfx::WallpaperBackdrop backdrop;
  backdrop.Initialize(&device);
  auto image = std::make_shared<gfx::WallpaperImage>();
  image->path = L"live-static.png";
  image->width = 64;
  image->height = 64;
  image->pitch = 64 * 4;
  image->bgra.assign(static_cast<size_t>(image->pitch) * image->height, 90);
  for (size_t index = 3; index < image->bgra.size(); index += 4) image->bgra[index] = 255;
  gfx::WallpaperMonitor monitor;
  monitor.rect = RECT{0, 0, 64, 64};
  monitor.dpi = 96;
  monitor.wallpaper = L"live-static.png";
  monitor.position = 2;
  monitor.key = L"live-test";
  gfx::WallpaperSource source;
  source.request_id = 1;
  source.ok = true;
  source.monitors.push_back(monitor);
  source.images.push_back(image);
  backdrop.SetSourceForTesting(std::move(source));
  CHECK(backdrop.Prepare());
  HWND hwnd = CreateTestWindow(false, 64, 64);
  CHECK(hwnd != nullptr);
  std::unique_ptr<gfx::Surface> surface;
  CHECK(device.CreateSurface(hwnd, true, 64, 64, 96.0f, &surface, &error));
  gfx::WallpaperBackdrop::GlassParams params;
  const auto render = [&](std::vector<uint8_t>* output, bool plain = false) {
    UINT width = 0;
    UINT height = 0;
    return surface->DrawCallbackAndCapture(
        [&](ID2D1RenderTarget* target, std::string* draw_error) {
          if (plain) return backdrop.Draw(target, RECT{0, 0, 64, 64}, 96.0f, draw_error);
          return backdrop.DrawGlass(target, RECT{0, 0, 64, 64}, 96.0f, 64.0f, 64.0f, 12.0f,
                                    params, draw_error);
        },
        output, &width, &height, &error);
  };
  const auto average_luma = [](const std::vector<uint8_t>& pixels) {
    double sum = 0.0;
    size_t count = 0;
    for (size_t index = 0; index + 3 < pixels.size(); index += 4) {
      sum += pixels[index] * 0.114 + pixels[index + 1] * 0.587 + pixels[index + 2] * 0.299;
      ++count;
    }
    return count == 0 ? 0.0 : sum / static_cast<double>(count);
  };
  std::vector<uint8_t> dark(static_cast<size_t>(64) * 64 * 4, 0);
  CHECK(backdrop.InjectLiveFrameForTesting(dark, 64, 64));
  std::vector<uint8_t> dark_pixels;
  CHECK(render(&dark_pixels));
  const double dark_luma = average_luma(dark_pixels);
  auto initial_target=backdrop.PrepareGlass(RECT{0,0,64,64},96.f,12.f,params,&error);
  CHECK(initial_target!=nullptr);
  std::vector<uint8_t> bright(static_cast<size_t>(64) * 64 * 4, 255);
  CHECK(backdrop.InjectLiveFrameForTesting(bright, 64, 64));
  std::vector<uint8_t> bright_pixels;
  CHECK(render(&bright_pixels));
  const double bright_luma = average_luma(bright_pixels);
  auto updated_target=backdrop.PrepareGlass(RECT{0,0,64,64},96.f,12.f,params,&error);
  CHECK(updated_target!=nullptr);
  CHECK(initial_target.Get()!=updated_target.Get());
  // 再注入一帧，验证双缓冲确实复用第一个目标，第二个目标仍可供合成。
  CHECK(backdrop.InjectLiveFrameForTesting(bright, 64, 64));
  auto third_target=backdrop.PrepareGlass(RECT{0,0,64,64},96.f,12.f,params,&error);
  CHECK(third_target.Get()==initial_target.Get());
  // 注入帧变化必须改变玻璃采样结果，否则说明动态帧没有进入材质。
  CHECK(bright_luma > dark_luma + 40.0);
  CHECK(render(&bright_pixels, true));
  CHECK(backdrop.InjectLiveFrameForTesting(dark, 64, 64));
  CHECK(render(&dark_pixels, true));
  CHECK(average_luma(bright_pixels) > average_luma(dark_pixels) + 40.0);
  CHECK(backdrop.live_active());
  // 低分辨率兼容帧左右亮度相反，检验源框坐标与 GPU 放大路径。
  std::vector<uint8_t> halves(32*32*4,255);
  for (int y=0;y<32;++y) for (int x=0;x<16;++x)
    for (int c=0;c<3;++c) halves[(y*32+x)*4+c]=0;
  CHECK(backdrop.InjectLiveFrameForTesting(halves,32,32));
  auto half_luma=[&](LONG x) {
    UINT width=0,height=0;
    std::vector<uint8_t> output;
    const bool ok=surface->DrawCallbackAndCapture(
        [&](ID2D1RenderTarget* target,std::string* failure) {
          target->Clear(D2D1::ColorF(0,0,0,0));
          return backdrop.DrawGlass(target,RECT{x,0,x+32,64},96,32,64,6,params,failure);
        },&output,&width,&height,&error);
    if (!ok) return -1.;
    // 仅统计卡片内部，排除交换链中未绘制的右半区和透明圆角。
    double sum=0;
    for (UINT y=8;y<56;++y) for (UINT col=8;col<24;++col)
      sum+=output[(y*width+col)*4+1];
    return sum/(48*16);
  };
  const auto left=half_luma(0),right=half_luma(32);
  std::printf("GPU crop left=%.2f right=%.2f %s\n",left,right,error.c_str());
  CHECK(left>=0 && right>left+20);
  surface.reset();
  DestroyWindow(hwnd);
  backdrop.Shutdown();
  device.Shutdown();
  CoUninitialize();
}

TEST_CASE(WidgetMaskClipsOpaqueForegroundAtFractionalDpi) {
  CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  gfx::RenderDevice device;
  std::string error;
  CHECK(device.Initialize(&error));
  HWND hwnd = CreateTestWindow(true, 96, 96);
  CHECK(hwnd != nullptr);
  std::unique_ptr<gfx::Surface> surface;
  CHECK(device.CreateSurface(hwnd, false, 96, 96, 144.0f, &surface, &error));
  scene::Scene foreground;
  scene::Command panel;
  panel.op = scene::Op::kRect;
  panel.width = 64;
  panel.height = 64;
  foreground.commands.push_back(panel);
  CHECK(surface->DrawWithMaskedBackground(
      [](ID2D1RenderTarget*, std::string*) { return true; }, foreground, 64, 64, 26, &error));
  std::vector<uint8_t> bgra;
  UINT width = 0;
  UINT height = 0;
  CHECK(surface->CaptureBgra(&bgra, &width, &height, &error));
  CHECK_EQ(bgra[3], static_cast<uint8_t>(0));
  CHECK_EQ(bgra[(width * (height / 2) + width / 2) * 4 + 3], static_cast<uint8_t>(255));
  int partial[4]{};
  for (UINT y = 0; y < height; ++y) {
    for (UINT x = 0; x < width; ++x) {
      const auto pixel = (y * width + x) * 4;
      const auto alpha = bgra[pixel + 3];
      if (alpha > 0 && alpha < 255) {
        ++partial[(x >= width / 2 ? 1 : 0) + (y >= height / 2 ? 2 : 0)];
      }
      CHECK(bgra[pixel] <= alpha && bgra[pixel + 1] <= alpha && bgra[pixel + 2] <= alpha);
    }
  }
  for (int count : partial) CHECK(count >= 4);
  foreground.commands.front().color = {.5,.5,.5,1};
  // 内容绘制完毕后不应再额外覆盖白色轮廓。
  CHECK(surface->DrawWithMaskedBackground(
      [](ID2D1RenderTarget*, std::string*) { return true; }, foreground, 64,64,26,&error));
  CHECK(surface->CaptureBgra(&bgra,&width,&height,&error));
  auto green = [&](UINT x, UINT y) { return bgra[4*(y*width+x)+1]; };
  CHECK(std::abs(green(width/2,0)-128)<=1 && std::abs(green(width/2,height-1)-128)<=1);
  CHECK(std::abs(green(0,height/2)-128)<=1 && std::abs(green(width-1,height/2)-128)<=1);
  CHECK(bgra[3]==0);
  surface.reset();
  DestroyWindow(hwnd);
  device.Shutdown();
  CoUninitialize();
}
