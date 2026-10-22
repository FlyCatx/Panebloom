/*
 * 功能：在桌面便签组件位置承载标题/正文的原生编辑会话。
 * 结构：以组件窗口为 owner 的无边框宿主窗口承载 EDIT 与自绘按钮；宿主按组件
 * 屏幕矩形和圆角 region 定位，随组件移动/缩放更新，不随页面滚动漂移。
 * 主要函数：Begin、Save、Cancel、Layout、HostProc、EditProc。
 * 线程：仅 UI 线程；EDIT 保留系统 IME、选择、撤销、剪贴板和读屏。
 */
#include "app/inline_note_editor.h"

#include <commctrl.h>
#include <imm.h>
#include <windowsx.h>

#include <algorithm>
#include <cwchar>
#include <mutex>
#include <vector>

#include "common/log.h"
#include "common/strings.h"
#include "i18n/localization.h"
#include "window/widget_window.h"

namespace dw::app {
namespace {

using i18n::S;
using i18n::T;

constexpr wchar_t kHostClass[] = L"DesktopWidget.NoteInlineHost";
constexpr int kTitleEdit = 501;
constexpr int kBodyEdit = 502;
constexpr int kSaveButton = 503;
constexpr int kCancelButton = 505;
constexpr UINT kRelayoutMessage = WM_APP + 42;

constexpr COLORREF kHostBackground = RGB(14, 22, 35);
constexpr COLORREF kEditBackground = RGB(22, 33, 50);
constexpr COLORREF kText = RGB(242, 245, 250);
constexpr COLORREF kMuted = RGB(154, 164, 178);
constexpr COLORREF kBorder = RGB(61, 78, 101);
constexpr COLORREF kAccent = RGB(10, 132, 255);
constexpr COLORREF kDanger = RGB(232, 92, 92);

std::once_flag g_register_once;

std::wstring WF(S id) { return Utf8ToUtf16(std::string(T(id))); }

void DrawLine(HDC dc, const std::wstring& text, RECT rect, COLORREF color,
              UINT align = DT_LEFT) {
  SetBkMode(dc, TRANSPARENT);
  SetTextColor(dc, color);
  DrawTextW(dc, text.c_str(), static_cast<int>(text.size()), &rect,
            align | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
}

}  // namespace

InlineNoteEditor::~InlineNoteEditor() { Close(false); }

bool InlineNoteEditor::Begin(HWND widget_window, const std::string& widget_id,
                             content::Store* store, const std::string& note_id, bool read_only,
                             const InlineNoteDraft* draft, std::function<void()> on_changed,
                             std::function<void()> on_closed,
                             std::function<void(const std::string&, const InlineNoteDraft&)>
                                 on_retained,
                             std::string* error) {
  if (!widget_window || !IsWindow(widget_window)) {
    if (error) *error = "note editor requires a live widget window";
    return false;
  }
  if (!store) {
    if (error) *error = "note editor requires a content store";
    return false;
  }
  const content::Note* note = store->FindNote(note_id);
  if (!note) {
    if (error) *error = "note not found";
    return false;
  }
  if (host_) {
    if (widget_id_ == widget_id && note_id_ == note_id) {
      Layout();
      SetFocus(body_edit_);
      return true;
    }
    if (!CommitPending()) {
      if (error) *error = "could not save the previous note";
      return false;
    }
    Close(false);
  }
  parent_ = widget_window;
  store_ = store;
  widget_id_ = widget_id;
  note_id_ = note_id;
  read_only_ = read_only;
  on_changed_ = std::move(on_changed);
  on_closed_ = std::move(on_closed);
  on_retained_ = std::move(on_retained);
  revision_ = note->revision;
  dirty_ = false;
  loading_ = true;
  status_.clear();
  status_error_ = false;

  dpi_ = GetDpiForWindow(parent_);
  if (dpi_ == 0) dpi_ = 96;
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
  // DirectComposition 与 UpdateLayeredWindow 都会遮住子 HWND，因此输入宿主
  // 是以组件为 owner 的无边框弹出层；它按组件的屏幕矩形和圆角 region 精确
  // 裁切并随组件移动，不是随页面滚动漂移的通用顶层 EDIT。
  host_ = CreateWindowExW(WS_EX_TOOLWINDOW, kHostClass, L"",
                          WS_POPUP | WS_CLIPSIBLINGS | WS_CLIPCHILDREN, 0, 0, 1, 1, parent_,
                          nullptr, GetModuleHandleW(nullptr), this);
  if (!host_) {
    if (error) *error = "cannot create inline note host: " + Win32ErrorText(GetLastError());
    Close(false);
    return false;
  }
  CreateControls();
  if (!title_edit_ || !body_edit_ || !save_button_) {
    if (error) *error = "cannot create inline note controls";
    Close(false);
    return false;
  }
  ApplyFonts();
  ApplyColors();
  SetWindowTextW(title_edit_, Utf8ToUtf16(draft && draft->dirty ? draft->title : note->title)
                                   .c_str());
  SetWindowTextW(body_edit_, Utf8ToUtf16(draft && draft->dirty ? draft->body : note->body)
                                  .c_str());
  if (draft && draft->dirty) {
    revision_ = draft->revision != 0 ? draft->revision : note->revision;
    dirty_ = true;
  }
  loading_ = false;
  if (read_only_) {
    SendMessageW(title_edit_, EM_SETREADONLY, TRUE, 0);
    SendMessageW(body_edit_, EM_SETREADONLY, TRUE, 0);
    EnableWindow(save_button_, FALSE);
  }
  UpdateStatus(dirty_ ? WF(S::kNoteStatusUnsaved) : WF(S::kStatusSaved), false);
  if (auto* widget =
          reinterpret_cast<window::WidgetWindow*>(GetWindowLongPtrW(parent_, GWLP_USERDATA))) {
    widget->SetInlineEditing(true);
    widget->SetInlineHost(host_);
  }
  Layout();
  ShowWindow(host_, SW_SHOWNA);
  SetForegroundWindow(host_);
  SetFocus(body_edit_);
  LogInfo("note.inline.open", {{"widget", widget_id_}, {"note", note_id_}});
  return true;
}

void InlineNoteEditor::CreateControls() {
  title_edit_ = CreateWindowExW(0, L"EDIT", L"",
                                WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_LEFT | ES_AUTOHSCROLL,
                                0, 0, 0, 0, host_,
                                reinterpret_cast<HMENU>(static_cast<INT_PTR>(kTitleEdit)),
                                GetModuleHandleW(nullptr), nullptr);
  body_edit_ = CreateWindowExW(0, L"EDIT", L"",
                               WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | ES_LEFT |
                                   ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN | ES_NOHIDESEL,
                               0, 0, 0, 0, host_,
                               reinterpret_cast<HMENU>(static_cast<INT_PTR>(kBodyEdit)),
                               GetModuleHandleW(nullptr), nullptr);
  save_button_ = CreateWindowExW(0, L"BUTTON", WF(S::kBtnSave).c_str(),
                                 WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, 0, 0, 0,
                                 0, host_,
                                 reinterpret_cast<HMENU>(static_cast<INT_PTR>(kSaveButton)),
                                 GetModuleHandleW(nullptr), nullptr);
  // 取消按钮由宿主自绘并命中：按钮子窗口在部分 DPI 组合下不进入 owner-draw
  // 绘制，宿主自绘保证文字和边框始终可见；保存按钮仍保留原生键盘语义。
  SetWindowSubclass(title_edit_, EditProc, 1, reinterpret_cast<DWORD_PTR>(this));
  SetWindowSubclass(body_edit_, EditProc, 2, reinterpret_cast<DWORD_PTR>(this));
}

void InlineNoteEditor::ApplyFonts() {
  if (font_) DeleteObject(font_);
  if (title_font_) DeleteObject(title_font_);
  LOGFONTW logfont{};
  logfont.lfHeight = -MulDiv(11, static_cast<int>(dpi_), 72);
  logfont.lfWeight = FW_NORMAL;
  logfont.lfCharSet = DEFAULT_CHARSET;
  wcscpy_s(logfont.lfFaceName, L"Microsoft YaHei UI");
  font_ = CreateFontIndirectW(&logfont);
  logfont.lfWeight = FW_SEMIBOLD;
  logfont.lfHeight = -MulDiv(12, static_cast<int>(dpi_), 72);
  title_font_ = CreateFontIndirectW(&logfont);
  if (title_edit_)
    SendMessageW(title_edit_, WM_SETFONT, reinterpret_cast<WPARAM>(title_font_), TRUE);
  if (body_edit_) SendMessageW(body_edit_, WM_SETFONT, reinterpret_cast<WPARAM>(font_), TRUE);
  if (save_button_) SendMessageW(save_button_, WM_SETFONT, reinterpret_cast<WPARAM>(font_), TRUE);
  if (cancel_button_)
    SendMessageW(cancel_button_, WM_SETFONT, reinterpret_cast<WPARAM>(font_), TRUE);
}

void InlineNoteEditor::ApplyColors() {
  if (background_brush_) DeleteObject(background_brush_);
  if (edit_brush_) DeleteObject(edit_brush_);
  background_brush_ = CreateSolidBrush(kHostBackground);
  edit_brush_ = CreateSolidBrush(kEditBackground);
}

int InlineNoteEditor::Scale(int value) const {
  return MulDiv(value, static_cast<int>(dpi_), 96);
}

void InlineNoteEditor::Layout() {
  if (!host_) return;
  RECT client{};
  GetClientRect(host_, &client);
  const int margin = Scale(12);
  const int label_height = Scale(17);
  const int edit_height = Scale(29);
  const int gap = Scale(7);
  const int button_height = Scale(31);
  const int button_width = Scale(86);
  const int width = std::max(1, static_cast<int>(client.right) - margin * 2);
  if (width <= 1) return;
  int y = margin;
  y += label_height;
  if (title_edit_) {
    SetWindowPos(title_edit_, nullptr, margin, y, width, edit_height, SWP_NOZORDER);
  }
  y += edit_height + gap;
  y += label_height;
  const int buttons_top =
      std::max(y + edit_height,
               static_cast<int>(client.bottom) - margin - button_height - Scale(26));
  const int body_height = std::max(edit_height, buttons_top - gap - y);
  if (body_edit_) {
    SetWindowPos(body_edit_, nullptr, margin, y, width, body_height, SWP_NOZORDER);
  }
  const int button_y = static_cast<int>(client.bottom) - margin - button_height;
  if (save_button_) {
    SetWindowPos(save_button_, nullptr, margin + width - button_width * 2 - gap, button_y,
                 button_width, button_height, SWP_NOZORDER | SWP_SHOWWINDOW);
    InvalidateRect(save_button_, nullptr, TRUE);
  }
  InvalidateRect(host_, nullptr, TRUE);
}

void InlineNoteEditor::UpdateStatus(const std::wstring& text, bool error) {
  status_ = text;
  status_error_ = error;
  if (host_) InvalidateRect(host_, nullptr, FALSE);
}

void InlineNoteEditor::MarkDirty() {
  if (read_only_ || loading_) return;
  dirty_ = true;
  UpdateStatus(WF(S::kNoteStatusUnsaved), false);
}

std::wstring InlineNoteEditor::ReadText(HWND edit) const {
  if (!edit) return {};
  const int length = GetWindowTextLengthW(edit);
  if (length <= 0) return {};
  std::vector<wchar_t> buffer(static_cast<size_t>(length) + 1, L'\0');
  const int written = GetWindowTextW(edit, buffer.data(), length + 1);
  if (written <= 0) return {};
  return std::wstring(buffer.data(), static_cast<size_t>(written));
}

bool InlineNoteEditor::ImeComposing() const {
  HWND focus = GetFocus();
  if (!focus) focus = body_edit_;
  HIMC context = ImmGetContext(focus);
  if (!context) return false;
  const LONG length = ImmGetCompositionStringW(context, GCS_COMPSTR, nullptr, 0);
  ImmReleaseContext(focus, context);
  return length > 0;
}

bool InlineNoteEditor::Save() {
  if (!host_ || !store_) return false;
  if (read_only_) {
    Close(false);
    return true;
  }
  const content::Note* note = store_->FindNote(note_id_);
  if (!note) {
    UpdateStatus(WF(S::kNoteDeletedNotice), true);
    return false;
  }
  const std::string title = Utf16ToUtf8(ReadText(title_edit_));
  const std::string body = Utf16ToUtf8(ReadText(body_edit_));
  if (title.size() > content::Store::kMaxNoteTitleBytes ||
      body.size() > content::Store::kMaxNoteBodyBytes) {
    UpdateStatus(WF(S::kNoteTooLong), true);
    return false;
  }
  UpdateStatus(WF(S::kStatusSaving), false);
  const content::Result result = store_->UpdateNote(note_id_, revision_, title, body);
  if (!result.ok()) {
    if (result.code == content::ResultCode::kConflict) {
      UpdateStatus(WF(S::kStatusConflict), true);
    } else {
      UpdateStatus(Utf8ToUtf16(i18n::F(S::kStatusSaveFailed, result.message)), true);
    }
    return false;
  }
  const content::Note* updated = store_->FindNote(note_id_);
  if (updated) revision_ = updated->revision;
  dirty_ = false;
  UpdateStatus(WF(S::kStatusSaved), false);
  LogInfo("note.inline.saved", {{"widget", widget_id_}, {"note", note_id_}});
  if (on_changed_) on_changed_();
  Close(false);
  return true;
}

bool InlineNoteEditor::CommitPending() {
  if (!host_) return true;
  if (!dirty_ || read_only_) return true;
  return Save();
}

void InlineNoteEditor::Cancel() {
  if (!host_) return;
  if (dirty_ && !read_only_) {
    const int choice = MessageBoxW(host_, WF(S::kNoteCloseConfirm).c_str(),
                                  WF(S::kNoteSaveFailedTitle).c_str(),
                                  MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2);
    if (choice != IDYES) return;
  }
  dirty_ = false;
  Close(false);
}

void InlineNoteEditor::DetachForWindowDestroy() {
  if (!host_) return;
  retain_on_destroy_ = dirty_ && !read_only_;
  closing_ = true;
  HWND host = host_;
  // 先断开 GWLP_USERDATA，再销毁宿主；否则窗口销毁消息会回调已经释放的
  // InlineNoteEditor 对象。宿主是 owner 弹层，不随组件自动销毁。
  SetWindowLongPtrW(host, GWLP_USERDATA, 0);
  host_ = nullptr;
  title_edit_ = nullptr;
  body_edit_ = nullptr;
  save_button_ = nullptr;
  cancel_button_ = nullptr;
  parent_ = nullptr;
  DestroyWindow(host);
}

bool InlineNoteEditor::SnapshotDraft(InlineNoteDraft* draft) const {
  if (!draft || !host_) return false;
  draft->title = Utf16ToUtf8(ReadText(title_edit_));
  draft->body = Utf16ToUtf8(ReadText(body_edit_));
  draft->dirty = dirty_;
  draft->revision = revision_;
  return true;
}

void InlineNoteEditor::Close(bool keep_draft) {
  if (!host_) {
    if (font_) DeleteObject(font_);
    if (title_font_) DeleteObject(title_font_);
    if (background_brush_) DeleteObject(background_brush_);
    if (edit_brush_) DeleteObject(edit_brush_);
    font_ = nullptr;
    title_font_ = nullptr;
    background_brush_ = nullptr;
    edit_brush_ = nullptr;
    return;
  }
  closing_ = true;
  retain_on_destroy_ = keep_draft && dirty_ && !read_only_;
  if (retain_on_destroy_ && on_retained_) {
    InlineNoteDraft draft;
    draft.title = Utf16ToUtf8(ReadText(title_edit_));
    draft.body = Utf16ToUtf8(ReadText(body_edit_));
    draft.dirty = true;
    draft.revision = revision_;
    on_retained_(widget_id_, draft);
  }
  HWND host = host_;
  HWND old_parent = parent_;
  const std::string closing_note = note_id_;
  host_ = nullptr;
  DestroyWindow(host);
  if (old_parent && IsWindow(old_parent)) {
    if (auto* widget = reinterpret_cast<window::WidgetWindow*>(
            GetWindowLongPtrW(old_parent, GWLP_USERDATA))) {
      widget->SetInlineHost(nullptr);
      widget->SetInlineEditing(false);
      widget->RequestRender(0);
    }
  }
  if (font_) DeleteObject(font_);
  if (title_font_) DeleteObject(title_font_);
  if (background_brush_) DeleteObject(background_brush_);
  if (edit_brush_) DeleteObject(edit_brush_);
  font_ = nullptr;
  title_font_ = nullptr;
  background_brush_ = nullptr;
  edit_brush_ = nullptr;
  title_edit_ = nullptr;
  body_edit_ = nullptr;
  save_button_ = nullptr;
  cancel_button_ = nullptr;
  parent_ = nullptr;
  widget_id_.clear();
  note_id_.clear();
  dirty_ = false;
  closing_ = false;
  retain_on_destroy_ = false;
  if (on_closed_) on_closed_();
  LogInfo("note.inline.close", {{"note", closing_note}});
}

LRESULT CALLBACK InlineNoteEditor::HostProc(HWND hwnd, UINT message, WPARAM wparam,
                                            LPARAM lparam) {
  if (message == WM_NCCREATE) {
    auto* create = reinterpret_cast<CREATESTRUCTW*>(lparam);
    auto* self = static_cast<InlineNoteEditor*>(create->lpCreateParams);
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    if (self) self->host_ = hwnd;
  }
  auto* self = reinterpret_cast<InlineNoteEditor*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  if (!self) return DefWindowProcW(hwnd, message, wparam, lparam);
  return self->HandleHost(hwnd, message, wparam, lparam);
}

LRESULT InlineNoteEditor::HandleHost(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
  switch (message) {
    case WM_ERASEBKGND: {
      HDC dc = reinterpret_cast<HDC>(wparam);
      RECT client{};
      GetClientRect(hwnd, &client);
      FillRect(dc, &client, background_brush_);
      return 1;
    }
    case WM_PAINT: {
      PAINTSTRUCT paint{};
      HDC dc = BeginPaint(hwnd, &paint);
      RECT client{};
      GetClientRect(hwnd, &client);
      FillRect(dc, &client, background_brush_);
      const int margin = Scale(12);
      const int label_height = Scale(17);
      const int edit_height = Scale(29);
      const int gap = Scale(7);
      const int button_height = Scale(31);
      int y = margin;
      DrawLine(dc, WF(S::kNoteTitleLabel),
               RECT{margin, y, client.right - margin, y + label_height}, kMuted);
      y += label_height + edit_height + gap;
      DrawLine(dc, WF(S::kNoteBodyLabel),
               RECT{margin, y, client.right - margin, y + label_height}, kMuted);
      y += label_height;
      const int body_top = y;
      const int buttons_top =
          std::max(body_top + edit_height,
                   static_cast<int>(client.bottom) - margin - button_height - Scale(26));
      const int status_top = buttons_top + Scale(5);
      if (!status_.empty()) {
        RECT status_rect{margin, status_top, client.right - margin - Scale(190),
                         status_top + Scale(20)};
        DrawLine(dc, status_, status_rect, status_error_ ? kDanger : kMuted);
      }
      const int button_width = Scale(86);
      const int button_y = static_cast<int>(client.bottom) - margin - button_height;
      const int width = std::max(1, static_cast<int>(client.right) - margin * 2);
      RECT cancel_rect{margin + width - button_width, button_y, margin + width,
                       button_y + button_height};
      HBRUSH cancel_fill = CreateSolidBrush(RGB(28, 39, 56));
      FillRect(dc, &cancel_rect, cancel_fill);
      DeleteObject(cancel_fill);
      HPEN cancel_pen = CreatePen(PS_SOLID, 1, kBorder);
      HGDIOBJ cancel_old_pen = SelectObject(dc, cancel_pen);
      HGDIOBJ cancel_old_brush = SelectObject(dc, GetStockObject(NULL_BRUSH));
      Rectangle(dc, cancel_rect.left, cancel_rect.top, cancel_rect.right, cancel_rect.bottom);
      SelectObject(dc, cancel_old_brush);
      SelectObject(dc, cancel_old_pen);
      DeleteObject(cancel_pen);
      DrawLine(dc, WF(S::kBtnCancel), cancel_rect, kText, DT_CENTER);
      HPEN border_pen = CreatePen(PS_SOLID, 1, kBorder);
      HGDIOBJ old_pen = SelectObject(dc, border_pen);
      HGDIOBJ old_brush = SelectObject(dc, GetStockObject(NULL_BRUSH));
      Rectangle(dc, 0, 0, client.right, client.bottom);
      SelectObject(dc, old_brush);
      SelectObject(dc, old_pen);
      DeleteObject(border_pen);
      EndPaint(hwnd, &paint);
      return 0;
    }
    case WM_SIZE: {
      const int radius = Scale(14);
      HRGN region = CreateRoundRectRgn(0, 0, LOWORD(lparam) + 1, HIWORD(lparam) + 1,
                                       radius * 2, radius * 2);
      if (region) SetWindowRgn(hwnd, region, TRUE);
      Layout();
      return 0;
    }
    case kRelayoutMessage:
      Layout();
      return 0;
    case WM_COMMAND: {
      const int id = LOWORD(wparam);
      const int code = HIWORD(wparam);
      if ((id == kTitleEdit || id == kBodyEdit) && code == EN_CHANGE) {
        MarkDirty();
        return 0;
      }
      if (id == kSaveButton && code == BN_CLICKED) {
        Save();
        return 0;
      }
      if (id == kCancelButton && code == BN_CLICKED) {
        Cancel();
        return 0;
      }
      return 0;
    }
    case WM_DRAWITEM: {
      auto* item = reinterpret_cast<DRAWITEMSTRUCT*>(lparam);
      if (!item || !item->hwndItem) return 0;
      const bool save = item->CtlID == kSaveButton;
      const bool pressed = (item->itemState & ODS_SELECTED) != 0;
      const bool disabled = (item->itemState & ODS_DISABLED) != 0;
      RECT local{0, 0, item->rcItem.right - item->rcItem.left,
                 item->rcItem.bottom - item->rcItem.top};
      HBRUSH fill = CreateSolidBrush(save ? (pressed ? RGB(8, 105, 205) : kAccent)
                                          : (pressed ? RGB(32, 45, 64) : RGB(28, 39, 56)));
      FillRect(item->hDC, &local, fill);
      DeleteObject(fill);
      HPEN pen = CreatePen(PS_SOLID, 1, save ? kAccent : kBorder);
      HGDIOBJ old_pen = SelectObject(item->hDC, pen);
      HGDIOBJ old_brush = SelectObject(item->hDC, GetStockObject(NULL_BRUSH));
      Rectangle(item->hDC, local.left, local.top, local.right, local.bottom);
      SelectObject(item->hDC, old_brush);
      SelectObject(item->hDC, old_pen);
      DeleteObject(pen);
      const std::wstring label = save ? WF(S::kBtnSave) : WF(S::kBtnCancel);
      DrawLine(item->hDC, label, local, disabled ? kMuted : kText, DT_CENTER);
      if ((item->itemState & ODS_FOCUS) != 0) {
        RECT focus = local;
        InflateRect(&focus, -3, -3);
        DrawFocusRect(item->hDC, &focus);
      }
      return TRUE;
    }
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORBTN: {
      HDC dc = reinterpret_cast<HDC>(wparam);
      SetTextColor(dc, kText);
      SetBkColor(dc, kEditBackground);
      return reinterpret_cast<LRESULT>(edit_brush_);
    }
    case WM_LBUTTONUP: {
      POINT point{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
      RECT client{};
      GetClientRect(hwnd, &client);
      const int margin = Scale(12);
      const int width = std::max(1, static_cast<int>(client.right) - margin * 2);
      const int button_width = Scale(86);
      const int button_height = Scale(31);
      RECT cancel_rect{margin + width - button_width,
                       static_cast<int>(client.bottom) - margin - button_height,
                       margin + width,
                       static_cast<int>(client.bottom) - margin};
      if (PtInRect(&cancel_rect, point)) {
        Cancel();
      }
      return 0;
    }
    case WM_SETCURSOR:
      SetCursor(LoadCursorW(nullptr, IDC_ARROW));
      return TRUE;
    case WM_CLOSE:
      Cancel();
      return 0;
    case WM_DESTROY:
      if (retain_on_destroy_ && on_retained_ && !widget_id_.empty()) {
        InlineNoteDraft draft;
        draft.title = Utf16ToUtf8(ReadText(title_edit_));
        draft.body = Utf16ToUtf8(ReadText(body_edit_));
        draft.dirty = true;
        draft.revision = revision_;
        on_retained_(widget_id_, draft);
      }
      return 0;
    case WM_NCDESTROY:
      SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
      host_ = nullptr;
      return 0;
    default:
      return DefWindowProcW(hwnd, message, wparam, lparam);
  }
}

LRESULT CALLBACK InlineNoteEditor::EditProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam,
                                            UINT_PTR subclass_id, DWORD_PTR ref_data) {
  auto* self = reinterpret_cast<InlineNoteEditor*>(ref_data);
  if (message == WM_KEYDOWN) {
    const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    if (ctrl && (wparam == 'S' || wparam == 's')) {
      PostMessageW(GetParent(hwnd), WM_COMMAND, MAKEWPARAM(kSaveButton, BN_CLICKED), 0);
      return 0;
    }
    if (wparam == VK_ESCAPE) {
      if (self && self->ImeComposing()) return DefSubclassProc(hwnd, message, wparam, lparam);
      PostMessageW(GetParent(hwnd), WM_COMMAND, MAKEWPARAM(kCancelButton, BN_CLICKED), 0);
      return 0;
    }
  }
  if (message == WM_NCDESTROY) RemoveWindowSubclass(hwnd, EditProc, subclass_id);
  return DefSubclassProc(hwnd, message, wparam, lparam);
}

}  // namespace dw::app
