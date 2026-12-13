#pragma once

#include <windows.h>

#include <d2d1.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <filesystem>
#include <memory>
#include <string>

#include "gfx/render_device.h"
#include "gfx/surface.h"
#include "ui/accessibility.h"
#include "ui/canvas.h"
#include "ui/chrome.h"
#include "ui/theme.h"
#include "ui/tokens.h"

namespace dw::ui {

// 功能：管理系统/编辑器窗口的非客户区、D2D 合成目标、DPI 和红黄绿按钮。
// 生命周期：派生类必须先调用 Create；窗口销毁时基类释放 DirectComposition 目标与缓存。
// 线程：全部方法只能在创建窗口的 UI 线程调用。
class Window : public AccessibleHost {
 public:
  struct Options {
    const wchar_t* class_name = nullptr;
    std::wstring title;
    int width_dip = 1080;
    int height_dip = 760;
    int min_width_dip = 800;
    int min_height_dip = 560;
    bool close_hides = false;
    bool inset_sidebar = false;
    bool tiling = true;
    gfx::RenderDevice* render_device = nullptr;
    std::filesystem::path tokens_path;
  };

  Window();
  virtual ~Window();
  Window(const Window&) = delete;
  Window& operator=(const Window&) = delete;

  bool Create(HWND owner, const Options& options, std::string* error);
  void Destroy();
  bool visible() const;
  HWND hwnd() const { return hwnd_; }
  float dpi() const { return dpi_; }
  const RectF& body_rect() const { return body_rect_; }
  const Tokens& tokens() const { return tokens_; }
  const EffectiveTheme& theme() const { return theme_; }
  const char* backend_name() const;

  void Invalidate();
  void SetTitle(const std::wstring& title);
  void SetTheme(ThemePreference preference, const std::string& accent_hex);

  // 功能：MSAA 虚拟树默认实现；派生窗口按需覆盖。
  int AccessibleChildCount() const override { return 0; }
  bool AccessibleChild(int, AccessibleNode*) const override { return false; }
  bool AccessibleHitTest(float, float, int*) const override { return false; }
  void AccessibleInvoke(int) override {}
  void AccessibleFocus(int) override {}
  std::wstring AccessibleWindowName() const override;
  HWND AccessibleHwnd() const override { return hwnd_; }

 protected:
  // 功能：绘制标题栏以下的窗口内容。调用时 Canvas 已处于 BeginDraw 状态。
  virtual void OnPaint(Canvas& canvas) = 0;
  virtual bool HeaderControl(float,float) const { return false; }
  virtual bool CanTile() const { return true; }
  void DrawTileMenu(Canvas& canvas,int hot);
  void WindowAction(ChromeAction action) { PerformChromeAction(action); }
  virtual void OnResize() {}
  virtual void OnMinimized() {}
  virtual void OnRestored() {}
  virtual void OnDpiChanged() {}
  virtual void OnThemeChanged() {}
  virtual bool OnMouseDown(float x, float y, int button) {
    (void)x;
    (void)y;
    (void)button;
    return false;
  }
  virtual void OnMouseMove(float x, float y, bool down) {
    (void)x;
    (void)y;
    (void)down;
  }
  virtual void OnMouseUp(float x, float y, int button) {
    (void)x;
    (void)y;
    (void)button;
  }
  virtual void OnMouseDoubleClick(float x, float y) {
    (void)x;
    (void)y;
  }
  virtual void OnMouseWheel(float x, float y, int delta) {
    (void)x;
    (void)y;
    (void)delta;
  }
  virtual bool OnKeyDown(UINT virtual_key, UINT repeat_count, UINT flags) {
    (void)virtual_key;
    (void)repeat_count;
    (void)flags;
    return false;
  }
  virtual bool WantsHandCursor(float x, float y) {
    (void)x;
    (void)y;
    return false;
  }
  // 返回 true 表示派生类已处理关闭；否则按 close_hides 设置隐藏或销毁。
  virtual bool OnClose() { return false; }
  virtual void OnDestroyed() {}
  virtual LRESULT OnMessage(UINT message, WPARAM wparam, LPARAM lparam) {
    (void)message;
    (void)wparam;
    (void)lparam;
    return 0;
  }

  void SetMinimumSize(int width_dip, int height_dip);
  // 功能：为离屏验收渲染设置逻辑尺寸；正常绘制路径会在 WM_SIZE/WM_PAINT 中覆盖。
  void SetCaptureLayout(float width_dip, float height_dip);
  bool ComposeFrame(const gfx::Surface::DrawCallback& callback, std::string* error);
  bool CaptureFrame(std::vector<uint8_t>* pixels, UINT* width, UINT* height,
                    std::string* error);
  void ApplyThemeInternal();

 private:
  static LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam);
  LRESULT HandleMessage(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam);
  bool CreateNativeWindow(HWND owner, bool composition, std::string* error);
  bool InitializeRenderer(std::string* error);
  void ReleaseRenderer();
  void PaintFrame();
  void ResizeRenderer();
  void UpdateCursor();
  void PerformChromeAction(ChromeAction action);
  float ToDipX(int px) const;
  float ToDipY(int px) const;
  int ToPx(float dip) const;

  bool tile_open_=false;
  int tile_hot_=-1;
  int tile_pressed_=-1;
  void CloseTiles();
  bool TileTarget(int slot, RECT* result) const;
  void ApplyTile(int slot);
  HWND hwnd_ = nullptr;
  HWND owner_ = nullptr;
  Options options_;
  Tokens tokens_;
  EffectiveTheme theme_;

  std::unique_ptr<gfx::Surface> surface_;
  Microsoft::WRL::ComPtr<ID2D1HwndRenderTarget> hwnd_target_;
  Microsoft::WRL::ComPtr<ID2D1Factory> d2d_factory_;
  Microsoft::WRL::ComPtr<IDWriteFactory> dwrite_;
  std::unique_ptr<Canvas> canvas_;
  ChromeLayout chrome_;
  RectF body_rect_;
  float dpi_ = 96.0f;
  int min_width_dip_ = 800;
  int min_height_dip_ = 560;
  bool composition_ = false;
  bool active_ = true;
  bool group_hover_ = false;
  bool tracking_leave_ = false;
  ChromeAction hot_action_ = ChromeAction::kNone;
  ChromeAction pressed_action_ = ChromeAction::kNone;
  bool created_ = false;
  bool painting_ = false;
};

}  // namespace dw::ui
