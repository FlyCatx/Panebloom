#include "support/test_harness.h"

#include <windows.h>
#include <d2d1.h>

#include <cmath>
#include <vector>

#include "common/path.h"
#include "gfx/render_device.h"
#include "gfx/surface.h"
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
