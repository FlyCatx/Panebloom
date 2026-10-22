#include "app/input_dialog.h"

#include <dwmapi.h>

#include <algorithm>
#include <cwchar>
#include <mutex>
#include <vector>

#include "common/strings.h"
#include "i18n/localization.h"

namespace dw::app {
namespace {

constexpr wchar_t kDialogClass[] = L"DesktopWidget.InputDialog";
constexpr int kOkButton = 1;
constexpr int kCancelButton = 2;
constexpr int kFirstEdit = 100;

std::once_flag g_register_once;

struct DialogState {
  HWND hwnd = nullptr;
  std::vector<InputField>* fields = nullptr;
  std::vector<HWND> controls;
  std::vector<HWND> labels;
  std::vector<bool> combo;
  std::vector<bool> multiline;
  HWND ok = nullptr;
  HWND cancel = nullptr;
  UINT dpi = 96;
  bool accepted = false;
  bool finished = false;
  HBRUSH background = nullptr;
  HBRUSH edit_background = nullptr;
  HFONT font = nullptr;
};

constexpr COLORREF kDialogBackground = RGB(18, 19, 22);
constexpr COLORREF kDialogEdit = RGB(34, 36, 42);
constexpr COLORREF kDialogText = RGB(242, 244, 248);
constexpr COLORREF kDialogMuted = RGB(154, 160, 172);
constexpr COLORREF kDialogBorder = RGB(62, 66, 76);
constexpr COLORREF kDialogAccent = RGB(10, 132, 255);

int Scale(UINT dpi, int value) { return MulDiv(value, static_cast<int>(dpi), 96); }

DialogState* StateOf(HWND hwnd) {
  return reinterpret_cast<DialogState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
}

void Collect(DialogState* state) {
  if (!state || !state->fields) return;
  for (size_t i = 0; i < state->fields->size() && i < state->controls.size(); ++i) {
    HWND control = state->controls[i];
    const int length = GetWindowTextLengthW(control);
    std::vector<wchar_t> buffer(static_cast<size_t>(std::max(0, length)) + 1, L'\0');
    if (length > 0) GetWindowTextW(control, buffer.data(), length + 1);
    (*state->fields)[i].value =
        std::wstring(buffer.data(), static_cast<size_t>(std::max(0, length)));
  }
}

void Layout(DialogState* state) {
  if (!state || !state->hwnd) return;
  RECT client{};
  GetClientRect(state->hwnd, &client);
  const int margin = Scale(state->dpi, 12);
  const int label_height = Scale(state->dpi, 18);
  const int gap = Scale(state->dpi, 6);
  const int button_height = Scale(state->dpi, 28);
  const int button_width = Scale(state->dpi, 88);
  int y = margin;
  for (size_t i = 0; i < state->controls.size(); ++i) {
    if (i < state->labels.size()) {
      SetWindowPos(state->labels[i], nullptr, margin, y, client.right - margin * 2,
                   label_height, SWP_NOZORDER);
    }
    y += label_height;
    const bool multiline = i < state->multiline.size() && state->multiline[i];
    const int height = multiline ? Scale(state->dpi, 92) : Scale(state->dpi, 25);
    SetWindowPos(state->controls[i], nullptr, margin, y, client.right - margin * 2, height,
                 SWP_NOZORDER);
    y += height + gap;
  }
  const int bottom = client.bottom - margin - button_height;
  if (state->ok) {
    SetWindowPos(state->ok, nullptr, client.right - margin - button_width * 2 - gap, bottom,
                 button_width, button_height, SWP_NOZORDER);
  }
  if (state->cancel) {
    SetWindowPos(state->cancel, nullptr, client.right - margin - button_width, bottom,
                 button_width, button_height, SWP_NOZORDER);
  }
}

LRESULT CALLBACK DialogProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
  if (message == WM_NCCREATE) {
    auto* create = reinterpret_cast<CREATESTRUCTW*>(lparam);
    auto* state = static_cast<DialogState*>(create->lpCreateParams);
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(state));
    if (state) state->hwnd = hwnd;
  }
  DialogState* state = StateOf(hwnd);
  switch (message) {
    case WM_ERASEBKGND: {
      RECT client{};
      GetClientRect(hwnd, &client);
      if (state && state->background) {
        FillRect(reinterpret_cast<HDC>(wparam), &client, state->background);
      }
      return 1;
    }
    case WM_PAINT: {
      PAINTSTRUCT paint{};
      HDC dc = BeginPaint(hwnd, &paint);
      RECT client{};
      GetClientRect(hwnd, &client);
      if (state && state->background) FillRect(dc, &client, state->background);
      HPEN pen = CreatePen(PS_SOLID, 1, kDialogBorder);
      HGDIOBJ old_pen = SelectObject(dc, pen);
      HGDIOBJ old_brush = SelectObject(dc, GetStockObject(NULL_BRUSH));
      Rectangle(dc, 0, 0, client.right, client.bottom);
      SelectObject(dc, old_brush);
      SelectObject(dc, old_pen);
      DeleteObject(pen);
      EndPaint(hwnd, &paint);
      return 0;
    }
    case WM_CTLCOLORSTATIC: {
      HDC dc = reinterpret_cast<HDC>(wparam);
      SetTextColor(dc, kDialogMuted);
      SetBkColor(dc, kDialogBackground);
      return reinterpret_cast<LRESULT>(state ? state->background : nullptr);
    }
    case WM_CTLCOLOREDIT: {
      HDC dc = reinterpret_cast<HDC>(wparam);
      SetTextColor(dc, kDialogText);
      SetBkColor(dc, kDialogEdit);
      return reinterpret_cast<LRESULT>(state ? state->edit_background : nullptr);
    }
    case WM_CTLCOLORBTN: {
      HDC dc = reinterpret_cast<HDC>(wparam);
      SetTextColor(dc, kDialogText);
      SetBkColor(dc, kDialogBackground);
      return reinterpret_cast<LRESULT>(state ? state->background : nullptr);
    }
    case WM_DRAWITEM: {
      auto* item = reinterpret_cast<DRAWITEMSTRUCT*>(lparam);
      if (!item) return 0;
      const bool primary = item->CtlID == kOkButton;
      const bool pressed = (item->itemState & ODS_SELECTED) != 0;
      RECT local{0, 0, item->rcItem.right - item->rcItem.left,
                 item->rcItem.bottom - item->rcItem.top};
      HBRUSH fill = CreateSolidBrush(primary ? (pressed ? RGB(8, 105, 205) : kDialogAccent)
                                             : (pressed ? RGB(42, 45, 54) : RGB(34, 36, 42)));
      FillRect(item->hDC, &local, fill);
      DeleteObject(fill);
      HPEN pen = CreatePen(PS_SOLID, 1, primary ? kDialogAccent : kDialogBorder);
      HGDIOBJ old_pen = SelectObject(item->hDC, pen);
      HGDIOBJ old_brush = SelectObject(item->hDC, GetStockObject(NULL_BRUSH));
      Rectangle(item->hDC, local.left, local.top, local.right, local.bottom);
      SelectObject(item->hDC, old_brush);
      SelectObject(item->hDC, old_pen);
      DeleteObject(pen);
      wchar_t text[128] = {};
      GetWindowTextW(item->hwndItem, text, 127);
      SetBkMode(item->hDC, TRANSPARENT);
      SetTextColor(item->hDC, kDialogText);
      DrawTextW(item->hDC, text, -1, &local,
                DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
      if ((item->itemState & ODS_FOCUS) != 0) {
        RECT focus = local;
        InflateRect(&focus, -3, -3);
        DrawFocusRect(item->hDC, &focus);
      }
      return TRUE;
    }
    case WM_SIZE:
      Layout(state);
      return 0;
    case WM_COMMAND: {
      const int id = LOWORD(wparam);
      if (id == kOkButton) {
        if (state) {
          Collect(state);
          state->accepted = true;
          state->finished = true;
        }
        DestroyWindow(hwnd);
        return 0;
      }
      if (id == kCancelButton) {
        if (state) {
          state->accepted = false;
          state->finished = true;
        }
        DestroyWindow(hwnd);
        return 0;
      }
      return 0;
    }
    case WM_KEYDOWN:
      if (wparam == VK_ESCAPE) {
        if (state) {
          state->accepted = false;
          state->finished = true;
        }
        DestroyWindow(hwnd);
        return 0;
      }
      if (wparam == VK_RETURN && GetKeyState(VK_CONTROL) >= 0) {
        if (state && !state->multiline.empty() && state->multiline[0]) return 0;
        PostMessageW(hwnd, WM_COMMAND, MAKEWPARAM(kOkButton, BN_CLICKED), 0);
        return 0;
      }
      return 0;
    case WM_CLOSE:
      if (state) {
        state->accepted = false;
        state->finished = true;
      }
      DestroyWindow(hwnd);
      return 0;
    case WM_NCDESTROY:
      SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
      if (state) state->hwnd = nullptr;
      return 0;
    default:
      return DefWindowProcW(hwnd, message, wparam, lparam);
  }
}

}  // namespace

