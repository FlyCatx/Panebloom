#include "support/test_harness.h"

#include <d2d1.h>
#include <d2d1helper.h>
#include <wrl/client.h>

#include <cmath>
#include <limits>
#include <string>

#include <oleauto.h>

#include "gfx/image_asset.h"
#include "ui/accessibility.h"
#include "ui/canvas.h"
#include <wincodec.h>
#include "ui/chrome.h"
#include "ui/geometry.h"
#include "ui/theme.h"
#include "ui/tokens.h"
#include "ui/ui_standard.h"
#include "ui/types.h"

using namespace dw;
using namespace test;

// 功能：用离屏软件目标检查窗口外壳与编辑器画布的嵌套裁剪，避免依赖截图肉眼判断。
TEST_CASE(NestedRoundClipsFinishDraw) {
  const HRESULT initialized = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  struct ComScope { bool owns; ~ComScope() { if (owns) CoUninitialize(); } } scope{SUCCEEDED(initialized)};
  Microsoft::WRL::ComPtr<IWICImagingFactory> wic;
  CHECK(SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                  IID_PPV_ARGS(&wic))));
  Microsoft::WRL::ComPtr<IWICBitmap> bitmap;
  CHECK(SUCCEEDED(wic->CreateBitmap(128, 128, GUID_WICPixelFormat32bppPBGRA,
                                   WICBitmapCacheOnLoad, &bitmap)));
  Microsoft::WRL::ComPtr<ID2D1Factory> factory;
  CHECK(SUCCEEDED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, factory.GetAddressOf())));
  Microsoft::WRL::ComPtr<ID2D1RenderTarget> target;
  CHECK(SUCCEEDED(factory->CreateWicBitmapRenderTarget(bitmap.Get(),
      D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE), &target)));
  const auto tokens = ui::Tokens::Defaults();
  ui::Canvas canvas(target.Get(), nullptr, tokens);
  target->BeginDraw();
  canvas.Clear({0, 0, 0, 0});
  canvas.PushRoundClip({0, 0, 128, 128}, 12);
  canvas.PushRoundClip({20, 20, 100, 100}, 10);
  canvas.FillRect({0, 0, 128, 128}, {1, 0, 0, 1});
  canvas.PopRoundClip();
  canvas.PushRoundClip({20, 20, 20, 20}, 10);
  canvas.FillRect({0, 0, 128, 128}, {0, 0, 1, 1});
  canvas.PopRoundClip();
  canvas.FillRect({105, 60, 115, 70}, {0, 1, 0, 1});
  canvas.PopRoundClip();
  CHECK(SUCCEEDED(target->EndDraw()));
  WICRect lock_rect{0, 0, 128, 128};
  Microsoft::WRL::ComPtr<IWICBitmapLock> locked;
  CHECK(SUCCEEDED(bitmap->Lock(&lock_rect, WICBitmapLockRead, &locked)));
  UINT stride = 0, length = 0;
  BYTE* pixels = nullptr;
  CHECK(SUCCEEDED(locked->GetStride(&stride)));
  CHECK(SUCCEEDED(locked->GetDataPointer(&length, &pixels)));
  CHECK(length >= stride * 128);
  CHECK(pixels[60 * stride + 60 * 4 + 2] == 255);
  CHECK(pixels[65 * stride + 110 * 4 + 1] == 255);
  CHECK(pixels[0 * stride + 0 * 4 + 3] == 0);
}

namespace {

Microsoft::WRL::ComPtr<ID2D1Factory> CreateFactory() {
  Microsoft::WRL::ComPtr<ID2D1Factory> factory;
  if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, factory.GetAddressOf()))) {
    throw Failure("D2D factory creation failed");
  }
  return factory;
}

D2D1_RECT_F BoundsOf(ID2D1PathGeometry* geometry) {
  D2D1_RECT_F bounds{};
  if (FAILED(geometry->GetBounds(D2D1::IdentityMatrix(), &bounds))) {
    throw Failure("path bounds query failed");
  }
  return bounds;
}

class FakeAccessibleHost final : public ui::AccessibleHost {
 public:
  int invoked = 0;
  int focused = 0;

