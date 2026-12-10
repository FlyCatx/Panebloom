#include "app/chat_window.h"

#include <imm.h>

#include <algorithm>
#include <string>

#include "common/strings.h"
#include "i18n/localization.h"

namespace dw::app {
namespace {

constexpr wchar_t kChatClass[] = L"DesktopWidget.AiChat";
constexpr UINT kSendMessage = WM_APP + 41;
constexpr UINT_PTR kRefreshTimer = 1;
constexpr int kInputHeight = 92;
constexpr int kButtonHeight = 34;

void EnsureClass(HINSTANCE instance) {
  static bool registered = false;
  if (registered) return;
  WNDCLASSEXW window_class{};
  window_class.cbSize = sizeof(window_class);
  window_class.style = CS_DBLCLKS;
  window_class.lpfnWndProc = ChatWindow::WindowProc;
  window_class.hInstance = instance;
  window_class.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  window_class.hbrBackground = CreateSolidBrush(RGB(24, 27, 33));
  window_class.lpszClassName = kChatClass;
  RegisterClassExW(&window_class);
  registered = true;
}

}  // namespace

ChatWindow::~ChatWindow() { Destroy(); }

bool ChatWindow::Show(HINSTANCE instance, HWND owner, ai::Service* service,
                      const std::string& conversation_id, std::string* error) {
  if (valid()) {
    ShowWindow(hwnd_, SW_SHOWNORMAL);
    SetForegroundWindow(hwnd_);
    return true;
  }
  if (!service) {
    if (error) *error = "AI 服务不可用";
    return false;
  }
  const ai::Conversation* conversation = service->FindConversation(conversation_id);
  if (!conversation) {
    if (error) *error = "会话不存在";
    return false;
  }
  instance_ = instance;
  service_ = service;
  conversation_id_ = conversation_id;
  EnsureClass(instance);
  hwnd_ = CreateWindowExW(0, kChatClass, L"AI", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                          CW_USEDEFAULT, CW_USEDEFAULT, 760, 660, owner, nullptr, instance,
                          this);
  if (!hwnd_) {
    if (error) *error = "无法创建聊天窗口";
    return false;
  }
  font_ = CreateFontW(-15, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                      OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                      DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
  background_ = CreateSolidBrush(RGB(24, 27, 33));
  edit_background_ = CreateSolidBrush(RGB(32, 36, 44));
  transcript_ = CreateWindowExW(0, L"EDIT", L"",
                                WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE |
                                    ES_READONLY | ES_AUTOVSCROLL,
                                0, 0, 0, 0, hwnd_, nullptr, instance, nullptr);
  input_ = CreateWindowExW(0, L"EDIT", L"",
                           WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL,
                           0, 0, 0, 0, hwnd_, nullptr, instance, nullptr);
  send_button_ = CreateWindowExW(0, L"BUTTON", L"发送",
                                 WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 0, 0, 0, 0, hwnd_,
                                 reinterpret_cast<HMENU>(101), instance, nullptr);
  stop_button_ = CreateWindowExW(0, L"BUTTON", L"停止",
                                 WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 0, 0, 0, 0, hwnd_,
                                 reinterpret_cast<HMENU>(102), instance, nullptr);
  status_ = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_LEFT, 0, 0, 0, 0,
                            hwnd_, nullptr, instance, nullptr);
  for (HWND control : {transcript_, input_, send_button_, stop_button_, status_}) {
    if (control && font_) SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(font_), TRUE);
  }
  old_input_proc_ = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(
      input_, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(ChatWindow::InputProc)));
  SetWindowLongPtrW(input_, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
  Layout();
  RefreshTranscript(true);
  SetTimer(hwnd_, kRefreshTimer, 100, nullptr);
  timer_active_ = true;
  ShowWindow(hwnd_, SW_SHOWNORMAL);
  UpdateWindow(hwnd_);
  SetFocus(input_);
  return true;
}

