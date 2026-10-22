#include "support/test_harness.h"

#include <d2d1.h>
#include <d2d1helper.h>
#include <wrl/client.h>

#include <cmath>
#include <limits>
#include <string>

#include <oleauto.h>

#include "ui/accessibility.h"
#include "ui/chrome.h"
#include "ui/geometry.h"
#include "ui/theme.h"
#include "ui/tokens.h"
#include "ui/types.h"

using namespace dw;
using namespace test;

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
  CHECK_NEAR(tokens.radii.window, 16.0, 0.01);
  CHECK_NEAR(tokens.radii.card, 12.0, 0.01);
  CHECK_NEAR(tokens.sizes.titlebar, 44.0, 0.01);
  CHECK_NEAR(tokens.sizes.traffic_step, 20.0, 0.01);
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
