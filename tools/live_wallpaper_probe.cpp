/*
 * 功能：可控动态壁纸源（验收工具，不安装到发行包）。创建一个与主显示器同尺寸
 * 的顶层窗口，绘制移动斜条纹、渐变和帧号，用来验证
 * “壁纸宿主发现 → Windows.Graphics.Capture → 降采样 → C# 玻璃材质更新”链路。
 * 结构：单个 GDI 窗口与 20 帧/秒定时器；--seconds 控制运行时长，到时自动退出。
 * 线程：只使用创建窗口的线程与消息循环；不读写配置或用户数据。
 * 用途：只用于本机验收。真实 Wallpaper Engine 的宿主窗口被 Windows 10 的
 * Graphics.Capture 拒绝时，用它验证同一抓取入口。
 */

#include <windows.h>
#include <d3d11.h>
#include <wrl/client.h>

#include <cstdio>
#include <cwchar>
#include <string>
#include <vector>

#include "gfx/window_capture.h"

using namespace dw;

namespace {

constexpr wchar_t kClassName[] = L"LiveWallpaperProbe";
constexpr wchar_t kWindowTitle[] = L"Wallpaper Probe";
constexpr UINT_PTR kFrameTimer = 1;
constexpr UINT kFrameIntervalMs = 50;

struct ProbeState {
  unsigned frame = 0;
  int seconds = 10;
  ULONGLONG started = 0;
};

ProbeState g_state;

void DrawProbe(HWND window) {
  PAINTSTRUCT paint{};
  HDC dc = BeginPaint(window, &paint);
  RECT client{};
  GetClientRect(window, &client);
  const int width = client.right - client.left;
  const int height = client.bottom - client.top;
  if (width > 0 && height > 0) {
    // 渐变底：蓝到青，每帧保持相同基础色，便于玻璃折射观察色相变化。
    const int bands = 24;
    for (int index = 0; index < bands; ++index) {
      const int top = height * index / bands;
      const int bottom = height * (index + 1) / bands;
      const int red = 20 + index * 3;
      const int green = 90 + index * 5;
      const int blue = 200 - index * 3;
      HBRUSH brush = CreateSolidBrush(RGB(red, green, blue));
      RECT band{0, top, width, bottom};
      FillRect(dc, &band, brush);
      DeleteObject(brush);
    }
    // 移动斜条纹：相位随帧变化，帧与帧之间的像素内容确实不同。
    const int phase = static_cast<int>((g_state.frame * 13) % 240);
    HPEN pen = CreatePen(PS_SOLID, 10, RGB(235, 245, 255));
    HGDIOBJ old_pen = SelectObject(dc, pen);
    for (int offset = -height; offset < width + height; offset += 240) {
      const int x = offset + phase;
      MoveToEx(dc, x, 0, nullptr);
      LineTo(dc, x + height, height);
    }
    SelectObject(dc, old_pen);
    DeleteObject(pen);
    // 帧号与色块：用于人工与自动核对抓取帧确实在更新。
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(255, 255, 255));
    wchar_t label[96] = {};
    std::swprintf(label, 96, L"FRAME %06u", g_state.frame);
    HFONT font = CreateFontW(-64, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                             OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY,
                             DEFAULT_PITCH, L"Segoe UI");
    HGDIOBJ old_font = SelectObject(dc, font);
    TextOutW(dc, 48, 48, label, static_cast<int>(wcslen(label)));
    SelectObject(dc, old_font);
    DeleteObject(font);
    const int marker = 160;
    HBRUSH marker_brush = CreateSolidBrush(
        RGB(40 + (g_state.frame * 7) % 200, (g_state.frame * 11) % 255, 60));
    RECT marker_rect{width - marker - 48, height - marker - 48, width - 48, height - 48};
    FillRect(dc, &marker_rect, marker_brush);
    DeleteObject(marker_brush);
  }
  EndPaint(window, &paint);
}

