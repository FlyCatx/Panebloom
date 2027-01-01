// 自绘顶层窗口与消息处理。窗口类共享进程图标，图标由系统管理。主要接口为 RefreshOpenWindows、Create、Destroy。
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

// 让原生控件保留独立的 GDI 位图，供分层表单和合成工作区使用。
bool RedirectNativeChild(HWND child);

// 功能：同一 UI 线程的窗口移动只保留一笔待绘请求。坐标由绘制时的 HWND 提供。
// 由窗口拥有，失效、退出移动和销毁时撤销一次性补帧，避免最后一次移动丢失。
class MoveFrames {
 public:
  static constexpr UINT_PTR kTimer=0x9402;
  void Request(HWND hwnd) {
    if(queued_)return;
    if(painted_ && GetTickCount64()-painted_<8) {
      if(timer_ || (timer_=SetTimer(hwnd,kTimer,USER_TIMER_MINIMUM,nullptr)!=0))return;
    }
    Queue(hwnd);
  }
  void OnTimer(HWND hwnd) {
    if(timer_)Queue(hwnd);
  }
  void Painted(HWND hwnd) {
    Reset(hwnd);
    painted_=GetTickCount64();
  }
  void Reset(HWND hwnd) {
    if(timer_ && hwnd)KillTimer(hwnd,kTimer);
    timer_=queued_=false;
    painted_=0;
  }
 private:
  void Queue(HWND hwnd) {
    if(timer_)KillTimer(hwnd,kTimer);
    timer_=false;
    queued_=InvalidateRect(hwnd,nullptr,FALSE)!=FALSE;
  }
  bool timer_=false,queued_=false;
  ULONGLONG painted_=0;
};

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
    bool double_click = false;
    bool close_hides = false;
    bool inset_sidebar = false;
    bool tiling = true;
    gfx::RenderDevice* render_device = nullptr;
    std::filesystem::path tokens_path;
    // 含原生子控件时仅重定向控件本身，保持父窗口像素透明度。
    bool native_children = false;
  };

  inline static gfx::RenderDevice* shared_device=nullptr;
  inline static bool (*wallpaper)(ID2D1RenderTarget*,HWND,float)=nullptr;
  static void RefreshOpenWindows();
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
  // 同线程弹窗以已绘制帧序号判断是否需要重新取样。
  void MarkWallpaperUsed() { uses_wallpaper_=true; }
  bool NeedsWallpaperFrame() const { return uses_wallpaper_; }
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
  virtual void OnLocaleChanged() { OnResize(); }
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
  // 在派发尺寸事件、绘制窗口或离屏截图前，同步标题栏与客户区的逻辑边界。
  void UpdateClientLayout(float width_dip, float height_dip);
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
  void ClipFrame();
  int clip_width_ = -1, clip_height_ = -1, clip_radius_ = -1;
  void UpdateCursor();
  void PerformChromeAction(ChromeAction action);
  float ToDipX(int px) const;
  float ToDipY(int px) const;
  int ToPx(float dip) const;

  bool fullscreen_=false;
  WINDOWPLACEMENT previous_{};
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
  bool uses_wallpaper_=false;
  bool in_move_loop_=false;
  Microsoft::WRL::ComPtr<ID2D1Bitmap> move_content_;
  Canvas::RailBackdrop move_rail_;
  MoveFrames move_frames_;
  bool content_dirty_=true;
  uint64_t renderer_generation_=0;
  UINT renderer_width_=0,renderer_height_=0;
  float renderer_dpi_=0;
  bool painting_ = false;
};

}  // namespace dw::ui