  int AccessibleChildCount() const override { return 2; }
  bool AccessibleChild(int index, ui::AccessibleNode* node) const override {
    if (!node || index < 0 || index > 1) return false;
    *node = ui::AccessibleNode{};
    node->child_id = index + 1;
    node->action_id = 40 + index;
    node->name = index == 0 ? L"主按钮" : L"设置";
    node->role = index == 0 ? L"button" : L"checkbox";
    node->value = index == 0 ? L"" : L"on";
    node->rect = ui::RectF{10.0f, 10.0f, 110.0f, 40.0f};
    node->focused = index == 1;
    node->selected = index == 1;
    node->disabled = false;
    return true;
  }
  bool AccessibleHitTest(float, float, int*) const override { return false; }
  void AccessibleInvoke(int action_id) override {
    if (action_id == 40) ++invoked;
  }
  void AccessibleFocus(int action_id) override { focused = action_id; }
  std::wstring AccessibleWindowName() const override { return L"测试窗口"; }
  HWND AccessibleHwnd() const override { return nullptr; }
};

}  // namespace

TEST_CASE(AccessibleProviderExposesNamesRolesStatesAndActions) {
  FakeAccessibleHost host;
  Microsoft::WRL::ComPtr<IAccessible> accessible;
  CHECK(SUCCEEDED(ui::CreateAccessible(&host, &accessible)));
  long count = 0;
  CHECK(SUCCEEDED(accessible->get_accChildCount(&count)));
  CHECK_EQ(count, 2L);
  VARIANT child{};
  VariantInit(&child);
  child.vt = VT_I4;
  child.lVal = 1;
  BSTR name = nullptr;
  CHECK(SUCCEEDED(accessible->get_accName(child, &name)));
  CHECK(std::wstring(name ? name : L"") == std::wstring(L"主按钮"));
  SysFreeString(name);
  VARIANT role{};
  CHECK(SUCCEEDED(accessible->get_accRole(child, &role)));
  CHECK_EQ(role.vt, static_cast<USHORT>(VT_I4));
  CHECK_EQ(role.lVal, static_cast<long>(ROLE_SYSTEM_PUSHBUTTON));
  child.lVal = 2;
  VARIANT state{};
  CHECK(SUCCEEDED(accessible->get_accState(child, &state)));
  CHECK((state.lVal & STATE_SYSTEM_FOCUSED) != 0);
  CHECK((state.lVal & STATE_SYSTEM_SELECTED) != 0);
  CHECK(SUCCEEDED(accessible->accDoDefaultAction(child)));
  // 第二个节点没有默认动作，provider 仍会调用宿主；这里只验证第一个动作。
  child.lVal = 1;
  CHECK(SUCCEEDED(accessible->accDoDefaultAction(child)));
  CHECK_EQ(host.invoked, 1);
  child.lVal = 2;
  CHECK(SUCCEEDED(accessible->accSelect(SELFLAG_TAKEFOCUS, child)));
  CHECK_EQ(host.focused, 41);
}

