/*
 * 功能：离屏渲染深浅两套控件状态样张，供视觉规范和验收比对。
 * 主要函数：main、RenderSheet。
 * 生命周期：WIC/D2D 资源只在本次进程内存在，输出 PNG 由调用方指定。
 */
#include <windows.h>
#include <d2d1.h>
#include <d2d1helper.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <filesystem>
#include <string>
#include <vector>

#include "common/path.h"
#include "common/strings.h"
#include "ui/canvas.h"
#include "ui/chrome.h"
#include "ui/controls.h"
#include "ui/theme.h"
#include "ui/tokens.h"

namespace {

namespace ui = dw::ui;
using Microsoft::WRL::ComPtr;

bool SavePng(IWICImagingFactory* wic, IWICBitmap* bitmap, const std::filesystem::path& path,
             std::string* error) {
  ComPtr<IWICStream> stream;
  if (FAILED(wic->CreateStream(&stream)) ||
      FAILED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE))) {
    if (error) *error = "cannot open gallery output";
    return false;
  }
  ComPtr<IWICBitmapEncoder> encoder;
  if (FAILED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder)) ||
      FAILED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache))) {
    if (error) *error = "cannot create PNG encoder";
    return false;
  }
  ComPtr<IWICBitmapFrameEncode> frame;
  UINT width = 0;
  UINT height = 0;
  bitmap->GetSize(&width, &height);
  if (FAILED(encoder->CreateNewFrame(&frame, nullptr)) || FAILED(frame->Initialize(nullptr)) ||
      FAILED(frame->SetSize(width, height)) || FAILED(frame->WriteSource(bitmap, nullptr)) ||
      FAILED(frame->Commit()) || FAILED(encoder->Commit())) {
    if (error) *error = "cannot commit PNG";
    return false;
  }
  return true;
}