LRESULT CALLBACK ProbeWindowProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
  switch (message) {
    case WM_PAINT:
      DrawProbe(window);
      return 0;
    case WM_TIMER:
      if (wparam != kFrameTimer) break;
      ++g_state.frame;
      InvalidateRect(window, nullptr, FALSE);
      if (g_state.seconds > 0 &&
          GetTickCount64() - g_state.started >=
              static_cast<ULONGLONG>(g_state.seconds) * 1000ULL) {
        KillTimer(window, kFrameTimer);
        DestroyWindow(window);
      }
      return 0;
    case WM_ERASEBKGND:
      return 1;
    case WM_DESTROY:
      PostQuitMessage(0);
      return 0;
    default:
      break;
  }
  return DefWindowProcW(window, message, wparam, lparam);
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
  std::wstring capture_self;
  for (int index = 1; index < argc; ++index) {
    if (std::wcscmp(argv[index], L"--seconds") == 0 && index + 1 < argc) {
      g_state.seconds = _wtoi(argv[++index]);
    } else if (std::wcscmp(argv[index], L"--capture-self") == 0 && index + 1 < argc) {
      capture_self = argv[++index];
    }
  }
  if (g_state.seconds <= 0 || g_state.seconds > 120) g_state.seconds = 10;
  WNDCLASSEXW window_class{};
  window_class.cbSize = sizeof(window_class);
  window_class.lpfnWndProc = ProbeWindowProc;
  window_class.hInstance = GetModuleHandleW(nullptr);
  window_class.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  window_class.lpszClassName = kClassName;
  if (!RegisterClassExW(&window_class)) {
    std::fwprintf(stderr, L"probe.register_failed error=%lu\n", GetLastError());
    return 2;
  }
  MONITORINFO monitor_info{};
  monitor_info.cbSize = sizeof(monitor_info);
  const HMONITOR monitor = MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
  if (!GetMonitorInfoW(monitor, &monitor_info)) {
    std::fwprintf(stderr, L"probe.monitor_failed error=%lu\n", GetLastError());
    return 3;
  }
  const int width = monitor_info.rcMonitor.right - monitor_info.rcMonitor.left;
  const int height = monitor_info.rcMonitor.bottom - monitor_info.rcMonitor.top;
  HWND window = CreateWindowExW(
      WS_EX_NOACTIVATE, kClassName, kWindowTitle, WS_POPUP | WS_VISIBLE,
      monitor_info.rcMonitor.left, monitor_info.rcMonitor.top, width, height, nullptr,
      nullptr, GetModuleHandleW(nullptr), nullptr);
  if (!window) {
    std::fwprintf(stderr, L"probe.create_failed error=%lu\n", GetLastError());
    return 4;
  }
  ShowWindow(window, SW_SHOWNOACTIVATE);
  SetWindowPos(window, HWND_BOTTOM, 0, 0, 0, 0,
               SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
  UpdateWindow(window);
  if (!capture_self.empty()) {
    // 自检：在独立进程里对自己的顶层窗口做一次 WGC 抓取，用来区分
    // “系统/环境不可用”和“目标窗口类型不可捕获”。
    Microsoft::WRL::ComPtr<ID3D11Device> device;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context;
    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1,
                                        D3D_FEATURE_LEVEL_10_0};
    const HRESULT created =
        D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
                          D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels,
                          static_cast<UINT>(sizeof(levels) / sizeof(levels[0])),
                          D3D11_SDK_VERSION, &device, nullptr, &context);
    std::printf("probe.d3d hr=0x%08lX\n", static_cast<unsigned long>(created));
    if (FAILED(created) || !device || !context) return 5;
    std::vector<uint8_t> pixels;
    UINT captured_width = 0;
    UINT captured_height = 0;
    std::string error;
    const bool ok = gfx::CaptureWindowBgra(window, device.Get(), context.Get(), &pixels,
                                           &captured_width, &captured_height, &error);
    std::printf("probe.capture_self ok=%s width=%u height=%u error=%s\n", ok ? "true" : "false",
                captured_width, captured_height, error.c_str());
    if (ok) {
      gfx::EncodeBgraPng(pixels, captured_width, captured_height, capture_self, &error);
    }
    return ok ? 0 : 6;
  }
  g_state.started = GetTickCount64();
  SetTimer(window, kFrameTimer, kFrameIntervalMs, nullptr);
  std::printf("probe.ready class=LiveWallpaperProbe hwnd=%p size=%dx%d seconds=%d\n",
              reinterpret_cast<void*>(window), width, height, g_state.seconds);
  std::fflush(stdout);
  MSG message{};
  while (GetMessageW(&message, nullptr, 0, 0) > 0) {
    TranslateMessage(&message);
    DispatchMessageW(&message);
  }
  std::printf("probe.exit frames=%u\n", g_state.frame);
  std::fflush(stdout);
  return 0;
}