void ChatWindow::Destroy() {
  if (hwnd_ && IsWindow(hwnd_)) {
    DestroyWindow(hwnd_);
  }
  hwnd_ = nullptr;
  transcript_ = nullptr;
  input_ = nullptr;
  send_button_ = nullptr;
  stop_button_ = nullptr;
  status_ = nullptr;
  if (font_) {
    DeleteObject(font_);
    font_ = nullptr;
  }
  if (background_) {
    DeleteObject(background_);
    background_ = nullptr;
  }
  if (edit_background_) {
    DeleteObject(edit_background_);
    edit_background_ = nullptr;
  }
  old_input_proc_ = nullptr;
  last_transcript_.clear();
  timer_active_ = false;
}

void ChatWindow::Layout() {
  if (!hwnd_) return;
  RECT client{};
  GetClientRect(hwnd_, &client);
  const int width = client.right - client.left;
  const int height = client.bottom - client.top;
  const int padding = 12;
  const int input_top = height - kInputHeight - kButtonHeight - padding * 3;
  MoveWindow(transcript_, padding, padding, width - padding * 2,
             std::max(80, input_top - padding * 2), TRUE);
  MoveWindow(input_, padding, input_top, width - padding * 2 - 180, kInputHeight, TRUE);
  MoveWindow(send_button_, width - padding - 170, input_top, 80, kButtonHeight, TRUE);
  MoveWindow(stop_button_, width - padding - 84, input_top, 72, kButtonHeight, TRUE);
  MoveWindow(status_, padding, input_top + kInputHeight + 6, width - padding * 2, 20, TRUE);
}

void ChatWindow::Refresh() {
  if (!valid() || !service_) return;
  RefreshTranscript(false);
}

void ChatWindow::UpdateStatus() {
  if (!valid() || !service_ || !status_) return;
  const ai::ChatState& state = service_->state();
  std::wstring status;
  if (state.conversation_id == conversation_id_) {
    switch (state.status) {
      case ai::ChatStatus::kConnecting: status = Utf8ToUtf16(i18n::T(i18n::S::kAiStateConnecting)); break;
      case ai::ChatStatus::kStreaming: status = Utf8ToUtf16(i18n::T(i18n::S::kAiStateStreaming)); break;
      case ai::ChatStatus::kFailed:
        status = Utf8ToUtf16(std::string(i18n::T(i18n::S::kAiStateFailed)) + ": " + state.error);
        break;
      case ai::ChatStatus::kCancelled: status = Utf8ToUtf16(i18n::T(i18n::S::kAiStateCancelled)); break;
      default: break;
    }
  }
  SetWindowTextW(status_, status.c_str());
  const bool busy = state.conversation_id == conversation_id_ &&
                    (state.status == ai::ChatStatus::kConnecting ||
                     state.status == ai::ChatStatus::kStreaming);
  EnableWindow(send_button_, busy ? FALSE : TRUE);
  EnableWindow(stop_button_, busy ? TRUE : FALSE);
}

void ChatWindow::RefreshTranscript(bool force_scroll) {
  (void)force_scroll;
  if (!valid() || !service_) return;
  const ai::Conversation* conversation = service_->FindConversation(conversation_id_);
  if (!conversation) return;
  std::string text;
  for (const ai::Message& message : conversation->messages) {
    text += message.role == "user" ? "你：" : "AI：";
    text += message.content;
    text += "\n\n";
    if (text.size() > 200 * 1024) break;
  }
  if (text != last_transcript_) {
    SetWindowTextW(transcript_, Utf8ToUtf16(text).c_str());
    last_transcript_ = text;
    SendMessageW(transcript_, EM_SETSEL, static_cast<WPARAM>(-1), static_cast<LPARAM>(-1));
    SendMessageW(transcript_, EM_SCROLLCARET, 0, 0);
  }
  if (conversation->title.size() > 0) {
    SetWindowTextW(hwnd_, (L"AI - " + Utf8ToUtf16(conversation->title)).c_str());
  }
  UpdateStatus();
}

