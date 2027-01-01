#include "ui/brand.h"
#include "ui/chrome.h"
// 便签文本编辑和保存。主要接口为 NoteEditor::Show、NoteEditor::Close、NoteEditor::Scale。
#include "workspace/shared/input_dialog.h"
#include "app/editor/note_editor.h"

#include <imm.h>
#include <windowsx.h>

#include <algorithm>
#include <cwchar>
#include <mutex>
#include <vector>

#include "common/log.h"
#include "common/strings.h"
#include "i18n/localization.h"

namespace dw::app {
namespace {

using i18n::S;
using i18n::T;

constexpr wchar_t kEditorClass[] = L"DesktopWidget.NoteEditor";
constexpr UINT_PTR kAutosaveTimer = 7;
constexpr int kTitleEdit = 101;
constexpr int kBodyEdit = 102;
constexpr int kStatus = 103;
constexpr int kSaveButton = 104;
constexpr int kCloseButton = 105;

std::once_flag g_register_once;

}  // namespace

NoteEditor::~NoteEditor() { Close(); }

bool NoteEditor::Show(HWND owner, content::Store* store, const std::string& note_id,
                      bool read_only, std::function<void(const std::string&)> on_changed,
                      std::function<void(const std::string&)> on_closed, std::string* error) {
  if (!store) {
    if (error) *error = "note editor requires a content store";
    return false;
  }
  if (hwnd_) {
    if (note_id_ == note_id && read_only_ == read_only) {
      Refresh();
      SetForegroundWindow(hwnd_);
      SetFocus(body_edit_);
      return true;
    }
    if (dirty_ && !Commit(true)) {
      if (error) *error = "could not save the previous note";
      return false;
    }
    DestroyWindow(hwnd_);
    hwnd_ = nullptr;
  }
  std::call_once(g_register_once, [] {
    WNDCLASSEXW window_class{};
    window_class.cbSize = sizeof(window_class);
    window_class.style = CS_HREDRAW | CS_VREDRAW;
    window_class.lpfnWndProc = WindowProc;
    window_class.hInstance = GetModuleHandleW(nullptr);
  window_class.hIcon = dw::ui::BrandIcon(false);
  window_class.hIconSm = dw::ui::BrandIcon(true);
    window_class.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    window_class.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    window_class.lpszClassName = kEditorClass;
    RegisterClassExW(&window_class);
  });
  owner_ = owner;
  store_ = store;
  note_id_ = note_id;
  read_only_ = read_only;
  on_changed_ = std::move(on_changed);
  on_closed_ = std::move(on_closed);
  dpi_ = owner ? GetDpiForWindow(owner) : GetDpiForSystem();
  if (dpi_ == 0) dpi_ = 96;
  const std::wstring title = Utf8ToUtf16(std::string(T(S::kNoteWindowTitle)) + " - " +
                                         (store->FindNote(note_id)
                                              ? (store->FindNote(note_id)->title.empty()
                                                     ? std::string(T(S::kNoteWindowTitle))
                                                     : store->FindNote(note_id)->title)
                                              : std::string(T(S::kErrNoteMissing))));
  hwnd_ = CreateWindowExW(WS_EX_APPWINDOW, kEditorClass, title.c_str(),
                          WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT,
                          Scale(640), Scale(520), nullptr, nullptr,
                          GetModuleHandleW(nullptr), this);
  if (!hwnd_) {
    if (error) *error = "cannot create note editor window: " + Win32ErrorText(GetLastError());
    return false;
  }
  ApplyFonts();
  title_label_ = CreateWindowExW(0, L"STATIC", Utf8ToUtf16(T(S::kNoteTitleLabel)).c_str(),
                                 WS_CHILD | WS_VISIBLE | SS_LEFT, 0, 0, 0, 0, hwnd_,
                                 reinterpret_cast<HMENU>(static_cast<INT_PTR>(1)),
                                 GetModuleHandleW(nullptr), nullptr);
  title_edit_ = CreateWindowExW(0, L"EDIT", L"",
                                WS_CHILD | WS_VISIBLE | ES_LEFT | ES_AUTOHSCROLL, 0, 0, 0, 0,
                                hwnd_,
                                reinterpret_cast<HMENU>(static_cast<INT_PTR>(kTitleEdit)),
                                GetModuleHandleW(nullptr), nullptr);
  body_label_ = CreateWindowExW(0, L"STATIC", Utf8ToUtf16(T(S::kNoteBodyLabel)).c_str(),
                                WS_CHILD | WS_VISIBLE | SS_LEFT, 0, 0, 0, 0, hwnd_,
                                reinterpret_cast<HMENU>(static_cast<INT_PTR>(2)),
                                GetModuleHandleW(nullptr), nullptr);
  body_edit_ = CreateWindowExW(
      0, L"EDIT", L"",
      WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_LEFT | ES_MULTILINE | ES_AUTOVSCROLL |
          ES_WANTRETURN | ES_NOHIDESEL | WS_VSCROLL,
      0, 0, 0, 0, hwnd_,
      reinterpret_cast<HMENU>(static_cast<INT_PTR>(kBodyEdit)), GetModuleHandleW(nullptr),
      nullptr);
  status_ = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_LEFT, 0, 0, 0, 0,
                            hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kStatus)),
                            GetModuleHandleW(nullptr), nullptr);
  save_button_ = CreateWindowExW(0, L"BUTTON", Utf8ToUtf16(T(S::kBtnSave)).c_str(),
                                 WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, 0, 0, 0,
                                 0, hwnd_,
                                 reinterpret_cast<HMENU>(static_cast<INT_PTR>(kSaveButton)),
                                 GetModuleHandleW(nullptr), nullptr);
  close_button_ = CreateWindowExW(0, L"BUTTON", Utf8ToUtf16(T(S::kBtnClose)).c_str(),
                                  WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, 0, 0, 0,
                                  0, hwnd_,
                                  reinterpret_cast<HMENU>(static_cast<INT_PTR>(kCloseButton)),
                                  GetModuleHandleW(nullptr), nullptr);
  if (!title_label_ || !title_edit_ || !body_label_ || !body_edit_ || !status_ ||
      !save_button_ || !close_button_) {
    if (error) *error = "cannot create note editor controls";
    DestroyWindow(hwnd_);
    hwnd_ = nullptr;
    return false;
  }
  ApplyFonts();
  if (!LoadNote(error)) {
    DestroyWindow(hwnd_);
    hwnd_ = nullptr;
    return false;
  }
  Layout();
  RECT work{};
  SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
  RECT window{};
  GetWindowRect(hwnd_, &window);
  const int width = window.right - window.left;
  const int height = window.bottom - window.top;
  SetWindowPos(hwnd_, HWND_TOP, work.left + (work.right - work.left - width) / 2,
               work.top + (work.bottom - work.top - height) / 2, 0, 0,
               SWP_NOSIZE | SWP_SHOWWINDOW);
  SetForegroundWindow(hwnd_);
  SetFocus(body_edit_);
  LogInfo("note.editor.open", {{"note", note_id}, {"read_only", read_only ? "true" : "false"}});
  return true;
}

