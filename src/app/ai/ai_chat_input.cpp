// 功能：AI 大卡片原位输入实现。宿主是组件窗口 owner 的弹出层，内部 EDIT
// 保留系统 IME、撤销、选择和剪贴板；逐帧渲染不接触本文件。
#include "app/ai/ai_chat_input.h"

#include <commctrl.h>
#include <imm.h>

#include <algorithm>
#include <cmath>
#include <mutex>

#include "common/strings.h"
#include "geometry/geometry.h"

namespace dw::app {
namespace {

constexpr wchar_t kHostClass[] = L"DesktopWidgetAiChatInput";
constexpr size_t kMaxInputBytes = 32 * 1024;
std::once_flag g_register_once;

std::wstring ReadEditText(HWND edit, size_t maximum) {
  if (!edit) return {};
  const int length = GetWindowTextLengthW(edit);
  if (length <= 0) return {};
  std::wstring text(static_cast<size_t>(length) + 1, L'\0');
  const int copied = GetWindowTextW(edit, text.data(), static_cast<int>(text.size()));
  text.resize(static_cast<size_t>(std::max(0, copied)));
  if (text.size() > maximum) text.resize(maximum);
  return text;
}

}  // namespace

AiChatInput::~AiChatInput() { Detach(); }

bool AiChatInput::Attach(HWND parent, UINT dpi, const std::string& draft,
                         SendHandler on_send, ErrorHandler on_error) {
  Detach();
  if (!parent || !IsWindow(parent)) return false;
  parent_ = parent;
  dpi_ = dpi == 0 ? 96 : std::clamp<UINT>(dpi, 96, 384);
  on_send_ = std::move(on_send);
  on_error_ = std::move(on_error);
  std::call_once(g_register_once, [] {
    WNDCLASSEXW window_class{};
    window_class.cbSize = sizeof(window_class);
    window_class.lpfnWndProc = HostProc;
    window_class.hInstance = GetModuleHandleW(nullptr);
    window_class.hCursor = LoadCursorW(nullptr, IDC_IBEAM);
    window_class.hbrBackground = nullptr;
    window_class.lpszClassName = kHostClass;
    RegisterClassExW(&window_class);
  });
  const double scale = static_cast<double>(dpi_) / 96.0;
  background_ = CreateSolidBrush(RGB(48, 55, 64));
  font_ = CreateFontW(-MulDiv(13, static_cast<int>(dpi_), 96), 0, 0, 0, FW_NORMAL, FALSE,
                      FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                      CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_DONTCARE,
                      L"Microsoft YaHei");
  host_ = CreateWindowExW(WS_EX_TOOLWINDOW, kHostClass, L"", WS_POPUP | WS_CLIPCHILDREN,
                          0, 0, 1, 1, parent_, nullptr, GetModuleHandleW(nullptr), this);
  if (!host_) {
    Detach();
    return false;
  }

  edit_ = CreateWindowExW(0, L"EDIT", L"",
                          WS_CHILD | WS_VISIBLE | ES_MULTILINE | ES_AUTOVSCROLL |
                              ES_WANTRETURN | ES_NOHIDESEL,
                          static_cast<int>(4 * scale), static_cast<int>(4 * scale), 1, 1,
                          host_, nullptr, GetModuleHandleW(nullptr), nullptr);
  if (!edit_) {
    Detach();
    return false;
  }
  if (font_) SendMessageW(edit_, WM_SETFONT, reinterpret_cast<WPARAM>(font_), TRUE);
  SendMessageW(edit_, EM_SETLIMITTEXT, static_cast<WPARAM>(kMaxInputBytes), 0);
  SetWindowSubclass(edit_, EditProc, 1, reinterpret_cast<DWORD_PTR>(this));
  if (!draft.empty()) SetWindowTextW(edit_, Utf8ToUtf16(draft.substr(0, kMaxInputBytes)).c_str());
  visible_ = false;
  PositionHost();
  return true;
}

void AiChatInput::Detach() {
  if (edit_) {
    RemoveWindowSubclass(edit_, EditProc, 1);
    edit_ = nullptr;
  }
  if (host_) {
    DestroyWindow(host_);
    host_ = nullptr;
  }
  if (font_) {
    DeleteObject(font_);
    font_ = nullptr;
  }
  if (background_) {
    DeleteObject(background_);
    background_ = nullptr;
  }
  parent_ = nullptr;
  visible_ = false;
  on_send_ = nullptr;
  on_error_ = nullptr;
}

void AiChatInput::Layout(bool widget_visible, bool top, bool translate, bool compact) {
  if(edit_ && translate!=translating_){
    auto style=GetWindowLongPtrW(edit_,GWL_STYLE);
    SetWindowLongPtrW(edit_,GWL_STYLE,translate?style|ES_AUTOHSCROLL:style&~ES_AUTOHSCROLL);
  }
  translating_=translate; compact_=compact;
  top_ = top;
  if (!active()) return;
  PositionHost();
  SetVisible(widget_visible);
}

void AiChatInput::SetVisible(bool visible) {
  if (!active()) return;
  if (visible_ == visible) return;
  visible_ = visible;
  ShowWindow(host_, visible ? SW_SHOWNOACTIVATE : SW_HIDE);
  if (visible) {
    SetWindowPos(host_, HWND_TOP, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
  }
}

void AiChatInput::PositionHost() {
  if (!active() || !parent_ || !IsWindow(parent_)) return;
  RECT client{};
  if (!GetClientRect(parent_, &client)) return;
  const double scale = static_cast<double>(dpi_) / 96.0;
  const int margin = static_cast<int>(std::lround((translating_ ? (compact_ ? 10 : 14) : 12) * scale));
  const int button = static_cast<int>(std::lround((translating_ ? (compact_ ? 40 : 60) : 76) * scale));
  const int height = translating_ ? static_cast<int>((compact_ ? 24 : 28)*scale) : std::max(28, static_cast<int>(std::lround(38.0 * scale)));
  const int top = translating_ ? client.bottom-height-margin : top_ ? margin : client.bottom - static_cast<int>(std::lround(50.0 * scale));
  const int width =
      std::max(20, static_cast<int>(client.right) - margin * 2 - button);
  POINT origin{static_cast<LONG>(margin), static_cast<LONG>(top)};
  ClientToScreen(parent_, &origin);
  SetWindowPos(host_, HWND_TOP, origin.x, origin.y, width, height,
               SWP_NOACTIVATE | (visible_ ? SWP_SHOWWINDOW : SWP_NOZORDER));
  const int radius=MulDiv(14,static_cast<int>(dpi_),96);
  HRGN clip=ui::BezierRegion(0,0,width,height,radius,radius);
  if(clip && !SetWindowRgn(host_,clip,TRUE))DeleteObject(clip);
  RECT edit_rect{0, 0, width, height};
  const int border = translating_ ? 2 : std::max(3, static_cast<int>(std::lround(4.0 * scale)));
  InflateRect(&edit_rect, -border, -border);
  MoveWindow(edit_, edit_rect.left, edit_rect.top, edit_rect.right - edit_rect.left,
             edit_rect.bottom - edit_rect.top, TRUE);
}

std::string AiChatInput::Text() const {
  const std::wstring text = ReadEditText(edit_, kMaxInputBytes);
  return Utf16ToUtf8(text);
}

void AiChatInput::Clear() {
  if (edit_) SetWindowTextW(edit_, L"");
}

void AiChatInput::Focus() {
  if (!active()) return;
  SetVisible(true);
  SetForegroundWindow(GetAncestor(host_, GA_ROOT));
  SetFocus(edit_);
  SendMessageW(edit_, EM_SETSEL, static_cast<WPARAM>(-1), static_cast<LPARAM>(-1));
}

bool AiChatInput::ImeComposing() const {
  if (!edit_) return false;
  HIMC context = ImmGetContext(edit_);
  if (!context) return false;
  const LONG length = ImmGetCompositionStringW(context, GCS_COMPSTR, nullptr, 0);
  ImmReleaseContext(edit_, context);
  return length > 0;
}

void AiChatInput::TrySend() {
  std::string text = Text();
  const size_t start = text.find_first_not_of(" \t\r\n");
  if (start == std::string::npos) return;
  text = text.substr(start);
  if (!on_send_) return;
  std::string error;
  if (!on_send_(text, &error)) {
    if (on_error_ && !error.empty()) on_error_(error);
    return;
  }
  if (translating_) { Clear(); SetVisible(false); return; }
  Clear();
  SetFocus(edit_);
}

LRESULT CALLBACK AiChatInput::HostProc(HWND hwnd, UINT message, WPARAM wparam,
                                       LPARAM lparam) {
  AiChatInput* self = reinterpret_cast<AiChatInput*>(
      GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  if (message == WM_NCCREATE) {
    const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lparam);
    self = static_cast<AiChatInput*>(create->lpCreateParams);
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
  }
  if (!self) return DefWindowProcW(hwnd, message, wparam, lparam);
  return self->HandleHost(hwnd, message, wparam, lparam);
}

LRESULT AiChatInput::HandleHost(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
  switch (message) {
    case WM_CTLCOLOREDIT: {
      HDC dc = reinterpret_cast<HDC>(wparam);
      SetTextColor(dc, RGB(232, 236, 244));
      SetBkColor(dc, RGB(48, 55, 64));
      return reinterpret_cast<LRESULT>(background_);
    }
    case WM_ERASEBKGND: {
      RECT client{};
      GetClientRect(hwnd, &client);
      FillRect(reinterpret_cast<HDC>(wparam), &client, background_);
      return 1;
    }
    case WM_PAINT: {
      PAINTSTRUCT paint{};
      HDC dc = BeginPaint(hwnd, &paint);
      RECT client{};
      GetClientRect(hwnd, &client);
      FillRect(dc, &client, background_);
      EndPaint(hwnd, &paint);
      return 0;
    }
    case WM_SIZE:
      if (edit_) {
        const int border = translating_ ? 2 : std::max(3, static_cast<int>(std::lround(4.0 * dpi_ / 96.0)));
        MoveWindow(edit_, border, border,
                   std::max(1, LOWORD(lparam) - border * 2),
                   std::max(1, HIWORD(lparam) - border * 2), TRUE);
      }
      return 0;
    default:
      break;
  }
  return DefWindowProcW(hwnd, message, wparam, lparam);
}

LRESULT CALLBACK AiChatInput::EditProc(HWND hwnd, UINT message, WPARAM wparam,
                                       LPARAM lparam, UINT_PTR subclass_id,
                                       DWORD_PTR ref_data) {
  (void)subclass_id;
  auto* self = reinterpret_cast<AiChatInput*>(ref_data);
  if (!self) return DefSubclassProc(hwnd, message, wparam, lparam);
  if(self->translating_ && message==WM_MBUTTONUP){
    PostMessageW(self->parent_,WM_MBUTTONUP,0,0);
    return 0;
  }
  if (self && self->translating_ && (message==WM_KILLFOCUS || (message==WM_KEYDOWN && wparam==VK_ESCAPE))) self->SetVisible(false);
  if (message == WM_GETDLGCODE) {
    return DefSubclassProc(hwnd, message, wparam, lparam) | DLGC_WANTALLKEYS |
           DLGC_WANTARROWS | DLGC_WANTCHARS;
  }
  if (message == WM_KEYDOWN && wparam == VK_RETURN && !self->ImeComposing()) {
    // Enter/Shift+Enter 的字符由 WM_CHAR 处理；这里吞掉默认提示音。
    return 0;
  }
  if (message == WM_CHAR && wparam == VK_RETURN) {
    if (self->ImeComposing()) return DefSubclassProc(hwnd, message, wparam, lparam);
    if (GetKeyState(VK_SHIFT) < 0) return DefSubclassProc(hwnd, message, wparam, lparam);
    self->TrySend();
    return 0;
  }
  if (message == WM_CHAR && wparam == VK_ESCAPE) return 0;
  return DefSubclassProc(hwnd, message, wparam, lparam);
}

}  // namespace dw::app
