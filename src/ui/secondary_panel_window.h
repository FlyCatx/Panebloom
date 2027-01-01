#pragma once

#include <windows.h>

#include <functional>
#include <string>

#include "ui/window.h"

namespace dw::ui {

// 功能：统一二级面板外壳。复用现有自绘窗口、标题栏和红黄绿按钮；内容区由
// 调用方绘制并处理点击。Esc、失去激活和红色关闭按钮都走同一关闭路径。
// 线程：只在创建它的 UI 线程使用。
class SecondaryPanelWindow final : public Window {
 public:
  struct Content {
    std::function<void(Canvas&, const RectF&)> paint;
    std::function<bool(float, float)> click;
    std::function<void()> tick;
  std::function<void()> animate;
    std::function<bool(UINT)> key;
    std::function<void(float,float,int,bool)> wheel;
    std::function<void(float,float,bool)> drag;
    std::function<void(float,float)> release;
    std::function<bool(float,float)> header;
    std::function<void(float,float)> context_menu;
    int minimum = 660;
    bool full_bleed = false;
  };

  SecondaryPanelWindow() = default;
  ~SecondaryPanelWindow() override = default;
  SecondaryPanelWindow(const SecondaryPanelWindow&) = delete;
  SecondaryPanelWindow& operator=(const SecondaryPanelWindow&) = delete;

  bool Show(HWND owner, const std::wstring& title, const RECT& physical_rect, UINT dpi,
            ThemePreference theme, const std::string& accent, Content content,
            std::function<void()> on_closed, std::string* error);
  void Reposition(const RECT& physical_rect, UINT dpi);
  void Refresh();
  void SetPanelMinimum(int width) { SetMinimumSize(width,360); }
  std::vector<AccessibleNode> controls;
  int AccessibleChildCount() const override { return static_cast<int>(controls.size()); }
  bool AccessibleChild(int index, AccessibleNode* node) const override {
    if (!node || index<0 || index>=AccessibleChildCount()) return false;
    *node=controls[static_cast<size_t>(index)];
    return true;
  }
  bool AccessibleHitTest(float x,float y,int* id) const override {
    for (const auto& c:controls) if (c.rect.Contains(x,y)) { *id=c.action_id; return true; }
    return false;
  }
  void AccessibleInvoke(int id) override {
    for (const auto& c:controls) if (c.action_id==id && content_.click) {
      const float x=(c.rect.left+c.rect.right)/2,y=(c.rect.top+c.rect.bottom)/2;
      content_.click(x,y);
      if (content_.release) content_.release(x,y);
      return;
    }
  }
  bool HeaderControl(float x,float y) const override { return content_.header && content_.header(x,y); }
  void OnMouseWheel(float x,float y,int delta) override {
    if (content_.wheel) content_.wheel(x,y,delta,false);
  }
  void OnMouseMove(float x,float y,bool down) override {
    if (content_.drag) content_.drag(x,y,down);
  }
  void OnMouseUp(float x,float y,int) override {
    if (content_.release) content_.release(x,y);
  }
  // 功能：走与 Esc/红色按钮相同的关闭路径，通知所有者一次。
  void ClosePanel();
  // 功能：模态子对话框期间暂停“失去激活即关闭”，避免打开输入框时面板消失。
  void SetAutoCloseEnabled(bool enabled) { auto_close_ = enabled; }
  bool panel_open() const { return hwnd() != nullptr && visible(); }

 protected:
  void OnPaint(Canvas& canvas) override;
  bool OnMouseDown(float x, float y, int button) override;
  bool OnKeyDown(UINT virtual_key, UINT repeat_count, UINT flags) override;
  LRESULT OnMessage(UINT message, WPARAM wparam, LPARAM lparam) override;
  bool OnClose() override;
  void OnDestroyed() override;

 private:
  void RequestClose();
  static constexpr UINT kCloseMessage = WM_APP + 77;

  HWND owner_ = nullptr;
  Content content_;
  std::function<void()> on_closed_;
  bool armed_ = false;
  bool closing_ = false;
  bool auto_close_ = true;
};

}  // namespace dw::ui