void NoteEditor::Close() {
  if (!hwnd_ || closing_) return;
  closing_ = true;
  if (dirty_ && !read_only_) Commit(true);
  const std::string note_id = note_id_;
  DestroyWindow(hwnd_);
  hwnd_ = nullptr;
  if (font_) {
    DeleteObject(font_);
    font_ = nullptr;
  }
  if (title_font_) {
    DeleteObject(title_font_);
    title_font_ = nullptr;
  }
  store_ = nullptr;
  note_id_.clear();
  dirty_ = false;
  closing_ = false;
  if (on_closed_) on_closed_(note_id);
  LogInfo("note.editor.close", {{"note", note_id}});
}

int NoteEditor::Scale(int value) const { return MulDiv(value, static_cast<int>(dpi_), 96); }

void NoteEditor::ApplyFonts() {
  if (!hwnd_) return;
  if (font_) DeleteObject(font_);
  if (title_font_) DeleteObject(title_font_);
  LOGFONTW logfont{};
  logfont.lfHeight = -MulDiv(10, static_cast<int>(dpi_), 72);
  logfont.lfWeight = FW_NORMAL;
  logfont.lfCharSet = DEFAULT_CHARSET;
  wcscpy_s(logfont.lfFaceName, L"Microsoft YaHei UI");
  font_ = CreateFontIndirectW(&logfont);
  logfont.lfWeight = FW_SEMIBOLD;
  logfont.lfHeight = -MulDiv(11, static_cast<int>(dpi_), 72);
  title_font_ = CreateFontIndirectW(&logfont);
  const HWND controls[] = {title_label_, title_edit_, body_label_,
                           body_edit_,   status_,     save_button_,
                           close_button_};
  for (HWND control : controls) {
    if (control) SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(font_), TRUE);
  }
  if (title_edit_) {
    SendMessageW(title_edit_, WM_SETFONT, reinterpret_cast<WPARAM>(title_font_), TRUE);
  }
  if (body_edit_) {
    SendMessageW(body_edit_, WM_SETFONT, reinterpret_cast<WPARAM>(font_), TRUE);
  }
}

