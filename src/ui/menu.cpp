/*
 * 功能：绘制自定义菜单。ShowContext 与 Show 共用布局、子菜单和输入处理。
 * 生命周期：每层独立持有预乘位图、背景切片和选择帧，关闭后释放。
 * 线程：仅在 UI 线程测量和绘制，离屏预览不显示窗口、不抢焦点。
 */
#include "ui/window.h"
#include <d2d1_1helper.h>
#include <mutex>
#include "i18n/localization.h"
#include "ui/menu.h"
#include "ui/bitmap_transfer.h"

#include <d2d1.h>
#include <d2d1helper.h>
#include <dwrite.h>
#include <shellscalingapi.h>
#include <wincodec.h>
#include <windowsx.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "common/log.h"
#include "common/path.h"
#include "common/strings.h"
#include "ui/canvas.h"
#include "ui/controls.h"
#include "ui/tokens.h"

namespace dw::ui {
namespace {

using Microsoft::WRL::ComPtr;

constexpr wchar_t kMenuClass[] = L"DesktopWidget.PopupMenu";
constexpr int kItemHeight = 28;
constexpr int kSeparatorHeight = 9;
constexpr int kPadding = 6;
constexpr int kCheckColumn = 24;
constexpr int kArrowColumn = 18;
constexpr int kSidePadding = 12;
constexpr int kGap = 22;
constexpr UINT_PTR kSubmenuOpenTimer = 91;
constexpr UINT_PTR kSubmenuCloseTimer = 92;
constexpr UINT_PTR kFadeTimer = 94;
constexpr UINT_PTR kDesktopDismissTimer = 93;
constexpr UINT_PTR kGlassReadyTimer = 95;

std::once_flag g_class_once;

std::filesystem::path TokensPath() {
  return path::ExecutableDirectory() / L"resources" / L"design_tokens.json";
}

int ScaleDip(float dip, UINT dpi) {
  return static_cast<int>(std::lround(dip * static_cast<float>(dpi) / 96.0f));
}

// 功能：各层只读同一菜单实例的主题与尺寸。UI 线程关闭宿主前解除回调。
thread_local std::function<bool()> application_dark;

thread_local PopupMenu::GlassSource context_glass;
thread_local std::function<MenuMaterial()> context_material;

// 功能：使用每层最终的物理位置和圆角制作真实尺寸的折射图。
// 只在打开或壁纸更新时跨设备复制，滚动、悬停和键盘选择复用现有底图。
ComPtr<ID2D1Bitmap> MenuBackdrop(const RECT& bounds, ID2D1RenderTarget* target,
                                UINT dpi, float radius, MenuMaterial mode, const Color& fill) {
  if (!context_glass || !Window::shared_device || !Window::shared_device->d2d_device()) return {};
  auto tile = context_glass(bounds, static_cast<float>(dpi), radius, mode, fill);
  if (!tile) return {};
  ComPtr<ID2D1DeviceContext> context;
  if (FAILED(Window::shared_device->d2d_device()->CreateDeviceContext(
          D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &context))) return {};
  return CopyBitmapToTarget(context.Get(), tile.Get(), target);
}

}  // namespace

// 功能：按主题底色亮度限制高光，沿上下边到灰色侧边连续过渡，内侧逐步衰减。
// 资源由调用线程的 Canvas 与当前绘图目标拥有。高对比度时仅保留系统描边。
void DrawPopupEdge(Canvas& canvas, const RectF& rect, float radius, const Color& fill,
                   bool high_contrast, const Color& border, bool color_picker) {
  if (high_contrast) {
    canvas.StrokeRoundRect(rect, radius, border, 1);
    return;
  }
  const auto& edge = canvas.tokens().popup_edge;
  auto* target = canvas.target();
  if (!target || edge.highlight <= 0 || rect.Width() < 2 || rect.Height() < 2) return;
  const float luminance = RelativeLuminance(fill);
  const float adaptive = .76f + luminance * (.46f - .74f * luminance);
  // 浅色调色板与页面同色，顶边和底边改用同色系浅灰，转角直接过渡到侧边。
  const bool gray_caps = color_picker && luminance > .5f;
  const auto white = D2D1::ColorF(1, 1, 1, edge.highlight * adaptive);
  const auto gray = D2D1::ColorF(.06f, .06f, .07f, edge.side);
  auto cap = gray;
  cap.a = edge.picker_edge;
  // D2D 会插值透明端点的 RGB，分别淡至透明白和透明灰，避免浅色底出现暗缝。
  auto clearWhite=white, clearGray=gray;
  clearWhite.a=clearGray.a=0;
  const float turn = std::clamp(radius / rect.Height(), .001f, .49f);
  const D2D1_GRADIENT_STOP stops[] = {
      {0,white},{turn*.25f,clearWhite},{turn*.30f,clearGray},{turn*.55f,gray},
      {1-turn*.55f,gray},{1-turn*.30f,clearGray},{1-turn*.25f,clearWhite},{1,white}};
  const D2D1_GRADIENT_STOP picker_stops[] = {
      {0,cap},{turn*.55f,gray},{1-turn*.55f,gray},{1,cap}};
  ComPtr<ID2D1GradientStopCollection> colors;
  ComPtr<ID2D1LinearGradientBrush> brush;
  if (FAILED(target->CreateGradientStopCollection(gray_caps ? picker_stops : stops,
          gray_caps ? ARRAYSIZE(picker_stops) : ARRAYSIZE(stops), &colors)) ||
      FAILED(target->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties(
          D2D1::Point2F(0, 0), D2D1::Point2F(0, rect.Height())), colors.Get(), &brush))) return;
  D2D1::Matrix3x2F previous;
  target->GetTransform(&previous);
  for (float d = .5f; d < edge.depth; d += 1) {
    const auto inner = rect.Inset(d);
    if (inner.Width() <= 0 || inner.Height() <= 0) break;
    auto path = canvas.geometry_cache().Get(inner.Width(), inner.Height(), std::max(radius - d, 0.f));
    if (!path) break;
    const float proximity = 1 - (d - .5f) / edge.depth;
    brush->SetOpacity(d < 1 ? 1 : std::min(1.f, edge.glow / edge.highlight) * proximity * proximity);
    brush->SetTransform(D2D1::Matrix3x2F::Translation(0, -d));
    target->SetTransform(D2D1::Matrix3x2F::Translation(inner.left, inner.top) * previous);
    target->DrawGeometry(path.Get(), brush.Get(), 1);
  }
  target->SetTransform(previous);
}