bool ShowInputDialog(HWND owner, const std::wstring& title, std::vector<InputField>* fields) {
  if (!fields || fields->empty()) return false;
  std::call_once(g_register_once, [] {
    WNDCLASSEXW window_class{};
    window_class.cbSize = sizeof(window_class);
    window_class.lpfnWndProc = DialogProc;
    window_class.hInstance = GetModuleHandleW(nullptr);
    window_class.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    window_class.hbrBackground = nullptr;
    window_class.lpszClassName = kDialogClass;
    RegisterClassExW(&window_class);
  });
  DialogState state;
  state.fields = fields;
  state.background = CreateSolidBrush(kDialogBackground);
  state.edit_background = CreateSolidBrush(kDialogEdit);
  state.dpi = owner ? GetDpiForWindow(owner) : GetDpiForSystem();
  if (state.dpi == 0) state.dpi = 96;
  const int width = Scale(state.dpi, 480);
  int height = Scale(state.dpi, 96);
  for (const auto& field : *fields) {
    height += Scale(state.dpi, field.multiline ? 118 : 49);
  }
  height = std::max(height, Scale(state.dpi, 200));
  RECT work{};
  SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
  RECT owner_rect{};
  if (owner) GetWindowRect(owner, &owner_rect);
  const int left = owner && owner_rect.right > owner_rect.left
                       ? owner_rect.left + ((owner_rect.right - owner_rect.left) - width) / 2
                       : work.left + (work.right - work.left - width) / 2;
  const int top = work.top + (work.bottom - work.top - height) / 2;
  HWND hwnd = CreateWindowExW(WS_EX_DLGMODALFRAME | WS_EX_CONTROLPARENT, kDialogClass,
                              title.c_str(), WS_POPUP | WS_CAPTION | WS_SYSMENU, left, top,
                              width, height, owner, nullptr, GetModuleHandleW(nullptr),
                              &state);
  if (!hwnd) return false;
  BOOL dark_title = TRUE;
  DwmSetWindowAttribute(hwnd, 20, &dark_title, sizeof(dark_title));
  HFONT font = CreateFontW(-MulDiv(10, static_cast<int>(state.dpi), 72), 0, 0, 0, FW_NORMAL,
                           FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                           CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH,
                           L"Microsoft YaHei UI");
  state.font = font;
  for (size_t i = 0; i < fields->size(); ++i) {
    HWND label = CreateWindowExW(0, L"STATIC", (*fields)[i].label.c_str(),
                                 WS_CHILD | WS_VISIBLE | SS_LEFT, 0, 0, 0, 0, hwnd, nullptr,
                                 GetModuleHandleW(nullptr), nullptr);
    HWND control = nullptr;
    const bool is_combo = !(*fields)[i].choices.empty();
    if (is_combo) {
      control = CreateWindowExW(
          WS_EX_CLIENTEDGE, L"COMBOBOX", L"",
          WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL, 0, 0, 0, 0,
          hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kFirstEdit + i)),
          GetModuleHandleW(nullptr), nullptr);
      for (const auto& choice : (*fields)[i].choices) {
        SendMessageW(control, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(choice.c_str()));
      }
      int selection = 0;
      for (size_t c = 0; c < (*fields)[i].choices.size(); ++c) {
        if ((*fields)[i].choices[c] == (*fields)[i].value) selection = static_cast<int>(c);
      }
      SendMessageW(control, CB_SETCURSEL, selection, 0);
    } else {
      const DWORD style = WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_LEFT |
                          ((*fields)[i].multiline
                               ? (ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN | WS_VSCROLL |
                                  ES_NOHIDESEL)
                               : ES_AUTOHSCROLL);
      control = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", (*fields)[i].value.c_str(),
                                style, 0, 0, 0, 0, hwnd,
                                reinterpret_cast<HMENU>(static_cast<INT_PTR>(kFirstEdit + i)),
                                GetModuleHandleW(nullptr), nullptr);
    }
    if (!label || !control) continue;
    SendMessageW(label, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    state.labels.push_back(label);
    state.controls.push_back(control);
    state.combo.push_back(is_combo);
    state.multiline.push_back((*fields)[i].multiline);
  }
  state.ok = CreateWindowExW(0, L"BUTTON", Utf8ToUtf16(i18n::T(i18n::S::kCommonOk)).c_str(),
                             WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, 0, 0, 0, 0,
                             hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kOkButton)),
                             GetModuleHandleW(nullptr), nullptr);
  state.cancel =
      CreateWindowExW(0, L"BUTTON", Utf8ToUtf16(i18n::T(i18n::S::kCommonCancel)).c_str(),
                      WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, 0, 0, 0, 0, hwnd,
                      reinterpret_cast<HMENU>(static_cast<INT_PTR>(kCancelButton)),
                      GetModuleHandleW(nullptr), nullptr);
  if (state.ok) SendMessageW(state.ok, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
  if (state.cancel) {
    SendMessageW(state.cancel, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
  }
  Layout(&state);
  if (!state.controls.empty()) {
    if (!state.combo[0]) {
      SendMessageW(state.controls[0], EM_SETSEL, 0, -1);
    }
    SetFocus(state.controls[0]);
  }
  if (owner) EnableWindow(owner, FALSE);
  ShowWindow(hwnd, SW_SHOW);
  SetForegroundWindow(hwnd);
  MSG message{};
  while (IsWindow(hwnd)) {
    const BOOL result = GetMessageW(&message, nullptr, 0, 0);
    if (result <= 0) {
      if (result == 0) PostQuitMessage(static_cast<int>(message.wParam));
      break;
    }
    if (!IsDialogMessageW(hwnd, &message)) {
      TranslateMessage(&message);
      DispatchMessageW(&message);
    }
  }
  if (owner) {
    EnableWindow(owner, TRUE);
    SetForegroundWindow(owner);
  }
  DeleteObject(font);
  if (state.background) DeleteObject(state.background);
  if (state.edit_background) DeleteObject(state.edit_background);
  return state.accepted && state.finished;
}

}  // namespace dw::app
