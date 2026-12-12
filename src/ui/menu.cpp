/*
 * 鍔熻兘锛氳嚜缁樺渾瑙掑脊鍑鸿彍鍗曪紝鏇夸唬绯荤粺 HMENU 鐨勭煩褰㈠瑙傘€? * 缁撴瀯锛歅opupMenu::Impl 绠＄悊鏍硅彍鍗曞拰瀛愯彍鍗曠獥鍙ｃ€佹祴閲忕粨鏋溿€佹粴鍔ㄥ拰閿洏鐘舵€併€? * 涓昏鍑芥暟锛歋how銆丆reateLevel銆丳aintLevel銆丠andleKey銆丱penSubmenu銆丳laceLevel銆? * 鐢熷懡鍛ㄦ湡锛歋how 鍐呴儴杩愯妯℃€佹秷鎭惊鐜紱杩斿洖鍓嶉攢姣佸叏閮ㄨ彍鍗曠獥鍙ｅ苟閲婃斁鎹曡幏銆? * 绾跨▼锛氬彧鍦?UI 绾跨▼浣跨敤锛汥irectWrite 鏂囨湰搴﹂噺涓庣粯鍒跺叡鐢ㄥ悓涓€鏍煎紡銆? */
#include "ui/menu.h"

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
constexpr int kItemHeight = 34;
constexpr int kSeparatorHeight = 9;
constexpr int kPadding = 6;
constexpr int kCheckColumn = 24;
constexpr int kArrowColumn = 18;
constexpr int kSidePadding = 12;
constexpr int kGap = 22;
constexpr UINT_PTR kSubmenuOpenTimer = 91;
constexpr UINT_PTR kSubmenuCloseTimer = 92;
constexpr UINT_PTR kDesktopDismissTimer = 93;

std::once_flag g_class_once;

std::filesystem::path TokensPath() {
  return path::ExecutableDirectory() / L"resources" / L"design_tokens.json";
}

int ScaleDip(float dip, UINT dpi) {
  return static_cast<int>(std::lround(dip * static_cast<float>(dpi) / 96.0f));
}

}  // namespace