void NoteEditor::Layout() {
  if (!hwnd_) return;
  RECT client{};
  GetClientRect(hwnd_, &client);
  const int margin = Scale(12);
  const int label_height = Scale(18);
  const int edit_height = Scale(25);
  const int button_width = Scale(88);
  const int button_height = Scale(28);
  const int gap = Scale(8);
  const int width = client.right - client.left;
  int y = Scale(46);
  if (title_label_) {
    SetWindowPos(title_label_, nullptr, margin, y, width - margin * 2, label_height,
                 SWP_NOZORDER);
  }
  y += label_height + Scale(2);
  if (title_edit_) {
    SetWindowPos(title_edit_, nullptr, margin, y, width - margin * 2, edit_height,
                 SWP_NOZORDER);
  }
  y += edit_height + gap;
  if (body_label_) {
    SetWindowPos(body_label_, nullptr, margin, y, width - margin * 2, label_height,
                 SWP_NOZORDER);
  }
  y += label_height + Scale(2);
  const int bottom = client.bottom - margin;
  const int body_bottom = bottom - button_height - gap;
  if (body_edit_) {
    SetWindowPos(body_edit_, nullptr, margin, y, width - margin * 2,
                 std::max(Scale(40), body_bottom - y), SWP_NOZORDER);
  }
  if (status_) {
    SetWindowPos(status_, nullptr, margin, body_bottom + gap + Scale(5),
                 std::max(Scale(80), width - margin * 2 - button_width * 2 - gap * 2),
                 Scale(20), SWP_NOZORDER);
  }
  if (close_button_) {
    SetWindowPos(close_button_, nullptr, width - margin - button_width,
                 body_bottom + gap, button_width, button_height, SWP_NOZORDER);
  }
  if (save_button_) {
    SetWindowPos(save_button_, nullptr, width - margin - button_width * 2 - gap,
                 body_bottom + gap, button_width, button_height, SWP_NOZORDER);
  }
}

std::wstring NoteEditor::ReadText(HWND control) const {
  if (!control) return {};
  const int length = GetWindowTextLengthW(control);
  if (length <= 0) return {};
  std::vector<wchar_t> buffer(static_cast<size_t>(length) + 1, L'\0');
  const int written = GetWindowTextW(control, buffer.data(), length + 1);
  if (written <= 0) return {};
  return std::wstring(buffer.data(), static_cast<size_t>(written));
}

std::string NoteEditor::ReadUtf8(HWND control) const { return Utf16ToUtf8(ReadText(control)); }