// 功能：图片后台解码、失败状态、target 上传与 Canvas 只读绘制；绘制不再读文件。
TEST_CASE(ImageAssetServiceDecodesOffThreadAndCanvasDrawsBitmap) {
  const HRESULT initialized = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  struct ComScope { bool owns; ~ComScope() { if (owns) CoUninitialize(); } } scope{
      SUCCEEDED(initialized)};
  gfx::ImageAssetService service;
  service.Start();
  auto asset = service.Request(SourceDir() / L"tests" / L"fixtures" / L"assets" / L"pixel.png",
                               2048);
  for (int i = 0; i < 200 && asset->status() == gfx::ImageAssetState::kPending; ++i) {
    Sleep(10);
  }
  CHECK(asset->status() == gfx::ImageAssetState::kReady);
  CHECK_EQ(asset->pixels.width, 16u);
  CHECK_EQ(asset->pixels.height, 16u);

  auto missing = service.Request(
      SourceDir() / L"tests" / L"fixtures" / L"assets" / L"missing.png", 2048);
  for (int i = 0; i < 200 && missing->status() == gfx::ImageAssetState::kPending; ++i) {
    Sleep(10);
  }
  CHECK(missing->status() == gfx::ImageAssetState::kError);
  CHECK(!missing->error.empty());

  Microsoft::WRL::ComPtr<IWICImagingFactory> wic;
  CHECK(SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                  IID_PPV_ARGS(&wic))));
  Microsoft::WRL::ComPtr<IWICBitmap> bitmap;
  CHECK(SUCCEEDED(wic->CreateBitmap(64, 64, GUID_WICPixelFormat32bppPBGRA,
                                   WICBitmapCacheOnLoad, &bitmap)));
  Microsoft::WRL::ComPtr<ID2D1Factory> factory;
  CHECK(SUCCEEDED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED,
                                    factory.GetAddressOf())));
  Microsoft::WRL::ComPtr<ID2D1RenderTarget> target;
  CHECK(SUCCEEDED(factory->CreateWicBitmapRenderTarget(
      bitmap.Get(), D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE), &target)));
  std::string error;
  auto uploaded = service.AcquireBitmap(asset, target.Get(), &error);
  CHECK(uploaded != nullptr);
  CHECK(service.upload_count() == 1);
  // 再次取得同一 target 的位图不应重复上传。
  CHECK(service.AcquireBitmap(asset, target.Get(), &error).Get() == uploaded.Get());
  CHECK(service.upload_count() == 1);

  ui::Canvas canvas(target.Get(), nullptr, ui::Tokens::Defaults());
  target->BeginDraw();
  canvas.Clear({0, 0, 0, 0});
  CHECK(canvas.DrawBitmap(uploaded.Get(), ui::RectF{0.0f, 0.0f, 32.0f, 16.0f},
                          "contain", 1.0f));
  CHECK(SUCCEEDED(target->EndDraw()));
  WICRect lock_rect{0, 0, 64, 64};
  Microsoft::WRL::ComPtr<IWICBitmapLock> locked;
  CHECK(SUCCEEDED(bitmap->Lock(&lock_rect, WICBitmapLockRead, &locked)));
  UINT stride = 0, length = 0;
  BYTE* pixels = nullptr;
  CHECK(SUCCEEDED(locked->GetStride(&stride)));
  CHECK(SUCCEEDED(locked->GetDataPointer(&length, &pixels)));
  CHECK(length >= stride * 64);
  // 16x16 源图在 32x16 的 contain 区域中居中到 x=8..24。
  CHECK_EQ(static_cast<int>(pixels[8 * stride + 2 * 4 + 3]), 0);
  CHECK_EQ(static_cast<int>(pixels[8 * stride + 12 * 4 + 3]), 255);
  CHECK_EQ(static_cast<int>(pixels[8 * stride + 29 * 4 + 3]), 0);
  service.ReleaseTarget(target.Get());
  service.Stop();
}

TEST_CASE(BezierRoundedRectUsesRequestedBoundsAndClampsRadius) {
  auto factory = CreateFactory();
  ID2D1PathGeometry* geometry = nullptr;
  CHECK(SUCCEEDED(ui::CreateBezierRoundedRect(
      factory.Get(), D2D1::RectF(10.0f, 20.0f, 110.0f, 80.0f), 18.0f, &geometry)));
  CHECK(geometry != nullptr);
  const D2D1_RECT_F normal = BoundsOf(geometry);
  geometry->Release();
  CHECK_NEAR(normal.left, 10.0, 0.01);
  CHECK_NEAR(normal.top, 20.0, 0.01);
  CHECK_NEAR(normal.right, 110.0, 0.01);
  CHECK_NEAR(normal.bottom, 80.0, 0.01);

  geometry = nullptr;
  CHECK(SUCCEEDED(ui::CreateBezierRoundedRect(
      factory.Get(), D2D1::RectF(0.0f, 0.0f, 80.0f, 40.0f), 500.0f, &geometry)));
  const D2D1_RECT_F clamped = BoundsOf(geometry);
  geometry->Release();
  CHECK_NEAR(clamped.left, 0.0, 0.01);
  CHECK_NEAR(clamped.top, 0.0, 0.01);
  CHECK_NEAR(clamped.right, 80.0, 0.01);
  CHECK_NEAR(clamped.bottom, 40.0, 0.01);

  geometry = nullptr;
  CHECK(SUCCEEDED(ui::CreateBezierRoundedRect(
      factory.Get(), D2D1::RectF(0.0f, 0.0f, 40.0f, 24.0f), 0.0f, &geometry)));
  CHECK(geometry != nullptr);
  const D2D1_RECT_F square = BoundsOf(geometry);
  geometry->Release();
  CHECK_NEAR(square.right, 40.0, 0.01);
  CHECK_NEAR(square.bottom, 24.0, 0.01);
}

