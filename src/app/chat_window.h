#pragma once

// 功能：独立 AI 聊天窗口。按 conversationId 复用；输入使用原生 EDIT（保留 IME、
// 选择、撤销与剪贴板），对话流为只读文本区；发送/停止调用 AiService。
// 线程：窗口、服务调用和刷新都在 UI 线程；网络在服务内部 worker。

#include <windows.h>

#include <string>

#include "ai/ai_service.h"

namespace dw::app {

class ChatWindow {
 public:
  ChatWindow() = default;
  ~ChatWindow();
  ChatWindow(const ChatWindow&) = delete;
  ChatWindow& operator=(const ChatWindow&) = delete;

  bool Show(HINSTANCE instance, HWND owner, ai::Service* service,
            const std::string& conversation_id, std::string* error);
  void Destroy();
  void Refresh();
  bool valid() const { return hwnd_ && IsWindow(hwnd_); }
  HWND hwnd() const { return hwnd_; }
  const std::string& conversation_id() const { return conversation_id_; }

  static LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam);
  static LRESULT CALLBACK InputProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam);

 private:
  LRESULT HandleMessage(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam);
  void Layout();
  void RefreshTranscript(bool force_scroll);
  void SendCurrent();
  void UpdateStatus();
  bool ImeComposing() const;

  HINSTANCE instance_ = nullptr;
  HWND hwnd_ = nullptr;
  HWND transcript_ = nullptr;
  HWND input_ = nullptr;
  HWND send_button_ = nullptr;
  HWND stop_button_ = nullptr;
  HWND status_ = nullptr;
  HFONT font_ = nullptr;
  HBRUSH background_ = nullptr;
  HBRUSH edit_background_ = nullptr;
  WNDPROC old_input_proc_ = nullptr;
  ai::Service* service_ = nullptr;
  std::string conversation_id_;
  std::string last_transcript_;
  bool timer_active_ = false;
};

}  // namespace dw::app
