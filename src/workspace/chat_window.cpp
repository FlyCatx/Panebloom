// 共享工作区窗口管理标题栏、主题、缩放和侧栏。RichEdit 只接收转义后的文本。
#include "workspace/chat_window.h"
#include "workspace/shared/workspace_rail.h"
#include "workspace/shared/input_dialog.h"
#include "common/strings.h"
#include "i18n/localization.h"
#include "ui/menu.h"
#include <windowsx.h>
#include <imm.h>
#include <richedit.h>
#include <fstream>
#include "workspace/notes/markdown_rtf.h"
#include <algorithm>

namespace dw::app {
namespace {
using i18n::S;
constexpr UINT kSendMessage = WM_APP + 41;

COLORREF Rgb(ui::Color c) {
  return RGB(int(c.r * 255 + .5f), int(c.g * 255 + .5f), int(c.b * 255 + .5f));
}

std::wstring Draft(HWND field) {
  std::wstring value(GetWindowTextLengthW(field) + 1, 0);
  value.resize(GetWindowTextW(field, value.data(), int(value.size())));
  return value;
}
}  // namespace

ChatWindow::~ChatWindow() { Destroy(); }
bool ChatWindow::Show(HWND owner, ai::Service* service, const std::string& id,
                      ui::ThemePreference pref, const std::string& accent, std::string* error) {
  if (!service || !service->FindConversation(id)) {
    if (error) *error = i18n::T(S::kChatUnavailable);
    return false;
  }
  service_ = service;
  if (!hwnd()) {
    Options opt;
    opt.class_name = L"DesktopWidget.AiChat";
    opt.title = L"AI";
    opt.inset_sidebar = true;
    opt.native_children = true;
    opt.width_dip = 1000;
    opt.height_dip = 690;
    opt.min_width_dip = 640;
    opt.min_height_dip = 420;
    if (!Create(owner, opt, error)) return false;
    static HMODULE rich = LoadLibraryExW(L"Msftedit.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    rich_ = rich != nullptr;
    transcript_ = CreateWindowExW(
        0, rich_ ? L"RICHEDIT50W" : L"EDIT", L"",
        WS_CHILD | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | (rich_ ? 0 : WS_VSCROLL), 0, 0, 0,
        0, hwnd(), nullptr, GetModuleHandleW(nullptr), nullptr);
    input_ = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_MULTILINE | ES_AUTOVSCROLL,
                             0, 0, 0, 0, hwnd(), nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!input_ || !transcript_) {
      if (error) *error = i18n::T(S::kChatUnavailable);
      Destroy();
      return false;
    }
    SendMessageW(input_, EM_SETLIMITTEXT, 65535, 0);
    if (rich_) SendMessageW(transcript_, EM_EXLIMITTEXT, 0, 2 * 1024 * 1024);
    old_input_proc_ = reinterpret_cast<WNDPROC>(
        SetWindowLongPtrW(input_, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(InputProc)));
    SetWindowLongPtrW(input_, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
    if (rich_) {
      SetWindowLongPtrW(transcript_, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
      old_transcript_proc_ = reinterpret_cast<WNDPROC>(
          SetWindowLongPtrW(transcript_, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(TranscriptProc)));
    }
    OnDpiChanged();
    if (rich_) SendMessageW(transcript_, EM_SETEVENTMASK, 0, ENM_REQUESTRESIZE | ENM_SCROLL);
  }
  SetTheme(pref, accent);
  Switch(id);
  if (IsIconic(hwnd())) ShowWindow(hwnd(), SW_RESTORE);
  SetForegroundWindow(hwnd());
  SetFocus(input_);
  return true;
}
void ChatWindow::OnDestroyed() {
  if (input_ && IsWindow(input_)) drafts_[conversation_id_] = Draft(input_);
  input_ = transcript_ = nullptr;
  conversation_id_.clear();
  if (font_) DeleteObject(font_);
  if (brush_) DeleteObject(brush_);
  font_ = nullptr;
  brush_ = nullptr;
}
void ChatWindow::OnDpiChanged() {
  if (!input_) return;
  auto old = font_;
  font_ = CreateFontW(-MulDiv(15, int(dpi()), 96), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0,
                      0, CLEARTYPE_QUALITY, 0, L"Microsoft YaHei UI");
  for (HWND field : {input_, transcript_})
    SendMessageW(field, WM_SETFONT, reinterpret_cast<WPARAM>(font_), TRUE);
  if (old) DeleteObject(old);
  OnResize();
}
void ChatWindow::OnThemeChanged() {
  if (!input_) return;
  if (brush_) DeleteObject(brush_);
  brush_ = CreateSolidBrush(Rgb(theme().palette.control));
  if (rich_) SendMessageW(transcript_, EM_SETBKGNDCOLOR, 0, Rgb(theme().palette.window));
  InvalidateRect(input_, nullptr, TRUE);
  RefreshTranscript(true);
}
void ChatWindow::Switch(const std::string& id) {
  if (id.empty() || !service_->FindConversation(id)) return;
  if (!conversation_id_.empty()) drafts_[conversation_id_] = Draft(input_);
  conversation_id_ = id;
  trash_ = false;
  preview_.clear();
  if (!drafts_.contains(id)) drafts_[id] = Utf8ToUtf16(service_->FindConversation(id)->draft);
  SetWindowTextW(input_, drafts_[id].c_str());
  RefreshTranscript(true);
  SetFocus(input_);
}
void ChatWindow::OnResize() {
  if (!input_) return;
  float w = body_rect().right, h = body_rect().bottom;
  side_ = w < 760 ? 176.f : 222.f;
  float mid = (w + side_) / 2, half = std::min(354.f, (w - side_) / 2 - 24);
  left_ = mid - half;
  right_ = mid + half;
  top_ = h - 121;
  auto px = [this](float n) { return int(n * dpi() / 96 + .5f); };
  MoveWindow(input_, px(left_ + 16), px(top_ + 12), px(half * 2 - 32), px(49), TRUE);
  MoveWindow(transcript_, px(left_), px(58), px(half * 2), px(std::max(1.f, top_ - 74)), TRUE);
  ShowWindow(transcript_, last_transcript_.empty() ? SW_HIDE : SW_SHOWNA);
  view_height_ = top_ - 74;
  if (rich_) SendMessageW(transcript_, EM_REQUESTRESIZE, 0, 0);
}
void ChatWindow::OnPaint(ui::Canvas& c) {
  if (!input_) return;
  const auto& p = theme().palette;
  float h = body_rect().bottom;
  links_.clear();
  auto label = [&](ui::RectF r, const std::wstring& text, float size, ui::Color color,
                   bool center = false) {
    ui::TextStyle s;
    s.size = size;
    s.weight = size >= 16 ? 600 : 400;
    if (center) s.align = ui::TextAlign::kCenter;
    c.DrawText(text, r, s, color);
  };
  PaintRail(c, {8, 8, side_, h - 8}, theme().dark);
  ui::RectF fresh{17, 59, side_ - 9, 95};
  c.FillRoundRect(fresh, 11, p.control);
  label(fresh, L"＋  " + std::wstring(i18n::TW(S::kNewAi)), 14, p.accent, true);
  links_.push_back({fresh, {}, {}});
  trash_button_ = {17, h - 55, side_ - 9, h - 19};
  if (trash_) c.FillRoundRect(trash_button_, 10, p.selected);
  ToolIcon(c, {20, h - 55, 51, h - 19}, 0xE74D, p.secondary, 14);
  label({54, h - 55, side_ - 13, h - 19}, i18n::TW(S::kChatTrash), 13, p.text);
  label({25, 108, side_, 136}, i18n::TW(trash_ ? S::kChatTrash : S::kAiHistory), 12, p.secondary);
  if (trash_ && service_->deleted().empty())
    label({25, 141, side_ - 12, 176}, i18n::TW(S::kChatTrashEmpty), 12, p.secondary);
  float y = 141;
  const auto& history = trash_ ? service_->deleted() : service_->conversations();
  int skip = scroll_;
  for (auto it = history.rbegin(); it != history.rend() && y + 36 < h - 60; ++it) {
    if (skip-- > 0) continue;
    ui::RectF row{17, y, side_ - 9, y + 34};
    if (it->id == conversation_id_) c.FillRoundRect(row, 9, p.selected);
    links_.push_back({row, it->id, {}});
    row.left += 9;
    label(row, it->title.empty() ? i18n::TW(S::kNewAi) : Utf8ToUtf16(it->title), 13, p.text);
    y += 37;
  }
  auto chat = service_->FindConversation(conversation_id_);
  auto model = chat ? Utf8ToUtf16(chat->model) : L"AI";
  label({side_ + 22, 0, right_ - 46, 50}, model, 16, p.text);
  if (!preview_.empty()) CloseButton(c, {right_ - 34, 11, right_ - 6, 39}, p.control, p.secondary);
  thumb_ = {};
  if (rich_ && !last_transcript_.empty() && content_height_ > view_height_ + 1) {
    POINT pos{};
    SendMessageW(transcript_, EM_GETSCROLLPOS, 0, reinterpret_cast<LPARAM>(&pos));
    const float height = std::max(26.f, view_height_ * view_height_ / content_height_);
    float fraction = std::clamp(pos.y * 96.f / dpi() / (content_height_ - view_height_), 0.f, 1.f);
    float top = 58 + (view_height_ - height) * fraction;
    float edge = body_rect().right - 7;
    thumb_ = {edge - 5, top, edge, top + height};
    c.FillRoundRect(thumb_, 2.5f, ui::WithAlpha(p.secondary, dragging_ ? .8f : .46f));
  }
  ui::RectF box{left_, top_, right_, top_ + 107};
  c.FillRoundRect(box, 22, p.control);
  c.StrokeRoundRect(box, 22, ui::WithAlpha(p.secondary, .32f), 1);
  label({left_ + 16, top_ + 65, right_ - 52, top_ + 101},
        L"＋  " + std::wstring(i18n::TW(S::kChatFile)), 13, p.secondary);
  c.FillCircle(right_ - 29, top_ + 81, 17, p.accent);
  label({right_ - 46, top_ + 64, right_ - 12, top_ + 98}, busy_ ? L"■" : L"↑", 17, p.white, true);
  label({left_ + 200, top_ + 65, right_ - 54, top_ + 101}, status_, 12, p.secondary);
  if (last_transcript_.empty()) {
    label({left_, std::max(60.f, top_ / 2 - 68), right_, std::max(106.f, top_ / 2 - 22)},
          i18n::TW(S::kAiGreeting), 22, p.text, true);
    y = std::max(112.f, top_ / 2 - 10);
    for (auto key : {S::kPromptOne, S::kPromptTwo, S::kPromptThree}) {
      if (y + 34 > top_ - 12) break;
      ui::RectF row{left_, y, right_, y + 34};
      c.FillRoundRect(row, 11, p.control);
      links_.push_back({row, {}, i18n::TW(key)});
      row.left += 12;
      label(row, i18n::TW(key), 13, p.text);
      y += 42;
    }
  }
}
void ChatWindow::OnMouseWheel(float x, float, int delta) {
  if (x > side_) {
    if (last_transcript_.empty()) return;
    if (rich_) {
      POINT pos{};
      SendMessageW(transcript_, EM_GETSCROLLPOS, 0, reinterpret_cast<LPARAM>(&pos));
      pos.y = std::max(0L, pos.y - MulDiv(delta, static_cast<int>(dpi()), 2 * WHEEL_DELTA));
      SendMessageW(transcript_, EM_SETSCROLLPOS, 0, reinterpret_cast<LPARAM>(&pos));
    } else
      SendMessageW(transcript_, EM_LINESCROLL, 0, -delta / 40);
    Invalidate();
    return;
  }
  scroll_ = std::clamp(
      scroll_ + (delta > 0 ? -1 : 1), 0,
      std::max(0, int(trash_ ? service_->deleted().size() : service_->conversations().size()) -
                      std::max(1, int((body_rect().bottom - 201) / 37))));
  Invalidate();
}
bool ChatWindow::OnMouseDown(float x, float y, int) {
  if (trash_button_.Contains(x, y)) {
    trash_ = !trash_;
    scroll_ = 0;
    Invalidate();
    return true;
  }
  if (thumb_.Height() > 0 && thumb_.Inset(-5).Contains(x, y)) {
    grab_ = y - thumb_.top;
    dragging_ = true;
    SetCapture(hwnd());
    Invalidate();
    return true;
  }
  for (auto link : links_)
    if (link.rect.Contains(x, y)) {
      if (!link.prompt.empty()) {
        SetWindowTextW(input_, link.prompt.c_str());
        SetFocus(input_);
        SendMessageW(input_, EM_SETSEL, WPARAM(-1), -1);
      } else if (!link.id.empty()) {
        if (trash_)
          ChangeHistory(link.id, ai::Service::HistoryAction::Restore);
        else
          Switch(link.id);
      } else if (auto chat = service_->FindConversation(conversation_id_)) {
        auto connection = chat->connection_id;
        scroll_ = 0;
        Switch(service_->NewConversation(connection));
      }
      return true;
    }
  if (HeaderControl(x, y)) {
    preview_.clear();
    RefreshTranscript(true);
    return true;
  }
  if (y >= top_ + 62 && y <= top_ + 106 && x >= left_ && x <= right_) {
    if (x > right_ - 52) {
      if (busy_)
        service_->StopConversation(conversation_id_);
      else
        SendCurrent();
    } else if (x < left_ + 200)
      Preview();
    return true;
  }
  return false;
}
// 文件在本地预览，不自动发送文件正文。
void ChatWindow::Preview() {
  std::wstring path;
  if (!PickNoteAttachment(hwnd(), false, &path)) return;
  std::filesystem::path file(path);
  auto ext = file.extension().wstring();
  CharLowerBuffW(ext.data(), DWORD(ext.size()));
  std::error_code ec;
  auto size = std::filesystem::file_size(file, ec);
  if (!ec && size > 0 && size <= 1048576 &&
      (ext == L".md" || ext == L".markdown" || ext == L".txt")) {
    std::string bytes(size, 0);
    std::ifstream stream(file, std::ios::binary);
    if (stream.read(bytes.data(), size) && bytes.find('\0') == bytes.npos &&
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bytes.data(), int(size), nullptr, 0)) {
      if (bytes.starts_with("\xef\xbb\xbf")) bytes.erase(0, 3);
      preview_ = "# " + Utf16ToUtf8(file.filename().wstring()) + "\n" + bytes;
      RefreshTranscript(true);
      return;
    }
  }
  ShowAlert(hwnd(), i18n::TW(S::kChatFileError), L"AI", MB_OK);
}
void ChatWindow::Refresh() {
  if (input_) RefreshTranscript(false);
}
void ChatWindow::RefreshTranscript(bool force) {
  auto chat = service_->FindConversation(conversation_id_);
  if (!chat) return;
  std::string text;
  if (preview_.empty()) {
    // 优先显示最近的完整消息，避免长会话把新回复挤出预览。
    size_t first = chat->messages.size();
    size_t bytes = 0;
    while (first) {
      const size_t next = chat->messages[first - 1].content.size() + 32;
      if (bytes && bytes + next > 512 * 1024) break;
      bytes += next;
      --first;
    }
    text.reserve(bytes);
    for (size_t i = first; i < chat->messages.size(); ++i) {
      const auto& message = chat->messages[i];
      text += "**";
      text += i18n::T(message.role == "user" ? S::kChatUser : S::kChatAssistant);
      text += "**\n";
      text += message.content;
      text += "\n\n";
    }
  } else if (force)
    text = preview_;
  const auto& state = service_->state();
  bool current = state.conversation_id == conversation_id_;
  const bool busy = current && (state.status == ai::ChatStatus::kConnecting ||
                                state.status == ai::ChatStatus::kStreaming);
  std::wstring status;
  if (busy)
    status = i18n::TW(state.status == ai::ChatStatus::kConnecting ? S::kAiStateConnecting
                                                                  : S::kAiStateStreaming);
  else if (current && state.status == ai::ChatStatus::kFailed)
    status = Utf8ToUtf16(state.error);
  else if (current && state.status == ai::ChatStatus::kCancelled)
    status = i18n::TW(S::kAiStateCancelled);
  if (status != status_ || busy != busy_) {
    busy_ = busy;
    status_ = status;
    Invalidate();
  }
  if (!force && (!preview_.empty() || text == last_transcript_)) return;
  const bool visibility_changed = text.empty() != last_transcript_.empty();
  last_transcript_.swap(text);
  if (visibility_changed) OnResize();
  if (rich_) {
    auto data = MarkdownRtf(last_transcript_, Rgb(theme().palette.text));
    SETTEXTEX opt{ST_DEFAULT, CP_ACP};
    SendMessageW(transcript_, EM_SETTEXTEX, reinterpret_cast<WPARAM>(&opt),
                 reinterpret_cast<LPARAM>(data.c_str()));
  } else
    SetWindowTextW(transcript_, Utf8ToUtf16(last_transcript_).c_str());
  if (rich_) SendMessageW(transcript_, EM_REQUESTRESIZE, 0, 0);
  const int caret = preview_.empty() ? GetWindowTextLengthW(transcript_) : 0;
  SendMessageW(transcript_, EM_SETSEL, caret, caret);
  SendMessageW(transcript_, EM_SCROLLCARET, 0, 0);
  SetTitle(L"AI · " +
           (chat->title.empty() ? std::wstring(i18n::TW(S::kNewAi)) : Utf8ToUtf16(chat->title)));
  Invalidate();
}
void ChatWindow::ScrollTo(float y) {
  const float track = view_height_ - thumb_.Height();
  if (track <= 0) return;
  const float ratio = std::clamp((y - grab_ - 58) / track, 0.f, 1.f);
  POINT pos{0, LONG((content_height_ - view_height_) * dpi() / 96 * ratio)};
  SendMessageW(transcript_, EM_SETSCROLLPOS, 0, reinterpret_cast<LPARAM>(&pos));
  Invalidate();
}
void ChatWindow::OnMouseMove(float, float y, bool down) {
  if (dragging_ && down && GetCapture() == hwnd()) ScrollTo(y);
}
void ChatWindow::OnMouseUp(float, float, int) {
  if (!dragging_) return;
  dragging_ = false;
  if (GetCapture() == hwnd()) ReleaseCapture();
  Invalidate();
}
void ChatWindow::HistoryMenu(POINT point) {
  auto it = std::find_if(links_.begin(), links_.end(), [&](const Link& row) {
    return !row.id.empty() && row.rect.Contains(point.x * 96.f / dpi(), point.y * 96.f / dpi());
  });
  if (it == links_.end()) return;
  // 菜单消息循环可能重绘列表，只保留稳定的会话 ID。
  const auto id = it->id;
  ClientToScreen(hwnd(), &point);
  ui::PopupMenu menu;
  std::vector<ui::MenuItem> items;
  if (trash_) {
    items.push_back({i18n::TW(S::kCommonRestore), L"", 2});
    items.push_back({i18n::TW(S::kChatPurge), L"", 3});
  } else
    items.push_back({i18n::TW(S::kAiDelete), L"", 1});
  int command = menu.ShowContext(hwnd(), point, std::move(items));
  using Action = ai::Service::HistoryAction;
  if (!valid()) return;
  if (command == 1) ChangeHistory(id, Action::Delete);
  if (command == 2) ChangeHistory(id, Action::Restore);
  if (command == 3 && ShowAlert(hwnd(), i18n::TW(S::kChatPurgeConfirm), i18n::TW(S::kChatPurge),
                                MB_OKCANCEL) == IDOK)
    ChangeHistory(id, Action::Purge);
}
void ChatWindow::ChangeHistory(const std::string& id, ai::Service::HistoryAction action) {
  using Action = ai::Service::HistoryAction;
  auto current = service_->FindConversation(conversation_id_);
  if (!current) return;
  auto connection = current->connection_id;
  if (action == Action::Delete) {
    if (id == conversation_id_) drafts_[id] = Draft(input_);
    if (drafts_.contains(id)) service_->SetDraft(id, Utf16ToUtf8(drafts_[id]));
  }
  std::string error;
  if (!service_->UpdateHistory(id, action, &error)) {
    ShowAlert(hwnd(), Utf8ToUtf16(error).c_str(), L"AI", MB_OK);
    return;
  }
  scroll_ = 0;
  if (action == Action::Purge)
    drafts_.erase(id);
  else if (action == Action::Restore)
    Switch(id);
  else if (id == conversation_id_) {
    auto next = service_->conversations().empty() ? service_->NewConversation(connection)
                                                  : service_->conversations().back().id;
    Switch(next);
  }
  Invalidate();
}
LRESULT ChatWindow::OnMessage(UINT msg, WPARAM wp, LPARAM lp) {
  if (msg == WM_RBUTTONUP) {
    HistoryMenu({GET_X_LPARAM(lp), GET_Y_LPARAM(lp)});
    return 1;
  }
  if (msg == WM_CAPTURECHANGED) dragging_ = false;
  if (msg == WM_COMMAND && reinterpret_cast<HWND>(lp) == transcript_ && HIWORD(wp) == EN_VSCROLL)
    Invalidate();
  if (msg == WM_NOTIFY && lp) {
    auto* note = reinterpret_cast<REQRESIZE*>(lp);
    if (note->nmhdr.hwndFrom == transcript_ && note->nmhdr.code == EN_REQUESTRESIZE) {
      content_height_ = (note->rc.bottom - note->rc.top) * 96.f / dpi();
      Invalidate();
      return 1;
    }
  }
  if (msg == kSendMessage) {
    if (!busy_) SendCurrent();
    return 1;
  }
  if (msg == WM_CTLCOLOREDIT || msg == WM_CTLCOLORSTATIC) {
    auto dc = reinterpret_cast<HDC>(wp);
    SetTextColor(dc, Rgb(theme().palette.text));
    SetBkColor(dc, Rgb(theme().palette.control));
    return reinterpret_cast<LRESULT>(brush_);
  }
  return 0;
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
    ShowAlert(hwnd(), Utf8ToUtf16(error).c_str(), L"AI", MB_OK | MB_ICONWARNING);
    return;
  }
  SetWindowTextW(input_, L"");
  preview_.clear();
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

// RichEdit 隐藏原生滚动条后不再处理滚轮，仍由它负责选择和键盘导航。
LRESULT CALLBACK ChatWindow::TranscriptProc(HWND field, UINT msg, WPARAM wp, LPARAM lp) {
  auto* self = reinterpret_cast<ChatWindow*>(GetWindowLongPtrW(field, GWLP_USERDATA));
  if (!self || !self->old_transcript_proc_) return DefWindowProcW(field, msg, wp, lp);
  if (msg == WM_MOUSEWHEEL && !(GET_KEYSTATE_WPARAM(wp) & MK_CONTROL)) {
    self->OnMouseWheel(self->right_, 0, GET_WHEEL_DELTA_WPARAM(wp));
    return 0;
  }
  return CallWindowProcW(self->old_transcript_proc_, field, msg, wp, lp);
}

LRESULT CALLBACK ChatWindow::InputProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
  auto* self = reinterpret_cast<ChatWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  if (self && message == WM_KEYDOWN && wparam == VK_RETURN) {
    const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
    if (!shift && !self->ImeComposing()) {
      PostMessageW(self->hwnd(), kSendMessage, 0, 0);
      return 0;
    }
  }
  if (self && self->old_input_proc_) {
    return CallWindowProcW(self->old_input_proc_, hwnd, message, wparam, lparam);
  }
  return DefWindowProcW(hwnd, message, wparam, lparam);
}

}  // namespace dw::app