struct PopupMenu::Impl {
  struct Row {
    int index = 0;
    RectF rect;
    int height = kItemHeight;
  };
  struct Level {
    ~Level() {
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
  bool dark = false;
  bool desktop_context = false;
  HWND previous_foreground = nullptr;
  int command = 0;
  bool closed = false;
  int pending_open_level = -1;
  int pending_open_row = -1;
  int pending_close_level = -1;
  POINT origin{};
  RECT work{};
  UINT dpi = 96;
  float font_size = 14.0f;
  ComPtr<IDWriteFactory> measure_factory;

  static std::map<HWND, Impl*>* Registry() {
    static std::map<HWND, Impl*> registry;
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

  float MeasureTextWidth(const std::wstring& text) {
    if (text.empty() || !measure_factory) return 0.0f;
    ComPtr<IDWriteTextFormat> format;
    if (FAILED(measure_factory->CreateTextFormat(L"Microsoft YaHei UI", nullptr,
                                              DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                                              DWRITE_FONT_STRETCH_NORMAL, font_size, L"",
                                              &format))) {
      return static_cast<float>(text.size()) * font_size * 0.6f;
    }
    ComPtr<IDWriteTextLayout> layout;
    if (FAILED(measure_factory->CreateTextLayout(text.c_str(),
                                                 static_cast<UINT32>(text.size()),
                                                 format.Get(), 600.0f, 100.0f, &layout))) {
      return static_cast<float>(text.size()) * font_size * 0.6f;
    }
    DWRITE_TEXT_METRICS metrics{};
    if (FAILED(layout->GetMetrics(&metrics))) return 0.0f;
    return metrics.widthIncludingTrailingWhitespace;
  }

  float MeasureTextHeight(const std::wstring& text, float width) {
    if (text.empty() || !measure_factory) return font_size * 1.3f;
    ComPtr<IDWriteTextFormat> format;
    if (FAILED(measure_factory->CreateTextFormat(L"Microsoft YaHei UI", nullptr,
                                              DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                                              DWRITE_FONT_STRETCH_NORMAL, font_size, L"",
                                              &format))) {
      return font_size * 1.3f;
    }
    ComPtr<IDWriteTextLayout> layout;
    if (FAILED(measure_factory->CreateTextLayout(text.c_str(),
                                                 static_cast<UINT32>(text.size()),
                                                 format.Get(), width, 200.0f, &layout))) {
      return font_size * 1.3f;
    }
    DWRITE_TEXT_METRICS metrics{};
    if (FAILED(layout->GetMetrics(&metrics))) return font_size * 1.3f;
    return metrics.height;
  }

  ComPtr<IDWriteFactory> CreateDWrite() {
    ComPtr<IDWriteFactory> factory;
    DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                        reinterpret_cast<IUnknown**>(factory.GetAddressOf()));
    return factory;
  }

  int ComputeWidth(const std::vector<MenuItem>& items) {
    float label = 0.0f;
    float shortcut = 0.0f;
    bool has_check = false;
    bool has_submenu = false;
    for (const auto& item : items) {
      if (item.separator) continue;
      label = std::max(label, MeasureTextWidth(item.label));
      shortcut = std::max(shortcut, MeasureTextWidth(item.shortcut));
      has_check = has_check || item.checked;
      has_submenu = has_submenu || !item.submenu.empty();
    }
    float width = kSidePadding * 2.0f + kCheckColumn + label +
                  (shortcut > 0.0f ? kGap + shortcut : 0.0f) +
                  (has_submenu ? kArrowColumn : 0.0f);
    if (!has_check) width -= 6.0f;
    const int max_width = std::max(160, static_cast<int>(work.right - work.left) - 16);
    return std::clamp(static_cast<int>(std::lround(width)), 160, std::min(max_width, 620));
  }

  void BuildRows(Level& level) {
    level.rows.clear();
    const float text_width =
        std::max(80.0f, level.rect.Width() - kSidePadding * 2.0f - kCheckColumn -
                            kArrowColumn - kGap);
    float y = kPadding;
    for (size_t i = 0; i < level.items.size(); ++i) {
      const MenuItem& item = level.items[i];
      int height = kItemHeight;
      if (item.separator) {
        height = kSeparatorHeight;
      } else {
        const float text_height = MeasureTextHeight(item.label, text_width);
        height = std::max(kItemHeight, static_cast<int>(std::ceil(text_height + 12.0f)));
      }
      Row row;
      row.index = static_cast<int>(i);
      row.height = height;
      row.rect = RectF{0.0f, y, level.rect.Width(), y + static_cast<float>(height)};
      level.rows.push_back(row);
      y += static_cast<float>(height);
    }
    level.content_height = y + kPadding;
  }

  Level* CreateLevel(std::vector<MenuItem> items, const RECT& desired, int parent_index) {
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
    const int width = ComputeWidth(level->items);
    level->rect = RectF{static_cast<float>(desired.left), static_cast<float>(desired.top),
                        static_cast<float>(desired.left + width),
                        static_cast<float>(desired.top + kPadding * 2.0f)};
    BuildRows(*level);
    int height = static_cast<int>(std::ceil(level->content_height));
    height = std::min(height, max_height);
    height = std::max(height, kPadding * 2 + kItemHeight);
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
    // 透明预乘 alpha 的分层窗口：圆角由 D2D 抗锯齿几何遮罩生成，
    // 不再使用二值 SetWindowRgn 剪断边缘。
    const DWORD ex_style = WS_EX_LAYERED | WS_EX_TOOLWINDOW |
                           (desktop_context ? WS_EX_TOPMOST : 0) |
                           (parent_index >= 0 ? WS_EX_NOACTIVATE : 0);
    level->hwnd = CreateWindowExW(ex_style,
                                  kMenuClass, L"", WS_POPUP, left_px, top_px, w, h, owner,
                                  nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!level->hwnd) return nullptr;
    (*Registry())[level->hwnd] = this;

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
    ShowWindow(level->hwnd, SW_SHOWNOACTIVATE);
    SetWindowPos(level->hwnd, desktop_context ? HWND_TOPMOST : HWND_TOP,
                 left_px, top_px, w, h,
                 SWP_NOACTIVATE | SWP_SHOWWINDOW);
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
    pending_open_level = level_index;
    pending_open_row = row;
    if (pending_close_level >= 0) {
      KillTimer(levels.front()->hwnd, kSubmenuCloseTimer);
      pending_close_level = -1;
    }
    SetTimer(levels.front()->hwnd, kSubmenuOpenTimer, 180, nullptr);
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
      if (local >= row.rect.top && local < row.rect.bottom) return row.index;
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
    const float visible = level.rect.Height() - kPadding * 2.0f;
    if (it->rect.top < level.scroll) level.scroll = it->rect.top;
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
    RECT desired{static_cast<LONG>(level.rect.right - 4.0f),
                 static_cast<LONG>(level.rect.top + kPadding +
                                   level.rows[static_cast<size_t>(index)].rect.top - level.scroll),
                 static_cast<LONG>(level.rect.right - 4.0f + 220.0f),
                 static_cast<LONG>(level.rect.top + 200.0f)};
    if (desired.left + 220 > work.right - 8) {
      desired.left = static_cast<LONG>(level.rect.left - 220 + 4);
    }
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
      case WM_LBUTTONUP: {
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
        Activate(target, row);
        return 0;
      }
      case WM_MOUSEWHEEL: {
        POINT point{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
        const int index = LevelIndexAt(point);
        if (index < 0) return 0;
        Level& target = *levels[static_cast<size_t>(index)];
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
    if (!level.hwnd || !level.dc) return;
    POINT destination{level.window_px.left, level.window_px.top};
    SIZE size{level.window_px.right - level.window_px.left,
              level.window_px.bottom - level.window_px.top};
    POINT source{0, 0};
    BLENDFUNCTION blend{};
    blend.BlendOp = AC_SRC_OVER;
    blend.SourceConstantAlpha = 255;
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
    if (!level.target || !level.hwnd) return;
    const float width = level.rect.Width();
    const float height = level.rect.Height();
    level.target->SetDpi(static_cast<float>(level.dpi), static_cast<float>(level.dpi));
    level.target->BeginDraw();
    Canvas canvas(level.target.Get(), level.dwrite.Get(), *tokens);
    canvas.Clear(Color{0.0f, 0.0f, 0.0f, 0.0f});
    canvas.PushRoundClip(RectF{0.0f, 0.0f, width, height}, tokens->radii.menu);
    canvas.FillRoundRect(RectF{0.0f, 0.0f, width, height}, tokens->radii.menu, palette.card);
    canvas.StrokeRoundRect(RectF{0.5f, 0.5f, width - 0.5f, height - 0.5f},
                           tokens->radii.menu, palette.border, 1.0f);
    canvas.PushClip(RectF{kPadding, kPadding, width - kPadding, height - kPadding});
    for (const Row& row : level.rows) {
      const float top = row.rect.top - level.scroll;
      if (top + row.height < kPadding || top > level.rect.Height() - kPadding) continue;
      const MenuItem& item = level.items[static_cast<size_t>(row.index)];
      if (item.separator) {
        canvas.DrawLine(kSidePadding, top + row.height * 0.5f,
                        level.rect.Width() - kSidePadding, top + row.height * 0.5f,
                        palette.divider, 1.0f);
        continue;
      }
      const RectF item_rect{kPadding, top, level.rect.Width() - kPadding,
                            top + row.height};
      if (row.index == level.selected) {
        canvas.FillRoundRect(item_rect, tokens->radii.control, palette.hover);
      }
      const Color text_color = item.disabled ? palette.disabled : palette.text;
      if (item.checked) {
        canvas.DrawCheck(RectF{kSidePadding + 4.0f, top + row.height * 0.5f - 7.0f,
                               kSidePadding + 18.0f, top + row.height * 0.5f + 7.0f},
                         palette.accent, 2.0f);
      }
      TextStyle style = BodyStyle(*tokens);
      style.size = font_size;
      style.valign = TextVAlign::kCenter;
      style.ellipsis = false;
      style.wrap = true;
      float shortcut_width = 0.0f;
      if (!item.shortcut.empty()) shortcut_width = MeasureTextWidth(item.shortcut);
      const float arrow = item.submenu.empty() ? 0.0f : kArrowColumn;
      canvas.DrawText(item.label,
                      RectF{kSidePadding + kCheckColumn, top,
                            level.rect.Width() - kSidePadding - shortcut_width - arrow -
                                (shortcut_width > 0 ? kGap : 4.0f),
                            top + row.height},
                      style, text_color);
      if (!item.shortcut.empty()) {
        TextStyle shortcut_style = CaptionStyle(*tokens);
        shortcut_style.size = font_size - 2.0f;
        shortcut_style.align = TextAlign::kRight;
        shortcut_style.ellipsis = false;
        canvas.DrawText(item.shortcut,
                        RectF{level.rect.Width() - kSidePadding - kArrowColumn - shortcut_width,
                              top, level.rect.Width() - kSidePadding - kArrowColumn,
                              top + row.height},
                        shortcut_style, palette.secondary);
      }
      if (!item.submenu.empty()) {
        canvas.DrawChevron(
            RectF{level.rect.Width() - kSidePadding - 12.0f, top + row.height * 0.5f - 5.0f,
                  level.rect.Width() - kSidePadding - 2.0f, top + row.height * 0.5f + 5.0f},
            true, item.disabled ? palette.disabled : palette.secondary, 1.5f);
      }
    }
    canvas.PopClip();
    const float max_scroll = std::max(0.0f, level.content_height - level.rect.Height());
    if (max_scroll > 0.0f) {
      DrawScrollbar(canvas, palette,
                    RectF{level.rect.Width() - 5.0f, kPadding,
                          level.rect.Width() - 2.0f, level.rect.Height() - kPadding},
                    level.scroll / max_scroll,
                    std::min(1.0f, level.rect.Height() / level.content_height));
    }
    canvas.PopRoundClip();
    const HRESULT end = level.target->EndDraw();
    if (FAILED(end)) {
      LogWarn("menu.paint.enddraw", {{"hresult", HresultText(static_cast<long>(end))}});
      return;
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

int PopupMenu::Show(HWND owner, POINT screen_point, std::vector<MenuItem> items, bool dark,
                    bool desktop_context) {
  if (!impl_ || items.empty()) return 0;
  impl_->owner = owner;
  impl_->dark = dark;
  impl_->desktop_context = desktop_context;
  impl_->previous_foreground = GetForegroundWindow();
  impl_->tokens = &LoadTokensOnce(TokensPath(), nullptr);
  impl_->palette = dark ? impl_->tokens->dark : impl_->tokens->light;
  impl_->font_size = impl_->tokens->typography.body.size;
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
                               std::string* error) {
  if (!impl_) return false;
  impl_->tokens = &LoadTokensOnce(TokensPath(), nullptr);
  impl_->palette = dark ? impl_->tokens->dark : impl_->tokens->light;
  impl_->font_size = impl_->tokens->typography.body.size;
  impl_->dpi = GetDpiForSystem();
  if (impl_->dpi == 0) impl_->dpi = 96;
  impl_->work = RECT{0, 0, 1600, 1200};
  impl_->origin = POINT{0, 0};
  if (!impl_->measure_factory) impl_->measure_factory = impl_->CreateDWrite();
  std::vector<MenuItem> items;
  items.push_back({L"编辑内容…", L"", 1});
  items.push_back({L"组件设置…", L"", 2});
  items.push_back({L"", L"", 0, false, false, true, {}});
  items.push_back({L"锁定位置", L"", 3, false, false});
  items.push_back({L"层级", L"", 0, false, false, false,
                   {{L"普通", L"", 4, false, true}, {L"置顶", L"", 5}}});
  items.push_back({L"移动到显示器", L"", 0, false, false, false,
                   {{L"主显示器", L"", 6, false, true}}});
  items.push_back({L"复制", L"", 7});
  items.push_back({L"隐藏", L"", 8});
  items.push_back({L"移除", L"", 9});
  items.push_back({L"", L"", 0, false, false, true, {}});
  items.push_back({L"退出程序", L"", 10});
  RECT desired{0, 0, 260, 400};
  Impl::Level* level = impl_->CreateLevel(std::move(items), desired, -1);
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

