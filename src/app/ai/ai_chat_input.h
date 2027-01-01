#pragma once

// 功能：桌面 AI 大卡片（4x2/4x4）的原生多行输入宿主。
// 结构：DirectComposition/UpdateLayeredWindow 会遮住普通子 HWND，因此这里创建
// 一个以组件窗口为 owner 的无边框弹出宿主，内部放真实 EDIT；宿主按组件客户区
// 底部的输入区域定位，并随组件移动、尺寸、DPI 和可见性更新。
// 线程：只允许 UI 线程创建/布局/销毁；网络发送通过宿主回调完成。
// 生命周期：宿主归 AiChatInput 所有；窗口销毁前必须 Detach，避免悬空 owner。

#include <windows.h>

#include <cstdint>
#include <functional>
#include <string>

namespace dw::app {

class AiChatInput {
 public:
  // 发送回调：返回 true 表示已受理，输入框清空；false 时保留正文并显示 error。
  using SendHandler = std::function<bool(const std::string&, std::string*)>;
  using ErrorHandler = std::function<void(const std::string&)>;

  AiChatInput() = default;
  ~AiChatInput();
  AiChatInput(const AiChatInput&) = delete;
  AiChatInput& operator=(const AiChatInput&) = delete;

  // 功能：为组件窗口创建输入宿主。parent 必须可见且有效；draft 非空时恢复。
  bool Attach(HWND parent, UINT dpi, const std::string& draft, SendHandler on_send,
              ErrorHandler on_error);
  void Detach();
  // 功能：组件移动/尺寸/DPI 变化后重新贴合输入区。widget_visible=false 时隐藏。
  void Layout(bool widget_visible, bool top, bool translate=false, bool compact=false);
  void SetVisible(bool visible);
  bool active() const { return host_ != nullptr && IsWindow(host_); }
  HWND edit() const { return edit_; }
  HWND host() const { return host_; }
  std::string Text() const;
  void Clear();
  void Focus();

 private:
  static LRESULT CALLBACK HostProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam);
  static LRESULT CALLBACK EditProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam,
                                   UINT_PTR subclass_id, DWORD_PTR ref_data);
  LRESULT HandleHost(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam);
  bool ImeComposing() const;
  void TrySend();
  void PositionHost();

  HWND parent_ = nullptr;
  HWND host_ = nullptr;
  HWND edit_ = nullptr;
  HFONT font_ = nullptr;
  HBRUSH background_ = nullptr;
  UINT dpi_ = 96;
  bool translating_ = false, compact_ = false;
  bool top_ = false;
  bool visible_ = false;
  SendHandler on_send_;
  ErrorHandler on_error_;
};

}  // namespace dw::app