TEST_CASE(BezierRoundedRectRejectsIllegalInputAndClearsOutput) {
  auto factory = CreateFactory();
  ID2D1PathGeometry* geometry = reinterpret_cast<ID2D1PathGeometry*>(0x1);
  CHECK_EQ(ui::CreateBezierRoundedRect(nullptr, D2D1::RectF(0, 0, 10, 10), 2, &geometry),
           E_POINTER);
  CHECK(geometry == nullptr);
  geometry = reinterpret_cast<ID2D1PathGeometry*>(0x1);
  CHECK_EQ(ui::CreateBezierRoundedRect(factory.Get(), D2D1::RectF(0, 0, 10, 10), 2, nullptr),
           E_POINTER);
  CHECK(geometry == reinterpret_cast<ID2D1PathGeometry*>(0x1));
  geometry = reinterpret_cast<ID2D1PathGeometry*>(0x1);
  CHECK_EQ(ui::CreateBezierRoundedRect(factory.Get(), D2D1::RectF(0, 0, 0, 10), 2, &geometry),
           E_INVALIDARG);
  CHECK(geometry == nullptr);
  geometry = reinterpret_cast<ID2D1PathGeometry*>(0x1);
  CHECK_EQ(ui::CreateBezierRoundedRect(factory.Get(), D2D1::RectF(0, 0, 10, 10), -1, &geometry),
           E_INVALIDARG);
  CHECK(geometry == nullptr);
  geometry = reinterpret_cast<ID2D1PathGeometry*>(0x1);
  CHECK_EQ(ui::CreateBezierRoundedRect(
               factory.Get(),
               D2D1::RectF(0, 0, std::numeric_limits<float>::quiet_NaN(), 10), 2, &geometry),
           E_INVALIDARG);
  CHECK(geometry == nullptr);
}

TEST_CASE(GeometryCacheReturnsSameGeometryForSameKey) {
  auto factory = CreateFactory();
  ui::GeometryCache cache(factory.Get());
  auto first = cache.Get(120.0f, 80.0f, 12.0f);
  auto second = cache.Get(120.0f, 80.0f, 12.0f);
  CHECK(first != nullptr);
  CHECK(first.Get() == second.Get());
  CHECK(cache.Get(0.0f, 10.0f, 2.0f) == nullptr);
}

TEST_CASE(DesignTokensLoadAndEnforceUserCurve) {
  ui::Tokens tokens;
  std::string error;
  CHECK(tokens.LoadFromFile(SourceDir() / L"resources" / L"design_tokens.json", &error));
  CHECK_NEAR(tokens.curve_handle, 0.675, 1e-7);
  CHECK_NEAR(tokens.curve_epsilon, 0.000155, 1e-9);
  CHECK_NEAR(tokens.radii.window, 24.0, 0.01);
  CHECK_NEAR(tokens.radii.card, 12.0, 0.01);
  CHECK_NEAR(tokens.sizes.titlebar, 44.0, 0.01);
  CHECK_NEAR(tokens.sizes.traffic_step, 23.0, 0.01);
  CHECK(ui::ContrastRatio(tokens.dark.text, tokens.dark.window) >= 4.5f);
  CHECK(ui::ContrastRatio(tokens.light.text, tokens.light.window) >= 4.5f);
  CHECK(ui::ContrastRatio(tokens.dark.border, tokens.dark.card) >= 3.0f);
  CHECK(ui::ContrastRatio(tokens.light.border, tokens.light.card) >= 3.0f);

  ui::Tokens tampered;
  CHECK(!ui::ParseTokens(
      "{\"schema_version\":1,\"curve\":{\"handle_factor\":0.6,\"epsilon_factor\":0.000155},"
      "\"dark\":{},\"light\":{}}",
      &tampered, &error));
}

TEST_CASE(InsetChromeAndMonitorWorkAreas) {
  auto layout=ui::LayoutChrome(725,ui::Tokens::Defaults(),true);
  CHECK_NEAR(layout.close.Center().x,27,0.01);
  CHECK_NEAR(layout.minimize.Center().x,50,0.01);
  CHECK_NEAR(layout.maximize.Center().x,73,0.01);
  CHECK_NEAR(layout.close.Center().y,26,0.01);
  RECT tile{};
  const RECT work{-1921,40,0,1080};
  CHECK(ui::TileBounds(work,0,800,560,&tile));
  CHECK_EQ(tile.right,-961);
  CHECK(!ui::TileBounds(work,4,800,560,&tile));
  CHECK(ui::TileBounds(work,7,800,500,&tile));
  CHECK_EQ(tile.left,-961);
  CHECK_EQ(tile.top,560);
  CHECK_EQ(tile.bottom,1080);
  CHECK(!ui::TileBounds(work,9,0,0,&tile));
}