struct PopupMenu::Impl {
  struct Row {
    int index = 0;
    RectF rect;
    int height = kItemHeight;
    float shortcut_width = 0, label_right = 0;
  };
  struct Level {
    // 菜单项在这一层存续期间不变。滚动后清空，单层像素缓存限制为 8 MiB。
    std::map<int, std::vector<uint8_t>> frames;
    float cachedScroll = 0;
    bool mutable_rows = false, present = true;
    ComPtr<ID2D1Bitmap> backdrop;
    unsigned backdrop_retries = 0;
    bool backdrop_pending = false;
    void QueueBackdrop(UINT delay) {
      if (!backdrop_pending)
        backdrop_pending = SetTimer(hwnd, kGlassReadyTimer, delay, nullptr) != 0;
    }
    ULONGLONG fadeStart = 0, fadeMs = 0;
    std::unique_ptr<Canvas> canvas;
    ~Level() {
      canvas.reset();
      target.Reset();
      if (dc) {
        if (old_bitmap) SelectObject(dc, old_bitmap);
        DeleteDC(dc);
      }
      if (dib) DeleteObject(dib);
    }
    HWND hwnd = nullptr;
    std::vector<MenuItem> items;
    std::vector<Row> rows;
    RectF rect;
    RECT window_px{};
    float check_width=0;
    float content_height = 0.0f;
    int selected = -1;
    float scroll = 0.0f;
    int parent_index = -1;
    UINT dpi = 96;
    ComPtr<ID2D1DCRenderTarget> target;
    ComPtr<ID2D1Factory> d2d_factory;
    ComPtr<IDWriteFactory> dwrite;
    HBITMAP dib = nullptr;
    HDC dc = nullptr;
    HGDIOBJ old_bitmap = nullptr;
    void* bits = nullptr;
  };

  HWND owner = nullptr;
  std::vector<std::unique_ptr<Level>> levels;
  const Tokens* tokens = nullptr;
  Palette palette;
  bool context = false, high_contrast = false;
  MenuMaterial material = MenuMaterial::Solid;
  float padding = kPadding, side = kSidePadding, inset = kPadding;
  float radius = 0, item_height = kItemHeight;
  bool desktop_context = false;
  HWND previous_foreground = nullptr;
  int command = 0;
  bool stepped_on_down = false;
  bool closed = false;
  int pending_open_level = -1;
  int pending_open_row = -1;
  int pending_close_level = -1;
  POINT origin{};
  RECT work{};
  UINT dpi = 96;
  int anchor_width=0;
  ComPtr<IDWriteFactory> measure_factory;
  std::unique_ptr<Canvas> measure;

  static std::map<HWND, Impl*>* Registry() {
    static thread_local std::map<HWND, Impl*> registry;
    return &registry;
  }