bool NoteEditor::LoadNote(std::string* error) {
  if (!store_) return false;
  const content::Note* note = store_->FindNote(note_id_);
  if (!note) {
    if (error) *error = "note not found";
    loading_ = true;
    SetWindowTextW(title_edit_, L"");
    SetWindowTextW(body_edit_, L"");
    loading_ = false;
    EnableWindow(title_edit_, FALSE);
    EnableWindow(body_edit_, FALSE);
    if (save_button_) ShowWindow(save_button_, SW_HIDE);
    SetStatus(Utf8ToUtf16(T(S::kNoteDeletedNotice)));
    return true;
  }
  revision_ = note->revision;
  loading_ = true;
  SetWindowTextW(title_edit_, Utf8ToUtf16(note->title).c_str());
  SetWindowTextW(body_edit_, Utf8ToUtf16(note->body).c_str());
  loading_ = false;
  dirty_ = false;
  SetStatus(Utf8ToUtf16(T(S::kStatusSaved)));
  if (read_only_) {
    SendMessageW(title_edit_, EM_SETREADONLY, TRUE, 0);
    SendMessageW(body_edit_, EM_SETREADONLY, TRUE, 0);
    if (save_button_) ShowWindow(save_button_, SW_HIDE);
    SetStatus(Utf8ToUtf16(T(S::kNoteReadOnlyNotice)));
  } else {
    SendMessageW(title_edit_, EM_SETREADONLY, FALSE, 0);
    SendMessageW(body_edit_, EM_SETREADONLY, FALSE, 0);
    if (save_button_) ShowWindow(save_button_, SW_SHOW);
  }
  return true;
}

void NoteEditor::Refresh() {
  if (!hwnd_ || dirty_) return;
  LoadNote(nullptr);
}

void NoteEditor::SetStatus(const std::wstring& text) {
  if (status_) SetWindowTextW(status_, text.c_str());
}

void NoteEditor::ScheduleAutosave() {
  if (!hwnd_) return;
  KillTimer(hwnd_, kAutosaveTimer);
  SetTimer(hwnd_, kAutosaveTimer, 500, nullptr);
}

bool NoteEditor::ImeComposing() const {
  HWND focus = GetFocus();
  if (!focus) focus = body_edit_;
  HIMC context = ImmGetContext(focus);
  if (!context) return false;
  const LONG length = ImmGetCompositionStringW(context, GCS_COMPSTR, nullptr, 0);
  ImmReleaseContext(focus, context);
  return length > 0;
}

bool NoteEditor::Commit(bool explicit_save) {
  (void)explicit_save;
  if (!store_ || !hwnd_ || read_only_) return true;
  const content::Note* note = store_->FindNote(note_id_);
  if (!note) {
    dirty_ = false;
    SetStatus(Utf8ToUtf16(T(S::kNoteDeletedNotice)));
    return false;
  }
  const std::string title = ReadUtf8(title_edit_);
  const std::string body = ReadUtf8(body_edit_);
  if (title.size() > content::Store::kMaxNoteTitleBytes ||
      body.size() > content::Store::kMaxNoteBodyBytes) {
    SetStatus(Utf8ToUtf16(T(S::kNoteTooLong)));
    dirty_ = true;
    return false;
  }
  SetStatus(Utf8ToUtf16(T(S::kStatusSaving)));
  const content::Result result = store_->UpdateNote(note_id_, revision_, title, body);
  if (result.ok()) {
    const content::Note* updated = store_->FindNote(note_id_);
    if (updated) {
      revision_ = updated->revision;
      const std::wstring window_title =
          Utf8ToUtf16(std::string(T(S::kNoteWindowTitle)) + " - " +
                      (updated->title.empty() ? std::string(T(S::kNoteWindowTitle))
                                              : updated->title));
      SetWindowTextW(hwnd_, window_title.c_str());
    }
    dirty_ = false;
    SetStatus(Utf8ToUtf16(T(S::kStatusSaved)));
    if (on_changed_) on_changed_(note_id_);
    return true;
  }
  if (result.code == content::ResultCode::kConflict) {
    const content::Note* latest = store_->FindNote(note_id_);
    if (latest) revision_ = latest->revision;
    SetStatus(Utf8ToUtf16(T(S::kStatusConflict)));
    dirty_ = true;
    return false;
  }
  SetStatus(Utf8ToUtf16(i18n::F(S::kStatusSaveFailed, result.message)));
  dirty_ = true;
  return false;
}