TEST_CASE(ChromeLayoutKeepsIndependentTrafficHits) {
  ui::Tokens tokens = ui::Tokens::Defaults();
  const ui::ChromeLayout layout = ui::LayoutChrome(1080.0f, tokens);
  CHECK_NEAR(layout.close.Width(), tokens.sizes.traffic_hit_width, 0.01);
  CHECK_NEAR(layout.close.Height(), tokens.sizes.traffic_hit_height, 0.01);
  CHECK_NEAR((layout.minimize.left + layout.minimize.right) * 0.5 -
                 (layout.close.left + layout.close.right) * 0.5,
             tokens.sizes.traffic_step, 0.01);
  CHECK(ui::HitTestChrome(
            layout, static_cast<float>((layout.close.left + layout.close.right) * 0.5),
            static_cast<float>((layout.close.top + layout.close.bottom) * 0.5)) ==
        ui::ChromeAction::kClose);
  CHECK(ui::HitTestChrome(
            layout, static_cast<float>((layout.minimize.left + layout.minimize.right) * 0.5),
            static_cast<float>((layout.minimize.top + layout.minimize.bottom) * 0.5)) ==
        ui::ChromeAction::kMinimize);
  CHECK(ui::HitTestChrome(
            layout, static_cast<float>((layout.maximize.left + layout.maximize.right) * 0.5),
            static_cast<float>((layout.maximize.top + layout.maximize.bottom) * 0.5)) ==
        ui::ChromeAction::kMaximize);
  CHECK(ui::HitTestChrome(layout, 500.0f, 20.0f) == ui::ChromeAction::kNone);
}

TEST_CASE(ThemePreferenceAndColorParsingAreDeterministic) {
  ui::Tokens tokens = ui::Tokens::Defaults();
  const ui::EffectiveTheme dark = ui::ResolveTheme(tokens, ui::ThemePreference::kDark, "");
  CHECK(dark.dark);
  CHECK_EQ(dark.id, std::string("dark"));
  const ui::EffectiveTheme light = ui::ResolveTheme(tokens, ui::ThemePreference::kLight, "");
  CHECK(!light.dark);
  CHECK_EQ(light.id, std::string("light"));
  ui::Color color;
  CHECK(ui::ParseColor("#0A84FF", &color));
  CHECK_NEAR(color.r, 10.0 / 255.0, 0.0001);
  CHECK_NEAR(color.a, 1.0, 0.0001);
  CHECK(ui::ParseColor("#0A84FF80", &color));
  CHECK_NEAR(color.a, 128.0 / 255.0, 0.0001);
  CHECK(!ui::ParseColor("#XYZ", &color));
  CHECK(!ui::ParseColor("0A84FF", &color));
}

TEST_CASE(UiStandardMeasuresSettingRowsAndStacksNarrowLayouts) {
  const ui::Tokens tokens = ui::Tokens::Defaults();
  const ui_standard::SettingRowMetrics metrics = ui_standard::Metrics(tokens);
  const float control = ui_standard::ControlHeight(tokens);
  CHECK(control >= 20.0f);
  CHECK(ui_standard::ControlHeight(tokens, ui_standard::ControlTier::kSmall) < control);
  CHECK(ui_standard::ControlHeight(tokens, ui_standard::ControlTier::kLarge) > control);

  const ui_standard::RowLayout wide =
      ui_standard::LayoutSettingRow(720.0f, metrics, 20.0f, control);
  CHECK(!wide.stacked);
  CHECK(wide.height >= metrics.min_height);
  CHECK(wide.text.right < wide.action.left);
  CHECK(wide.action.right <= 720.0f - metrics.padding + 0.001f);

  const ui_standard::RowLayout narrow =
      ui_standard::LayoutSettingRow(300.0f, metrics, 44.0f, control);
  CHECK(narrow.stacked);
  CHECK(narrow.action.top >= narrow.text.bottom);
  CHECK(narrow.height >= narrow.action.bottom);

  const ui_standard::RowLayout invalid =
      ui_standard::LayoutSettingRow(-1.0f, metrics, 20.0f, control);
  CHECK_EQ(invalid.height, 0.0f);
  CHECK(invalid.text.Width() == 0.0f);

  const ui::Palette& palette = tokens.dark;
  CHECK_NEAR(ui_standard::ResolveColor(palette, ui_standard::ColorRole::kError).r,
             palette.error.r, 0.0001);
  CHECK_NEAR(ui_standard::ResolveText(tokens, ui_standard::TextRole::kTitle).size,
             tokens.typography.title.size, 0.001);
}