  static LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    auto* registry = Registry();
    auto it = registry->find(hwnd);
    if (it == registry->end()) return DefWindowProcW(hwnd, message, wparam, lparam);
    return it->second->Handle(hwnd, message, wparam, lparam);
  }

  static void EnsureClass() {
    std::call_once(g_class_once, [] {
      WNDCLASSEXW window_class{};
      window_class.cbSize = sizeof(window_class);
      window_class.lpfnWndProc = WindowProc;
      window_class.hInstance = GetModuleHandleW(nullptr);
      window_class.hCursor = LoadCursorW(nullptr, IDC_ARROW);
      window_class.hbrBackground = nullptr;
      window_class.lpszClassName = kMenuClass;
      RegisterClassExW(&window_class);
    });
  }

  Level* FindLevel(HWND hwnd) {
    for (auto& level : levels) {
      if (level->hwnd == hwnd) return level.get();
    }
    return nullptr;
  }

  ComPtr<IDWriteFactory> CreateDWrite() {
    ComPtr<IDWriteFactory> factory;
    DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                        reinterpret_cast<IUnknown**>(factory.GetAddressOf()));
    return factory;
  }

  // 功能：主题和排版随根菜单打开一次，子菜单共享；每层独立持有背景和帧缓存。
  void Configure(bool use_dark, MenuPresentation presentation) {
    closed = false;
    tokens = &LoadTokensOnce(TokensPath(), nullptr);
    const auto theme = ResolveTheme(*tokens, use_dark ? ThemePreference::kDark : ThemePreference::kLight, {});
    palette = theme.palette;
    high_contrast = theme.high_contrast;
    context = presentation == MenuPresentation::Context;
    material = context && !high_contrast
        ? (context_material ? context_material() : MenuMaterial::Glass) : MenuMaterial::Solid;
    const auto& style = tokens->context_menu;
    padding = context ? style.padding : kPadding;
    side = context ? style.side : kSidePadding;
    radius = context ? style.radius : tokens->radii.menu;
    item_height = context ? style.row : kItemHeight;
    inset = context ? style.hover_inset : padding;
    if (context && !high_contrast) {
      const auto& colors = use_dark ? style.dark : style.light;
      palette.card = colors.fill;
      palette.text = colors.text;
      palette.hover = colors.hover;
      palette.divider = colors.divider;
      palette.secondary = WithAlpha(colors.text, .78f);
      palette.disabled = WithAlpha(colors.text, .53f);
    }
    if (!measure_factory) measure_factory = CreateDWrite();
    measure = std::make_unique<Canvas>(nullptr, measure_factory.Get(), *tokens);
  }

  TextStyle LabelStyle(const MenuItem& item, bool tools) const {
    auto style = BodyStyle(*tokens);
    if (context) {
      style.family = tokens->context_menu.family;
      style.size = tokens->context_menu.body.size;
      style.weight = tokens->context_menu.body.weight;
      if (!item.command && item.submenu.empty() && !item.checked && !item.step_value)
        style.size = tokens->typography.caption.size;
    }
    if (tools && item.command >= 6 && item.command <= 8) {
      style.weight = 700;
      style.size = 18.f - (item.command - 6) * 2.f;
    }
    style.ellipsis = false;
    style.wrap = true;
    return style;
  }

  TextStyle ShortcutStyle() const {
    auto style = CaptionStyle(*tokens);
    style.align = TextAlign::kRight;
    style.wrap = true;
    style.ellipsis = false;
    return style;
  }

  float CheckWidth(const std::vector<MenuItem>& items) const {
    if (context) return tokens->context_menu.check;
    return std::any_of(items.begin(), items.end(), [](const auto& item) { return item.checked; })
        ? float(kCheckColumn) : 0.f;
  }

  // 均使用 Canvas 的实际字族与字重。长文本按工作区换行，步进器预留原有热区。
  int ComputeWidth(const std::vector<MenuItem>& items, int anchor = 0) {
    const int tools = items.empty() ? 0 : items.front().toolbar_count;
    float width = tools ? 180.f : 0.f;
    const float check = CheckWidth(items);
    for (const auto& item : items) {
      if (item.separator) continue;
      const float label = measure->MeasureText(item.label, LabelStyle(item, tools != 0), 4096).width;
      const float shortcut = item.shortcut.empty() ? 0.f :
          std::ceil(measure->MeasureText(item.shortcut, ShortcutStyle(), 4096).width) + kGap;
      const float right = item.step_value ? 116.f :
          side + shortcut + (item.submenu.empty() ? 0.f : float(kArrowColumn));
      width = std::max(width, side + check + label + right + 8);
    }
    if (tools && !context) width = 180;
    const int maximum = std::clamp(static_cast<int>(work.right - work.left) - 16, 1, 620);
    const int minimum = anchor > 0 ? anchor : (context ? int(tokens->context_menu.min_width) : 160);
    return std::clamp(int(std::ceil(width)), std::min(maximum, minimum), maximum);
  }

  void BuildRows(Level& level) {
    level.rows.clear();
    level.check_width = CheckWidth(level.items);
    float y = padding;
    const int tools = level.items.front().toolbar_count;
    for (size_t i = 0; i < level.items.size(); ++i) {
      const MenuItem& item = level.items[i];
      Row row;
      row.index = static_cast<int>(i);
      if (row.index < tools) {
        const float span = (level.rect.Width() - 2 * padding) / tools;
        const float left = padding + span * row.index;
        row.height = 30;
        row.rect = {left, y, left + span, y + 30};
        if (row.index + 1 == tools) y += 30;
      } else {
        row.height = kSeparatorHeight;
        if (!item.separator) {
          const float arrow = item.submenu.empty() ? 0.f : float(kArrowColumn);
          const float available = std::max(1.f, level.rect.Width() - 2 * side - level.check_width - arrow);
          float label_width = available;
          float shortcut_height = 0;
          if (item.step_value) {
            label_width = level.rect.Width() - side - level.check_width - 116;
          } else if (!item.shortcut.empty()) {
            const auto style = ShortcutStyle();
            row.shortcut_width = std::min(available * .45f,
                std::ceil(measure->MeasureText(item.shortcut, style, 4096).width));
            shortcut_height = measure->MeasureText(item.shortcut, style, row.shortcut_width).height;
            label_width -= row.shortcut_width + kGap;
          }
          row.label_right = side + level.check_width + std::max(1.f, label_width);
          const float content = measure->MeasureText(item.label, LabelStyle(item, tools != 0), label_width).height;
          row.height = int(std::ceil(std::max(item_height, std::max(content, shortcut_height) + 8)));
          if (tools && !context) row.height = 29;
        }
        row.rect = {0, y, level.rect.Width(), y + row.height};
        y += row.height;
      }
      level.rows.push_back(row);
    }
    level.content_height = y + padding;
  }

  Level* CreateLevel(std::vector<MenuItem> items, const RECT& desired, int parent_index, bool preview = false) {
    EnsureClass();
    auto level = std::make_unique<Level>();
    level->items = std::move(items);
    level->parent_index = parent_index;
    level->dpi = dpi;
    if (!measure_factory) measure_factory = CreateDWrite();
    level->dwrite = measure_factory;
    if (!level->dwrite) return nullptr;
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED,
                                 level->d2d_factory.GetAddressOf()))) {
      return nullptr;
    }
    const int max_height = std::max(80, static_cast<int>(work.bottom - work.top) - 16);
    const int width = ComputeWidth(level->items,parent_index<0?anchor_width:0);
    level->rect = RectF{static_cast<float>(desired.left), static_cast<float>(desired.top),
                        static_cast<float>(desired.left + width),
                        static_cast<float>(desired.top + padding * 2.0f)};
    BuildRows(*level);
    int height = static_cast<int>(std::ceil(level->content_height));
    height = std::min(height, max_height);
    height = std::max(height, int(std::ceil(padding * 2 + item_height)));
    level->rect.bottom = level->rect.top + static_cast<float>(height);
    level->selected = -1;
    for (size_t i = 0; i < level->items.size(); ++i) {
      if (!level->items[i].separator && !level->items[i].disabled) {
        level->selected = static_cast<int>(i);
        break;
      }
    }
    PlaceLevel(level->rect);
    const int left_px = ScaleDip(level->rect.left, level->dpi);
    const int top_px = ScaleDip(level->rect.top, level->dpi);
    const int w = ScaleDip(level->rect.Width(), level->dpi);
    const int h = ScaleDip(level->rect.Height(), level->dpi);
    level->window_px = RECT{left_px, top_px, left_px + w, top_px + h};
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = w;
    info.bmiHeader.biHeight = -h;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    level->dib = CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!level->dib || !bits) return nullptr;
    level->bits = bits;
    level->dc = CreateCompatibleDC(nullptr);
    if (!level->dc) return nullptr;
    level->old_bitmap = SelectObject(level->dc, level->dib);
    const D2D1_RENDER_TARGET_PROPERTIES properties = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_DEFAULT,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        static_cast<float>(level->dpi), static_cast<float>(level->dpi),
        D2D1_RENDER_TARGET_USAGE_NONE, D2D1_FEATURE_LEVEL_DEFAULT);
    if (FAILED(level->d2d_factory->CreateDCRenderTarget(&properties, &level->target))) {
      return nullptr;
    }
    RECT surface_rect{0, 0, w, h};
    if (FAILED(level->target->BindDC(level->dc, &surface_rect))) return nullptr;
    level->mutable_rows = std::any_of(level->items.begin(), level->items.end(),
                                      [](const auto& item) { return item.step_value != nullptr; });
    const DWORD ex_style = WS_EX_LAYERED | WS_EX_TOOLWINDOW |
                           (desktop_context ? WS_EX_TOPMOST : 0) |
                           (parent_index >= 0 ? WS_EX_NOACTIVATE : 0);
    level->hwnd = CreateWindowExW(ex_style, kMenuClass, L"", WS_POPUP, left_px, top_px,
                                  w, h, owner, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!level->hwnd) return nullptr;
    (*Registry())[level->hwnd] = this;
    if (material != MenuMaterial::Solid) {
      level->backdrop = MenuBackdrop(level->window_px, level->target.Get(), level->dpi, radius, material, palette.card);
      // 宿主刚启动时静态壁纸可能仍在解码。让首帧立即显示，待壁纸就绪再替换底图。
      if (!preview && !level->backdrop && context_glass)
        level->QueueBackdrop(120);
    }
    if (preview) {
      level->present = false;
      Paint(*level);
      levels.push_back(std::move(level));
      return levels.back().get();
    }
    ShowWindow(level->hwnd, SW_SHOWNOACTIVATE);
    SetWindowPos(level->hwnd, desktop_context ? HWND_TOPMOST : HWND_TOP,
                 left_px, top_px, w, h,
                 SWP_NOACTIVATE | SWP_SHOWWINDOW);
    level->fadeMs = 0;
    if (level->fadeMs &&
        SetTimer(level->hwnd, kFadeTimer, 16, nullptr)) level->fadeStart = GetTickCount64();
    Paint(*level);
    levels.push_back(std::move(level));
    return levels.back().get();
  }

  void PlaceLevel(RectF& rect) {
    const float width = rect.Width();
    const float height = rect.Height();
    if (rect.left + width > work.right - 8.0f) rect.left = work.right - width - 8.0f;
    if (rect.left < work.left + 8.0f) rect.left = work.left + 8.0f;
    if (rect.top + height > work.bottom - 8.0f) {
      rect.top = std::max(static_cast<float>(work.top + 8),
                          static_cast<float>(origin.y) - height);
    }
    if (rect.top < work.top + 8.0f) rect.top = work.top + 8.0f;
    rect.right = rect.left + width;
    rect.bottom = rect.top + height;
  }

  void CloseSubmenusFrom(int level_index) {
    while (static_cast<int>(levels.size()) > level_index) {
      DestroyLevel(static_cast<int>(levels.size()) - 1);
    }
  }

  void DestroyLevel(int index) {
    if (index < 0 || index >= static_cast<int>(levels.size())) return;
    HWND hwnd = levels[static_cast<size_t>(index)]->hwnd;
    if (hwnd) {
      Registry()->erase(hwnd);
      DestroyWindow(hwnd);
    }
    levels.erase(levels.begin() + index);
  }

  void KillPendingTimers() {
    if (!levels.empty() && levels.front()->hwnd) {
      KillTimer(levels.front()->hwnd, kSubmenuOpenTimer);
      KillTimer(levels.front()->hwnd, kSubmenuCloseTimer);
    }
    pending_open_level = -1;
    pending_open_row = -1;
    pending_close_level = -1;
  }

  void CloseAll() {
    KillPendingTimers();
    while (!levels.empty()) DestroyLevel(static_cast<int>(levels.size()) - 1);
    closed = true;
  }

  void ScheduleOpen(int level_index, int row) {
    if (levels.empty() || !levels.front()->hwnd) return;
    if(pending_open_level==level_index&&pending_open_row==row)return;
    pending_open_level = level_index;
    pending_open_row = row;
    if (pending_close_level >= 0) {
      KillTimer(levels.front()->hwnd, kSubmenuCloseTimer);
      pending_close_level = -1;
    }
    SetTimer(levels.front()->hwnd, kSubmenuOpenTimer, 90, nullptr);
  }

  void ScheduleClose(int level_index) {
    if (levels.empty() || !levels.front()->hwnd) return;
    pending_close_level = level_index;
    SetTimer(levels.front()->hwnd, kSubmenuCloseTimer, 260, nullptr);
  }

  void OnTimer(UINT_PTR timer) {
    if (levels.empty()) return;
    HWND root = levels.front()->hwnd;
    if (timer == kSubmenuOpenTimer) {
      KillTimer(root, kSubmenuOpenTimer);
      const int level_index = pending_open_level;
      const int row = pending_open_row;
      pending_open_level = -1;
      pending_open_row = -1;
      if (level_index < 0 || level_index >= static_cast<int>(levels.size())) return;
      Level& level = *levels[static_cast<size_t>(level_index)];
      if (row < 0 || row >= static_cast<int>(level.items.size())) return;
      if (level.items[static_cast<size_t>(row)].submenu.empty()) return;
      KillTimer(root, kSubmenuCloseTimer);
      pending_close_level = -1;
      OpenSubmenu(level, row);
      return;
    }
    if (timer == kSubmenuCloseTimer) {
      KillTimer(root, kSubmenuCloseTimer);
      const int level_index = pending_close_level;
      pending_close_level = -1;
      if (level_index < 0) return;
      CloseSubmenusFrom(level_index + 1);
    }
  }

  void UpdateHover(POINT screen) {
    const int index = LevelIndexAt(screen);
    if (index < 0) {
      KillPendingTimers();
      for (auto& level : levels) {
        if (level->selected != -1) {
          level->selected = -1;
          InvalidateLevel(*level);
        }
      }
      if (!levels.empty()) ScheduleClose(0);
      return;
    }
    if (index > pending_close_level && pending_close_level >= 0) {
      KillTimer(levels.front()->hwnd, kSubmenuCloseTimer);
      pending_close_level = -1;
    }
    Level& target = *levels[static_cast<size_t>(index)];
    const int row = RowAt(target, ToLocalDip(screen.x, target.window_px.left, target.dpi),
                          ToLocalDip(screen.y, target.window_px.top, target.dpi));
    const bool usable =
        row >= 0 && !target.items[static_cast<size_t>(row)].separator &&
        !target.items[static_cast<size_t>(row)].disabled;
    const int effective = usable ? row : -1;
    if (target.selected != effective) {
      target.selected = effective;
      InvalidateLevel(target);
    }
    if (index + 1 < static_cast<int>(levels.size())) {
      Level& child = *levels[static_cast<size_t>(index + 1)];
      if (effective == child.parent_index) {
        KillPendingTimers();
        KillTimer(levels.front()->hwnd, kSubmenuCloseTimer);
        pending_close_level = -1;
        return;
      }
      if (effective < 0 ||
          target.items[static_cast<size_t>(effective)].submenu.empty()) {
        KillPendingTimers();
        ScheduleClose(index);
        return;
      }
      ScheduleClose(index);
      ScheduleOpen(index, effective);
      return;
    }
    if (effective >= 0 &&
        !target.items[static_cast<size_t>(effective)].submenu.empty()) {
      ScheduleOpen(index, effective);
    } else {
      KillTimer(levels.front()->hwnd, kSubmenuOpenTimer);
      pending_open_level = -1;
      pending_open_row = -1;
    }
  }

  Level* TopLevel() { return levels.empty() ? nullptr : levels.back().get(); }

  int RowAt(Level& level, float x, float y) {
    if (x < 0 || x > level.rect.Width()) return -1;
    const float local = y + level.scroll;
    for (const Row& row : level.rows) {
      if (local >= row.rect.top && local < row.rect.bottom && x>=row.rect.left && x<row.rect.right) return row.index;
    }
    return -1;
  }

  int LevelIndexAt(POINT point) {
    for (int i = static_cast<int>(levels.size()) - 1; i >= 0; --i) {
      const RECT& rect = levels[static_cast<size_t>(i)]->window_px;
      if (point.x >= rect.left && point.x < rect.right && point.y >= rect.top &&
          point.y < rect.bottom) {
        return i;
      }
    }
    return -1;
  }

  static float ToLocalDip(int value, int origin, UINT dpi) {
    return static_cast<float>(value - origin) * 96.0f / static_cast<float>(dpi);
  }

  void SelectItem(Level& level, int index) {
    if (index < 0 || index >= static_cast<int>(level.items.size())) return;
    if (level.items[static_cast<size_t>(index)].separator ||
        level.items[static_cast<size_t>(index)].disabled) {
      return;
    }
    level.selected = index;
    EnsureVisible(level);
  }

  void EnsureVisible(Level& level) {
    if (level.selected < 0) return;
    const auto it = std::find_if(level.rows.begin(), level.rows.end(),
                                 [&](const Row& row) { return row.index == level.selected; });
    if (it == level.rows.end()) return;
    const float visible = level.rect.Height() - padding;
    if (it->rect.top < level.scroll + padding) level.scroll = it->rect.top - padding;
    if (it->rect.bottom > level.scroll + visible) level.scroll = it->rect.bottom - visible;
    const float max_scroll = std::max(0.0f, level.content_height - level.rect.Height());
    level.scroll = std::clamp(level.scroll, 0.0f, max_scroll);
  }

  int IndexOf(const Level& level) const {
    for (size_t i = 0; i < levels.size(); ++i) {
      if (levels[i].get() == &level) return static_cast<int>(i);
    }
    return -1;
  }

  void OpenSubmenu(Level& level, int index) {
    if (index < 0 || index >= static_cast<int>(level.items.size())) return;
    const MenuItem& item = level.items[static_cast<size_t>(index)];
    const int level_index = IndexOf(level);
    if (level_index < 0) return;
    if (level_index + 1 < static_cast<int>(levels.size()) &&
        levels[static_cast<size_t>(level_index + 1)]->parent_index == index)
      return;
    if (item.disabled || item.submenu.empty()) {
      CloseSubmenusFrom(level_index + 1);
      return;
    }
    CloseSubmenusFrom(level_index + 1);
    const int width = ComputeWidth(item.submenu);
    const float left = level.rect.right + width - 2 <= work.right - 8 ||
                       level.rect.left - work.left < work.right - level.rect.right
                       ? level.rect.right - 2 : level.rect.left - width + 2;
    RECT desired{static_cast<LONG>(left),
                 static_cast<LONG>(level.rect.top + level.rows[static_cast<size_t>(index)].rect.top - level.scroll),
                 0,0};
    if (!CreateLevel(item.submenu, desired, index)) return;
    // 子菜单使用 WS_EX_NOACTIVATE，焦点和捕获始终留在根菜单。
  }

  void Activate(Level& level, int index) {
    if (index < 0 || index >= static_cast<int>(level.items.size())) return;
    const MenuItem& item = level.items[static_cast<size_t>(index)];
    if (item.separator || item.disabled) return;
    if (!item.submenu.empty()) {
      OpenSubmenu(level, index);
      return;
    }
    if (!item.command) return;
    command = item.command;
    CloseAll();
  }

  bool HandleKey(Level& level, UINT key) {
    const int count = static_cast<int>(level.items.size());
    if (key == VK_ESCAPE) {
      if (levels.size() > 1) {
        DestroyLevel(static_cast<int>(levels.size()) - 1);
      } else {
        CloseAll();
      }
      return true;
    }
    if((key==VK_LEFT||key==VK_RIGHT)&&level.selected>=0&&level.selected<count){
      auto& item=level.items[size_t(level.selected)];
      if(item.step_value&&!item.disabled){
        *item.step_value=std::clamp(*item.step_value+(key==VK_LEFT?-1:1),1,16);
        Paint(level);return true;
      }
    }
    if (key == VK_LEFT) {
      if (levels.size() > 1) {
        DestroyLevel(static_cast<int>(levels.size()) - 1);
        return true;
      }
      return false;
    }
    if (key == VK_RIGHT) {
      if (level.selected >= 0) {
        OpenSubmenu(level, level.selected);
        return true;
      }
      return false;
    }
    if (key == VK_UP || key == VK_DOWN) {
      if (count == 0) return true;
      int index = level.selected;
      for (int step = 0; step < count; ++step) {
        index = (index + (key == VK_DOWN ? 1 : -1) + count) % count;
        if (!level.items[static_cast<size_t>(index)].separator &&
            !level.items[static_cast<size_t>(index)].disabled) {
          SelectItem(level, index);
          InvalidateLevel(level);
          return true;
        }
      }
      return true;
    }
    if (key == VK_HOME || key == VK_END) {
      for (int i = 0; i < count; ++i) {
        const int index = key == VK_HOME ? i : count - 1 - i;
        if (!level.items[static_cast<size_t>(index)].separator &&
            !level.items[static_cast<size_t>(index)].disabled) {
          SelectItem(level, index);
          InvalidateLevel(level);
          break;
        }
      }
      return true;
    }
    if(key==VK_RETURN && level.selected>=0 && level.selected<count &&
       level.items[static_cast<size_t>(level.selected)].step_value){
      Activate(level,count-1);
      return true;
    }
    if (key == VK_RETURN || key == VK_SPACE) {
      if (level.selected >= 0) Activate(level, level.selected);
      return true;
    }
    return false;
  }

  LRESULT Handle(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    Level* level = FindLevel(hwnd);
    if (!level) return DefWindowProcW(hwnd, message, wparam, lparam);
    switch (message) {
      case WM_ERASEBKGND:
        return 1;
      case WM_PAINT: {
        PAINTSTRUCT paint{};
        BeginPaint(hwnd, &paint);
        EndPaint(hwnd, &paint);
        Paint(*level);
        return 0;
      }
      case WM_MOUSEMOVE: {
        // 每一层都用屏幕坐标重新定位；同层换行与跨层移动走同一条路径。
        POINT point{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
        ClientToScreen(hwnd, &point);
        UpdateHover(point);
        return 0;
      }
      case WM_TIMER:
        if (wparam == kGlassReadyTimer) {
          KillTimer(hwnd, kGlassReadyTimer);
          level->backdrop_pending = false;
          auto next = MenuBackdrop(level->window_px, level->target.Get(), level->dpi,
                                   radius, material, palette.card);
          if (next) {
            level->backdrop = std::move(next);
            level->backdrop_retries = 0;
            // 缓存帧包含底图，保留选中行和滚动位置，避免移入另一行时切回旧壁纸。
            level->frames.clear();
            Paint(*level);
          } else if (!level->backdrop && ++level->backdrop_retries < 4) {
            level->QueueBackdrop(120);
          }
          return 0;
        }
        if (wparam == kFadeTimer) {
          // 复用已经画好的位图，动画期间只更新整窗透明度。
          Present(*level);
          return 0;
        }
        if (wparam == kDesktopDismissTimer) {
          // 调用方是 Explorer 桌面的非激活子窗口，菜单可能拿不到前台权限；
          // 这时鼠标仍可命中菜单，退出由短期定时器补齐。
          const HWND foreground = GetForegroundWindow();
          POINT cursor{};
          const bool pressed = ((GetAsyncKeyState(VK_LBUTTON) | GetAsyncKeyState(VK_RBUTTON) |
                                 GetAsyncKeyState(VK_MBUTTON)) & 0x8000) != 0;
          if ((foreground != previous_foreground && foreground != hwnd) ||
              (GetAsyncKeyState(VK_ESCAPE) & 0x8000) ||
              (pressed && GetCursorPos(&cursor) && LevelIndexAt(cursor) < 0)) {
            CloseAll();
          }
        } else {
          OnTimer(static_cast<UINT_PTR>(wparam));
        }
        return 0;
      case WM_LBUTTONDOWN:
      case WM_LBUTTONUP: {
        // 桌面子菜单可能没有捕获权。按下时更新行列，释放时不重复计数。
        if(message==WM_LBUTTONUP && stepped_on_down){
          stepped_on_down=false;
          return 0;
        }
        stepped_on_down=false;
        KillPendingTimers();
        POINT point{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
        ClientToScreen(hwnd, &point);
        const int index = LevelIndexAt(point);
        if (index < 0) {
          CloseAll();
          return 0;
        }
        Level& target = *levels[static_cast<size_t>(index)];
        const int row =
            RowAt(target, ToLocalDip(point.x, target.window_px.left, target.dpi),
                  ToLocalDip(point.y, target.window_px.top, target.dpi));
        if(row>=0&&size_t(row)<target.items.size()){
          auto& item=target.items[size_t(row)];
          if(item.step_value&&!item.disabled){
            stepped_on_down=message==WM_LBUTTONDOWN;
            float offset=target.rect.Width()-ToLocalDip(point.x,target.window_px.left,target.dpi);
            if(offset<42|| (offset>=70&&offset<=116)){
              *item.step_value=std::clamp(*item.step_value+(offset<42?1:-1),1,16);
              Paint(target);
            }else if(item.command && offset>=42 && offset<70){
              if(message==WM_LBUTTONUP)Activate(target,row);
              stepped_on_down=false;
            }
            return 0;
          }
        }
        if(message==WM_LBUTTONUP) Activate(target, row);
        return 0;
      }
      case WM_MOUSEWHEEL: {
        POINT point{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
        const int index = LevelIndexAt(point);
        if (index < 0) return 0;
        Level& target = *levels[static_cast<size_t>(index)];
        const int row=RowAt(target,ToLocalDip(point.x,target.window_px.left,target.dpi),
                            ToLocalDip(point.y,target.window_px.top,target.dpi));
        if(row>=0){
          auto& item=target.items[static_cast<size_t>(row)];
          if(item.step_value&&!item.disabled){
            *item.step_value=std::clamp(*item.step_value+(GET_WHEEL_DELTA_WPARAM(wparam)>0?1:-1),1,16);
            Paint(target);
            return 0;
          }
        }
        const float max_scroll = std::max(0.0f, target.content_height - target.rect.Height());
        target.scroll = std::clamp(
            target.scroll - static_cast<float>(GET_WHEEL_DELTA_WPARAM(wparam)) /
                                WHEEL_DELTA * 42.0f,
            0.0f, max_scroll);
        InvalidateLevel(target);
        return 0;
      }
      case WM_KEYDOWN:
        if (TopLevel() && HandleKey(*TopLevel(), static_cast<UINT>(wparam))) return 0;
        break;
      case WM_ACTIVATE:
        if (LOWORD(wparam) == WA_INACTIVE && hwnd == levels.front()->hwnd &&
            Registry()->find(reinterpret_cast<HWND>(lparam)) == Registry()->end()) {
          CloseAll();
          return 0;
        }
        break;
      case WM_ACTIVATEAPP:
        // 菜单首次显示时进程可能尚未取得前台，不能在这里立即关闭；
        // 点击外部由鼠标捕获与 WM_ACTIVATE(WA_INACTIVE) 处理。
        break;
      case WM_RBUTTONDOWN:
      case WM_MBUTTONDOWN:
        CloseAll();
        return 0;
      case WM_NCDESTROY:
        Registry()->erase(hwnd);
        return 0;
      default:
        break;
    }
    return DefWindowProcW(hwnd, message, wparam, lparam);
  }

  void InvalidateLevel(Level& level) {
    if (level.hwnd) Paint(level);
  }

  void Present(Level& level) {
    if (!level.hwnd || !level.dc || !level.present) return;
    POINT destination{level.window_px.left, level.window_px.top};
    SIZE size{level.window_px.right - level.window_px.left,
              level.window_px.bottom - level.window_px.top};
    POINT source{0, 0};
    BLENDFUNCTION blend{};
    blend.BlendOp = AC_SRC_OVER;
    blend.SourceConstantAlpha = 255;
    if (level.fadeStart) {
      const auto elapsed = GetTickCount64() - level.fadeStart;
      if (elapsed >= level.fadeMs) {
        KillTimer(level.hwnd, kFadeTimer);
        level.fadeStart = 0;
      } else {
        const auto remaining = level.fadeMs - elapsed;
        blend.SourceConstantAlpha = static_cast<BYTE>(255 - 112 * remaining * remaining / (level.fadeMs * level.fadeMs));
      }
    }
    blend.AlphaFormat = AC_SRC_ALPHA;
    HDC screen = GetDC(nullptr);
    if (!screen) return;
    const BOOL updated = UpdateLayeredWindow(level.hwnd, screen, &destination, &size, level.dc,
                                             &source, 0, &blend, ULW_ALPHA);
    ReleaseDC(nullptr, screen);
    if (!updated) {
      LogWarn("menu.present.failed", {{"error", Win32ErrorText(GetLastError())}});
    }
  }

  void Paint(Level& level) {
    if (!level.target) return;
    if (level.scroll != level.cachedScroll) {
      level.frames.clear();
      level.cachedScroll = level.scroll;
    }
    if (const auto it = level.frames.find(level.selected); it != level.frames.end()) {
      std::memcpy(level.bits, it->second.data(), it->second.size());
      Present(level);
      return;
    }
    const float width = level.rect.Width();
    const float height = level.rect.Height();
    level.target->SetDpi(static_cast<float>(level.dpi), static_cast<float>(level.dpi));
    level.target->BeginDraw();
    if (!level.canvas) level.canvas = std::make_unique<Canvas>(level.target.Get(), level.dwrite.Get(), *tokens);
    Canvas& canvas = *level.canvas;
    canvas.Clear(Color{0.0f, 0.0f, 0.0f, 0.0f});
    const RectF bounds{0, 0, width, height};
    canvas.PushRoundClip(bounds, radius);
    Color fill = palette.card;
    // 分层窗体内部始终不透明。先用实色兜底，圆角遮罩只合成一次。
    canvas.FillRect(bounds,WithAlpha(fill,1.f));
    if (level.backdrop) {
      canvas.DrawBitmap(level.backdrop.Get(),bounds,"stretch",1.f);
      if (material == MenuMaterial::Blur) canvas.FillRect(bounds,fill);
    }
    // 液态玻璃已经在同一着色器中合成底色、折射与边光，无需再套一圈描边。
    if (!level.backdrop || material != MenuMaterial::Glass)
      DrawPopupEdge(canvas,bounds,radius,fill,high_contrast,palette.border);
    canvas.PushClip({inset, padding, width - inset, height - padding});
    for (const Row& row : level.rows) {
      const float top = row.rect.top - level.scroll;
      if (top + row.height < padding || top > height - padding) continue;
      const MenuItem& item = level.items[static_cast<size_t>(row.index)];
      if (item.separator) {
        const float margin = context ? tokens->context_menu.separator : side;
        const float y = top + row.height * .5f;
        canvas.DrawLine(margin, y, width - margin, y, palette.divider, 1);
        continue;
      }
      if (row.index<level.items.front().toolbar_count) {
        const RectF cell{row.rect.left,top,row.rect.right,top+row.height};
        if (level.selected==row.index) canvas.FillRoundRect(cell,7,palette.hover);
        auto style=BodyStyle(*tokens);
        style.align=TextAlign::kCenter;
        style.weight=row.index==0?800:500;
        style.size=17;
        canvas.DrawText(item.label,cell,style,row.index==4?palette.accent:palette.text);
        if (row.index==2 || row.index==3) {
          const float y=top+(row.index==2?24.f:16.f);
          canvas.DrawLine(cell.left+9,y,cell.right-9,y,palette.text,1);
        }
        continue;
      }
      const RectF item_rect{inset, top, width - inset, top + row.height};
      if (row.index == level.selected)
        canvas.FillRoundRect(item_rect, tokens->radii.control, palette.hover);
      Color text_color = item.disabled ? palette.disabled : palette.text;
      if (high_contrast && row.index == level.selected) {
        const auto rgb = GetSysColor(COLOR_HIGHLIGHTTEXT);
        text_color = {GetRValue(rgb)/255.f, GetGValue(rgb)/255.f, GetBValue(rgb)/255.f, 1};
      }
      if (item.checked) {
        const float x = context ? side : side + 4;
        const float y = top + row.height * .5f;
        canvas.DrawCheck({x, y - 7, x + 14, y + 7}, context ? text_color : palette.accent, 2);
      }
      auto style = LabelStyle(item, level.items.front().toolbar_count != 0);
      canvas.DrawText(item.label, {side + level.check_width, top, row.label_right, top + row.height},
                      style, text_color);
      if(item.step_value){
        float right=level.rect.Width();
        style.align=TextAlign::kCenter;
        canvas.DrawText(L"‹",{right-112,top,right-72,top+row.height},style,*item.step_value>1?text_color:palette.disabled);
        canvas.DrawText(std::to_wstring(*item.step_value),{right-72,top,right-40,top+row.height},style,text_color);
        canvas.DrawText(L"›",{right-40,top,right,top+row.height},style,*item.step_value<16?text_color:palette.disabled);
        continue;
      }
      if (!item.shortcut.empty()) {
        const float right = width - side - (item.submenu.empty() ? 0.f : float(kArrowColumn));
        canvas.DrawText(item.shortcut, {right - row.shortcut_width, top, right, top + row.height},
                        ShortcutStyle(), high_contrast || item.disabled ? text_color : palette.secondary);
      }
      if (!item.submenu.empty()) {
        canvas.DrawChevron(
            RectF{level.rect.Width() - side - 12.0f, top + row.height * 0.5f - 5.0f,
                  level.rect.Width() - side - 2.0f, top + row.height * 0.5f + 5.0f},
            true, high_contrast || item.disabled ? text_color : palette.secondary, 1.5f);
      }
    }
    canvas.PopClip();
    const float max_scroll = std::max(0.0f, level.content_height - level.rect.Height());
    if (max_scroll > 0.0f) {
      DrawScrollbar(canvas, palette,
                    RectF{level.rect.Width() - 5.0f, padding,
                          level.rect.Width() - 2.0f, level.rect.Height() - padding},
                    level.scroll / max_scroll,
                    std::min(1.0f, level.rect.Height() / level.content_height));
    }
    canvas.PopRoundClip();
    const HRESULT end = level.target->EndDraw();
    if (FAILED(end)) {
      LogWarn("menu.paint.enddraw", {{"hresult", HresultText(static_cast<long>(end))}});
      return;
    }
    const size_t bytes = size_t(level.window_px.right - level.window_px.left) *
                         (level.window_px.bottom - level.window_px.top) * 4;
    if (!level.mutable_rows && bytes && bytes <= 8 * 1024 * 1024 / (level.frames.size() + 1)) {
      GdiFlush();
      const auto* first = static_cast<const uint8_t*>(level.bits);
      level.frames.try_emplace(level.selected, first, first + bytes);
    }
    Present(level);
  }
};

PopupMenu::PopupMenu() : impl_(new Impl()) {}

PopupMenu::~PopupMenu() {
  if (impl_) {
    if (!impl_->levels.empty()) impl_->CloseAll();
    delete impl_;
    impl_ = nullptr;
  }
}

void PopupMenu::AppendWallpaperAreas(std::vector<RECT>& areas) {
  for (const auto& [hwnd, menu] : *Impl::Registry()) {
    if (menu->material == MenuMaterial::Solid || !IsWindowVisible(hwnd)) continue;
    if (const auto* level = menu->FindLevel(hwnd)) areas.push_back(level->window_px);
  }
}

void PopupMenu::RequestWallpaperFrames() {
  // 不在每次通知时重置计时器，否则连续到帧会推迟刷新。关闭该层时 HWND 一并释放计时器。
  for (const auto& [hwnd, menu] : *Impl::Registry()) {
    if (menu->material == MenuMaterial::Solid || !IsWindowVisible(hwnd)) continue;
    if (auto* level = menu->FindLevel(hwnd)) level->QueueBackdrop(30);
  }
}

void PopupMenu::SetContextTheme(std::function<bool()> dark) {
  application_dark = std::move(dark);
}

void PopupMenu::SetContextGlass(GlassSource source, std::function<MenuMaterial()> material) {
  context_material = std::move(material);
  context_glass = std::move(source);
}

int PopupMenu::ShowContext(HWND owner, POINT point, std::vector<MenuItem> items,
                           bool desktop_context) {
  const bool dark = application_dark ? application_dark() : SystemUsesDarkTheme();
  return Show(owner, point, std::move(items), dark, desktop_context, 0, MenuPresentation::Context);
}

int PopupMenu::Show(HWND owner, POINT screen_point, std::vector<MenuItem> items, bool dark,
                    bool desktop_context, int anchor_width_dip, MenuPresentation presentation) {
  if (!impl_ || items.empty()) return 0;
  impl_->anchor_width=std::clamp(anchor_width_dip,0,620);
  auto trim=[](auto&& self,std::vector<MenuItem>& list)->void{
    for(auto& item:list){
      item.label.erase(0,item.label.find_first_not_of(L" \t　"));
      if(!item.submenu.empty()) self(self,item.submenu);
    }
  };
  trim(trim,items);
  impl_->owner = owner;
  impl_->Configure(dark, presentation);
  impl_->desktop_context = desktop_context;
  impl_->previous_foreground = GetForegroundWindow();
  MONITORINFO monitor{};
  monitor.cbSize = sizeof(monitor);
  HMONITOR handle = MonitorFromPoint(screen_point, MONITOR_DEFAULTTONEAREST);
  if (!handle || !GetMonitorInfoW(handle, &monitor)) {
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &monitor.rcWork, 0);
  }
  UINT dpi_x = 96;
  UINT dpi_y = 96;
  if (handle && SUCCEEDED(GetDpiForMonitor(handle, MDT_EFFECTIVE_DPI, &dpi_x, &dpi_y))) {
    impl_->dpi = dpi_x;
  } else {
    impl_->dpi = GetDpiForSystem();
  }
  const float scale = static_cast<float>(impl_->dpi) / 96.0f;
  impl_->origin = POINT{static_cast<LONG>(std::lround(screen_point.x / scale)),
                        static_cast<LONG>(std::lround(screen_point.y / scale))};
  impl_->work = RECT{static_cast<LONG>(std::lround(monitor.rcWork.left / scale)),
                     static_cast<LONG>(std::lround(monitor.rcWork.top / scale)),
                     static_cast<LONG>(std::lround(monitor.rcWork.right / scale)),
                     static_cast<LONG>(std::lround(monitor.rcWork.bottom / scale))};
  RECT desired{impl_->origin.x, impl_->origin.y, impl_->origin.x + 220,
               impl_->origin.y + 240};
  Impl::Level* root = impl_->CreateLevel(std::move(items), desired, -1);
  if (!root) {
    impl_->CloseAll();
    return 0;
  }
  const HWND root_hwnd = root->hwnd;
  SetForegroundWindow(root_hwnd);
  if (!desktop_context || GetForegroundWindow() == root_hwnd) {
    SetFocus(root_hwnd);
    SetCapture(root_hwnd);
  }
  if (desktop_context) SetTimer(root_hwnd, kDesktopDismissTimer, 30, nullptr);
  if (owner) PostMessageW(owner, WM_NULL, 0, 0);
  MSG message{};
  while (!impl_->closed) {
    const BOOL received = GetMessageW(&message, nullptr, 0, 0);
    if (received == 0) PostQuitMessage(static_cast<int>(message.wParam));
    if (received <= 0) break;
    TranslateMessage(&message);
    DispatchMessageW(&message);
  }
  if (GetCapture() == root_hwnd) ReleaseCapture();
  impl_->CloseAll();
  const int result = impl_->command;
  impl_->command = 0;
  impl_->closed = false;
  impl_->levels.clear();
  return result;
}

bool PopupMenu::CapturePreview(const std::filesystem::path& path, bool dark,
                               std::string* error, std::vector<MenuItem> items, UINT dpi) {
  if (!impl_) return false;
  impl_->Configure(dark, MenuPresentation::Context);
  impl_->anchor_width = 0;
  impl_->dpi = dpi ? std::clamp(dpi, 96u, 384u) : GetDpiForSystem();
  if (impl_->dpi == 0) impl_->dpi = 96;
  impl_->work = RECT{0, 0, 1600, 1200};
  impl_->origin = POINT{0, 0};
  if (items.empty()) {
    items.push_back({i18n::TW(i18n::S::kMenuEditContent), L"", 1});
    items.push_back({i18n::TW(i18n::S::kMenuEditSettings), L"", 2});
    items.push_back({L"", L"", 0, false, false, true, {}});
    items.push_back({i18n::TW(i18n::S::kMenuLockPosition), L"", 3, false, true});
    items.push_back({i18n::TW(i18n::S::kMenuLayer), L"", 0, false, false, false,
                     {{i18n::TW(i18n::S::kMenuNormal), L"", 4, false, true}, {i18n::TW(i18n::S::kAtlasPanelPin), L"", 5}}});
    items.push_back({i18n::TW(i18n::S::kMenuMoveMonitor), L"", 0, false, false, false,
                     {{i18n::TW(i18n::S::kCommonPrimaryMonitor), L"", 6, false, true}}});
    items.push_back({i18n::TW(i18n::S::kAiCopy), L"Ctrl+C", 7});
    items.push_back({i18n::TW(i18n::S::kMenuHide), L"", 8});
    items.push_back({i18n::TW(i18n::S::kListRemove), L"", 9});
    items.push_back({L"", L"", 0, false, false, true, {}});
    items.push_back({i18n::TW(i18n::S::kMenuExitProgram), L"", 10});
  }
  RECT desired{0, 0, 260, 400};
  Impl::Level* level = impl_->CreateLevel(std::move(items), desired, -1, true);
  if (!level) {
    if (error) *error = "cannot create menu preview";
    impl_->CloseAll();
    return false;
  }
  const int width = level->window_px.right - level->window_px.left;
  const int height = level->window_px.bottom - level->window_px.top;
  if (!level->bits || width <= 0 || height <= 0) {
    if (error) *error = "menu preview has no surface";
    impl_->CloseAll();
    return false;
  }
  std::vector<uint8_t> pixels(static_cast<size_t>(width) * height * 4);
  GdiFlush();
  std::memcpy(pixels.data(), level->bits, pixels.size());
  Microsoft::WRL::ComPtr<IWICImagingFactory> wic;
  HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&wic));
  Microsoft::WRL::ComPtr<IWICBitmap> bitmap;
  if (SUCCEEDED(hr)) {
    hr = wic->CreateBitmapFromMemory(static_cast<UINT>(width), static_cast<UINT>(height),
                                     GUID_WICPixelFormat32bppPBGRA,
                                     static_cast<UINT>(width) * 4,
                                     static_cast<UINT>(pixels.size()), pixels.data(), &bitmap);
  }
  Microsoft::WRL::ComPtr<IWICStream> stream;
  if (SUCCEEDED(hr)) hr = wic->CreateStream(&stream);
  if (SUCCEEDED(hr)) hr = stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE);
  Microsoft::WRL::ComPtr<IWICBitmapEncoder> encoder;
  if (SUCCEEDED(hr)) hr = wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder);
  if (SUCCEEDED(hr)) hr = encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache);
  Microsoft::WRL::ComPtr<IWICBitmapFrameEncode> frame;
  if (SUCCEEDED(hr)) hr = encoder->CreateNewFrame(&frame, nullptr);
  if (SUCCEEDED(hr)) hr = frame->Initialize(nullptr);
  if (SUCCEEDED(hr)) hr = frame->SetSize(static_cast<UINT>(width), static_cast<UINT>(height));
  if (SUCCEEDED(hr)) hr = frame->WriteSource(bitmap.Get(), nullptr);
  if (SUCCEEDED(hr)) hr = frame->Commit();
  if (SUCCEEDED(hr)) hr = encoder->Commit();
  impl_->CloseAll();
  impl_->closed = false;
  if (FAILED(hr)) {
    if (error) *error = "menu preview PNG failed: " + HresultText(static_cast<long>(hr));
    return false;
  }
  return true;
}

}  // namespace dw::ui

