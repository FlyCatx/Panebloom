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