void ChatWindow::SendCurrent() {
  if (!valid() || !service_) return;
  const int length = GetWindowTextLengthW(input_);
  if (length <= 0) return;
  std::vector<wchar_t> buffer(static_cast<size_t>(length) + 1, L'\0');
  GetWindowTextW(input_, buffer.data(), length + 1);
  const std::string text = Utf16ToUtf8(std::wstring(buffer.data(), static_cast<size_t>(length)));
  std::string error;
  if (!service_->Send(conversation_id_, text, &error)) {
    MessageBoxW(hwnd_, Utf8ToUtf16(error).c_str(), L"AI", MB_OK | MB_ICONWARNING);
    return;
  }
  SetWindowTextW(input_, L"");
  RefreshTranscript(true);
}

bool ChatWindow::ImeComposing() const {
  if (!input_) return false;
  HIMC context = ImmGetContext(input_);
  if (!context) return false;
  LONG length = ImmGetCompositionStringW(context, GCS_COMPSTR, nullptr, 0);
  ImmReleaseContext(input_, context);
  return length > 0;
}

LRESULT CALLBACK ChatWindow::InputProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
  auto* self = reinterpret_cast<ChatWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  if (self && message == WM_KEYDOWN && wparam == VK_RETURN) {
    const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
    if (!shift && !self->ImeComposing()) {
      PostMessageW(self->hwnd_, kSendMessage, 0, 0);
      return 0;
    }
  }
  if (self && self->old_input_proc_) {
    return CallWindowProcW(self->old_input_proc_, hwnd, message, wparam, lparam);
  }
  return DefWindowProcW(hwnd, message, wparam, lparam);
}

LRESULT CALLBACK ChatWindow::WindowProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
  if (message == WM_NCCREATE) {
    auto* create = reinterpret_cast<CREATESTRUCTW*>(lparam);
    auto* self = static_cast<ChatWindow*>(create->lpCreateParams);
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    if (self) self->hwnd_ = hwnd;
  }
  auto* self = reinterpret_cast<ChatWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  if (self) return self->HandleMessage(hwnd, message, wparam, lparam);
  return DefWindowProcW(hwnd, message, wparam, lparam);
}

LRESULT ChatWindow::HandleMessage(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
  switch (message) {
    case WM_SIZE:
      Layout();
      return 0;
    case WM_GETMINMAXINFO: {
      auto* info = reinterpret_cast<MINMAXINFO*>(lparam);
      info->ptMinTrackSize.x = 460;
      info->ptMinTrackSize.y = 420;
      return 0;
    }
    case WM_SETFOCUS:
      if (input_) SetFocus(input_);
      return 0;
    case WM_TIMER:
      if (wparam == kRefreshTimer && service_) {
        service_->Poll();
        Refresh();
      }
      return 0;
    case kSendMessage:
      SendCurrent();
      return 0;
    case WM_COMMAND:
      if (LOWORD(wparam) == 101) SendCurrent();
      if (LOWORD(wparam) == 102) {
        if (service_) service_->StopConversation(conversation_id_);
        Refresh();
      }
      return 0;
    case WM_CTLCOLORSTATIC: {
      HDC dc = reinterpret_cast<HDC>(wparam);
      SetTextColor(dc, RGB(222, 226, 233));
      SetBkColor(dc, RGB(24, 27, 33));
      return reinterpret_cast<LRESULT>(background_);
    }
    case WM_CTLCOLOREDIT: {
      HDC dc = reinterpret_cast<HDC>(wparam);
      SetTextColor(dc, RGB(232, 235, 240));
      SetBkColor(dc, RGB(32, 36, 44));
      return reinterpret_cast<LRESULT>(edit_background_);
    }
    case WM_CLOSE:
      DestroyWindow(hwnd);
      return 0;
    case WM_DESTROY:
      KillTimer(hwnd, kRefreshTimer);
      timer_active_ = false;
      if (old_input_proc_ && input_) {
        SetWindowLongPtrW(input_, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(old_input_proc_));
        old_input_proc_ = nullptr;
      }
      hwnd_ = nullptr;
      return 0;
    default:
      return DefWindowProcW(hwnd, message, wparam, lparam);
  }
}

}  // namespace dw::app