LRESULT CALLBACK NoteEditor::WindowProc(HWND hwnd, UINT message, WPARAM wparam,
                                        LPARAM lparam) {
  if (message == WM_NCCREATE) {
    auto* create = reinterpret_cast<CREATESTRUCTW*>(lparam);
    auto* self = static_cast<NoteEditor*>(create->lpCreateParams);
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    if (self) self->hwnd_ = hwnd;
  }
  auto* self = reinterpret_cast<NoteEditor*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  if (self) return self->HandleMessage(hwnd, message, wparam, lparam);
  return DefWindowProcW(hwnd, message, wparam, lparam);
}

LRESULT NoteEditor::HandleMessage(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
  LRESULT frame=0;
  if(HandleUtilityFrame(hwnd,message,wparam,lparam,&frame)) return frame;
  switch (message) {
    case WM_SIZE:
      if (wparam == SIZE_MAXIMIZED) SetTimer(hwnd, dw::ui::kWorkAreaTimer, 100, nullptr);
      Layout();
      return 0;
    case WM_SETTINGCHANGE:
    case WM_DISPLAYCHANGE:
      if (IsZoomed(hwnd)) SetTimer(hwnd, dw::ui::kWorkAreaTimer, 100, nullptr);
      return DefWindowProcW(hwnd, message, wparam, lparam);
    case WM_GETMINMAXINFO: {
      auto* info = reinterpret_cast<MINMAXINFO*>(lparam);
      dw::ui::QueryMaximizeBounds(hwnd, info);
      info->ptMinTrackSize.x = Scale(420);
      info->ptMinTrackSize.y = Scale(320);
      return 0;
    }
    case WM_DPICHANGED: {
      dpi_ = HIWORD(wparam);
      const RECT* suggested = reinterpret_cast<const RECT*>(lparam);
      if (suggested) {
        SetWindowPos(hwnd, nullptr, suggested->left, suggested->top,
                     suggested->right - suggested->left, suggested->bottom - suggested->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
      }
      ApplyFonts();
      Layout();
      return 0;
    }
    case WM_COMMAND: {
      const int id = LOWORD(wparam);
      const int code = HIWORD(wparam);
      if ((id == kTitleEdit || id == kBodyEdit) && code == EN_CHANGE) {
        if (loading_ || read_only_) return 0;
        dirty_ = true;
        SetStatus(Utf8ToUtf16(T(S::kNoteStatusUnsaved)));
        ScheduleAutosave();
        return 0;
      }
      if (id == kSaveButton && code == BN_CLICKED) {
        if (!Commit(true)) {
          ShowAlert(hwnd, Utf8ToUtf16(T(S::kNoteDraftKept)).c_str(),
                      Utf8ToUtf16(T(S::kNoteSaveFailedTitle)).c_str(),
                      MB_OK | MB_ICONWARNING);
        }
        return 0;
      }
      if (id == kCloseButton && code == BN_CLICKED) {
        PostMessageW(hwnd, WM_CLOSE, 0, 0);
        return 0;
      }
      return 0;
    }
    case WM_TIMER:
      if (wparam == dw::ui::kWorkAreaTimer) {
        KillTimer(hwnd, dw::ui::kWorkAreaTimer);
        dw::ui::FitMaximizedWindow(hwnd);
        return 0;
      }
      if (wparam == kAutosaveTimer) {
        KillTimer(hwnd, kAutosaveTimer);
        if (!dirty_) return 0;
        if (ImeComposing()) {
          SetTimer(hwnd, kAutosaveTimer, 300, nullptr);
          return 0;
        }
        Commit(false);
      }
      return 0;
    case WM_CLOSE: {
      if (!dirty_ || read_only_) {
        Close();
        return 0;
      }
      if (!Commit(true)) {
        const int choice =
            ShowAlert(hwnd, Utf8ToUtf16(T(S::kNoteCloseConfirm)).c_str(),
                        Utf8ToUtf16(T(S::kNoteSaveFailedTitle)).c_str(),
                        MB_YESNO | MB_ICONWARNING);
        if (choice != IDYES) return 0;
      }
      Close();
      return 0;
    }
    case WM_NCDESTROY:
      SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
      hwnd_ = nullptr;
      return 0;
    default:
      return DefWindowProcW(hwnd, message, wparam, lparam);
  }
}

}  // namespace dw::app