void RenderSheet(IWICImagingFactory* wic, ID2D1Factory* d2d, IDWriteFactory* dwrite,
                 const dw::ui::Tokens& tokens, bool dark, const std::filesystem::path& path,
                 std::string* error) {
  const UINT width = 1800;
  const UINT height = 1500;
  ComPtr<IWICBitmap> bitmap;
  if (FAILED(wic->CreateBitmap(width, height, GUID_WICPixelFormat32bppPBGRA,
                               WICBitmapCacheOnLoad, &bitmap))) {
    if (error) *error = "WIC bitmap creation failed";
    return;
  }
  const D2D1_RENDER_TARGET_PROPERTIES properties = D2D1::RenderTargetProperties(
      D2D1_RENDER_TARGET_TYPE_DEFAULT,
      D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 144.0f,
      144.0f);
  ComPtr<ID2D1RenderTarget> target;
  if (FAILED(d2d->CreateWicBitmapRenderTarget(bitmap.Get(), properties, &target))) {
    if (error) *error = "WIC render target creation failed";
    return;
  }
  dw::ui::EffectiveTheme theme = dw::ui::ResolveTheme(
      tokens, dark ? dw::ui::ThemePreference::kDark : dw::ui::ThemePreference::kLight, "");
  const dw::ui::Palette& palette = theme.palette;
  dw::ui::Canvas canvas(target.Get(), dwrite, tokens);
  target->BeginDraw();
  canvas.Clear(palette.window);
  const dw::ui::RectF body{0.0f, 44.0f, 1200.0f, 1000.0f};
  canvas.FillRect(body, palette.window);
  canvas.DrawText(dark ? L"控件状态样张 · Dark" : L"控件状态样张 · Light",
                  dw::ui::RectF{32.0f, 60.0f, 900.0f, 98.0f}, dw::ui::TitleStyle(tokens),
                  palette.text);
  canvas.DrawText(L"同一套 token、贝塞尔几何和控件状态机；所有状态在样张中并列展示。",
                  dw::ui::RectF{32.0f, 96.0f, 1100.0f, 122.0f},
                  dw::ui::CaptionStyle(tokens), palette.secondary);
  const dw::ui::ChromeLayout chrome = dw::ui::LayoutChrome(1200.0f, tokens);
  dw::ui::DrawChrome(canvas, palette, tokens, chrome, L"窗口按钮样张", true, false, true,
                     dw::ui::ChromeAction::kClose, dw::ui::ChromeAction::kNone);

  dw::ui::TextStyle section = dw::ui::SectionStyle(tokens);
  ui::ControlState state;
  float y = 150.0f;
  canvas.DrawText(L"按钮", dw::ui::RectF{32.0f, y, 300.0f, y + 26.0f}, section,
                  palette.text);
  const struct {
    const wchar_t* label;
    bool hover;
    bool pressed;
    bool focused;
    bool disabled;
  } buttons[] = {{L"常态", false, false, false, false},
                 {L"悬停", true, false, false, false},
                 {L"按下", true, true, false, false},
                 {L"焦点", false, false, true, false},
                 {L"禁用", false, false, false, true}};
  for (int i = 0; i < 5; ++i) {
    state = ui::ControlState{};
    state.hover = buttons[i].hover;
    state.pressed = buttons[i].pressed;
    state.focused = buttons[i].focused;
    state.disabled = buttons[i].disabled;
    dw::ui::DrawButton(canvas, palette,
                       dw::ui::RectF{32.0f + i * 150.0f, y + 36.0f,
                                     32.0f + i * 150.0f + 130.0f, y + 68.0f},
                       buttons[i].label, state, ui::ButtonKind::kSecondary, 8.0f);
  }
  for (int i = 0; i < 3; ++i) {
    state = ui::ControlState{};
    const ui::ButtonKind kinds[] = {ui::ButtonKind::kPrimary, ui::ButtonKind::kDanger,
                                    ui::ButtonKind::kQuiet};
    dw::ui::DrawButton(canvas, palette,
                       dw::ui::RectF{32.0f + i * 150.0f, y + 80.0f,
                                     32.0f + i * 150.0f + 130.0f, y + 112.0f},
                       i == 0 ? L"主要" : (i == 1 ? L"危险" : L"安静"), state, kinds[i],
                       8.0f);
  }

  y += 150.0f;
  canvas.DrawText(L"开关 / 复选 / 单选", dw::ui::RectF{32.0f, y, 520.0f, y + 26.0f},
                  section, palette.text);
  for (int i = 0; i < 4; ++i) {
    state = ui::ControlState{};
    state.hover = i == 1;
    state.focused = i == 2;
    state.disabled = i == 3;
    dw::ui::DrawToggle(canvas, palette,
                       dw::ui::RectF{32.0f + i * 70.0f, y + 40.0f,
                                     32.0f + i * 70.0f + 56.0f, y + 64.0f},
                       i % 2 == 0, state);
    dw::ui::DrawCheckbox(canvas, palette,
                         dw::ui::RectF{330.0f + i * 50.0f, y + 40.0f,
                                       330.0f + i * 50.0f + 22.0f, y + 62.0f},
                         i % 2 == 0, state);
    dw::ui::DrawRadio(canvas, palette,
                      dw::ui::RectF{560.0f + i * 50.0f, y + 40.0f,
                                    560.0f + i * 50.0f + 22.0f, y + 62.0f},
                      i % 2 == 0, state);
  }

  y += 100.0f;
  canvas.DrawText(L"导航与标签", dw::ui::RectF{32.0f, y, 500.0f, y + 26.0f}, section,
                  palette.text);
  for (int i = 0; i < 3; ++i) {
    state = ui::ControlState{};
    state.selected = i == 0;
    state.hover = i == 1;
    state.focused = i == 2;
    dw::ui::DrawNavItem(canvas, palette,
                        dw::ui::RectF{32.0f, y + 36.0f + i * 42.0f, 280.0f,
                                      y + 72.0f + i * 42.0f},
                        0xE713, i == 0 ? L"选中" : (i == 1 ? L"悬停" : L"焦点"), state,
                        8.0f);
  }
  for (int i = 0; i < 4; ++i) {
    state = ui::ControlState{};
    state.selected = i == 0;
    state.hover = i == 1;
    state.focused = i == 2;
    state.disabled = i == 3;
    dw::ui::DrawTab(canvas, palette,
                    dw::ui::RectF{360.0f + i * 130.0f, y + 36.0f,
                                  360.0f + i * 130.0f + 120.0f, y + 66.0f},
                    i == 0 ? L"选中" : (i == 1 ? L"悬停" : (i == 2 ? L"焦点" : L"禁用")),
                    state, 8.0f);
  }

  y += 170.0f;
  canvas.DrawText(L"输入与选择器", dw::ui::RectF{32.0f, y, 520.0f, y + 26.0f}, section,
                  palette.text);
  state = ui::ControlState{};
  dw::ui::DrawInputFrame(canvas, palette,
                         dw::ui::RectF{32.0f, y + 40.0f, 360.0f, y + 72.0f}, state, 8.0f);
  canvas.DrawText(L"常态输入", dw::ui::RectF{44.0f, y + 44.0f, 350.0f, y + 68.0f},
                  dw::ui::BodyStyle(tokens), palette.text);
  state.focused = true;
  dw::ui::DrawInputFrame(canvas, palette,
                         dw::ui::RectF{380.0f, y + 40.0f, 708.0f, y + 72.0f}, state, 8.0f);
  canvas.DrawText(L"焦点输入", dw::ui::RectF{392.0f, y + 44.0f, 698.0f, y + 68.0f},
                  dw::ui::BodyStyle(tokens), palette.text);
  state.error = true;
  dw::ui::DrawInputFrame(canvas, palette,
                         dw::ui::RectF{728.0f, y + 40.0f, 1056.0f, y + 72.0f}, state, 8.0f);
  canvas.DrawText(L"错误输入", dw::ui::RectF{740.0f, y + 44.0f, 1046.0f, y + 68.0f},
                  dw::ui::BodyStyle(tokens), palette.error);
  state = ui::ControlState{};
  dw::ui::DrawDropdownFrame(canvas, palette,
                            dw::ui::RectF{32.0f, y + 88.0f, 360.0f, y + 120.0f}, L"选择值",
                            state, 8.0f);
  dw::ui::DrawProgressBar(canvas, palette,
                          dw::ui::RectF{380.0f, y + 98.0f, 708.0f, y + 108.0f}, 0.62f);
  dw::ui::DrawChip(canvas, palette, dw::ui::RectF{728.0f, y + 90.0f, 820.0f, y + 116.0f},
                   L"状态", palette.selected, palette.accent, 6.0f);

  y += 160.0f;
  canvas.DrawText(L"窗口按钮", dw::ui::RectF{32.0f, y, 500.0f, y + 26.0f}, section,
                  palette.text);
  canvas.FillRoundRect(dw::ui::RectF{32.0f, y + 36.0f, 732.0f, y + 100.0f}, 12.0f,
                       palette.card);
  const auto offset_chrome = [](ui::ChromeLayout layout, float dx, float dy) {
    const auto move = [&](ui::RectF* rect) {
      rect->left += dx;
      rect->right += dx;
      rect->top += dy;
      rect->bottom += dy;
    };
    move(&layout.close);
    move(&layout.minimize);
    move(&layout.maximize);
    move(&layout.group);
    move(&layout.titlebar);
    move(&layout.title);
    return layout;
  };
  dw::ui::DrawChrome(canvas, palette, tokens,
                     offset_chrome(dw::ui::LayoutChrome(700.0f, tokens), 32.0f, y + 36.0f),
                     L"组悬停显示符号", true, false, true, dw::ui::ChromeAction::kClose,
                     dw::ui::ChromeAction::kNone);
  dw::ui::DrawChrome(
      canvas, palette, tokens,
      offset_chrome(dw::ui::LayoutChrome(700.0f, tokens), 32.0f, y + 100.0f),
      L"失焦弱化", false, false, false, dw::ui::ChromeAction::kNone,
      dw::ui::ChromeAction::kNone);

  target->EndDraw();
  if (!SavePng(wic, bitmap.Get(), path, error)) return;
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
  std::filesystem::path output = L".";
  std::filesystem::path tokens_path;
  for (int i = 1; i < argc; ++i) {
    const std::wstring arg = argv[i];
    if (arg == L"--out" && i + 1 < argc) {
      output = argv[++i];
    } else if (arg == L"--tokens" && i + 1 < argc) {
      tokens_path = argv[++i];
    }
  }
  if (tokens_path.empty()) {
    std::wstring module(32768, L'\0');
    const DWORD length = GetModuleFileNameW(nullptr, module.data(), 32767);
    module.resize(length);
    tokens_path = std::filesystem::path(module).parent_path() / L"resources" /
                  L"design_tokens.json";
  }
  std::string error;
  if (!dw::path::EnsureDirectory(output, &error)) return 2;
  dw::ui::Tokens tokens;
  if (!tokens.LoadFromFile(tokens_path, &error)) return 2;
  CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  ComPtr<IWICImagingFactory> wic;
  if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                              IID_PPV_ARGS(&wic)))) {
    return 2;
  }
  ComPtr<ID2D1Factory> d2d;
  if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2d.GetAddressOf()))) {
    return 2;
  }
  ComPtr<IDWriteFactory> dwrite;
  ComPtr<IUnknown> dwrite_unknown;
  if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                 &dwrite_unknown)) ||
      FAILED(dwrite_unknown.As(&dwrite))) {
    return 2;
  }
  RenderSheet(wic.Get(), d2d.Get(), dwrite.Get(), tokens, true, output / L"controls-dark.png",
              &error);
  RenderSheet(wic.Get(), d2d.Get(), dwrite.Get(), tokens, false, output / L"controls-light.png",
              &error);
  return error.empty() ? 0 : 3;
}
