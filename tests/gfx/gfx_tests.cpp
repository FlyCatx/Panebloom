#include "support/test_harness.h"

#include <windows.h>
#include <d2d1.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <chrono>
#include <cmath>
#include <condition_variable>
#include <filesystem>
#include <mutex>
#include <string>
#include <vector>

#include "common/path.h"
#include "common/strings.h"
#include "gfx/host_image_cache.h"
#include "gfx/image_decode.h"
#include "gfx/render_device.h"
#include "gfx/surface.h"
#include "gfx/wallpaper.h"
#include "scene/scene.h"

using namespace dw;
using namespace test;

namespace {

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
  CHECK_EQ(backdrop.resident_bytes(), static_cast<uint64_t>(64 * 64 * 4));

  // 相同内容键、不同查询序号：不重传、不重模糊。
  gfx::WallpaperSource repeated = source;
  repeated.request_id = 2;
  backdrop.SetSourceForTesting(repeated);
  backdrop.Prepare();
  // 状态可从 pending 回到 active，但不得产生新的上传/模糊/编码。
  CHECK_EQ(backdrop.build_count(), static_cast<uint64_t>(1));
  CHECK_EQ(backdrop.resident_bytes(), static_cast<uint64_t>(64 * 64 * 4));

  // 来源内容变化（监视器几何进入 key）：只构建新键。
  gfx::WallpaperSource changed = source;
  changed.request_id = 3;
  changed.monitors[0].rect = RECT{0, 0, 96, 96};
  changed.monitors[0].key = L"content-b";
  backdrop.SetSourceForTesting(changed);
  CHECK(backdrop.Prepare());
  CHECK_EQ(backdrop.build_count(), static_cast<uint64_t>(2));
  CHECK_EQ(backdrop.resident_bytes(), static_cast<uint64_t>(96 * 96 * 4));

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

TEST_CASE(GlassMaterialRunsGpuPathAndProducesPixels) {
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
      pixel[0] = static_cast<uint8_t>(255 - x * 4);  // B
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
  const bool drawn = render_glass(0.0f, &pixels, &width, &height, &error);
  CHECK(drawn);
  CHECK(backdrop.glass_supported());
  CHECK_EQ(width, 64u);
  CHECK_EQ(height, 64u);
  bool has_visible = false;
  for (size_t i = 0; i + 3 < pixels.size(); i += 4) {
    if (pixels[i + 3] != 0) has_visible = true;
  }
  CHECK(has_visible);
  std::vector<uint8_t> dispersed;
  UINT dispersed_width = 0;
  UINT dispersed_height = 0;
  CHECK(render_glass(4.0f, &dispersed, &dispersed_width, &dispersed_height, &error));
  CHECK_EQ(dispersed.size(), pixels.size());
  size_t differing_bytes = 0;
  for (size_t i = 0; i < pixels.size() && i < dispersed.size(); ++i) {
    if (pixels[i] != dispersed[i]) ++differing_bytes;
  }
  CHECK(differing_bytes > 0);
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
