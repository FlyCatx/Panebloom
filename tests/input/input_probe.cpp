#include <windows.h>

#include <cstdio>
#include <string>

namespace {

struct State {
  std::wstring output;
  int left = 0;
  int right = 0;
  int wheel = 0;
  int double_click = 0;
  int x = 0;
  int y = 0;
  int width = 400;
  int height = 300;
};

State* g_state = nullptr;

void WriteCounts() {
  std::string text = "{\"left\":" + std::to_string(g_state->left) +
                     ",\"right\":" + std::to_string(g_state->right) +
                     ",\"wheel\":" + std::to_string(g_state->wheel) +
                     ",\"double\":" + std::to_string(g_state->double_click) + "}";
  FILE* file = nullptr;
  _wfopen_s(&file, g_state->output.c_str(), L"wb");
  if (!file) return;
  fwrite(text.data(), 1, text.size(), file);
  fclose(file);
}

LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
  switch (message) {
    case WM_LBUTTONDOWN:
      ++g_state->left;
      WriteCounts();
      return 0;
    case WM_LBUTTONDBLCLK:
      ++g_state->double_click;
      WriteCounts();
      return 0;
    case WM_RBUTTONDOWN:
      ++g_state->right;
      WriteCounts();
      return 0;
    case WM_MOUSEWHEEL:
      ++g_state->wheel;
      WriteCounts();
      return 0;
    case WM_ERASEBKGND:
      return 1;
    case WM_PAINT: {
      PAINTSTRUCT paint{};
      HDC dc = BeginPaint(hwnd, &paint);
      RECT rect{};
      GetClientRect(hwnd, &rect);
      HBRUSH brush = CreateSolidBrush(RGB(24, 80, 160));
      FillRect(dc, &rect, brush);
      DeleteObject(brush);
      SetBkMode(dc, TRANSPARENT);
      SetTextColor(dc, RGB(255, 255, 255));
      DrawTextW(dc, L"input probe (behind the widget)", -1, &rect,
                DT_CENTER | DT_VCENTER | DT_SINGLELINE);
      EndPaint(hwnd, &paint);
      return 0;
    }
    case WM_TIMER:
      PostQuitMessage(0);
      return 0;
    default:
      return DefWindowProcW(hwnd, message, wparam, lparam);
  }
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
  State state;
  int duration_ms = 8000;
  for (int i = 1; i < argc; ++i) {
    const std::wstring arg = argv[i];
    auto next = [&](std::wstring* value) {
      if (i + 1 >= argc) return false;
      *value = argv[++i];
      return true;
    };
    std::wstring value;
    if (arg == L"--output") {
      if (!next(&state.output)) return 2;
    } else if (arg == L"--x") {
      if (!next(&value)) return 2;
      state.x = _wtoi(value.c_str());
    } else if (arg == L"--y") {
      if (!next(&value)) return 2;
      state.y = _wtoi(value.c_str());
    } else if (arg == L"--w") {
      if (!next(&value)) return 2;
      state.width = _wtoi(value.c_str());
    } else if (arg == L"--h") {
      if (!next(&value)) return 2;
      state.height = _wtoi(value.c_str());
    } else if (arg == L"--duration") {
      if (!next(&value)) return 2;
      duration_ms = _wtoi(value.c_str());
    }
  }
  if (state.output.empty()) return 2;
  g_state = &state;
  WriteCounts();
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
  WNDCLASSEXW window_class{};
  window_class.cbSize = sizeof(window_class);
  window_class.lpfnWndProc = WindowProc;
  window_class.hInstance = GetModuleHandleW(nullptr);
  window_class.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  window_class.lpszClassName = L"DesktopWidget.InputProbe";
  RegisterClassExW(&window_class);
  HWND hwnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, window_class.lpszClassName,
                              L"input probe", WS_POPUP, state.x, state.y, state.width,
                              state.height, nullptr, nullptr, window_class.hInstance, nullptr);
  if (!hwnd) return 3;
  ShowWindow(hwnd, SW_SHOWNOACTIVATE);
  UpdateWindow(hwnd);
  SetTimer(hwnd, 1, static_cast<UINT>(duration_ms), nullptr);
  MSG message{};
  while (GetMessageW(&message, nullptr, 0, 0) > 0) {
    TranslateMessage(&message);
    DispatchMessageW(&message);
  }
  return 0;
}
