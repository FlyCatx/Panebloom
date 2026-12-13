/*
 * 功能：宿主生命周期、窗口/内容/插件/数据服务编排与管理入口。
 * 主要函数：Run、Initialize、ApplyConfigDiff、OnData、OpenManagerWindow。
 * 生命周期：App 在 UI 线程拥有配置、内容存储、GPU 设备、窗口与子窗口；
 * 数据线程只发布不可变快照，逐帧绘制不读取文件或采样系统数据。
 */
#include "app/app.h"

#include <windows.h>
#include <dbghelp.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <shellscalingapi.h>
#include <shobjidl.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <wtsapi32.h>

#include <algorithm>
#include <chrono>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fstream>
#include <set>
#include <sstream>

#include "app/chat_window.h"
#include "app/ai_chat_input.h"
#include "app/color_picker.h"
#include "app/input_dialog.h"
#include "app/layout_service.h"
#include "app/scene_builder.h"
#include "app/todo_panel.h"
#include "app/tray.h"
#include "app/weather_panel.h"
#include "common/json.h"
#include "common/path.h"
#include "common/schema.h"
#include "common/strings.h"
#include "common/time_util.h"
#include "config/config.h"
#include "gfx/window_capture.h"
#include "runtime/activity_policy.h"
#include "ui/menu.h"
#include "ui/tokens.h"
#include "widget/registry.h"
#include "widget/widget_ui.h"
#include "widget/widget_settings.h"
#include "widget/widget_settings.h"
#include "cJSON.h"

#ifndef DW_VERSION
#define DW_VERSION "0.0.1"
#endif
#ifndef DW_GIT_COMMIT
#define DW_GIT_COMMIT "unknown"
#endif
#ifndef DW_BUILD_TYPE
#define DW_BUILD_TYPE "unknown"
#endif

namespace dw::app {
namespace {

constexpr UINT kMessageData = WM_APP + 1;
constexpr UINT kMessagePlugin = WM_APP + 2;
constexpr UINT kMessageReload = WM_APP + 3;
constexpr UINT kMessageRebuild = WM_APP + 4;
constexpr UINT kMessageToggleEdit = WM_APP + 5;
constexpr UINT kMessageReflow = WM_APP + 6;
constexpr UINT kMessageOpenManager = WM_APP + 7;
constexpr UINT kMessageRefreshContent = WM_APP + 8;
constexpr UINT kMessageWallpaperReady = WM_APP + 9;
constexpr UINT kMessageWeather = WM_APP + 10;
constexpr UINT kMessageAi = WM_APP + 11;
constexpr UINT kMessageSystem = WM_APP + 12;
constexpr UINT_PTR kTimerAttention = 173;
constexpr UINT_PTR kTimerDesktop = 1;
constexpr UINT_PTR kTimerCaptureUi = 7;
constexpr UINT_PTR kTimerExit = 2;
constexpr UINT_PTR kTimerRebuild = 3;
constexpr UINT_PTR kTimerReflow = 4;
constexpr UINT_PTR kTimerDayCheck = 5;
constexpr UINT_PTR kTimerTimedWidgets = 8;
constexpr UINT_PTR kTimerCaptureInlineNote = 9;
constexpr UINT_PTR kTimerEditorAcceptance = 10;
constexpr UINT_PTR kTimerCaptureMenu = 11;
constexpr UINT_PTR kTimerInlineNoteAcceptance = 12;
constexpr UINT_PTR kTimerWinD = 14;
constexpr UINT_PTR kTimerEditorInteraction = 15;
constexpr UINT_PTR kTimerWallpaper = 16;
constexpr UINT_PTR kTimerTodoPanel = 17;
constexpr UINT_PTR kTimerWeather = 18;
constexpr UINT_PTR kTimerWeatherAcceptance = 19;
constexpr UINT_PTR kTimerAi = 13;
constexpr UINT_PTR kTimerCaptureWidgets = 20;
constexpr UINT_PTR kTimerSystem = 21;
constexpr UINT_PTR kTimerUiSelfTest = 22;
constexpr UINT_PTR kTimerAiSelfTest = 23;
constexpr UINT_PTR kTimerAiProbe = 24;
constexpr UINT_PTR kTimerLiveWallpaperEvidence = 25;
constexpr UINT_PTR kTimerCaptureWidgetScenes = 26;
constexpr int kHotkeyEditMode = 1;
constexpr int kMenuAddWidgetBase = 5000;
constexpr int kMenuWidgetEditContent = 6000;
constexpr int kMenuWidgetSettings = 6003;
constexpr int kMenuWidgetExit = 6004;
constexpr int kRefreshForecast = 6005;
constexpr int kMenuWidgetLock = 6001;
constexpr int kMenuWidgetMonitorBase = 6020;
constexpr int kMenuWidgetDuplicate = 6040;
constexpr int kMenuWidgetVisibility = 6041;
constexpr int kMenuWidgetRemove = 6042;
constexpr int kMenuWidgetSizeBase = 6050;

constexpr wchar_t kMessageClass[] = L"DesktopWidget.AppHost";

// 功能：用 Windows.Graphics.Capture 把窗口的合成结果（含 DComp 与子 HWND）
// 写入 PNG，供原位编辑验收留证。只用于显式诊断命令，不进入逐帧路径。
bool CaptureWindowPng(HWND hwnd, gfx::RenderDevice* device, const std::filesystem::path& path,
                      std::string* error) {
  if (!device) {
    if (error) *error = "capture requires a render device";
    return false;
  }
  std::vector<uint8_t> pixels;
  UINT width = 0;
  UINT height = 0;
  if (!gfx::CaptureWindowBgra(hwnd, device->d3d_device(), device->immediate_context(), &pixels,
                              &width, &height, error)) {
    return false;
  }
  return gfx::EncodeBgraPng(pixels, width, height, path.wstring(), error);
}

// 功能：抓取组件所在监视器的合成画面并裁剪到窗口矩形。用于窗口抓取失败的
// DirectComposition/液态玻璃组件；输出包含真实壁纸与组件合成，便于视觉验收。
bool CaptureScreenRegionPng(HWND hwnd, gfx::RenderDevice* device,
                            const std::filesystem::path& path, std::string* error) {
  if (!device || !hwnd || !IsWindow(hwnd)) {
    if (error) *error = "capture target is not a window";
    return false;
  }
  RECT rect{};
  if (FAILED(DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &rect,
                                   sizeof(rect))) ||
      rect.right <= rect.left || rect.bottom <= rect.top) {
    if (!GetWindowRect(hwnd, &rect)) {
      if (error) *error = "cannot query window bounds";
      return false;
    }
  }
  HMONITOR monitor = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
  MONITORINFO info{};
  info.cbSize = sizeof(info);
  if (!monitor || !GetMonitorInfoW(monitor, &info)) {
    if (error) *error = "cannot query monitor bounds";
    return false;
  }
  std::vector<uint8_t> pixels;
  UINT width = 0;
  UINT height = 0;
  if (!gfx::CaptureMonitorBgra(monitor, device->d3d_device(), device->immediate_context(),
                               &pixels, &width, &height, error)) {
    return false;
  }
  const int monitor_width = info.rcMonitor.right - info.rcMonitor.left;
  const int monitor_height = info.rcMonitor.bottom - info.rcMonitor.top;
  const double scale_x = static_cast<double>(width) / std::max(1, monitor_width);
  const double scale_y = static_cast<double>(height) / std::max(1, monitor_height);
  const int left = std::clamp(
      static_cast<int>(std::lround((rect.left - info.rcMonitor.left) * scale_x)), 0,
      static_cast<int>(width));
  const int top = std::clamp(
      static_cast<int>(std::lround((rect.top - info.rcMonitor.top) * scale_y)), 0,
      static_cast<int>(height));
  const int right = std::clamp(
      static_cast<int>(std::lround((rect.right - info.rcMonitor.left) * scale_x)), left,
      static_cast<int>(width));
  const int bottom = std::clamp(
      static_cast<int>(std::lround((rect.bottom - info.rcMonitor.top) * scale_y)), top,
      static_cast<int>(height));
  const int crop_width = right - left;
  const int crop_height = bottom - top;
  if (crop_width <= 0 || crop_height <= 0) {
    if (error) *error = "capture crop is empty";
    return false;
  }
  std::vector<uint8_t> cropped(static_cast<size_t>(crop_width) * crop_height * 4);
  for (int row = 0; row < crop_height; ++row) {
    std::memcpy(cropped.data() + static_cast<size_t>(row) * crop_width * 4,
                pixels.data() +
                    (static_cast<size_t>(top + row) * width + left) * 4,
                static_cast<size_t>(crop_width) * 4);
  }
  return gfx::EncodeBgraPng(cropped, static_cast<UINT>(crop_width),
                            static_cast<UINT>(crop_height), path.wstring(), error);
}

// 功能：用 PrintWindow 抓取普通 GDI 子窗口（原位输入宿主）用于诊断留证。
bool CaptureGdiWindowPng(HWND hwnd, const std::filesystem::path& path, std::string* error) {
  if (!hwnd || !IsWindow(hwnd)) {
    if (error) *error = "capture target is not a window";
    return false;
  }
  RECT rect{};
  GetWindowRect(hwnd, &rect);
  const int width = std::max(1, static_cast<int>(rect.right - rect.left));
  const int height = std::max(1, static_cast<int>(rect.bottom - rect.top));
  BITMAPINFO info{};
  info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
  info.bmiHeader.biWidth = width;
  info.bmiHeader.biHeight = -height;
  info.bmiHeader.biPlanes = 1;
  info.bmiHeader.biBitCount = 32;
  info.bmiHeader.biCompression = BI_RGB;
  void* bits = nullptr;
  HBITMAP bitmap = CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
  if (!bitmap || !bits) {
    if (error) *error = "CreateDIBSection failed";
    return false;
  }
  HDC screen = GetDC(nullptr);
  HDC dc = CreateCompatibleDC(screen);
  HGDIOBJ old = SelectObject(dc, bitmap);
  const BOOL printed = PrintWindow(hwnd, dc, PW_RENDERFULLCONTENT);
  GdiFlush();
  SelectObject(dc, old);
  DeleteDC(dc);
  ReleaseDC(nullptr, screen);
  if (!printed) {
    DeleteObject(bitmap);
    if (error) *error = "PrintWindow failed";
    return false;
  }
  std::vector<uint8_t> pixels(static_cast<size_t>(width) * height * 4);
  std::memcpy(pixels.data(), bits, pixels.size());
  DeleteObject(bitmap);
  return gfx::EncodeBgraPng(pixels, static_cast<UINT>(width), static_cast<UINT>(height),
                            path.wstring(), error);
}

// 功能：从桌面 DC 复制指定屏幕矩形，用于确认子输入宿主确实合成在组件之上。
bool CaptureScreenRegionPng(const RECT& region, const std::filesystem::path& path,
                            std::string* error) {
  const int width = std::max(1, static_cast<int>(region.right - region.left));
  const int height = std::max(1, static_cast<int>(region.bottom - region.top));
  BITMAPINFO info{};
  info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
  info.bmiHeader.biWidth = width;
  info.bmiHeader.biHeight = -height;
  info.bmiHeader.biPlanes = 1;
  info.bmiHeader.biBitCount = 32;
  info.bmiHeader.biCompression = BI_RGB;
  void* bits = nullptr;
  HBITMAP bitmap = CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
  if (!bitmap || !bits) {
    if (error) *error = "CreateDIBSection failed";
    return false;
  }
  HDC screen = GetDC(nullptr);
  HDC dc = CreateCompatibleDC(screen);
  HGDIOBJ old = SelectObject(dc, bitmap);
  const BOOL copied = BitBlt(dc, 0, 0, width, height, screen, region.left, region.top,
                             SRCCOPY | CAPTUREBLT);
  GdiFlush();
  SelectObject(dc, old);
  DeleteDC(dc);
  ReleaseDC(nullptr, screen);
  if (!copied) {
    DeleteObject(bitmap);
    if (error) *error = "BitBlt failed";
    return false;
  }
  std::vector<uint8_t> pixels(static_cast<size_t>(width) * height * 4);
  std::memcpy(pixels.data(), bits, pixels.size());
  DeleteObject(bitmap);
  return gfx::EncodeBgraPng(pixels, static_cast<UINT>(width), static_cast<UINT>(height),
                            path.wstring(), error);
}

struct InlineEditHandles {
  HWND title = nullptr;
  HWND body = nullptr;
};

BOOL CALLBACK FindInlineEditProc(HWND hwnd, LPARAM lparam) {
  auto* handles = reinterpret_cast<InlineEditHandles*>(lparam);
  wchar_t class_name[64] = {};
  GetClassNameW(hwnd, class_name, 63);
  if (_wcsicmp(class_name, L"EDIT") != 0) return TRUE;
  const int id = GetDlgCtrlID(hwnd);
  if (id == 501) handles->title = hwnd;
  if (id == 502) handles->body = hwnd;
  return TRUE;
}

struct PostedData {
  std::shared_ptr<const data::Snapshot> snapshot;
};

struct PostedPlugin {
  plugin::PluginEvent event;
};

std::filesystem::path LocalAppDataDirectory() {
  wchar_t buffer[MAX_PATH + 1] = {};
  const DWORD length = GetEnvironmentVariableW(L"LOCALAPPDATA", buffer, MAX_PATH);
  if (length == 0 || length >= MAX_PATH) {
    return std::filesystem::path(L".") / L"DesktopWidget";
  }
  return std::filesystem::path(std::wstring(buffer, length)) / L"DesktopWidget";
}

std::filesystem::path FindConfigDirectory(const std::filesystem::path& executable_dir) {
  std::filesystem::path directory = executable_dir;
  for (int i = 0; i < 6; ++i) {
    const std::filesystem::path candidate = directory / L"config";
    if (std::filesystem::exists(candidate / L"widget.json")) return candidate;
    if (!directory.has_parent_path() || directory.parent_path() == directory) break;
    directory = directory.parent_path();
  }
  return executable_dir / L"config";
}

std::filesystem::path FindSchemaDirectory(const std::filesystem::path& config_dir,
                                          const std::filesystem::path& executable_dir) {
  std::filesystem::path candidate = config_dir.parent_path() / L"schemas";
  if (std::filesystem::exists(candidate / L"widget.schema.json")) return candidate;
  candidate = executable_dir / L"schemas";
  if (std::filesystem::exists(candidate / L"widget.schema.json")) return candidate;
  return config_dir.parent_path() / L"schemas";
}

std::filesystem::path FindPluginRoot(const std::filesystem::path& executable_dir) {
  std::filesystem::path directory = executable_dir;
  for (int i = 0; i < 6; ++i) {
    const std::filesystem::path candidate = directory / L"plugins";
    if (std::filesystem::exists(candidate)) return candidate;
    if (!directory.has_parent_path() || directory.parent_path() == directory) break;
    directory = directory.parent_path();
  }
  return executable_dir / L"plugins";
}

std::string OsVersionText() {
  using RtlGetVersionFn = LONG(WINAPI*)(PRTL_OSVERSIONINFOW);
  HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
  if (ntdll) {
    auto fn = reinterpret_cast<RtlGetVersionFn>(GetProcAddress(ntdll, "RtlGetVersion"));
    if (fn) {
      RTL_OSVERSIONINFOW info{};
      info.dwOSVersionInfoSize = sizeof(info);
      if (fn(&info) == 0) {
        return Format("%lu.%lu.%lu", info.dwMajorVersion, info.dwMinorVersion,
                      info.dwBuildNumber);
      }
    }
  }
  return "unknown";
}

bool CopyIfMissing(const std::filesystem::path& source,
                   const std::filesystem::path& destination) {
  std::error_code ec;
  if (!std::filesystem::exists(source, ec)) return false;
  if (std::filesystem::exists(destination, ec)) return true;
  std::filesystem::create_directories(destination.parent_path(), ec);
  std::filesystem::copy_file(source, destination, std::filesystem::copy_options::none, ec);
  return !ec;
}

std::wstring Wide(const char* text) { return Utf8ToUtf16(std::string(text)); }

}  // namespace

void WriteStdout(const std::string& text) {
  HANDLE handle = GetStdHandle(STD_OUTPUT_HANDLE);
  if (!handle || handle == INVALID_HANDLE_VALUE) {
    if (AttachConsole(ATTACH_PARENT_PROCESS)) {
      handle = CreateFileW(L"CONOUT$", GENERIC_WRITE, FILE_SHARE_WRITE, nullptr,
                           OPEN_EXISTING, 0, nullptr);
    }
  }
  if (!handle || handle == INVALID_HANDLE_VALUE) return;
  DWORD written = 0;
  WriteFile(handle, text.data(), static_cast<DWORD>(text.size()), &written, nullptr);
}

App::App() = default;
App::~App() { Shutdown(); }

LONG WINAPI CrashFilter(EXCEPTION_POINTERS* pointers) {
  wchar_t temp[MAX_PATH + 1] = {};
  const DWORD length = GetEnvironmentVariableW(L"DW_CRASH_DIR", temp, MAX_PATH);
  std::wstring directory = length > 0 ? std::wstring(temp, length) : L".";
  const std::wstring stamp = std::to_wstring(GetTickCount64());
  const std::wstring base =
      directory + L"\\crash-" + std::to_wstring(GetCurrentProcessId()) + L"-" + stamp;
  std::wstring text = base + L".txt";
  HANDLE file = CreateFileW(text.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                            FILE_ATTRIBUTE_NORMAL, nullptr);
  if (file != INVALID_HANDLE_VALUE) {
    char buffer[512];
    const int written = _snprintf_s(
        buffer, sizeof(buffer), _TRUNCATE,
        "unhandled exception code=0x%08lX address=%p\n",
        pointers && pointers->ExceptionRecord ? pointers->ExceptionRecord->ExceptionCode : 0,
        pointers && pointers->ExceptionRecord
            ? reinterpret_cast<void*>(pointers->ExceptionRecord->ExceptionAddress)
            : nullptr);
    DWORD bytes = 0;
    if (written > 0) WriteFile(file, buffer, static_cast<DWORD>(written), &bytes, nullptr);
    CloseHandle(file);
  }
  const std::wstring dump = base + L".dmp";
  HANDLE dump_file = CreateFileW(dump.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                 FILE_ATTRIBUTE_NORMAL, nullptr);
  if (dump_file != INVALID_HANDLE_VALUE) {
    MINIDUMP_EXCEPTION_INFORMATION info{};
    info.ThreadId = GetCurrentThreadId();
    info.ExceptionPointers = pointers;
    info.ClientPointers = FALSE;
    MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), dump_file, MiniDumpNormal,
                      pointers ? &info : nullptr, nullptr, nullptr);
    CloseHandle(dump_file);
  }
  return EXCEPTION_EXECUTE_HANDLER;
}

int App::Run(HINSTANCE instance, const AppOptions& options) {
  widget_high_contrast_ = ui::SystemHighContrastEnabled();
  options_ = options;
  instance_ = instance;
  version_ = DW_VERSION;
  started_at_ = std::chrono::steady_clock::now();
  if (!Initialize()) {
    Shutdown();
    return exit_code_ != 0 ? exit_code_ : 2;
  }
  running_ = true;
  MSG message{};
  int result = 0;
  while (GetMessageW(&message, nullptr, 0, 0) > 0) {
    TranslateMessage(&message);
    DispatchMessageW(&message);
  }
  result = static_cast<int>(message.wParam);
  Shutdown();
  return exit_code_ != 0 ? exit_code_ : result;
}

bool App::Initialize() {
  std::string directory_error;
  if (!path::EnsureDirectory(options_.data_dir, &directory_error)) {
    WriteStdout("cannot create data directory: " + directory_error + "\n");
    exit_code_ = 2;
    return false;
  }
  options_.data_dir = path::GetFullPath(options_.data_dir);
  if (options_.config_dir.empty()) options_.config_dir = FindConfigDirectory(path::ExecutableDirectory());
  options_.config_dir = path::GetFullPath(options_.config_dir);
  if (options_.schema_dir.empty()) {
    options_.schema_dir = FindSchemaDirectory(options_.config_dir, path::ExecutableDirectory());
  }
  options_.schema_dir = path::GetFullPath(options_.schema_dir);
  packaged_config_dir_ = options_.config_dir;
  widget_card_tokens_ = &ui::LoadTokensOnce(
      path::ExecutableDirectory() / L"resources" / L"design_tokens.json", nullptr).widget_card;
  if (options_.log_path.empty()) {
    options_.log_path = options_.data_dir / L"logs" / L"desktop_widget.log";
  }
  std::string log_error;
  if (!Logger::Get().Open(options_.log_path, options_.log_level, false, &log_error)) {
    OutputDebugStringA(("cannot open log: " + log_error).c_str());
  }
  SetEnvironmentVariableW(L"DW_CRASH_DIR", (options_.data_dir / L"crashes").c_str());
  path::EnsureDirectory(options_.data_dir / L"crashes", nullptr);
  SetUnhandledExceptionFilter(CrashFilter);

  LogInfo("app.start",
          {{"version", version_},
           {"commit", DW_GIT_COMMIT},
           {"build", DW_BUILD_TYPE},
           {"config", Utf16ToUtf8(options_.config_dir.wstring())},
           {"data", Utf16ToUtf8(options_.data_dir.wstring())},
           {"os", OsVersionText()},
           {"compiler", std::to_string(_MSC_VER)},
           {"command_line", Utf16ToUtf8(GetCommandLineW())}});

  const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
  if (SUCCEEDED(com)) {
    com_initialized_ = true;
  } else if (com == RPC_E_CHANGED_MODE) {
    LogWarn("app.com.mta_already_initialized");
  } else {
    LogWarn("app.com.init_failed", {{"hresult", HresultText(com)}});
  }

  if (!SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)) {
    if (GetLastError() == ERROR_ACCESS_DENIED) {
      LogInfo("app.dpi.awareness_from_manifest");
    } else {
      LogWarn("app.dpi.awareness_failed", {{"error", Win32ErrorText(GetLastError())}});
    }
  }

  const std::wstring mutex_name =
      L"Local\\DesktopWidget.Instance." +
      std::to_wstring(std::hash<std::wstring>()(options_.data_dir.wstring()));
  instance_mutex_ = CreateMutexW(nullptr, FALSE, mutex_name.c_str());
  if (!instance_mutex_) {
    LogError("app.mutex.failed", {{"error", Win32ErrorText(GetLastError())}});
    exit_code_ = 2;
    return false;
  }
  if (GetLastError() == ERROR_ALREADY_EXISTS) {
    LogWarn("app.instance.already_running");
    exit_code_ = 0;
    return false;
  }

  WNDCLASSEXW message_class{};
  message_class.cbSize = sizeof(message_class);
  message_class.lpfnWndProc = MessageWindowProc;
  message_class.hInstance = instance_;
  message_class.lpszClassName = kMessageClass;
  RegisterClassExW(&message_class);
  message_window_ = CreateWindowExW(0, kMessageClass, L"", 0, 0, 0, 0, 0, HWND_MESSAGE,
                                    nullptr, instance_, this);
  if (!message_window_) {
    LogError("app.message_window.failed", {{"error", Win32ErrorText(GetLastError())}});
    exit_code_ = 2;
    return false;
  }

  // 会话锁定期间只停止持续绘制；倒计时与番茄阶段仍由独立计时器按绝对时间推进。
  session_notifications_ =
      WTSRegisterSessionNotification(message_window_, NOTIFY_FOR_THIS_SESSION) != FALSE;
  if (!session_notifications_) {
    LogWarn("app.session.notify_unavailable", {{"error", Win32ErrorText(GetLastError())}});
  }
  if (!InitializeUserState()) return false;
  panel_service_ = std::make_unique<runtime::PanelService>();
  if (!render_device_.Initialize(&log_error)) {
    LogError("app.render_device.failed", {{"error", log_error}});
    exit_code_ = 3;
    return false;
  }
  render_device_.SetAssetRoot(config_.config_dir);
  render_device_.SetCacheRoot(options_.data_dir / L"cache");
  wallpaper_.Initialize(&render_device_);
  // 工作线程完成后只投递合并通知；UI 线程取走快照并准备 GPU 位图。
  wallpaper_.SetCompletionCallback([this] {
    PostMessageW(message_window_, kMessageWallpaperReady, 0, 0);
  });

  supervisor_ = std::make_unique<plugin::Supervisor>();
  supervisor_->SetEventCallback([this](const plugin::PluginEvent& event) {
    auto* posted = new PostedPlugin{event};
    if (!PostMessageW(message_window_, kMessagePlugin, 0, reinterpret_cast<LPARAM>(posted))) {
      delete posted;
    }
  });
  plugin::SupervisorOptions supervisor_options;
  supervisor_options.worker_path = options_.worker_path;
  supervisor_options.plugin_root = options_.plugin_root;
  supervisor_options.schema_dir = options_.schema_dir;
  supervisor_options.data_dir = options_.data_dir;
  supervisor_options.run_id = std::to_string(NowUnixMs()) + "-" + RandomHex(4);
  supervisor_options.try_sandbox = options_.try_sandbox;
  std::string supervisor_error;
  if (!supervisor_->Initialize(supervisor_options, &supervisor_error)) {
    LogWarn("app.plugins.catalog_failed", {{"error", supervisor_error}});
  }

  if (!CreateWindows()) LogError("app.windows.none");

  data_service_ = std::make_unique<data::Service>();
  const bool data_started = data_service_->Start(
          [this](std::shared_ptr<const data::Snapshot> snapshot) {
            auto* posted = new PostedData{std::move(snapshot)};
            if (!PostMessageW(message_window_, kMessageData, 0,
                              reinterpret_cast<LPARAM>(posted))) {
              delete posted;
            }
          },
          1000, &log_error);
  if (!data_started) {
    LogWarn("app.data.start_failed", {{"error", log_error}});
  } else {
    // 启动前已创建的组件在服务可用后补订；隐藏组件不订阅。
    SyncAllDataSubscriptions();
  }
  weather_provider_ = std::make_unique<data::WeatherProvider>();
  // 仅显式天气验收允许固定响应，报告中单独标识来源。
  if (!options_.test_weather_dir.empty()) {
    std::string fixture;
    if (path::ReadFileToString(options_.test_weather_dir/L"forecast.json",512*1024,&fixture,nullptr)) {
      weather_provider_->SetTransportForTesting([fixture](const std::string&,std::string* body,std::string*) {
        *body=fixture;
        return true;
      });
    }
  }
  if (!weather_provider_->Start(
          [this](const std::shared_ptr<const data::WeatherSnapshot>&) {
            PostMessageW(message_window_, kMessageWeather, 0, 0);
          },
          &log_error)) {
    LogWarn("app.weather.start_failed", {{"error", log_error}});
  }
  ai_service_ = std::make_unique<ai::Service>();
  if (!ai_service_->Load(options_.data_dir, &log_error)) {
    LogWarn("ai.load_failed", {{"error", log_error}});
  }
  ai_service_->SetChangeCallback([this] {
    PostMessageW(message_window_, kMessageAi, 0, 0);
  });
  RefreshAiViews();
  if (options_.ai_self_test) {
    const ai::Config& ai_config = ai_service_->Config().config();
    if (ai_config.connections.empty()) {
      LogError("ai.self_test.no_connection");
      exit_code_ = 1;
      return false;
    }
    ai_self_test_conversation_ =
        ai_service_->NewConversation(ai_config.connections.front().id);
    std::string send_error;
    if (!ai_service_->Send(ai_self_test_conversation_, "只回复 OK", &send_error)) {
      LogError("ai.self_test.send_failed", {{"error", send_error}});
      exit_code_ = 1;
      return false;
    }
    ai_self_test_started_ms_ = NowUnixMs();
    SetTimer(message_window_, kTimerAiSelfTest, 500, nullptr);
  }
  if (options_.ai_probe_self_test) {
    const ai::Config& ai_config = ai_service_->Config().config();
    if (ai_config.connections.empty()) {
      LogError("ai.probe_self_test.no_connection");
      exit_code_ = 1;
      return false;
    }
    std::string probe_error;
    if (!ai_service_->StartProbe(ai_config.connections.front().id, &probe_error)) {
      LogError("ai.probe_self_test.start_failed", {{"error", probe_error}});
      exit_code_ = 1;
      return false;
    }
    ai_probe_started_ms_ = NowUnixMs();
    SetTimer(message_window_, kTimerAiProbe, 300, nullptr);
  }

  audio_service_ = std::make_unique<system::AudioService>();
  if (!audio_service_->Initialize(&log_error)) {
    LogWarn("system.audio.unavailable", {{"error", log_error}});
  }
  brightness_service_ = std::make_unique<system::BrightnessService>();
  if (!brightness_service_->Initialize(&log_error)) {
    LogWarn("system.brightness.unavailable", {{"error", log_error}});
  }
  folder_service_ = std::make_unique<system::FolderService>();
  if (!folder_service_->Start([this] { PostMessageW(message_window_, kMessageSystem, 0, 0); },
                              &log_error)) {
    LogWarn("system.folder.start_failed", {{"error", log_error}});
  }
  clipboard_service_ = std::make_unique<system::ClipboardService>();
  clipboard_service_->SetHost(message_window_);
  clipboard_service_->SetCallback(
      [this] { PostMessageW(message_window_, kMessageSystem, 0, 0); });
  media_service_ = std::make_unique<system::MediaService>();
  if (!media_service_->Start([this] { PostMessageW(message_window_, kMessageSystem, 0, 0); },
                             &log_error)) {
    LogWarn("system.media.start_failed", {{"error", log_error}});
  }
  media_service_->SetCacheDir(options_.data_dir / L"cache" / L"media");
  image_cache_ = std::make_unique<gfx::HostImageCache>();
  if (!image_cache_->Start([this] { PostMessageW(message_window_, kMessageSystem, 0, 0); },
                           &log_error)) {
    LogWarn("gfx.image_cache.start_failed", {{"error", log_error}});
  }
  RefreshSystemServices();
  for (const auto& widget : config_.widgets) {
    if (widget.type == config::WidgetType::kWeather) RequestWeatherFor(widget, false);
  }
  SetTimer(message_window_, kTimerWeather, 60000, nullptr);

  config_watcher_ = std::make_unique<config::Watcher>();
  if (!config_watcher_->Start(
          config_.config_dir, [this] { PostMessageW(message_window_, kMessageReload, 0, 0); },
          &log_error)) {
    LogWarn("app.watcher.start_failed", {{"error", log_error}});
  }

  if (!options_.no_tray) {
    tray_ = std::make_unique<TrayIcon>();
    if (!tray_->Create(message_window_,
                       [this](TrayCommand command) { OnTrayCommand(static_cast<int>(command)); },
                       &log_error)) {
      LogWarn("app.tray.create_failed", {{"error", log_error}});
      tray_.reset();
    } else {
      tray_->SetContextMenuHandler([this](POINT point) { ShowTrayMenu(point); });
    }
  }
  UpdateTrayTooltip();

  SetTimer(message_window_, kTimerAttention, 180, nullptr);
  SetTimer(message_window_, kTimerDesktop, 5000, nullptr);
  // 首帧先使用实色回退；后台来源就绪后短周期推进，稳定后停止快速轮询。
  SetTimer(message_window_, kTimerWallpaper, 200, nullptr);
  SetTimer(message_window_, kTimerDayCheck, 30000, nullptr);
  SetTimer(message_window_, kTimerTimedWidgets, 1000, nullptr);
  SetTimer(message_window_, kTimerAi, 100, nullptr);
  SetTimer(message_window_, kTimerSystem, 1000, nullptr);
  TickTimedWidgets(NowUnixMs());
  if (options_.workspace) OpenWorkspace(options_.workspace);
  if (!options_.capture_workspaces.empty()) {
    std::filesystem::create_directories(options_.capture_workspaces);
    for (int page = 1; page <= 4; ++page) {
      OpenWorkspace(page);
      ui::Window* views[] = {calendar_window_.get(), todo_window_.get(), notes_window_.get(), clock_window_.get()};
      auto* view = views[page - 1];
      if (!view || !view->hwnd()) continue;
      view->SetTheme(ui::ThemePreference::kDark, settings_.ui_accent);
      RedrawWindow(view->hwnd(), nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);
      std::string failure;
      if (!CaptureGdiWindowPng(view->hwnd(), options_.capture_workspaces /
          (std::to_wstring(page) + L".png"), &failure)) LogWarn("workspace.capture", {{"error", failure}});
      ShowWindow(view->hwnd(), SW_HIDE);
    }
  }
  if (options_.exit_after_ms > 0) {
    SetTimer(message_window_, kTimerExit, static_cast<UINT>(options_.exit_after_ms), nullptr);
  }
  if (options_.simulate_device_rebuild) {
    SetTimer(message_window_, kTimerRebuild, 1500, nullptr);
  }
  RegisterEditHotkey(settings_.edit_shortcut, nullptr);
  if (options_.open_manager || settings_.open_manager_on_start ||
      !options_.capture_ui_dir.empty()) {
    PostMessageW(message_window_, kMessageOpenManager, 0, 0);
  }
  if (!options_.capture_ui_dir.empty()) {
    SetTimer(message_window_, kTimerCaptureUi, 1500, nullptr);
  }
  if (options_.ui_self_test) {
    SetTimer(message_window_, kTimerUiSelfTest, 1200, nullptr);
  }
  if (!options_.capture_widgets_dir.empty()) {
    SetTimer(message_window_, kTimerCaptureWidgets, 2200, nullptr);
  }
  if (!options_.capture_widget_scenes_dir.empty()) {
    SetTimer(message_window_, kTimerCaptureWidgetScenes, 2200, nullptr);
  }
  if (!options_.capture_live_wallpaper_dir.empty()) {
    SetTimer(message_window_, kTimerLiveWallpaperEvidence, 6000, nullptr);
  }
  if (!options_.capture_inline_note_dir.empty()) {
    SetTimer(message_window_, kTimerCaptureInlineNote, 1200, nullptr);
  }
  if (!options_.test_editor_dir.empty()) {
    SetTimer(message_window_, kTimerEditorAcceptance, 1500, nullptr);
  }
  if (!options_.capture_menu_dir.empty()) {
    SetTimer(message_window_, kTimerCaptureMenu, 800, nullptr);
  }
  if (!options_.test_inline_note_dir.empty()) {
    SetTimer(message_window_, kTimerInlineNoteAcceptance, 1500, nullptr);
  }
  if (!options_.test_win_d_dir.empty()) {
    SetTimer(message_window_, kTimerWinD, 1500, nullptr);
  }
  if (!options_.test_editor_interaction_dir.empty()) {
    SetTimer(message_window_, kTimerEditorInteraction, 1500, nullptr);
  }
  if (!options_.test_todo_panel_dir.empty()) {
    SetTimer(message_window_, kTimerTodoPanel, 1500, nullptr);
  }
  if (!options_.test_weather_dir.empty()) {
    SetTimer(message_window_, kTimerWeatherAcceptance, 1500, nullptr);
  }
  WriteEnvironmentFile();
  LogInfo("app.ready",
          {{"windows", std::to_string(windows_.size())},
           {"desktop", desktop_mode_},
           {"locale", i18n::LocaleCode(settings_.locale)},
           {"notes", std::to_string(content_.notes().size())},
           {"tasks", std::to_string(content_.tasks().size())},
           {"plugins", std::to_string(supervisor_ ? supervisor_->catalog().packages().size() : 0)}});
  return true;
}

bool App::InitializeUserState() {
  std::string error;
  settings_.Load(options_.data_dir, &error);
  if (!error.empty()) LogWarn("settings.load_warning", {{"error", error}});
  i18n::SetLocale(settings_.locale);
  // PrepareConfigDirectory needs the packaged location captured before the
  // active config path is redirected into the user data directory.
  if (!options_.config_explicit) {
    const std::filesystem::path packaged = options_.config_dir;
    const std::filesystem::path user = options_.data_dir / L"config";
    std::string directory_error;
    if (!path::EnsureDirectory(user, &directory_error)) {
      LogError("config.user_dir.failed", {{"error", directory_error}});
      exit_code_ = 2;
      return false;
    }
    CopyIfMissing(packaged / L"widget.json", user / L"widget.json");
    CopyIfMissing(packaged / L"theme.json", user / L"theme.json");
    options_.config_dir = user;
    LogInfo("config.location",
            {{"packaged", Utf16ToUtf8(packaged.wstring())},
             {"user", Utf16ToUtf8(user.wstring())}});
  }

  fresh_data_ = !settings_.welcome_note_created;
  content_.Load(options_.data_dir, &error);
  content_ready_ = true;
  if (!error.empty()) {
    last_content_warning_ = error;
    LogWarn("content.load_warning", {{"error", error}});
  } else if (!content_.load_warning().empty()) {
    last_content_warning_ = content_.load_warning();
    LogWarn("content.recovered", {{"detail", content_.load_warning()}});
  }
  if (options_.fail_content_writes) content_.SetFailWritesForTest(true);
  SeedUserContent();

  if (!LoadConfiguration(true)) {
    exit_code_ = 2;
    return false;
  }
  if (!EnsureWidgetContentIds(&config_, &error)) {
    LogWarn("config.content_ids.failed", {{"error", error}});
  }
  ImportSchedules();
  LoadTemplates();
  return true;
}

void App::LoadTemplates() {
  templates_.clear();
  const std::filesystem::path directory = editor::TemplatesDirectory(options_.data_dir);
  for (const std::string& id : editor::ListTemplateIds(directory)) {
    editor::Document document;
    std::string error;
    if (!editor::LoadDocument(directory / (id + ".json"), &document, &error)) {
      LogWarn("template.load_failed", {{"template", id}, {"error", error}});
      continue;
    }
    templates_[document.template_id] = std::move(document);
  }
  LogInfo("template.loaded", {{"count", std::to_string(templates_.size())}});
}

void App::SeedUserContent() {
  if (!content_ready_) return;
  const bool first_run = !settings_.welcome_note_created;
  std::string error;
  if (first_run && content_.notes().empty()) {
    std::string id;
    const content::Result result =
        content_.CreateNote(std::string(i18n::T(i18n::S::kWelcomeNoteTitle)),
                            std::string(i18n::T(i18n::S::kWelcomeNoteBody)), &id);
    if (!result.ok() && !result.save_failed()) {
      LogWarn("content.welcome_note.failed", {{"error", result.message}});
    } else {
      LogInfo("content.welcome_note.created", {{"id", id}});
    }
  }
  if (first_run && content_.lists().empty()) {
    std::string id;
    content_.CreateList(std::string(i18n::T(i18n::S::kTodoDefaultList)), &id);
    LogInfo("content.default_list.created", {{"id", id}});
  }
  if (first_run) {
    settings_.welcome_note_created = true;
    settings_.default_layout_seeded = true;
    if (!settings_.Save(&error)) LogWarn("settings.save_failed", {{"error", error}});
  }
}

bool App::EnsureWidgetContentIds(config::AppConfig* candidate, std::string* error) {
  if (!candidate) return false;
  bool changed = false;
  if (fresh_data_) {
    // 全新数据目录可能拿到带有旧引用 ID 的模板或复制配置；这些 ID 在本机
    // 没有对应内容，也不是回收站条目，清空后绑定本次新建的欢迎内容。
    for (auto& widget : candidate->widgets) {
      if (widget.type == config::WidgetType::kNote && !widget.note_id.empty() &&
          !content_.FindNote(widget.note_id) &&
          !content_.FindTrashEntity("note", widget.note_id)) {
        widget.note_id.clear();
        changed = true;
      }
      if (widget.type == config::WidgetType::kTodo && !widget.list_id.empty() &&
          !content_.FindList(widget.list_id) &&
          !content_.FindTrashEntity("list", widget.list_id)) {
        widget.list_id.clear();
        changed = true;
      }
    }
  }
  std::string note_id = content_.notes().empty() ? std::string() : content_.notes().front().id;
  std::string list_id = content_.DefaultListId();
  for (auto& widget : candidate->widgets) {
    if (widget.type == config::WidgetType::kNote) {
      // Only a brand-new widget (empty reference) receives a note. A reference
      // to a note that is in the recycle bin must stay missing so restoring the
      // note brings it back instead of silently creating a second note.
      if (widget.note_id.empty() && !widget.recent_notes) {
        if (note_id.empty() && !content_.notes().empty()) note_id = content_.notes().front().id;
        if (note_id.empty()) {
          std::string created;
          const content::Result result = content_.CreateNote("", "", &created);
          if (result.ok() || result.save_failed()) note_id = created;
          if (!result.ok() && !result.save_failed()) {
            if (error) *error = result.message;
            continue;
          }
        }
        widget.note_id = note_id;
        changed = true;
      }
    } else if (widget.type == config::WidgetType::kTodo) {
      if (widget.list_id.empty()) {
        if (list_id.empty()) {
          std::string created;
          const content::Result result =
              content_.CreateList(std::string(i18n::T(i18n::S::kTodoDefaultList)), &created);
          if (result.ok() || result.save_failed()) list_id = created;
          if (!result.ok() && !result.save_failed()) {
            if (error) *error = result.message;
            continue;
          }
        }
        widget.list_id = list_id;
        changed = true;
      }
    }
  }
  if (changed) {
    std::string save_error;
    if (!SaveConfigWithBackup(*candidate, &save_error)) {
      if (error) *error = save_error;
      return false;
    }
    config_ = *candidate;
    LogInfo("config.content_ids.assigned", {{"widgets", std::to_string(candidate->widgets.size())}});
  }
  return true;
}

bool App::LoadConfiguration(bool initial) {
  config::AppConfig candidate;
  const config::LoadResult result =
      config::Load(options_.config_dir, options_.schema_dir, &candidate);
  if (!result.ok) {
    std::string joined;
    for (const auto& error : result.errors) {
      LogError("config.invalid", {{"error", error.ToString()}});
      if (!joined.empty()) joined += "; ";
      joined += error.ToString();
    }
    last_config_error_ = joined;
    if (initial) WriteStdout("configuration is invalid:\n" + joined + "\n");
    return false;
  }
  config_ = std::move(candidate);
  config_valid_ = true;
  last_config_error_.clear();
  // 网格是权威布局：旧 anchor/offset/size 配置在这里一次性迁移，保存前保留
  // 带时间戳的备份；迁移幂等，失败时保留内存布局并记录可恢复错误。
  {
    const std::vector<window::MonitorInfo> monitors = window::EnumerateMonitors();
    layout_service::EnsureScreens(&config_, monitors);
    const bool legacy = config_.needs_layout_migration || config_.schema_version == 1;
    std::string layout_error;
    if (!layout_service::MigrateLayout(&config_, monitors, &layout_error)) {
      LogError("layout.migration.failed", {{"error", layout_error}});
      last_config_error_ = layout_error;
    } else if (legacy) {
      std::string save_error;
      if (!SaveConfigWithBackup(config_, &save_error)) {
        LogError("layout.migration.save_failed", {{"error", save_error}});
        last_config_error_ = save_error;
      } else {
        LogInfo("layout.migrated",
                {{"widgets", std::to_string(config_.widgets.size())},
                 {"screens", std::to_string(config_.screens.size())}});
      }
    }
  }
  if (initial) {
    runtime_state_.Load(options_.data_dir / L"runtime-state.json", nullptr);
    runtime_revisions_.clear();
    for (const auto& widget : config_.widgets) {
      const config::RuntimePosition* position = runtime_state_.Find(widget.id);
      if (position) runtime_revisions_[widget.id] = position->revision;
    }
    today_cache_ = calendar::FormatDate(calendar::TodayLocal());
  }
  LogInfo("config.loaded",
          {{"widgets", std::to_string(config_.widgets.size())},
           {"theme", config_.theme.id},
           {"file", Utf16ToUtf8(config_.config_dir.wstring())}});
  return true;
}

bool App::SaveConfigWithBackup(const config::AppConfig& candidate, std::string* error) {
  const std::filesystem::path widget_path = candidate.config_dir / L"widget.json";
  std::string previous;
  std::string read_error;
  const bool had_previous = path::ReadFileToString(widget_path, 4 * 1024 * 1024, &previous,
                                                   &read_error);
  std::filesystem::path backup_dir = options_.data_dir / L"backups";
  std::string directory_error;
  if (path::EnsureDirectory(backup_dir, &directory_error) && had_previous) {
    const std::filesystem::path backup =
        backup_dir /
        (L"widget-" + std::to_wstring(NowUnixMs()) + L"-" + std::to_wstring(RandomUint64()) +
         L".json");
    std::string backup_error;
    path::WriteFileAtomic(backup, previous, &backup_error);
    std::error_code ec;
    std::vector<std::filesystem::path> backups;
    for (const auto& entry : std::filesystem::directory_iterator(backup_dir, ec)) {
      if (entry.is_regular_file(ec) && entry.path().extension() == L".json") {
        backups.push_back(entry.path());
      }
    }
    std::sort(backups.begin(), backups.end(),
              [](const std::filesystem::path& a, const std::filesystem::path& b) {
                return a.filename().wstring() < b.filename().wstring();
              });
    while (backups.size() > 10) {
      std::filesystem::remove(backups.front(), ec);
      backups.erase(backups.begin());
    }
  }
  if (!config::Save(candidate, error)) return false;
  return true;
}

bool App::CommitConfig(const config::AppConfig& candidate, std::string* error) {
  const auto commit_started = std::chrono::steady_clock::now();
  const std::filesystem::path widget_path = candidate.config_dir / L"widget.json";
  std::string previous;
  const bool had_previous =
      path::ReadFileToString(widget_path, 4 * 1024 * 1024, &previous, nullptr);
  if (!SaveConfigWithBackup(candidate, error)) return false;
  config::AppConfig check;
  const config::LoadResult loaded =
      config::Load(candidate.config_dir, candidate.schema_dir, &check);
  if (!loaded.ok) {
    std::string joined;
    for (const auto& item : loaded.errors) {
      if (!joined.empty()) joined += "; ";
      joined += item.ToString();
    }
    if (had_previous) {
      std::string restore_error;
      path::WriteFileAtomic(widget_path, previous, &restore_error);
    }
    if (error) *error = joined;
    last_config_error_ = joined;
    return false;
  }
  config_ = std::move(check);
  last_config_error_.clear();
  const auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(
                           std::chrono::steady_clock::now() - commit_started)
                           .count();
  LogInfo("config.commit", {{"duration_us", std::to_string(elapsed)},
                            {"widgets", std::to_string(config_.widgets.size())}});
  return true;
}

bool App::ApplyConfigDiff(const config::AppConfig& candidate) {
  (void)candidate;
  // 网格位置是唯一来源：不存在需要先保存的自由像素位置。
  std::set<std::string> wanted;
  for (const auto& widget : config_.widgets) wanted.insert(widget.id);
  for (auto it = windows_.begin(); it != windows_.end();) {
    if (wanted.count((*it)->config().id) == 0) {
      window::WidgetWindow* window = it->get();
      if (supervisor_ && window->config().type == config::WidgetType::kPlugin) {
        supervisor_->DestroyInstance(window->config().id);
      }
      if (desktop_layer_.bound(window->hwnd())) desktop_layer_.Unbind(window->hwnd());
      if (panel_service_) panel_service_->CloseOwner(window->config().id);
      window->Destroy();
      calendar_views_.erase(window->config().id);
      calendar_list_choice_.erase(window->config().id);
      it = windows_.erase(it);
    } else {
      ++it;
    }
  }
  for (const auto& widget : config_.widgets) {
    window::WidgetWindow* existing = FindWindowById(widget.id);
    if (!existing) {
      CreateWindowForWidget(widget);
      continue;
    }
    const config::Widget old = existing->config();
    const bool recreate = old.type != widget.type || old.input != widget.input ||

                          (widget.type == config::WidgetType::kPlugin &&
                           old.plugin_id != widget.plugin_id);
    if (recreate) {
      DestroyWindowById(widget.id);
      CreateWindowForWidget(widget);
      continue;
    }
    if (widget.placement != "placed" || widget.type == config::WidgetType::kUnknown) {
      // 未放置或未知类型不创建窗口；配置和内容保留，可在设置中心恢复。
      DestroyWindowById(widget.id);
      continue;
    }
    const auto monitors = window::EnumerateMonitors();
    RECT target{};
    if (!layout_service::WidgetWindowRect(config_, widget, monitors, &target)) {
      DestroyWindowById(widget.id);
      continue;
    }
    const bool placement_changed =
        old.screen_id != widget.screen_id || old.region_id != widget.region_id ||
        old.grid_column != widget.grid_column || old.grid_row != widget.grid_row ||
        old.span_columns != widget.span_columns || old.span_rows != widget.span_rows;
    const bool size_changed = std::fabs(old.width - widget.width) > 0.01 ||
                              std::fabs(old.height - widget.height) > 0.01;
    if (placement_changed || size_changed) {
      const window::MonitorInfo* owner =
          layout_service::MonitorForScreen(config_, widget.screen_id, monitors);
      const UINT dpi = owner ? owner->dpi : 96;
      existing->SetRect(target, dpi, true);
    }
    config::Widget desktop_widget = widget;
    desktop_widget.layer = config::LayerMode::kDesktop;
    desktop_widget.topmost = false;
    existing->ApplyWidget(desktop_widget, config_.theme);
    existing->SetLightMode(WidgetUsesLightTheme());
    existing->SetVisible(existing->IsOnDesktopLayer() && IsWidgetVisible(widget.id));
    SyncAiChatInput(existing, widget);
    SyncDataSubscription(widget.id);
    if (widget.type == config::WidgetType::kWeather &&
        (old.weather_latitude != widget.weather_latitude ||
         old.weather_longitude != widget.weather_longitude ||
         old.weather_unit != widget.weather_unit ||
         old.weather_refresh_minutes != widget.weather_refresh_minutes)) {
      RequestWeatherFor(widget, false);
    }
    if (widget.type == config::WidgetType::kPlugin && supervisor_) {
      if (old.plugin_settings_json != widget.plugin_settings_json) {
        supervisor_->Configure(widget.id, widget.plugin_settings_json);
      }
    }
    existing->SetTopmost(false);
  }
  for (auto& window : windows_) {
    if (window->IsOnDesktopLayer() && IsWidgetVisible(window->config().id)) {
      window->SetVisible(true);
    }
  }
  UpdateTrayTooltip();
  SyncAllDataSubscriptions();
  RefreshSystemServices();
  if (management_) management_->OnConfigChanged();
  LogInfo("config.applied",
          {{"widgets", std::to_string(windows_.size())},
           {"data_subscribers", data_service_ ? std::to_string(data_service_->subscriber_count())
                                              : std::string("0")}});
  return true;
}

bool App::ApplyWidget(const config::Widget& widget, std::string* error) {
  config::Widget normalized = widget;
  normalized.layer = config::LayerMode::kDesktop;
  normalized.topmost = false;
  const int index = [&]() {
    for (size_t i = 0; i < config_.widgets.size(); ++i) {
      if (config_.widgets[i].id == normalized.id) return static_cast<int>(i);
    }
    return -1;
  }();
  if (index < 0) {
    if (error) *error = i18n::F(i18n::S::kErrWidgetMissing, normalized.id);
    return false;
  }
  const config::Widget& old = config_.widgets[static_cast<size_t>(index)];
  if (normalized.type != config::WidgetType::kUnknown &&
      (normalized.span_columns != old.span_columns || normalized.span_rows != old.span_rows) &&
      !widget::Supports(normalized.type,
                        layout::Span{normalized.span_columns, normalized.span_rows})) {
    if (error) *error = i18n::T(i18n::S::kSizeNotSupported);
    return false;
  }
  const bool explicit_cell = normalized.grid_column != old.grid_column ||
                             normalized.grid_row != old.grid_row;
  const bool layout_changed = explicit_cell || normalized.placement != old.placement ||
      normalized.screen_id != old.screen_id || normalized.region_id != old.region_id ||
      normalized.span_columns != old.span_columns || normalized.span_rows != old.span_rows;
  const auto monitors = window::EnumerateMonitors();
  config::AppConfig candidate = config_;
  if (layout_changed && normalized.placement == "placed") {
    layout_service::EnsureScreens(&candidate, monitors);
    if (explicit_cell || old.placement != "placed") {
      // 手动填写的格位必须能精确放置，失败时保留原布局。
      const layout::Placement requested{normalized.grid_column, normalized.grid_row,
                                        {normalized.span_columns, normalized.span_rows}};
      layout::Metrics metrics;
      if (!layout_service::MetricsForScreen(candidate, normalized.screen_id, monitors, &metrics) ||
          !layout::CanPlace(metrics, layout_service::OccupantsFor(candidate, normalized.screen_id,
                                normalized.region_id), normalized.id, requested)) {
        if (error) *error = i18n::T(i18n::S::kLayoutNoSpace);
        return false;
      }
    } else {
      layout::Placement nearest;
      if (!layout_service::PreviewSpanPlacement(candidate, normalized,
              {normalized.span_columns, normalized.span_rows}, monitors, &nearest, error)) {
        return false;
      }
      layout_service::SetPlacement(&normalized, normalized.screen_id, normalized.region_id, nearest);
    }
    normalized.has_collapse_bookmark = false;
  }
  candidate.widgets[static_cast<size_t>(index)] = normalized;
  layout_service::RefreshDerivedSizes(&candidate, monitors);
  if (layout_changed) ++candidate.layout_revision;
  if (!CommitConfig(candidate, error)) return false;
  ApplyConfigDiff(config_);
  return true;
}

config::Widget App::MakeNewWidget(config::WidgetType type) const {
  config::Widget widget;
  widget.type = type;
  widget.type_name = config::WidgetTypeName(type);
  widget.monitor = "primary";
  widget.anchor = config::Anchor::kTopLeft;
  widget.layer = config::LayerMode::kDesktop;
  widget.topmost = false;
  widget.input = config::InputMode::kInteractive;
  widget.draggable = true;
  widget.no_activate = true;
  widget.enabled = true;
  widget.panel = true;
  widget.align = config::TextAlign::kLeft;
  const layout::Span span = widget::DefaultSpan(type);
  widget.span_columns = span.columns;
  widget.span_rows = span.rows;
  widget.placement = "unplaced";
  widget.region_id = "main";
  const std::vector<window::MonitorInfo> monitors = window::EnumerateMonitors();
  if (const window::MonitorInfo* primary = window::ResolveMonitor("primary", monitors)) {
    widget.screen_id = layout_service::ScreenIdFor(*primary);
  }
  switch (type) {
    case config::WidgetType::kNote:
      widget.max_fps = 2;
      widget.font_size = 13;
      break;
    case config::WidgetType::kTodo:
      widget.max_fps = 2;
      widget.font_size = 13;
      break;
    case config::WidgetType::kCalendar:
      widget.max_fps = 2;
      widget.font_size = 12;
      break;
    case config::WidgetType::kClock:
      widget.max_fps = 1;
      widget.font_size = 34;
      widget.align = config::TextAlign::kCenter;
      widget.clock_show_date = true;
      widget.clock_show_weekday = true;
      widget.clock_24h = true;
      widget.clock_show_seconds = true;
      widget.clock_face = "ticks";
      break;
    case config::WidgetType::kData:
      widget.max_fps = 1;
      widget.font_size = 13;
      widget.rows = {"cpu.usage", "memory.usage", "net.rx"};
      widget.data_layout = "detailed";
      break;
    case config::WidgetType::kCountdown:
      widget.max_fps = 1;
      widget.font_size = 14;
      widget.countdown_remind = true;
      break;
    case config::WidgetType::kPomodoro:
      widget.max_fps = 1;
      widget.font_size = 14;
      widget.pomodoro_phase = "focus";
      widget.pomodoro_remaining_ms = 25 * 60000;
      widget.pomodoro_running = false;
      break;
    case config::WidgetType::kQuickLaunch:
      widget.max_fps = 2;
      widget.font_size = 13;
      break;
    case config::WidgetType::kWeather:
      widget.max_fps = 1;
      widget.font_size = 14;
      widget.weather_location = "上海";
      widget.weather_latitude = 31.2304;
      widget.weather_longitude = 121.4737;
      widget.weather_unit = "celsius";
      widget.weather_refresh_minutes = 10;
      break;
    case config::WidgetType::kSmartStack:
      widget.settings_json = R"({"children":[{"id":"morning","type":"weather","settings":{"location":"上海","latitude":31.2304,"longitude":121.4737}},{"id":"plan","type":"schedule","settings":{}},{"id":"tasks","type":"todo","settings":{}},{"id":"evening","type":"clock","settings":{}}]})";
      break;
    case config::WidgetType::kGlass:
      // 玻璃参数保存在 settings_json，逐键校验；默认跟随系统壁纸。
      widget.settings_json =
          "{\"blur\":18,\"refraction\":20,\"dispersion\":1.0,\"tint\":0.18,"
          "\"highlight\":0.5,\"ior\":1.7,\"fresnel\":0.5,\"exposure\":0,"
          "\"light_angle\":30,\"mode\":\"glass\"}";
      widget.max_fps = 0.5;
      break;
    case config::WidgetType::kSlideshow:
      widget.settings_json = "{\"fit\":\"cover\",\"interval_seconds\":30}";
      widget.max_fps = 0.2;
      break;
    case config::WidgetType::kDice:
      widget.settings_json = "{\"count\":2,\"sides\":6}";
      widget.max_fps = 2;
      break;
    case config::WidgetType::kGoal:
      widget.settings_json =
          "{\"title\":\"目标\",\"target\":100,\"current\":0,\"unit\":\"\"}";
      widget.max_fps = 2;
      break;
    case config::WidgetType::kToggle:
      widget.settings_json =
          "{\"kind\":\"mute\",\"label\":\"静音\",\"state\":false}";
      widget.max_fps = 2;
      break;
    case config::WidgetType::kTranslate:
      widget.settings_json =
          "{\"target\":\"中文\",\"input\":\"\",\"output\":\"\"}";
      widget.max_fps = 2;
      break;
    case config::WidgetType::kAiChat:
      widget.settings_json = "{\"click\":\"window\"}";
      widget.max_fps = 4;
      break;
    case config::WidgetType::kQuote:
      widget.settings_json = "{\"offset\":0}";
      widget.max_fps = 2;
      break;
    case config::WidgetType::kClipboard:
      widget.settings_json = "{\"enabled\":false}";
      widget.max_fps = 2;
      break;
    case config::WidgetType::kColorPicker:
      widget.settings_json = "{\"last_hex\":\"#3B82F6\"}";
      widget.max_fps = 2;
      break;
    case config::WidgetType::kConverter:
      widget.settings_json =
          "{\"category\":\"length\",\"from\":\"m\",\"to\":\"km\",\"value\":1}";
      widget.max_fps = 2;
      break;
    case config::WidgetType::kFolder:
      widget.settings_json = "{\"path\":\"\"}";
      widget.max_fps = 2;
      break;
    case config::WidgetType::kSearch:
      widget.settings_json = "{\"query\":\"\"}";
      widget.max_fps = 2;
      break;
    case config::WidgetType::kGame2048:
    case config::WidgetType::kMinesweeper:
    case config::WidgetType::kTicTacToe:
      widget.max_fps = 2;
      break;
    default:
      widget.max_fps = 2;
      break;
  }
  widget.id = NewWidgetId(type);
  return widget;
}

std::string App::NewWidgetId(config::WidgetType type) const {
  const std::string prefix = config::WidgetTypeName(type);
  for (int i = 1; i < 10000; ++i) {
    const std::string id = prefix + "-" + std::to_string(i);
    if (!config_.FindWidget(id)) return id;
  }
  return prefix + "-" + RandomHex(4);
}

bool App::AddWidget(config::WidgetType type, std::string* error) {
  const std::vector<window::MonitorInfo> monitors = window::EnumerateMonitors();
  std::string screen_id;
  if (const window::MonitorInfo* primary = window::ResolveMonitor("primary", monitors)) {
    screen_id = layout_service::ScreenIdFor(*primary);
  }
  return AddWidgetOnScreen(type, screen_id, widget::DefaultSpan(type), error);
}

bool App::ApplyCandidatePlacement(config::AppConfig* candidate, const std::string& id,
                                  const std::string& screen_id, const std::string& region_id,
                                  const layout::Placement& placement,
                                  std::string* error) const {
  if (!candidate) return false;
  config::Widget* widget = nullptr;
  for (auto& item : candidate->widgets) {
    if (item.id == id) {
      widget = &item;
      break;
    }
  }
  if (!widget) {
    if (error) *error = i18n::F(i18n::S::kErrWidgetMissing, id);
    return false;
  }
  if (!widget::Supports(widget->type, placement.span)) {
    if (error) *error = i18n::T(i18n::S::kSizeNotSupported);
    return false;
  }
  const std::vector<window::MonitorInfo> monitors = window::EnumerateMonitors();
  layout::Metrics metrics;
  if (!layout_service::MetricsForScreen(*candidate, screen_id, monitors, &metrics)) {
    if (error) *error = i18n::T(i18n::S::kLayoutNoSpace);
    return false;
  }
  if (!layout::CanPlace(metrics,
                        layout_service::OccupantsFor(*candidate, screen_id, region_id), id,
                        placement)) {
    if (error) *error = i18n::T(i18n::S::kLayoutNoSpace);
    return false;
  }
  layout_service::SetPlacement(widget, screen_id, region_id, placement);
  ++candidate->layout_revision;
  layout_service::RefreshDerivedSizes(candidate, monitors);
  return true;
}

// 仅应用于新建实例和对应预览，不改写用户已保存的形态或绑定。
static void ApplyLibraryStyle(config::Widget& card,const std::string& style) {
  if (style.empty()) return;
  using Type = config::WidgetType;
  if (card.type == Type::kWeather) card.weather_view = style;
  else if (card.type == Type::kClock) {
    card.clock_face = style;
    if (style=="ticks") {
      card.clock_show_date = false;
      card.clock_show_weekday = false;
      card.clock_show_seconds = false;
    }
  } else if (card.type == Type::kNote) card.recent_notes = style=="recent";
  else if (card.type == Type::kAnalogClock && style=="world")
    card.settings_json=R"({"world":true})";
  else card.alternate_style = style=="alt";
}

bool App::AddWidgetOnScreen(config::WidgetType type, const std::string& screen_id,
                            const layout::Span& span, std::string* error, const std::string& style) {
  if (config_.widgets.size() >= 64) {
    if (error) *error = i18n::T(i18n::S::kDeskMaxWidgets);
    return false;
  }
  if (!widget::Supports(type, span)) {
    if (error) *error = i18n::T(i18n::S::kSizeNotSupported);
    return false;
  }
  config::Widget widget = MakeNewWidget(type);
  ApplyLibraryStyle(widget,style);
  const std::string target_screen = screen_id.empty() ? widget.screen_id : screen_id;
  layout::Placement placement;
  if (!layout_service::FirstFitFor(config_, target_screen, "main", span,
                                   widget.id, &placement, error)) {
    return false;
  }
  if (type == config::WidgetType::kNote && !widget.recent_notes) {
    std::string note_id;
    const content::Result result = content_.CreateNote("", "", &note_id);
    if (!result.ok() && !result.save_failed()) {
      if (error) *error = result.message;
      return false;
    }
    widget.note_id = note_id;
  } else if (type == config::WidgetType::kTodo) {
    std::string list_id = content_.DefaultListId();
    if (list_id.empty()) {
      const content::Result result =
          content_.CreateList(std::string(i18n::T(i18n::S::kTodoDefaultList)), &list_id);
      if (!result.ok() && !result.save_failed()) {
        if (error) *error = result.message;
        return false;
      }
    }
    widget.list_id = list_id;
  }
  config::AppConfig candidate = config_;
  candidate.widgets.push_back(std::move(widget));
  const std::string new_id = candidate.widgets.back().id;
  if (!ApplyCandidatePlacement(&candidate, new_id, target_screen, "main", placement, error)) {
    return false;
  }
  if (!CommitConfig(candidate, error)) return false;
  ApplyConfigDiff(config_);
  NotifyContentChanged();
  LogInfo("widget.added", {{"id", new_id}, {"screen", target_screen},
                           {"span", layout::SpanName(placement.span)}});
  return true;
}

bool App::SetWidgetPlacement(const std::string& id, const std::string& screen_id,
                             const std::string& region_id, const layout::Placement& placement,
                             std::string* error) {
  config::AppConfig candidate = config_;
  if (!ApplyCandidatePlacement(&candidate, id, screen_id, region_id, placement, error)) {
    return false;
  }
  if (!CommitConfig(candidate, error)) return false;
  ApplyConfigDiff(config_);
  return true;
}

bool App::SetWidgetSpan(const std::string& id, const layout::Span& span, std::string* error) {
  const config::Widget* current = config_.FindWidget(id);
  if (!current) {
    if (error) *error = i18n::F(i18n::S::kErrWidgetMissing, id);
    return false;
  }
  if (!widget::Supports(current->type, span)) {
    if (error) *error = i18n::T(i18n::S::kSizeNotSupported);
    return false;
  }
  config::AppConfig candidate = config_;
  config::Widget* widget = nullptr;
  for (auto& item : candidate.widgets) {
    if (item.id == id) {
      widget = &item;
      break;
    }
  }
  if (!widget) return false;
  const std::vector<window::MonitorInfo> monitors = window::EnumerateMonitors();
  if (widget->placement == "placed") {
    layout::Placement placement;
    std::string place_error;
    if (!layout_service::PreviewSpanPlacement(candidate, *widget, span, monitors, &placement,
                                              &place_error)) {
      if (error) *error = place_error;
      return false;
    }
    if (!ApplyCandidatePlacement(&candidate, id, widget->screen_id, widget->region_id,
                                 placement, error)) {
      return false;
    }
    config::Widget* updated = nullptr;
    for (auto& item : candidate.widgets) {
      if (item.id == id) updated = &item;
    }
    // 常规尺寸切换清除过期的 AI 展开书签。
    if (updated) updated->has_collapse_bookmark = false;
  } else {
    widget->span_columns = span.columns;
    widget->span_rows = span.rows;
    widget->has_collapse_bookmark = false;
    ++candidate.layout_revision;
  }
  if (!CommitConfig(candidate, error)) return false;
  ApplyConfigDiff(config_);
  return true;
}

bool App::PlaceWidget(const std::string& id, std::string* error) {
  const config::Widget* widget = config_.FindWidget(id);
  if (!widget) {
    if (error) *error = i18n::F(i18n::S::kErrWidgetMissing, id);
    return false;
  }
  const layout::Span span{widget->span_columns, widget->span_rows};
  config::AppConfig candidate = config_;
  const std::vector<window::MonitorInfo> monitors = window::EnumerateMonitors();
  layout::Metrics metrics;
  if (!layout_service::MetricsForScreen(candidate, widget->screen_id, monitors, &metrics)) {
    if (error) *error = i18n::T(i18n::S::kLayoutNoSpace);
    return false;
  }
  std::optional<layout::Placement> placement = layout::NearestFit(
      metrics, layout_service::OccupantsFor(candidate, widget->screen_id, widget->region_id),
      span, widget->grid_column, widget->grid_row, id);
  if (!placement) {
    placement = layout::FirstFit(
        metrics, layout_service::OccupantsFor(candidate, widget->screen_id, widget->region_id),
        span, id);
  }
  if (!placement) {
    if (error) *error = i18n::T(i18n::S::kLayoutNoSpace);
    return false;
  }
  if (!ApplyCandidatePlacement(&candidate, id, widget->screen_id, widget->region_id,
                               *placement, error)) {
    return false;
  }
  if (!CommitConfig(candidate, error)) return false;
  ApplyConfigDiff(config_);
  return true;
}

bool App::SaveScreenRegion(const std::string& screen_id, const layout::Region& region,
                           std::string* error) {
  std::string validation;
  if (!layout::ValidateRegion(region, &validation)) {
    if (error) *error = validation;
    return false;
  }
  config::AppConfig candidate = config_;
  config::ScreenLayout* screen = candidate.FindScreen(screen_id);
  if (!screen) {
    if (error) *error = i18n::T(i18n::S::kCommonUnavailable);
    return false;
  }
  screen->region = region;
  // “恢复默认”提交的是当前工作区的自动区域：保留 auto 语义，后续 DPI/分辨率
  // 变化继续铺满；其他编辑明确标记为 custom，不被运行期覆盖。
  const std::vector<window::MonitorInfo> monitors = window::EnumerateMonitors();
  screen->mode = "custom";
  if (const window::MonitorInfo* monitor =
          layout_service::MonitorForScreen(candidate, screen_id, monitors)) {
    layout::Region default_region;
    if (layout_service::DefaultRegion(*monitor, &default_region) &&
        std::fabs(default_region.origin_x - region.origin_x) <= 0.002 &&
        std::fabs(default_region.origin_y - region.origin_y) <= 0.002 &&
        std::fabs(default_region.pitch - region.pitch) <= 0.002 &&
        std::fabs(default_region.gap - region.gap) <= 0.01 &&
        default_region.columns == region.columns && default_region.rows == region.rows) {
      screen->mode = "auto";
      screen->region = default_region;
    }
  }
  layout::Metrics metrics;
  if (!layout_service::MetricsForScreen(candidate, screen_id, monitors, &metrics)) {
    if (error) *error = i18n::T(i18n::S::kLayoutNoSpace);
    return false;
  }
  layout_service::ReflowRegion(&candidate, screen_id, metrics);
  ++candidate.layout_revision;
  layout_service::RefreshDerivedSizes(&candidate, monitors);
  if (!CommitConfig(candidate, error)) return false;
  ApplyConfigDiff(config_);
  return true;
}

layout::Region App::DefaultScreenRegion(const std::string& screen_id) const {
  const std::vector<window::MonitorInfo> monitors = window::EnumerateMonitors();
  const window::MonitorInfo* monitor =
      layout_service::MonitorForScreen(config_, screen_id, monitors);
  layout::Region region;
  if (monitor) layout_service::DefaultRegion(*monitor, &region);
  return region;
}

std::vector<ScreenView> App::Screens() const {
  const std::vector<window::MonitorInfo> monitors = window::EnumerateMonitors();
  std::vector<ScreenView> views;
  for (const config::ScreenLayout& screen : config_.screens) {
    ScreenView view;
    view.id = screen.id;
    view.label = screen.id;
    view.columns = screen.region.columns;
    view.rows = screen.region.rows;
    const window::MonitorInfo* monitor = window::ResolveMonitor(screen.monitor, monitors);
    if (!monitor) monitor = window::ResolveMonitor(screen.id, monitors);
    if (monitor) {
      view.connected = true;
      view.primary = monitor->primary;
      view.dpi = static_cast<int>(monitor->dpi);
      layout::Metrics metrics;
      if (layout_service::MetricsForScreen(config_, screen.id, monitors, &metrics)) {
        view.effective_columns = metrics.columns;
        view.effective_rows = metrics.rows;
        view.pitch_dip = metrics.pitch;
      }
      const int width_px = monitor->work.right - monitor->work.left;
      const int height_px = monitor->work.bottom - monitor->work.top;
      view.label = Utf16ToUtf8(monitor->device_name) + "  " + std::to_string(width_px) + "×" +
                   std::to_string(height_px) +
                   (monitor->primary ? "  主屏" : "");
    } else {
      view.label = screen.id + "  " + i18n::T(i18n::S::kCommonUnavailable);
    }
    views.push_back(std::move(view));
  }
  return views;
}

void App::RefreshAiViews() {
  ai_view_ = ai::ChatView{};
  if (!ai_service_) return;
  const ai::Config& config = ai_service_->Config().config();
  const ai::Conversation* selected = nullptr;
  if (!ai_service_->state().conversation_id.empty()) {
    selected = ai_service_->FindConversation(ai_service_->state().conversation_id);
  }
  if (!selected && !ai_service_->conversations().empty()) {
    selected = &ai_service_->conversations().back();
  }
  if (selected) {
    ai_view_.conversation_id = selected->id;
    ai_view_.title = selected->title;
    ai_view_.model = selected->model;
    for (const ai::Connection& connection : config.connections) {
      if (connection.id == selected->connection_id) {
        ai_view_.connection_name = connection.name;
        ai_view_.configured = true;
        if (connection.auth && !ai_service_->Config().HasCredential(connection)) {
          ai_view_.configured = false;
        }
        if (selected->model.empty() && connection.model.empty()) ai_view_.configured = false;
        break;
      }
    }
    const int total = static_cast<int>(selected->messages.size());
    const int first = std::max(0, total - 40);
    for (int i = first; i < total; ++i) {
      ai_view_.messages.emplace_back(selected->messages[static_cast<size_t>(i)].role,
                                     selected->messages[static_cast<size_t>(i)].content);
    }
    ai_view_.draft = selected->draft;
    if (ai_service_->state().conversation_id == selected->id) {
      ai_view_.status = ai_service_->state().status;
      ai_view_.error = ai_service_->state().error;
    }
  } else if (!config.connections.empty()) {
    ai_view_.configured = false;
  }
  // 翻译组件复用 AI 会话：仅在请求结束后把最终回答写回组件设置，避免流式过程
  // 每 100ms 写一次配置文件；流式显示直接读取会话视图。
  std::vector<config::Widget> updates;
  for (const config::Widget& widget : config_.widgets) {
    if (widget.type != config::WidgetType::kTranslate) continue;
    const widget::Settings settings(widget);
    const std::string conversation_id = settings.GetString("conversation", "", 64);
    if (conversation_id.empty()) continue;
    if (ai_service_->state().conversation_id == conversation_id &&
        (ai_service_->state().status == ai::ChatStatus::kConnecting ||
         ai_service_->state().status == ai::ChatStatus::kStreaming)) {
      continue;
    }
    const ai::Conversation* conversation = ai_service_->FindConversation(conversation_id);
    if (!conversation || conversation->messages.empty()) continue;
    const ai::Message& last = conversation->messages.back();
    if (last.role != "assistant" || last.content.empty()) continue;
    if (settings.GetString("output", "", 4096) == last.content) continue;
    config::Widget updated = widget;
    json::Document document;
    if (!json::Document::Parse(updated.settings_json.empty() ? "{}" : updated.settings_json,
                               json::Limits{}, &document, nullptr) ||
        !document.root() || !cJSON_IsObject(document.root())) {
      continue;
    }
    cJSON_DeleteItemFromObjectCaseSensitive(document.root(), "output");
    cJSON_AddStringToObject(document.root(), "output", last.content.c_str());
    updated.settings_json = json::PrintUnformatted(document.root());
    updates.push_back(std::move(updated));
  }
  for (const config::Widget& updated : updates) {
    std::string apply_error;
    if (!ApplyWidget(updated, &apply_error)) {
      LogWarn("translate.output.save_failed", {{"error", apply_error}});
    }
  }
  for (auto& entry : chat_windows_) {
    if (entry.second) entry.second->Refresh();
  }
  RefreshScenes(true);
}

void App::OpenAiChat(const std::string& conversation_id) {
  if (!ai_service_) return;
  const ai::Config& config = ai_service_->Config().config();
  if (config.connections.empty()) {
    OpenManagerWindow(4);
    return;
  }
  std::string id = conversation_id;
  if (id.empty()) {
    id = ai_service_->state().conversation_id;
  }
  if (id.empty() && !ai_service_->conversations().empty()) {
    id = ai_service_->conversations().back().id;
  }
  if (id.empty()) {
    std::string connection_id = config.default_connection;
    if (connection_id.empty() && config.connections.size() == 1) {
      connection_id = config.connections.front().id;
    }
    if (connection_id.empty()) {
      OpenManagerWindow(4);
      MessageBoxW(message_window_, L"请先在服务页选择默认模型连接。",
                  L"AI", MB_OK | MB_ICONINFORMATION);
      return;
    }
    id = ai_service_->NewConversation(connection_id);
  }
  auto found = chat_windows_.find(id);
  if (found != chat_windows_.end() && found->second && found->second->valid()) {
    found->second->Show(instance_, message_window_, ai_service_.get(), id, nullptr);
    return;
  }
  auto window = std::make_unique<ChatWindow>();
  std::string error;
  if (!window->Show(instance_, message_window_, ai_service_.get(), id, &error)) {
    MessageBoxW(message_window_, Utf8ToUtf16(error).c_str(), L"AI", MB_OK | MB_ICONWARNING);
    return;
  }
  chat_windows_[id] = std::move(window);
}

void App::DetachAiChatInput(const std::string& widget_id) {
  auto found = ai_chat_inputs_.find(widget_id);
  if (found == ai_chat_inputs_.end()) return;
  if (ai_service_ && found->second->active()) {
    const config::Widget* widget = config_.FindWidget(widget_id);
    if (widget) {
      const widget::Settings settings(*widget);
      const std::string conversation_id = settings.GetString("conversation", "", 64);
      if (!conversation_id.empty() && ai_service_->FindConversation(conversation_id)) {
        ai_service_->SetDraft(conversation_id, found->second->Text());
      }
    }
  }
  ai_chat_inputs_.erase(found);
}

void App::SyncAiChatInput(window::WidgetWindow* window, const config::Widget& widget) {
  if (!window) return;
  const bool chat_span =
      widget.type == config::WidgetType::kAiChat && widget.span_columns == 4 &&
      (widget.span_rows == 2 || widget.span_rows == 4);
  bool ready = false;
  if (ai_service_) {
    for (const ai::Connection& connection : ai_service_->Config().config().connections) {
      if (!connection.model.empty() &&
          (!connection.auth || ai_service_->Config().HasCredential(connection))) {
        ready = true;
        break;
      }
    }
  }
  const bool usable = chat_span && widget.enabled && !edit_mode_ && ready;
  auto found = ai_chat_inputs_.find(widget.id);
  if (!usable) {
    if (found != ai_chat_inputs_.end()) found->second->SetVisible(false);
    return;
  }
  if (found == ai_chat_inputs_.end()) {
    const widget::Settings settings(widget);
    const std::string conversation_id = settings.GetString("conversation", "", 64);
    std::string draft;
    if (!conversation_id.empty() && ai_service_) {
      if (const ai::Conversation* conversation =
              ai_service_->FindConversation(conversation_id)) {
        draft = conversation->draft;
      }
    }
    auto input = std::make_unique<AiChatInput>();
    const std::string id = widget.id;
    UINT input_dpi = GetDpiForWindow(window->hwnd());
    if (input_dpi == 0) input_dpi = 96;
    if (!input->Attach(
            window->hwnd(), input_dpi, draft,
            [this, id](const std::string& text, std::string* error) {
              return SendAiChatFromWidget(id, text, error);
            },
            [this, window](const std::string& error) {
              MessageBoxW(window->hwnd(), Wide(error.c_str()).c_str(),
                          Wide(i18n::T(i18n::S::kDlgErrorTitle)).c_str(),
                          MB_OK | MB_ICONWARNING);
            })) {
      return;
    }
    found = ai_chat_inputs_.emplace(id, std::move(input)).first;
  }
  found->second->Layout(true, widget.span_rows == 2);
}

bool App::SendAiChatFromWidget(const std::string& widget_id, const std::string& text,
                               std::string* error) {
  const config::Widget* current = config_.FindWidget(widget_id);
  if (!current || !ai_service_) {
    if (error) *error = i18n::T(i18n::S::kCommonUnavailable);
    return false;
  }
  const ai::Config& config = ai_service_->Config().config();
  if (config.connections.empty()) {
    OpenManagerWindow(4);
    if (error) *error = i18n::T(i18n::S::kAiNotConfigured);
    return false;
  }
  const widget::Settings settings(*current);
  std::string conversation_id = settings.GetString("conversation", "", 64);
  if (conversation_id.empty() || !ai_service_->FindConversation(conversation_id)) {
    const std::string instance_connection = settings.GetString("connection", "", 64);
    std::string connection_id = instance_connection.empty() ? config.default_connection
                                                            : instance_connection;
    bool known = false;
    for (const ai::Connection& connection : config.connections) {
      if (connection.id == connection_id) known = true;
    }
    if (connection_id.empty() || !known) {
      if (error) *error = "请先在服务页选择默认模型连接，再在卡片中发送。";
      OpenManagerWindow(4);
      return false;
    }
    conversation_id = ai_service_->NewConversation(connection_id);
    config::Widget updated = *current;
    json::Document document;
    if (json::Document::Parse(updated.settings_json.empty() ? "{}" : updated.settings_json,
                              json::Limits{}, &document, nullptr) &&
        document.root() && cJSON_IsObject(document.root())) {
      cJSON_DeleteItemFromObjectCaseSensitive(document.root(), "conversation");
      cJSON_AddStringToObject(document.root(), "conversation", conversation_id.c_str());
      updated.settings_json = json::PrintUnformatted(document.root());
      std::string apply_error;
      if (!ApplyWidget(updated, &apply_error)) {
        if (error) *error = apply_error;
        return false;
      }
    }
  }
  if (!ai_service_->Send(conversation_id, text, error)) return false;
  RefreshAiViews();
  return true;
}

bool App::HandleAiAction(window::WidgetWindow* window, const std::string& action,
                         std::string* error) {
  if (!window || !ai_service_) return false;
  const config::Widget* current = config_.FindWidget(window->config().id);
  if (!current) return false;
  if (action == "ai.settings") {
    OpenManagerWindow(4);
    return true;
  }
  if (action == "ai.input") {
    SyncAiChatInput(window, *current);
    auto input = ai_chat_inputs_.find(current->id);
    if (input == ai_chat_inputs_.end()) {
      if (error) *error = i18n::T(i18n::S::kAiNotConfigured);
      return false;
    }
    input->second->Focus();
    return true;
  }
  if (action == "ai.send_inline") {
    auto input = ai_chat_inputs_.find(current->id);
    if (input == ai_chat_inputs_.end()) return false;
    const std::string text = input->second->Text();
    if (text.find_first_not_of(" \t\r\n") == std::string::npos) {
      input->second->Focus();
      return true;
    }
    if (!SendAiChatFromWidget(current->id, text, error)) return false;
    input->second->Clear();
    input->second->Focus();
    return true;
  }
  if (action == "ai.stop") {
    const widget::Settings settings(*current);
    const std::string conversation_id = settings.GetString("conversation", "", 64);
    if (!conversation_id.empty() && ai_service_->StopConversation(conversation_id)) {
      return true;
    }
    if (error) *error = i18n::T(i18n::S::kCommonUnavailable);
    return false;
  }
  if (action == "ai.collapse") {
    return CollapseAiWidget(current->id, error);
  }
  if (action == "ai.expand") {
    return ExpandAiWidget(current->id, error);
  }
  if (action == "ai.click") {
    const widget::Settings settings(*current);
    const std::string click = settings.GetString("click", "window", 16);
    if (click == "expand") {
      if (!ExpandAiWidget(current->id, error)) return false;
      // 展开提交后重新获取实例，立即聚焦原生输入；不落到 OpenAiChat。
      const config::Widget* expanded = config_.FindWidget(current->id);
      if (expanded) {
        SyncAiChatInput(window, *expanded);
        auto input = ai_chat_inputs_.find(expanded->id);
        if (input != ai_chat_inputs_.end()) input->second->Focus();
      }
      return true;
    }
  }
  if (action == "ai.new" && current->span_columns == 4 &&
      (current->span_rows == 2 || current->span_rows == 4)) {
    const ai::Config& config = ai_service_->Config().config();
    if (config.connections.empty()) {
      OpenManagerWindow(4);
      if (error) *error = i18n::T(i18n::S::kAiNotConfigured);
      return false;
    }
    const widget::Settings settings(*current);
    std::string connection_id = settings.GetString("connection", "", 64);
    if (connection_id.empty()) connection_id = config.default_connection;
    bool known = false;
    for (const ai::Connection& connection : config.connections) {
      if (connection.id == connection_id) known = true;
    }
    if (connection_id.empty() || !known) {
      OpenManagerWindow(4);
      if (error) *error = "请先选择默认模型连接";
      return false;
    }
    const std::string conversation_id = ai_service_->NewConversation(connection_id);
    config::Widget updated = *current;
    json::Document document;
    if (json::Document::Parse(updated.settings_json.empty() ? "{}" : updated.settings_json,
                              json::Limits{}, &document, nullptr) &&
        document.root() && cJSON_IsObject(document.root())) {
      cJSON_DeleteItemFromObjectCaseSensitive(document.root(), "conversation");
      cJSON_AddStringToObject(document.root(), "conversation", conversation_id.c_str());
      updated.settings_json = json::PrintUnformatted(document.root());
      std::string apply_error;
      if (!ApplyWidget(updated, &apply_error)) {
        if (error) *error = apply_error;
        return false;
      }
    }
    RefreshAiViews();
    return true;
  }
  if (action == "ai.open" || action == "ai.window" || action == "ai.click" ||
      action == "ai.send") {
    const widget::Settings settings(*current);
    std::string conversation_id = settings.GetString("conversation", "", 64);
    const bool force_new = action == "ai.new";
    if (force_new || conversation_id.empty() ||
        !ai_service_->FindConversation(conversation_id)) {
      const ai::Config& config = ai_service_->Config().config();
      if (config.connections.empty()) {
        OpenManagerWindow(4);
        if (error) *error = i18n::T(i18n::S::kAiNotConfigured);
        return false;
      }
      std::string connection_id = settings.GetString("connection", "", 64);
      if (connection_id.empty()) connection_id = config.default_connection;
      bool valid = false;
      for (const ai::Connection& connection : config.connections) {
        if (connection.id == connection_id) valid = true;
      }
      if (connection_id.empty() || !valid) {
        OpenManagerWindow(4);
        if (error) *error = "请先选择默认模型连接";
        return false;
      }
      conversation_id = ai_service_->NewConversation(connection_id);
      config::Widget updated = *current;
      json::Document document;
      if (json::Document::Parse(updated.settings_json.empty() ? "{}" : updated.settings_json,
                                json::Limits{}, &document, nullptr) &&
          document.root() && cJSON_IsObject(document.root())) {
        cJSON* root = document.root();
        cJSON_DeleteItemFromObjectCaseSensitive(root, "conversation");
        cJSON_AddStringToObject(root, "conversation", conversation_id.c_str());
        updated.settings_json = json::PrintUnformatted(root);
        std::string apply_error;
        if (!ApplyWidget(updated, &apply_error)) {
          if (error) *error = apply_error;
          return false;
        }
      }
    }
    OpenAiChat(conversation_id);
    return true;
  }
  return false;
}

bool App::ExpandAiWidget(const std::string& id, std::string* error) {
  const config::Widget* current = config_.FindWidget(id);
  if (!current) {
    if (error) *error = i18n::F(i18n::S::kErrWidgetMissing, id);
    return false;
  }
  if (current->type != config::WidgetType::kAiChat) {
    if (error) *error = i18n::T(i18n::S::kCommonUnavailable);
    return false;
  }
  if (current->placement == "placed" &&
      (current->span_columns == 4 && current->span_rows == 2)) {
    return true;
  }
  config::AppConfig candidate = config_;
  std::vector<window::MonitorInfo> monitors = window::EnumerateMonitors();
  layout::Metrics metrics;
  if (!layout_service::MetricsForScreen(candidate, current->screen_id, monitors, &metrics)) {
    if (error) *error = i18n::T(i18n::S::kLayoutNoSpace);
    return false;
  }
  const layout::Placement target{current->grid_column, current->grid_row, layout::Span{4, 2}};
  std::optional<layout::Placement> placement;
  if (layout::CanPlace(metrics,
                       layout_service::OccupantsFor(candidate, current->screen_id,
                                                    current->region_id),
                       id, target)) {
    placement = target;
  } else {
    placement = layout::NearestFit(
        metrics, layout_service::OccupantsFor(candidate, current->screen_id, current->region_id),
        layout::Span{4, 2}, current->grid_column, current->grid_row, id);
  }
  if (!placement) {
    if (error) *error = i18n::T(i18n::S::kAiNoSpace);
    return false;
  }
  config::Widget* widget = nullptr;
  for (auto& item : candidate.widgets) {
    if (item.id == id) widget = &item;
  }
  if (!widget) return false;
  widget->has_collapse_bookmark = current->placement == "placed";
  if (widget->has_collapse_bookmark) {
    widget->collapse_screen_id = current->screen_id;
    widget->collapse_region_id = current->region_id;
    widget->collapse_column = current->grid_column;
    widget->collapse_row = current->grid_row;
    widget->collapse_span_columns = current->span_columns;
    widget->collapse_span_rows = current->span_rows;
  }
  if (!ApplyCandidatePlacement(&candidate, id, current->screen_id, current->region_id,
                               *placement, error)) {
    return false;
  }
  if (!CommitConfig(candidate, error)) return false;
  ApplyConfigDiff(config_);
  return true;
}

bool App::CollapseAiWidget(const std::string& id, std::string* error) {
  const config::Widget* current = config_.FindWidget(id);
  if (!current || !current->has_collapse_bookmark) {
    if (error) *error = i18n::T(i18n::S::kCommonUnavailable);
    return false;
  }
  const layout::Span span{std::max(1, current->collapse_span_columns),
                          std::max(1, current->collapse_span_rows)};
  if (!widget::Supports(config::WidgetType::kAiChat, span)) {
    if (error) *error = i18n::T(i18n::S::kSizeNotSupported);
    return false;
  }
  config::AppConfig candidate = config_;
  const std::vector<window::MonitorInfo> monitors = window::EnumerateMonitors();
  layout::Metrics metrics;
  if (!layout_service::MetricsForScreen(candidate, current->collapse_screen_id, monitors,
                                        &metrics)) {
    if (error) *error = i18n::T(i18n::S::kAiNoSpace);
    return false;
  }
  const auto placement = layout::NearestFit(
      metrics,
      layout_service::OccupantsFor(candidate, current->collapse_screen_id,
                                   current->collapse_region_id),
      span, current->collapse_column, current->collapse_row, id);
  if (!placement) {
    if (error) *error = i18n::T(i18n::S::kAiNoSpace);
    return false;
  }
  if (!ApplyCandidatePlacement(&candidate, id, current->collapse_screen_id,
                               current->collapse_region_id, *placement, error)) {
    return false;
  }
  for (auto& item : candidate.widgets) {
    if (item.id == id) item.has_collapse_bookmark = false;
  }
  if (!CommitConfig(candidate, error)) return false;
  ApplyConfigDiff(config_);
  return true;
}

bool App::SaveLayoutScheme(const std::string& name, std::string* error) {
  if (name.empty() || name.size() > 64) {
    if (error) *error = "方案名称必须为 1..64 字节";
    return false;
  }
  for (char c : name) {
    const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                    (c >= '0' && c <= '9') || c == '-' || c == '_' || c == ' ' ||
                    static_cast<unsigned char>(c) >= 0x80;
    if (!ok) {
      if (error) *error = "方案名称只能包含字母、数字、空格、下划线和连字符";
      return false;
    }
  }
  if (name == "." || name == "..") {
    if (error) *error = "非法方案名称";
    return false;
  }
  const std::filesystem::path directory = options_.data_dir / L"schemes";
  if (!path::EnsureDirectory(directory, error)) return false;
  cJSON* root = cJSON_CreateObject();
  if (!root) {
    if (error) *error = "cannot allocate scheme";
    return false;
  }
  cJSON_AddNumberToObject(root, "version", 1);
  cJSON_AddStringToObject(root, "name", name.c_str());
  cJSON_AddNumberToObject(root, "saved_ms", static_cast<double>(NowUnixMs()));
  cJSON_AddNumberToObject(root, "layout_revision",
                          static_cast<double>(config_.layout_revision));
  cJSON* screens = cJSON_AddArrayToObject(root, "screens");
  for (const auto& screen : config_.screens) {
    cJSON* item = cJSON_CreateObject();
    cJSON_AddStringToObject(item, "id", screen.id.c_str());
    cJSON_AddNumberToObject(item, "origin_x", screen.region.origin_x);
    cJSON_AddNumberToObject(item, "origin_y", screen.region.origin_y);
    cJSON_AddNumberToObject(item, "pitch", screen.region.pitch);
    cJSON_AddNumberToObject(item, "columns", screen.region.columns);
    cJSON_AddNumberToObject(item, "rows", screen.region.rows);
    cJSON_AddNumberToObject(item, "gap", screen.region.gap);
    cJSON_AddItemToArray(screens, item);
  }
  cJSON* widgets = cJSON_AddArrayToObject(root, "widgets");
  for (const auto& widget : config_.widgets) {
    cJSON* item = cJSON_CreateObject();
    cJSON_AddStringToObject(item, "id", widget.id.c_str());
    cJSON_AddStringToObject(item, "type",
                            widget.type == config::WidgetType::kUnknown
                                ? widget.type_name.c_str()
                                : config::WidgetTypeName(widget.type));
    cJSON_AddStringToObject(item, "placement", widget.placement.c_str());
    cJSON_AddStringToObject(item, "screen", widget.screen_id.c_str());
    cJSON_AddStringToObject(item, "region", widget.region_id.c_str());
    cJSON_AddNumberToObject(item, "column", widget.grid_column);
    cJSON_AddNumberToObject(item, "row", widget.grid_row);
    cJSON_AddNumberToObject(item, "columns", widget.span_columns);
    cJSON_AddNumberToObject(item, "rows", widget.span_rows);
    cJSON_AddItemToArray(widgets, item);
  }
  std::string text = json::PrintUnformatted(root);
  cJSON_Delete(root);
  const std::filesystem::path file = directory / (Utf8ToUtf16(name) + L".json");
  return path::WriteFileAtomic(file, text, error);
}

std::vector<SchemeSummary> App::LayoutSchemes() const {
  std::vector<SchemeSummary> schemes;
  const std::filesystem::path directory = options_.data_dir / L"schemes";
  std::error_code ec;
  if (!std::filesystem::is_directory(directory, ec)) return schemes;
  for (const auto& entry : std::filesystem::directory_iterator(directory, ec)) {
    if (!entry.is_regular_file(ec) || entry.path().extension() != L".json") continue;
    std::string text;
    if (!path::ReadFileToString(entry.path(), 2 * 1024 * 1024, &text, nullptr)) continue;
    json::Document document;
    if (!json::Document::Parse(text, json::Limits{}, &document, nullptr)) continue;
    const cJSON* root = document.root();
    const cJSON* name = cJSON_GetObjectItemCaseSensitive(root, "name");
    const cJSON* saved = cJSON_GetObjectItemCaseSensitive(root, "saved_ms");
    const cJSON* widgets = cJSON_GetObjectItemCaseSensitive(root, "widgets");
    if (!cJSON_IsString(name) || !name->valuestring) continue;
    SchemeSummary summary;
    summary.name = name->valuestring;
    summary.saved_ms = cJSON_IsNumber(saved) ? static_cast<uint64_t>(saved->valuedouble) : 0;
    summary.widget_count = cJSON_IsArray(widgets) ? cJSON_GetArraySize(widgets) : 0;
    schemes.push_back(std::move(summary));
  }
  std::sort(schemes.begin(), schemes.end(),
            [](const SchemeSummary& a, const SchemeSummary& b) { return a.name < b.name; });
  return schemes;
}

bool App::ApplyLayoutScheme(const std::string& name, std::string* error) {
  const std::filesystem::path file =
      options_.data_dir / L"schemes" / (Utf8ToUtf16(name) + L".json");
  std::string text;
  if (!path::ReadFileToString(file, 2 * 1024 * 1024, &text, error)) return false;
  json::Document document;
  std::string parse_error;
  if (!json::Document::Parse(text, json::Limits{}, &document, &parse_error)) {
    if (error) *error = parse_error;
    return false;
  }
  const cJSON* root = document.root();
  const cJSON* widgets = cJSON_GetObjectItemCaseSensitive(root, "widgets");
  if (!cJSON_IsArray(widgets)) {
    if (error) *error = "方案缺少 widgets";
    return false;
  }
  config::AppConfig candidate = config_;
  std::vector<std::string> missing;
  int applied = 0;
  for (const cJSON* item = widgets->child; item; item = item->next) {
    const cJSON* id = cJSON_GetObjectItemCaseSensitive(item, "id");
    if (!cJSON_IsString(id) || !id->valuestring) continue;
    bool found = false;
    for (auto& widget : candidate.widgets) {
      if (widget.id != id->valuestring) continue;
      found = true;
      const cJSON* placement = cJSON_GetObjectItemCaseSensitive(item, "placement");
      if (!cJSON_IsString(placement) || !placement->valuestring) continue;
      if (std::string(placement->valuestring) != "placed") {
        widget.placement = "unplaced";
        continue;
      }
      const cJSON* screen = cJSON_GetObjectItemCaseSensitive(item, "screen");
      const cJSON* region = cJSON_GetObjectItemCaseSensitive(item, "region");
      const cJSON* column = cJSON_GetObjectItemCaseSensitive(item, "column");
      const cJSON* row = cJSON_GetObjectItemCaseSensitive(item, "row");
      const cJSON* columns = cJSON_GetObjectItemCaseSensitive(item, "columns");
      const cJSON* rows = cJSON_GetObjectItemCaseSensitive(item, "rows");
      if (!cJSON_IsString(screen) || !cJSON_IsString(region) || !cJSON_IsNumber(column) ||
          !cJSON_IsNumber(row) || !cJSON_IsNumber(columns) || !cJSON_IsNumber(rows)) {
        continue;
      }
      widget.placement = "placed";
      widget.screen_id = screen->valuestring;
      widget.region_id = region->valuestring;
      widget.grid_column = static_cast<int>(column->valuedouble);
      widget.grid_row = static_cast<int>(row->valuedouble);
      widget.span_columns = static_cast<int>(columns->valuedouble);
      widget.span_rows = static_cast<int>(rows->valuedouble);
      ++applied;
    }
    if (!found) missing.push_back(id->valuestring);
  }
  if (applied == 0) {
    if (error) *error = "方案没有可应用的组件";
    return false;
  }
  // 完整验证：跨度受支持、屏幕存在、占位不重叠；失败不提交。
  const std::vector<window::MonitorInfo> monitors = window::EnumerateMonitors();
  std::map<std::string, std::vector<layout::Occupant>> occupancy;
  for (auto& widget : candidate.widgets) {
    if (widget.placement != "placed") continue;
    if (!widget::Supports(widget.type,
                          layout::Span{widget.span_columns, widget.span_rows})) {
      if (error) *error = "方案包含该组件不支持的尺寸: " + widget.id;
      return false;
    }
    layout::Metrics metrics;
    if (!layout_service::MetricsForScreen(candidate, widget.screen_id, monitors, &metrics)) {
      if (error) *error = "方案引用的屏幕当前不可用: " + widget.screen_id;
      return false;
    }
    const layout::Placement placement{widget.grid_column, widget.grid_row,
                                      layout::Span{widget.span_columns, widget.span_rows}};
    auto& items = occupancy[widget.screen_id + "/" + widget.region_id];
    if (!layout::CanPlace(metrics, items, widget.id, placement)) {
      if (error) *error = "方案布局重叠或越界: " + widget.id;
      return false;
    }
    items.push_back(layout::Occupant{widget.id, placement, true});
  }
  if (!missing.empty()) {
    if (error) {
      *error = "方案引用的组件当前不存在: ";
      for (size_t i = 0; i < missing.size() && i < 3; ++i) {
        if (i) *error += ", ";
        *error += missing[i];
      }
    }
    return false;
  }
  ++candidate.layout_revision;
  layout_service::RefreshDerivedSizes(&candidate, monitors);
  if (!CommitConfig(candidate, error)) return false;
  ApplyConfigDiff(config_);
  return true;
}

bool App::DeleteLayoutScheme(const std::string& name, std::string* error) {
  const std::filesystem::path file =
      options_.data_dir / L"schemes" / (Utf8ToUtf16(name) + L".json");
  if (!path::IsWithin(options_.data_dir / L"schemes", file)) {
    if (error) *error = "非法方案路径";
    return false;
  }
  std::error_code ec;
  if (!std::filesystem::remove(file, ec)) {
    if (error) *error = "无法删除方案";
    return false;
  }
  return true;
}

bool App::ExportLayoutScheme(const std::string& name, const std::filesystem::path& path,
                             std::string* error) {
  const std::filesystem::path file =
      options_.data_dir / L"schemes" / (Utf8ToUtf16(name) + L".json");
  std::string text;
  if (!path::ReadFileToString(file, 2 * 1024 * 1024, &text, error)) return false;
  return path::WriteFileAtomic(path, text, error);
}

bool App::ImportLayoutScheme(const std::filesystem::path& path, std::string* error) {
  std::string text;
  if (!path::ReadFileToString(path, 2 * 1024 * 1024, &text, error)) return false;
  json::Document document;
  if (!json::Document::Parse(text, json::Limits{}, &document, error)) return false;
  const cJSON* root = document.root();
  const cJSON* name = cJSON_GetObjectItemCaseSensitive(root, "name");
  const cJSON* widgets = cJSON_GetObjectItemCaseSensitive(root, "widgets");
  if (!cJSON_IsString(name) || !name->valuestring || !cJSON_IsArray(widgets)) {
    if (error) *error = "导入文件不是有效布局方案";
    return false;
  }
  std::string base = name->valuestring;
  if (base.empty() || base.size() > 48) base = "imported";
  std::string unique = base;
  const std::filesystem::path directory = options_.data_dir / L"schemes";
  if (!path::EnsureDirectory(directory, error)) return false;
  for (int i = 2; i < 100; ++i) {
    if (!std::filesystem::exists(directory / (Utf8ToUtf16(unique) + L".json"))) break;
    unique = base + "-" + std::to_string(i);
  }
  cJSON* copy = cJSON_Duplicate(root, 1);
  if (!copy) {
    if (error) *error = "cannot copy scheme";
    return false;
  }
  cJSON_DeleteItemFromObjectCaseSensitive(copy, "name");
  cJSON_AddStringToObject(copy, "name", unique.c_str());
  const std::string output = json::PrintUnformatted(copy);
  cJSON_Delete(copy);
  return path::WriteFileAtomic(directory / (Utf8ToUtf16(unique) + L".json"), output, error);
}

bool App::DuplicateWidget(const std::string& id, std::string* error) {
  const config::Widget* source = config_.FindWidget(id);
  if (!source) {
    if (error) *error = i18n::F(i18n::S::kErrWidgetMissing, id);
    return false;
  }
  if (config_.widgets.size() >= 64) {
    if (error) *error = i18n::T(i18n::S::kDeskMaxWidgets);
    return false;
  }
  config::Widget copy = *source;
  copy.id = NewWidgetId(copy.type);
  const std::string base = source->display_name.empty()
                               ? DefaultWidgetName(*source)
                               : source->display_name;
  copy.display_name = base + " " + i18n::T(i18n::S::kDeskDuplicateSuffix);
  copy.placement = "unplaced";
  copy.has_collapse_bookmark = false;
  if (copy.type == config::WidgetType::kNote) {
    const content::Note* note = content_.FindNote(source->note_id);
    std::string note_id;
    const content::Result result =
        content_.CreateNote(note ? note->title : "", note ? note->body : "", &note_id);
    if (!result.ok() && !result.save_failed()) {
      if (error) *error = result.message;
      return false;
    }
    copy.note_id = note_id;
  }
  config::AppConfig candidate = config_;
  candidate.widgets.push_back(std::move(copy));
  const std::string new_id = candidate.widgets.back().id;
  layout::Placement placement;
  std::string fit_error;
  if (!layout_service::FirstFitFor(candidate, source->screen_id, source->region_id,
                                   layout::Span{source->span_columns, source->span_rows},
                                   new_id, &placement, &fit_error)) {
    if (error) *error = fit_error;
    return false;
  }
  if (!ApplyCandidatePlacement(&candidate, new_id, source->screen_id, source->region_id,
                               placement, error)) {
    return false;
  }
  if (!CommitConfig(candidate, error)) return false;
  ApplyConfigDiff(config_);
  NotifyContentChanged();
  return true;
}

bool App::RemoveWidget(const std::string& id, std::string* error) {
  config::AppConfig candidate = config_;
  const auto before = candidate.widgets.size();
  candidate.widgets.erase(
      std::remove_if(candidate.widgets.begin(), candidate.widgets.end(),
                     [&](const config::Widget& widget) { return widget.id == id; }),
      candidate.widgets.end());
  if (candidate.widgets.size() == before) {
    if (error) *error = i18n::F(i18n::S::kErrWidgetMissing, id);
    return false;
  }
  ++candidate.layout_revision;
  if (!CommitConfig(candidate, error)) return false;
  ApplyConfigDiff(config_);
  return true;
}

bool App::SetWidgetVisible(const std::string& id, bool visible, std::string* error) {
  config::AppConfig candidate = config_;
  bool found = false;
  for (auto& widget : candidate.widgets) {
    if (widget.id != id) continue;
    widget.enabled = visible;
    found = true;
  }
  if (!found) {
    if (error) *error = i18n::F(i18n::S::kErrWidgetMissing, id);
    return false;
  }
  if (!CommitConfig(candidate, error)) return false;
  ApplyConfigDiff(config_);
  return true;
}

bool App::SetAllWidgetsVisible(bool visible) {
  config::AppConfig candidate = config_;
  for (auto& widget : candidate.widgets) widget.enabled = visible;
  std::string error;
  if (!CommitConfig(candidate, &error)) {
    LogWarn("config.visibility.failed", {{"error", error}});
    return false;
  }
  ApplyConfigDiff(config_);
  return true;
}

bool App::IsWidgetVisible(const std::string& id) const {
  const config::Widget* widget = config_.FindWidget(id);
  return widget && widget->enabled;
}

void App::LocateWidget(const std::string& id) {
  window::WidgetWindow* window = FindWindowById(id);
  if (!window) return;
  const config::Widget* widget = config_.FindWidget(id);
  if (widget && !widget->enabled) SetWidgetVisible(id, true, nullptr);
  window->SetVisible(true);
  window->SetTopmost(true);
  SetForegroundWindow(window->hwnd());
  window->FocusControls();
  FLASHWINFO info{};
  info.cbSize = sizeof(info);
  info.hwnd = window->hwnd();
  info.dwFlags = FLASHW_ALL | FLASHW_TIMERNOFG;
  info.uCount = 3;
  FlashWindowEx(&info);
  LogInfo("widget.locate", {{"widget", id}});
}

bool App::FindOffscreen(std::string* error) {
  const auto monitors = window::EnumerateMonitors();
  if (monitors.empty()) {
    if (error) *error = "no monitors";
    return false;
  }
  const window::MonitorInfo* primary = window::ResolveMonitor("primary", monitors);
  if (!primary) primary = &monitors.front();
  int moved = 0;
  for (auto& window : windows_) {
    if (!window->config().enabled) continue;
    const RECT rect = window->window_rect();
    bool visible = false;
    for (const auto& monitor : monitors) {
      RECT intersection{};
      if (IntersectRect(&intersection, &rect, &monitor.work) &&
          (intersection.right - intersection.left) > 24 &&
          (intersection.bottom - intersection.top) > 24) {
        visible = true;
        break;
      }
    }
    if (visible) continue;
    const RECT target = window::DipToPhysicalRect(40 + moved * 24, 40 + moved * 24,
                                                  window->config().width,
                                                  window->config().height, *primary);
    window->SetRect(window::ClampRectToWorkArea(target, primary->work), primary->dpi, true);
    SavePosition(window.get(), window->window_rect(), true);
    ++moved;
  }
  LogInfo("widgets.find_offscreen", {{"moved", std::to_string(moved)}});
  return true;
}

bool App::SetLanguage(i18n::Locale locale, std::string* error) {
  const i18n::Locale previous = settings_.locale;
  settings_.locale = locale;
  if (!settings_.Save(error)) {
    settings_.locale = previous;
    return false;
  }
  i18n::SetLocale(locale);
  ApplyLocaleToUi();
  LogInfo("settings.language", {{"locale", i18n::LocaleCode(locale)}});
  return true;
}

void App::ApplyLocaleToUi() {
  UpdateTrayTooltip();
  RefreshScenes(true);
  if (editor_shell_) editor_shell_->OnLanguageChanged();
}

bool App::SaveSettings(std::string* error) { return settings_.Save(error); }

bool App::ApplyHotkey(const std::string& text, std::string* error) {
  return RegisterEditHotkey(text, error);
}

bool App::RegisterEditHotkey(const std::string& text, std::string* error) {
  UINT modifiers = 0;
  UINT virtual_key = 0;
  if (!config::ParseShortcut(text, &modifiers, &virtual_key)) {
    if (error) *error = i18n::T(i18n::S::kSettingsHotkeyInvalid);
    return false;
  }
  if (hotkey_registered_ && message_window_) {
    UnregisterHotKey(message_window_, kHotkeyEditMode);
    hotkey_registered_ = false;
  }
  if (!message_window_ || !RegisterHotKey(message_window_, kHotkeyEditMode, modifiers,
                                          virtual_key)) {
    hotkey_registered_ =
        message_window_ &&
        RegisterHotKey(message_window_, kHotkeyEditMode, hotkey_modifiers_, hotkey_virtual_key_);
    if (error) *error = i18n::T(i18n::S::kSettingsHotkeyConflict);
    LogWarn("app.hotkey.conflict", {{"shortcut", text}});
    return false;
  }
  hotkey_registered_ = true;
  hotkey_modifiers_ = modifiers;
  hotkey_virtual_key_ = virtual_key;
  settings_.edit_shortcut = config::FormatShortcut(modifiers, virtual_key);
  std::string save_error;
  if (!settings_.Save(&save_error)) {
    LogWarn("settings.save_failed", {{"error", save_error}});
  }
  LogInfo("app.hotkey.registered", {{"shortcut", settings_.edit_shortcut}});
  return true;
}

bool App::SetAutostart(bool enabled, std::string* error) {
  HKEY key = nullptr;
  LSTATUS status = RegCreateKeyExW(HKEY_CURRENT_USER,
                                   L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0,
                                   nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr);
  if (status != ERROR_SUCCESS) {
    if (error) *error = Win32ErrorText(static_cast<unsigned long>(status));
    return false;
  }
  const wchar_t* value_name = L"DesktopWidget";
  if (enabled) {
    const std::wstring command =
        L"\"" + path::ExecutablePath().wstring() + L"\"";
    status = RegSetValueExW(key, value_name, 0, REG_SZ,
                            reinterpret_cast<const BYTE*>(command.c_str()),
                            static_cast<DWORD>((command.size() + 1) * sizeof(wchar_t)));
  } else {
    status = RegDeleteValueW(key, value_name);
    if (status == ERROR_FILE_NOT_FOUND) status = ERROR_SUCCESS;
  }
  RegCloseKey(key);
  if (status != ERROR_SUCCESS) {
    if (error) *error = Win32ErrorText(static_cast<unsigned long>(status));
    return false;
  }
  settings_.autostart = enabled;
  if (!settings_.Save(error)) return false;
  LogInfo("settings.autostart", {{"enabled", enabled ? "true" : "false"}});
  return true;
}

void App::NotifyContentChanged() {
  if (calendar_window_) calendar_window_->Refresh();
  if (todo_window_) todo_window_->Refresh();
  if (notes_window_) notes_window_->Refresh();
  RefreshScenes(false);
  if (panel_service_) panel_service_->RefreshAll();
  if (management_) management_->OnContentChanged();
}

void App::NotifySettingsChanged() {
  const bool light_mode = WidgetUsesLightTheme();
  for (const auto& window : windows_) {
    window->SetLightMode(light_mode);
    window->SetGlobalGlass(settings_.glass);
  }
  RefreshScenes(true);
  if (management_) management_->OnConfigChanged();
  if (editor_shell_) {
    ui::ThemePreference theme = ui::ThemePreference::kSystem;
    ui::ParseThemePreference(settings_.ui_theme, &theme);
    editor_shell_->ApplyPreferences(theme, settings_.ui_accent);
  }
}

void App::OpenNote(const std::string& note_id, bool read_only) {
  if (!content_.FindNote(note_id)) {
    const content::TrashEntry* trashed = content_.FindTrashEntity("note", note_id);
    const std::wstring question =
        Utf8ToUtf16(i18n::T(trashed ? i18n::S::kNoteInTrash : i18n::S::kNoteMissingBody));
    if (MessageBoxW(nullptr, question.c_str(),
                    Wide(i18n::T(i18n::S::kNoteMissingTitle)).c_str(),
                    MB_YESNO | MB_ICONQUESTION) != IDYES) {
      return;
    }
    std::string replacement;
    if (trashed) {
      const content::Result restored = content_.RestoreTrash(trashed->id, &replacement);
      if (!restored.ok()) {
        MessageBoxW(nullptr, Wide(restored.message.c_str()).c_str(),
                    Wide(i18n::T(i18n::S::kDlgErrorTitle)).c_str(), MB_OK | MB_ICONERROR);
        return;
      }
    } else {
      const content::Result created = content_.CreateNote("", "", &replacement);
      if (!created.ok() && !created.save_failed()) {
        MessageBoxW(nullptr, Wide(created.message.c_str()).c_str(),
                    Wide(i18n::T(i18n::S::kDlgErrorTitle)).c_str(), MB_OK | MB_ICONERROR);
        return;
      }
    }
    config::AppConfig candidate = config_;
    bool changed = false;
    for (auto& widget : candidate.widgets) {
      if (widget.type == config::WidgetType::kNote && widget.note_id == note_id) {
        widget.note_id = replacement;
        changed = true;
      }
    }
    if (changed) {
      std::string error;
      if (!CommitConfig(candidate, &error)) {
        LogWarn("note.relink.commit_failed", {{"error", error}});
        MessageBoxW(nullptr, Wide(error.c_str()).c_str(),
                    Wide(i18n::T(i18n::S::kDlgErrorTitle)).c_str(), MB_OK | MB_ICONERROR);
      } else {
        ApplyConfigDiff(config_);
      }
    }
    if (management_) management_->OnContentChanged();
    OpenNote(replacement, read_only);
    return;
  }
  // 桌面便签默认在原组件内部编辑；只有没有桌面实例的游离便签才使用
  // 独立的原生命名窗口作为回退。
  for (const auto& window : windows_) {
    if (window->config().note_id == note_id) {
      std::string inline_error;
      if (BeginInlineNote(window->config().id, &inline_error)) return;
      LogWarn("note.inline.fallback", {{"note", note_id}, {"error", inline_error}});
      break;
    }
  }
  if (!read_only) return OpenWorkspace(3, note_id);
  if (!note_editor_) note_editor_ = std::make_unique<NoteEditor>();
  std::string error;
  if (!note_editor_->Show(
          message_window_, &content_, note_id, read_only,
          [this](const std::string&) {
            RefreshScenes(false);
            if (management_) management_->OnContentChanged();
          },
          [](const std::string&) {}, &error)) {
    LogError("note.editor.failed", {{"note", note_id}, {"error", error}});
    MessageBoxW(nullptr, Wide(error.c_str()).c_str(),
                Wide(i18n::T(i18n::S::kDlgErrorTitle)).c_str(), MB_OK | MB_ICONERROR);
  }
}

bool App::BeginInlineNote(const std::string& widget_id, std::string* error) {
  const config::Widget* widget = config_.FindWidget(widget_id);
  if (!widget || widget->type != config::WidgetType::kNote) {
    if (error) *error = i18n::F(i18n::S::kErrWidgetMissing, widget_id);
    return false;
  }
  window::WidgetWindow* window = FindWindowById(widget_id);
  if (!window || !window->hwnd() || !IsWindow(window->hwnd())) {
    if (error) *error = "widget window is not available";
    return false;
  }
  if (!content_.FindNote(widget->note_id)) {
    if (error) *error = i18n::T(i18n::S::kNoteMissingBody);
    return false;
  }
  if (!inline_note_editor_) inline_note_editor_ = std::make_unique<InlineNoteEditor>();
  const auto draft = inline_drafts_.find(widget_id);
  const InlineNoteDraft* draft_ptr = draft == inline_drafts_.end() ? nullptr : &draft->second;
  std::string local_error;
  if (!inline_note_editor_->Begin(
          window->hwnd(), widget_id, &content_, widget->note_id, widget->content_readonly,
          draft_ptr,
          [this] {
            RefreshScenes(false);
            if (management_) management_->OnContentChanged();
          },
          [this, widget_id] {
            inline_drafts_.erase(widget_id);
            window::WidgetWindow* target = FindWindowById(widget_id);
            if (target) target->RequestRender(0);
          },
          [this, widget_id](const std::string& id, const InlineNoteDraft& value) {
            inline_drafts_[id] = value;
            (void)widget_id;
          },
          &local_error)) {
    if (error) *error = local_error;
    return false;
  }
  return true;
}

void App::CloseInlineNote(bool keep_draft) {
  if (!inline_note_editor_) return;
  if (keep_draft) {
    InlineNoteDraft draft;
    if (inline_note_editor_->SnapshotDraft(&draft) && draft.dirty) {
      inline_drafts_[inline_note_editor_->widget_id()] = draft;
    }
  }
  inline_note_editor_->Cancel();
}

bool App::CreateNoteForWidget(const std::string& widget_id, std::string* error) {
  const config::Widget* existing = config_.FindWidget(widget_id);
  if (!existing || existing->type != config::WidgetType::kNote) {
    if (error) *error = i18n::F(i18n::S::kErrWidgetMissing, widget_id);
    return false;
  }
  std::string note_id;
  const content::Result created = content_.CreateNote("", "", &note_id);
  if (!created.ok() && !created.save_failed()) {
    if (error) *error = created.message;
    return false;
  }
  config::Widget widget = *existing;
  widget.note_id = note_id;
  if (!ApplyWidget(widget, error)) return false;
  NotifyContentChanged();
  return true;
}

bool App::RestoreNoteForWidget(const std::string& widget_id, std::string* error) {
  const config::Widget* existing = config_.FindWidget(widget_id);
  if (!existing || existing->type != config::WidgetType::kNote) {
    if (error) *error = i18n::F(i18n::S::kErrWidgetMissing, widget_id);
    return false;
  }
  const content::TrashEntry* trashed =
      content_.FindTrashEntity("note", existing->note_id);
  if (!trashed) {
    if (error) *error = i18n::T(i18n::S::kNoteMissingBody);
    return false;
  }
  std::string restored_id;
  const content::Result restored = content_.RestoreTrash(trashed->id, &restored_id);
  if (!restored.ok()) {
    if (error) *error = restored.message;
    return false;
  }
  config::AppConfig candidate = config_;
  for (auto& widget : candidate.widgets) {
    if (widget.type == config::WidgetType::kNote &&
        widget.note_id == existing->note_id) {
      widget.note_id = restored_id;
    }
  }
  if (!CommitConfig(candidate, error)) return false;
  ApplyConfigDiff(config_);
  NotifyContentChanged();
  return true;
}

bool App::RelinkNoteForWidget(const std::string& widget_id, const std::string& note_id,
                              std::string* error) {
  const config::Widget* existing = config_.FindWidget(widget_id);
  if (!existing || existing->type != config::WidgetType::kNote) {
    if (error) *error = i18n::F(i18n::S::kErrWidgetMissing, widget_id);
    return false;
  }
  if (!content_.FindNote(note_id)) {
    if (error) *error = i18n::F(i18n::S::kErrNoteMissing, note_id);
    return false;
  }
  config::Widget widget = *existing;
  widget.note_id = note_id;
  if (!ApplyWidget(widget, error)) return false;
  NotifyContentChanged();
  return true;
}

bool App::CreateListForWidget(const std::string& widget_id, std::string* error) {
  const config::Widget* existing = config_.FindWidget(widget_id);
  if (!existing || existing->type != config::WidgetType::kTodo) {
    if (error) *error = i18n::F(i18n::S::kErrWidgetMissing, widget_id);
    return false;
  }
  std::string list_id;
  const content::Result created =
      content_.CreateList(std::string(i18n::T(i18n::S::kTodoDefaultList)), &list_id);
  if (!created.ok() && !created.save_failed()) {
    if (error) *error = created.message;
    return false;
  }
  config::Widget widget = *existing;
  widget.list_id = list_id;
  if (!ApplyWidget(widget, error)) return false;
  NotifyContentChanged();
  return true;
}

bool App::RelinkListForWidget(const std::string& widget_id, const std::string& list_id,
                              std::string* error) {
  const config::Widget* existing = config_.FindWidget(widget_id);
  if (!existing || existing->type != config::WidgetType::kTodo) {
    if (error) *error = i18n::F(i18n::S::kErrWidgetMissing, widget_id);
    return false;
  }
  if (!content_.FindList(list_id)) {
    if (error) *error = i18n::T(i18n::S::kTodoNoLists);
    return false;
  }
  config::Widget widget = *existing;
  widget.list_id = list_id;
  if (!ApplyWidget(widget, error)) return false;
  NotifyContentChanged();
  return true;
}

void App::OpenEditorShell() {
  // 组件/布局编辑器与便签内容编辑窗口分开；编辑器只维护模板工作副本。
  if (!editor_shell_) editor_shell_ = std::make_unique<EditorShell>();
  ui::ThemePreference theme = ui::ThemePreference::kSystem;
  ui::ParseThemePreference(settings_.ui_theme, &theme);
  std::string error;
  if (!editor_shell_->Show(
          message_window_, &render_device_, theme, settings_.ui_accent, config_.config_dir,
          options_.data_dir, config_.theme,
          [this](const editor::Document& document, std::string* deploy_error) {
            return DeployTemplate(document, deploy_error);
          },
          &error)) {
    LogError("editor.shell.failed", {{"error", error}});
    MessageBoxW(nullptr, Wide(error.c_str()).c_str(),
                Wide(i18n::T(i18n::S::kDlgErrorTitle)).c_str(), MB_OK | MB_ICONERROR);
    return;
  }
  LogInfo("editor.shell.open", {{"backend", editor_shell_->backend_name()}});
}

void App::ToggleTodoPanel(const std::string& widget_id, const config::Widget* child,
                          const std::string& date) {
  if (!panel_service_) return;
  const config::Widget* widget = child ? child : config_.FindWidget(widget_id);
  window::WidgetWindow* window = FindWindowById(widget_id);
  if (!widget || !window ||
      (date.empty() ? widget->type != config::WidgetType::kTodo
                    : (widget->type != config::WidgetType::kCalendar && widget->type != config::WidgetType::kDate))) return;
  std::string list_id = widget->list_id;
  if (!content_.FindList(list_id)) {
    if (const content::TaskList* fallback = content_.DefaultList()) {
      list_id = fallback->id;
    } else {
      std::string created;
      const content::Result result =
          content_.CreateList(i18n::T(i18n::S::kTodoDefaultList), &created);
      if (!result.ok()) {
        LogWarn("todo.panel.list_failed", {{"error", result.message}});
        return;
      }
      list_id = created;
      if (!child && date.empty()) {
        config::Widget copy = *widget;
        copy.list_id = list_id;
        std::string apply_error;
        if (!ApplyWidget(copy, &apply_error)) {
          LogWarn("todo.panel.bind_failed", {{"error", apply_error}});
        }
      }
    }
  }
  ui::ThemePreference theme = ui::ThemePreference::kSystem;
  ui::ParseThemePreference(settings_.ui_theme, &theme);
  const RECT anchor = window->window_rect();
  MONITORINFO monitor_info{};
  monitor_info.cbSize = sizeof(monitor_info);
  const HMONITOR monitor = MonitorFromWindow(window->hwnd(), MONITOR_DEFAULTTONEAREST);
  if (!monitor || !GetMonitorInfoW(monitor, &monitor_info)) return;
  runtime::PanelSpec spec;
  spec.owner_id = widget_id;
  spec.panel_key = date.empty() ? (child ? "todo:" + child->id : "todo") : "calendar-day";
  spec.owner_hwnd = window->hwnd();
  spec.anchor = anchor;
  spec.work_area = monitor_info.rcWork;
  spec.dpi = GetDpiForWindow(window->hwnd());
  spec.width_px = MulDiv(440, static_cast<int>(spec.dpi), 96);
  spec.height_px = MulDiv(540, static_cast<int>(spec.dpi), 96);
  const std::string captured_list = list_id;
  const std::string accent = settings_.ui_accent;
  auto factory = [this, captured_list, theme, accent, date] {
    auto panel = std::make_unique<TodoPanel>(
        &content_, captured_list, theme, accent, [this] { NotifyContentChanged(); }, date);
    todo_panel_ = panel.get();
    return panel;
  };
  std::string error;
  if (!panel_service_->Toggle(spec, factory, &error)) {
    todo_panel_ = nullptr;
    LogWarn("todo.panel.open_failed", {{"error", error}});
  } else {
    LogInfo("todo.panel.toggle", {{"widget", widget_id}, {"list", list_id}});
  }
}

void App::RequestWeatherFor(const config::Widget& widget, bool force) {
  if (!weather_provider_ || widget.type != config::WidgetType::kWeather) return;
  data::WeatherRequest request;
  request.latitude = widget.weather_latitude;
  request.longitude = widget.weather_longitude;
  request.location = widget.weather_location;
  request.unit = widget.weather_unit;
  request.refresh_minutes = widget.weather_refresh_minutes;
  request.force = force;
  weather_provider_->Request(request);
}

void App::ToggleWeatherPanel(const std::string& widget_id, const std::string& child_route) {
  if (!panel_service_ || !weather_provider_) return;
  const config::Widget* widget = config_.FindWidget(widget_id);
  config::Widget child;
  std::string child_action;
  if (!child_route.empty() && widget &&
      widget::ResolveContainerChild(*widget, child_route, &child, &child_action, nullptr)) {
    widget = &child;
  }
  window::WidgetWindow* window = FindWindowById(widget_id);
  if (!widget || widget->type != config::WidgetType::kWeather || !window) return;
  ui::ThemePreference theme = ui::ThemePreference::kSystem;
  ui::ParseThemePreference(settings_.ui_theme, &theme);
  MONITORINFO monitor_info{};
  monitor_info.cbSize = sizeof(monitor_info);
  const HMONITOR monitor = MonitorFromWindow(window->hwnd(), MONITOR_DEFAULTTONEAREST);
  if (!monitor || !GetMonitorInfoW(monitor, &monitor_info)) return;
  runtime::PanelSpec spec;
  spec.owner_id = widget_id;
  spec.panel_key = "weather";
  spec.owner_hwnd = window->hwnd();
  spec.anchor = window->window_rect();
  spec.work_area = monitor_info.rcWork;
  spec.dpi = GetDpiForWindow(window->hwnd());
  spec.width_px = std::min<int>(monitor_info.rcWork.right - monitor_info.rcWork.left, MulDiv(1048, static_cast<int>(spec.dpi), 96));
  spec.height_px = std::min<int>(monitor_info.rcWork.bottom - monitor_info.rcWork.top, MulDiv(760, static_cast<int>(spec.dpi), 96));
  data::WeatherRequest request;
  request.latitude = widget->weather_latitude;
  request.longitude = widget->weather_longitude;
  request.location = widget->weather_location;
  request.unit = widget->weather_unit;
  request.refresh_minutes = widget->weather_refresh_minutes;
  const std::string accent = settings_.ui_accent;
  auto factory = [this, request, theme, accent, widget_id, child_route] {
    auto panel = std::make_unique<WeatherPanel>(
        weather_provider_.get(), request, theme, accent, options_.data_dir / L"weather-cities.json",
        [this, widget_id, child_route](const data::WeatherRequest& updated) {
          const config::Widget* current = config_.FindWidget(widget_id);
          if (!current) return false;
          config::Widget copy = *current;
          if (!child_route.empty()) {
            config::Widget current_child;
            std::string resolved;
            if (!widget::ResolveContainerChild(*current, child_route, &current_child, &resolved,
                                               nullptr)) return false;
            json::Document settings;
            if (!json::Document::Parse(current_child.settings_json, json::Limits{}, &settings,
                                       nullptr)) return false;
            cJSON* root = settings.root();
            const auto set_number = [root](const char* name, double value) {
              cJSON_DeleteItemFromObjectCaseSensitive(root, name);
              cJSON_AddNumberToObject(root, name, value);
            };
            const auto set_text = [root](const char* name, const std::string& value) {
              cJSON_DeleteItemFromObjectCaseSensitive(root, name);
              cJSON_AddStringToObject(root, name, value.c_str());
            };
            set_number("latitude", updated.latitude);
            set_number("longitude", updated.longitude);
            set_number("refresh_minutes", updated.refresh_minutes);
            set_text("unit", updated.unit);
            set_text("location", updated.location);
            current_child.settings_json = json::PrintUnformatted(root);
            std::string error;
            if (!widget::PersistContainerChild(&copy, current_child, &error)) return false;
            return ApplyWidget(copy, &error);
          }
          copy.weather_latitude = updated.latitude;
          copy.weather_longitude = updated.longitude;
          copy.weather_location = updated.location;
          copy.weather_unit = updated.unit;
          copy.weather_refresh_minutes = updated.refresh_minutes;
          std::string error;
          if (!ApplyWidget(copy, &error)) {
            LogWarn("weather.panel.save_failed", {{"error", error}});
            return false;
          }
          return true;
        });
    // 拖放在目标显示器上一次性提交新卡与城市，避免写入中间默认城市。
    panel->create_card = [this](const data::WeatherRequest& city, POINT pt) {
      if (config_.widgets.size()>=64) return false;
      const auto monitors=window::EnumerateMonitors();
      for (const auto& monitor:monitors) {
        if (!PtInRect(&monitor.work,pt)) continue;
        auto card=MakeNewWidget(config::WidgetType::kWeather);
        card.weather_latitude=city.latitude;
        card.weather_longitude=city.longitude;
        card.weather_location=city.location;
        card.weather_unit=city.unit;
        card.weather_refresh_minutes=city.refresh_minutes;
        auto screen=layout_service::ScreenIdFor(monitor);
        layout::Placement placement;
        std::string failure;
        if (!layout_service::FirstFitFor(config_,screen,"main",widget::DefaultSpan(card.type),
                                         card.id,&placement,&failure)) return false;
        auto candidate=config_;
        candidate.widgets.push_back(card);
        if (!ApplyCandidatePlacement(&candidate,card.id,screen,"main",placement,&failure) ||
            !CommitConfig(candidate,&failure)) return false;
        ApplyConfigDiff(config_);
        NotifyContentChanged();
        return true;
      }
      return false;
    };
    weather_panel_ = panel.get();
    return panel;
  };
  std::string error;
  if (!panel_service_->Toggle(spec, factory, &error)) {
    weather_panel_ = nullptr;
    LogWarn("weather.panel.open_failed", {{"error", error}});
  } else {
    RequestWeatherFor(*widget, false);
    LogInfo("weather.panel.toggle", {{"widget", widget_id}});
  }
}

void App::RepositionPanelsForWidget(const std::string& widget_id, const RECT& rect) {
  if (panel_service_) panel_service_->RepositionOwner(widget_id, rect);
}

bool App::RunWeatherAcceptance(const std::filesystem::path& directory,
                               std::string* error) {
  std::error_code ec;
  std::filesystem::create_directories(directory, ec);
  const config::Widget* weather = nullptr;
  for (const auto& widget : config_.widgets) {
    if (widget.type == config::WidgetType::kWeather) {
      weather = &widget;
      break;
    }
  }
  if (!weather) {
    if (!AddWidget(config::WidgetType::kWeather, error)) return false;
    for (const auto& widget : config_.widgets) {
      if (widget.type == config::WidgetType::kWeather) weather = &widget;
    }
  }
  if (!weather || !weather_provider_) {
    if (error) *error = "weather provider is unavailable";
    return false;
  }
  const std::string key = data::WeatherProvider::MakeKey(
      weather->weather_latitude, weather->weather_longitude, weather->weather_unit);
  RequestWeatherFor(*weather, true);
  std::shared_ptr<const data::WeatherSnapshot> snapshot;
  for (int i = 0; i < 300; ++i) {
    snapshot = weather_provider_->Get(key);
    if (snapshot && (snapshot->status == data::WeatherStatus::kReady ||
                     snapshot->status == data::WeatherStatus::kError ||
                     snapshot->status == data::WeatherStatus::kStale)) {
      break;
    }
    Sleep(50);
  }
  if (!snapshot || snapshot->status == data::WeatherStatus::kError) {
    const std::string failure =
        snapshot ? snapshot->error : std::string("weather request timed out");
    const std::string json = "{\"ok\":false,\"status\":\"BLOCKED\",\"error\":\"" +
                             JsonEscape(failure) + "\"}";
    path::WriteFileAtomic(directory / L"weather-acceptance.json", json, nullptr);
    if (error) *error = failure;
    return false;
  }
  if (!std::isfinite(snapshot->temperature) || snapshot->temperature < -100.0 ||
      snapshot->temperature > 100.0 || snapshot->hourly.empty() ||
      snapshot->daily.empty()) {
    if (error) *error = "weather snapshot failed validation";
    return false;
  }
  if (window::WidgetWindow* window = FindWindowById(weather->id)) {
    window->RenderNow();
    std::vector<uint8_t> pixels;
    UINT width = 0;
    UINT height = 0;
    std::string capture_error;
    if (window->CaptureSceneBgra(&pixels, &width, &height, &capture_error)) {
      gfx::EncodeBgraPng(pixels, width, height,
                         (directory / L"weather-card.png").wstring(), &capture_error);
    }
  }
  ToggleWeatherPanel(weather->id);
  if (!weather_panel_ || !weather_panel_->CaptureLayouts(render_device_.dwrite_factory(),directory,error))
    return false;
  panel_service_->Close(weather->id,"weather");
  if (weather_panel_->open()) return false;
  const bool fixture=std::filesystem::exists(directory/L"forecast.json",ec);
  const std::string result =
      "{\"ok\":true,\"status\":\"VERIFIED\",\"source\":\"" + std::string(fixture?"fixture":"network")+"\",\"location\":\"" +
      JsonEscape(snapshot->location) + "\",\"temperature\":" +
      FormatDouble(snapshot->temperature, 2) + ",\"code\":" +
      std::to_string(snapshot->code) + ",\"hourly\":" +
      std::to_string(snapshot->hourly.size()) + ",\"daily\":" +
      std::to_string(snapshot->daily.size()) + ",\"timezone\":\"" +
      JsonEscape(snapshot->timezone) + "\",\"stale\":" +
      (snapshot->status == data::WeatherStatus::kStale ? "true" : "false") + "}";
  if (!path::WriteFileAtomic(directory / L"weather-acceptance.json", result, error)) {
    return false;
  }
  LogInfo("weather.acceptance",
          {{"location", snapshot->location},
           {"temperature", FormatDouble(snapshot->temperature, 1)},
           {"hourly", std::to_string(snapshot->hourly.size())},
           {"daily", std::to_string(snapshot->daily.size())}});
  return true;
}

bool App::RunTodoPanelAcceptance(const std::filesystem::path& directory,
                                 std::string* error) {
  std::error_code ec;
  std::filesystem::create_directories(directory, ec);
  const config::Widget* todo = nullptr;
  for (const auto& widget : config_.widgets) {
    if (widget.type == config::WidgetType::kTodo) {
      todo = &widget;
      break;
    }
  }
  if (!todo) {
    if (!AddWidget(config::WidgetType::kTodo, error)) return false;
    for (const auto& widget : config_.widgets) {
      if (widget.type == config::WidgetType::kTodo) todo = &widget;
    }
  }
  if (!todo) {
    if (error) *error = "no todo widget available";
    return false;
  }
  const std::string widget_id = todo->id;
  std::string list_id = todo->list_id;
  if (!content_.FindList(list_id)) {
    if (const content::TaskList* fallback = content_.DefaultList()) {
      list_id = fallback->id;
    } else {
      const content::Result created =
          content_.CreateList(i18n::T(i18n::S::kTodoDefaultList), &list_id);
      if (!created.ok()) {
        if (error) *error = created.message;
        return false;
      }
    }
  }
  std::string task_id;
  const std::string title =
      "panel-acceptance-" + std::to_string(static_cast<long long>(NowUnixMs()));
  const content::Result created = content_.CreateTask(list_id, title, "", &task_id);
  if (!created.ok()) {
    if (error) *error = created.message;
    return false;
  }
  NotifyContentChanged();
  ToggleTodoPanel(widget_id);
  if (!todo_panel_ || !todo_panel_->hwnd() || !IsWindow(todo_panel_->hwnd())) {
    if (error) *error = "todo detail panel did not open";
    return false;
  }
  const HWND first_panel = todo_panel_->hwnd();
  const UINT dpi = GetDpiForWindow(first_panel);
  ui::RectF row;
  bool found = false;
  for (int attempt = 0; attempt < 50 && !found; ++attempt) {
    UpdateWindow(first_panel);
    found = todo_panel_->TaskHitForTesting(task_id, &row);
    if (!found) Sleep(10);
  }
  if (!found) {
    if (error) *error = "todo task row is not visible in the panel";
    return false;
  }
  std::string capture_error;
  CaptureGdiWindowPng(first_panel, directory / L"todo-panel.png", &capture_error);
  const LPARAM click_point = MAKELPARAM(
      static_cast<WORD>(std::lround(row.Center().x * dpi / 96.0)),
      static_cast<WORD>(std::lround(row.Center().y * dpi / 96.0)));
  SendMessageW(first_panel, WM_LBUTTONDOWN, MK_LBUTTON, click_point);
  SendMessageW(first_panel, WM_LBUTTONUP, 0, click_point);
  const content::Task* toggled = content_.FindTask(task_id);
  if (!toggled || !toggled->done) {
    if (error) *error = "panel click did not toggle the task";
    return false;
  }
  if (content_.saved_revision() != content_.revision()) {
    if (error) *error = "content was not atomically saved after the panel click";
    return false;
  }
  SendMessageW(first_panel, WM_CLOSE, 0, 0);
  Sleep(300);
  ToggleTodoPanel(widget_id);
  if (!todo_panel_ || !todo_panel_->hwnd() || !IsWindow(todo_panel_->hwnd())) {
    if (error) *error = "todo panel did not reopen";
    return false;
  }
  const HWND second_panel = todo_panel_->hwnd();
  const content::Task* reopened = content_.FindTask(task_id);
  if (!reopened || !reopened->done) {
    if (error) *error = "task state was not preserved after reopening the panel";
    return false;
  }
  // Esc 走统一关闭路径。
  SendMessageW(second_panel, WM_KEYDOWN, VK_ESCAPE, 0);
  const bool esc_closed = !IsWindow(second_panel);
  Sleep(300);
  ToggleTodoPanel(widget_id);
  if (!todo_panel_ || !todo_panel_->hwnd()) {
    if (error) *error = "todo panel did not open for the deactivation check";
    return false;
  }
  const HWND third_panel = todo_panel_->hwnd();
  SendMessageW(third_panel, WM_ACTIVATE, MAKEWPARAM(WA_INACTIVE, 0), 0);
  for (int i = 0; i < 20 && IsWindow(third_panel); ++i) {
    MSG message{};
    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
      TranslateMessage(&message);
      DispatchMessageW(&message);
    }
    Sleep(10);
  }
  const bool outside_closed = !IsWindow(third_panel);
  const std::string result =
      "{\"ok\":true,\"widget\":\"" + JsonEscape(widget_id) + "\",\"task\":\"" +
      JsonEscape(task_id) + "\",\"done\":true,\"esc_closed\":" +
      (esc_closed ? "true" : "false") + ",\"outside_closed\":" +
      (outside_closed ? "true" : "false") + ",\"saved_revision\":" +
      std::to_string(content_.saved_revision()) + "}";
  if (!path::WriteFileAtomic(directory / L"todo-panel-acceptance.json", result, error)) {
    return false;
  }
  LogInfo("todo.panel.acceptance",
          {{"widget", widget_id},
           {"task", task_id},
           {"esc_closed", esc_closed ? "true" : "false"},
           {"outside_closed", outside_closed ? "true" : "false"}});
  if (!esc_closed || !outside_closed) {
    if (error) *error = "panel close paths did not close the window";
    return false;
  }
  return true;
}

bool App::DeployTemplate(const editor::Document& document, std::string* error) {
  if (!editor::ValidateDocument(document, error)) return false;
  templates_[document.template_id] = document;
  config::Widget widget;
  widget.id = NewWidgetId(config::WidgetType::kTemplate);
  widget.type = config::WidgetType::kTemplate;
  widget.type_name = config::WidgetTypeName(widget.type);
  widget.template_id = document.template_id;
  widget.display_name = document.template_id;
  widget.monitor = "primary";
  widget.anchor = config::Anchor::kCenter;
  widget.offset_x = 0;
  widget.offset_y = 0;
  widget.width = document.width;
  widget.height = document.height;
  widget.layer = config::LayerMode::kOverlay;
  widget.topmost = false;
  widget.no_activate = false;
  widget.input = config::InputMode::kInteractive;
  widget.draggable = true;
  widget.enabled = true;
  widget.panel = true;
  config::AppConfig candidate = config_;
  candidate.widgets.push_back(widget);
  if (!CommitConfig(candidate, error)) return false;
  ApplyConfigDiff(config_);
  LogInfo("template.deployed",
          {{"template", document.template_id}, {"widget", widget.id}});
  return true;
}

bool App::RunEditorAcceptance(const std::filesystem::path& directory, std::string* error) {
  std::error_code ec;
  std::filesystem::create_directories(directory, ec);
  editor::Document document;
  document.template_id = "acceptance-template";
  document.width = 320;
  document.height = 180;
  editor::Node text;
  text.id = "text-acceptance";
  text.type = editor::NodeType::kText;
  text.x = 20;
  text.y = 20;
  text.width = 280;
  text.height = 48;
  text.text = "编辑器验收";
  text.font_size = 24;
  text.color = "#F5F8FF";
  document.nodes.push_back(text);
  editor::Node shape;
  shape.id = "rect-acceptance";
  shape.type = editor::NodeType::kRect;
  shape.x = 20;
  shape.y = 82;
  shape.width = 120;
  shape.height = 56;
  shape.fill = "#2A3A52";
  shape.radius = 10;
  document.nodes.push_back(shape);
  editor::Node data_node;
  data_node.id = "data-acceptance";
  data_node.type = editor::NodeType::kDataText;
  data_node.x = 160;
  data_node.y = 82;
  data_node.width = 140;
  data_node.height = 56;
  data_node.binding = "clock.localTime";
  data_node.font_size = 26;
  document.nodes.push_back(data_node);
  editor::Node image;
  image.id = "image-acceptance";
  image.type = editor::NodeType::kImage;
  image.x = 20;
  image.y = 146;
  image.width = 32;
  image.height = 24;
  image.image = "resources/pixel.png";
  document.nodes.push_back(image);
  if (!editor::ValidateDocument(document, error)) return false;
  const std::string serialized = editor::SerializeDocument(document, error);
  if (serialized.empty()) return false;
  editor::Document roundtrip;
  if (!editor::ParseDocument(serialized, &roundtrip, error)) return false;
  if (editor::SerializeDocument(roundtrip, error) != serialized) {
    if (error) *error = "template round-trip changed the document";
    return false;
  }
  if (!editor::SaveDocument(editor::TemplatesDirectory(options_.data_dir), document, error)) {
    return false;
  }
  editor::Document reopened;
  if (!editor::LoadDocument(
          editor::TemplatesDirectory(options_.data_dir) / (document.template_id + ".json"),
          &reopened, error)) {
    return false;
  }
  if (reopened.nodes.size() != document.nodes.size()) {
    if (error) *error = "reopened template lost nodes";
    return false;
  }
  std::filesystem::path resource_dir = config_.config_dir / L"resources";
  if (!path::EnsureDirectory(resource_dir, error)) return false;
  const std::filesystem::path source =
      options_.schema_dir.parent_path() / L"tests" / L"fixtures" / L"assets" / L"pixel.png";
  if (std::filesystem::exists(source)) {
    std::filesystem::copy_file(source, resource_dir / L"pixel.png",
                               std::filesystem::copy_options::overwrite_existing, ec);
    if (ec) {
      if (error) *error = "cannot copy editor acceptance image: " + ec.message();
      return false;
    }
  } else {
    // 发行包不包含仓库测试资产；生成一个 8x8 红色 PNG，保证验收不依赖源码树。
    std::vector<uint8_t> pixel(8 * 8 * 4);
    for (size_t i = 0; i + 3 < pixel.size(); i += 4) {
      pixel[i] = 0;
      pixel[i + 1] = 0;
      pixel[i + 2] = 255;
      pixel[i + 3] = 255;
    }
    if (!gfx::EncodeBgraPng(pixel, 8, 8, (resource_dir / L"pixel.png").wstring(), error)) {
      return false;
    }
  }
  if (!DeployTemplate(document, error)) return false;
  config::Widget* deployed = nullptr;
  for (auto& widget : config_.widgets) {
    if (widget.type == config::WidgetType::kTemplate &&
        widget.template_id == document.template_id) {
      deployed = &widget;
      break;
    }
  }
  if (!deployed) {
    if (error) *error = "deployed template instance was not persisted";
    return false;
  }
  window::WidgetWindow* widget_window = FindWindowById(deployed->id);
  if (!widget_window) {
    if (error) *error = "deployed template window was not created";
    return false;
  }
  widget_window->RenderNow();
  std::vector<uint8_t> pixels;
  UINT width = 0;
  UINT height = 0;
  if (!widget_window->CaptureSceneBgra(&pixels, &width, &height, error)) return false;
  if (!gfx::EncodeBgraPng(pixels, width, height,
                          (directory / L"editor-deploy.png").wstring(), error)) {
    return false;
  }
  if (widget_window->present_count() == 0) {
    if (error) *error = "deployed template never presented a frame";
    return false;
  }
  const std::string result =
      "{\"ok\":true,\"template\":\"" + JsonEscape(document.template_id) +
      "\",\"widget\":\"" + JsonEscape(deployed->id) + "\",\"nodes\":" +
      std::to_string(document.nodes.size()) + ",\"frames\":" +
      std::to_string(widget_window->frame_count()) + "}";
  if (!path::WriteFileAtomic(directory / L"editor-acceptance.json", result, error)) {
    return false;
  }
  LogInfo("editor.acceptance.pass",
          {{"template", document.template_id}, {"widget", deployed->id}});
  return true;
}

bool App::RunInlineNoteAcceptance(const std::filesystem::path& directory, std::string* error) {
  std::error_code ec;
  std::filesystem::create_directories(directory, ec);
  window::WidgetWindow* note_window = nullptr;
  for (auto& window : windows_) {
    if (window->config().type == config::WidgetType::kNote &&
        !window->config().note_id.empty()) {
      note_window = window.get();
      break;
    }
  }
  if (!note_window) {
    if (error) *error = "no note widget is available";
    return false;
  }
  const std::string widget_id = note_window->config().id;
  const std::string note_id = note_window->config().note_id;
  const content::Note* original = content_.FindNote(note_id);
  if (!original) {
    if (error) *error = "welcome note is missing";
    return false;
  }
  const std::string original_title = original->title;
  const std::string original_body = original->body;
  if (!BeginInlineNote(widget_id, error)) return false;
  HWND host = inline_note_editor_ ? inline_note_editor_->host_window() : nullptr;
  InlineEditHandles handles;
  if (host) EnumChildWindows(host, FindInlineEditProc, reinterpret_cast<LPARAM>(&handles));
  if (!handles.title || !handles.body) {
    if (error) *error = "inline note edit controls were not created";
    return false;
  }
  SetWindowTextW(handles.title, L"验收标题");
  SetWindowTextW(handles.body, L"验收正文：原位保存与 revision 冲突。");
  if (!inline_note_editor_->CommitPending()) {
    if (error) *error = "inline note save failed";
    return false;
  }
  const content::Note* saved = content_.FindNote(note_id);
  if (!saved || saved->title != "验收标题" ||
      saved->body != "验收正文：原位保存与 revision 冲突。") {
    if (error) *error = "inline note save did not persist the expected content";
    return false;
  }
  if (!BeginInlineNote(widget_id, error)) return false;
  host = inline_note_editor_ ? inline_note_editor_->host_window() : nullptr;
  handles = InlineEditHandles{};
  if (host) EnumChildWindows(host, FindInlineEditProc, reinterpret_cast<LPARAM>(&handles));
  if (!handles.title || !handles.body) {
    if (error) *error = "inline note controls missing on reopen";
    return false;
  }
  SetWindowTextW(handles.title, L"冲突草稿");
  SetWindowTextW(handles.body, L"不应覆盖外部更新。");
  const content::Note* current = content_.FindNote(note_id);
  if (!current) {
    if (error) *error = "note disappeared during conflict test";
    return false;
  }
  const content::Result external =
      content_.UpdateNote(note_id, current->revision, "外部修改", "外部正文");
  if (!external.ok()) {
    if (error) *error = "cannot stage external revision: " + external.message;
    return false;
  }
  if (inline_note_editor_->CommitPending()) {
    if (error) *error = "stale inline save overwrote a newer revision";
    return false;
  }
  if (!inline_note_editor_->active()) {
    if (error) *error = "conflict closed the editor instead of keeping the draft";
    return false;
  }
  const content::Note* after_conflict = content_.FindNote(note_id);
  if (!after_conflict || after_conflict->body != "外部正文") {
    if (error) *error = "conflict overwrote externally persisted content";
    return false;
  }
  inline_note_editor_->DetachForWindowDestroy();
  inline_note_editor_.reset();
  const content::Note* latest = content_.FindNote(note_id);
  if (latest) {
    const content::Result restored =
        content_.UpdateNote(note_id, latest->revision, original_title, original_body);
    if (!restored.ok()) LogWarn("note.inline.acceptance_restore_failed",
                                {{"error", restored.message}});
  }
  const std::string result =
      "{\"ok\":true,\"save\":true,\"conflict\":true,\"draft_kept\":true}";
  if (!path::WriteFileAtomic(directory / L"inline-note-acceptance.json", result, error)) {
    return false;
  }
  LogInfo("note.inline.acceptance_pass", {{"note", note_id}});
  return true;
}

bool App::RunWinDAcceptance(const std::filesystem::path& directory, std::string* error) {
  std::error_code ec;
  std::filesystem::create_directories(directory, ec);
  struct State {
    size_t total = 0;
    size_t visible = 0;
    size_t iconic = 0;
  };
  const auto snapshot = [this]() {
    State state;
    for (const auto& window : windows_) {
      if (!window->hwnd() || !IsWindow(window->hwnd())) continue;
      ++state.total;
      if (IsWindowVisible(window->hwnd())) ++state.visible;
      if (IsIconic(window->hwnd())) ++state.iconic;
    }
    return state;
  };
  const State before = snapshot();
  if (before.total == 0) {
    if (error) *error = "no widget windows to test";
    return false;
  }
  const auto send_win_d = [] {
    keybd_event(VK_LWIN, 0, 0, 0);
    keybd_event('D', 0, 0, 0);
    keybd_event('D', 0, KEYEVENTF_KEYUP, 0);
    keybd_event(VK_LWIN, 0, KEYEVENTF_KEYUP, 0);
  };
  // 普通顶层探针用于确认 Win+D 真的切换了桌面；工具窗口本身不会被 Win+D
  // 隐藏，不能拿它判断“桌面是否处于显示状态”。
  HWND probe = CreateWindowExW(0, L"STATIC", L"", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 40,
                               40, 240, 120, nullptr, nullptr, instance_, nullptr);
  if (probe) {
    ShowWindow(probe, SW_SHOWNOACTIVATE);
    Sleep(300);
    if (!IsWindowVisible(probe) || IsIconic(probe)) {
      send_win_d();
      Sleep(600);
    }
  }
  send_win_d();
  Sleep(1200);
  const bool probe_hidden =
      probe && (!IsWindowVisible(probe) || IsIconic(probe));
  const State after = snapshot();
  bool interactive_after = false;
  for (auto& window : windows_) {
    if (window->config().type != config::WidgetType::kNote || !window->hwnd()) continue;
    RECT client{};
    GetClientRect(window->hwnd(), &client);
    const LPARAM point = MAKELPARAM(client.right / 2, client.bottom / 2);
    SendMessageW(window->hwnd(), WM_LBUTTONDOWN, MK_LBUTTON, point);
    SendMessageW(window->hwnd(), WM_LBUTTONUP, 0, point);
    Sleep(300);
    interactive_after = InlineNoteActive();
    if (interactive_after && inline_note_editor_) {
      inline_note_editor_->DetachForWindowDestroy();
      inline_note_editor_.reset();
    }
    break;
  }
  // 再按一次 Win+D 恢复应用窗口，避免测试进程影响桌面状态。
  if (probe_hidden) {
    send_win_d();
    Sleep(700);
  }
  if (probe) {
    ShowWindow(probe, SW_RESTORE);
    Sleep(200);
  }
  const bool desktop_restored =
      !probe || (IsWindowVisible(probe) && !IsIconic(probe));
  if (probe) DestroyWindow(probe);
  const bool ok = probe_hidden && desktop_restored && after.total == before.total &&
                  after.visible == before.visible && after.iconic == 0 &&
                  interactive_after;
  const std::string result =
      "{\"ok\":" + std::string(ok ? "true" : "false") +
      ",\"total\":" + std::to_string(before.total) +
      ",\"visible_after\":" + std::to_string(after.visible) +
      ",\"iconic_after\":" + std::to_string(after.iconic) +
      ",\"interactive_after\":" + std::string(interactive_after ? "true" : "false") +
      ",\"win_d_triggered\":" + std::string(probe_hidden ? "true" : "false") +
      ",\"desktop_restored\":" + std::string(desktop_restored ? "true" : "false") + "}";
  if (!path::WriteFileAtomic(directory / L"win-d-acceptance.json", result, error)) {
    return false;
  }
  LogInfo("wind.acceptance",
          {{"total", std::to_string(before.total)},
           {"visible_after", std::to_string(after.visible)},
           {"iconic_after", std::to_string(after.iconic)},
           {"interactive_after", interactive_after ? "true" : "false"},
           {"win_d_triggered", probe_hidden ? "true" : "false"},
           {"desktop_restored", desktop_restored ? "true" : "false"},
           {"ok", ok ? "true" : "false"}});
  if (!ok) {
    if (error) *error = "Win+D hid or minimized one or more widgets";
    return false;
  }
  return true;
}

bool App::RunEditorInteractionAcceptance(const std::filesystem::path& directory,
                                         std::string* error) {
  std::error_code ec;
  std::filesystem::create_directories(directory, ec);
  EditorShell editor;
  ui::ThemePreference theme = ui::ThemePreference::kSystem;
  ui::ParseThemePreference(settings_.ui_theme, &theme);
  if (!editor.Show(
          message_window_, &render_device_, theme, settings_.ui_accent, config_.config_dir,
          options_.data_dir, config_.theme,
          [](const editor::Document&, std::string*) { return true; }, error)) {
    return false;
  }
  std::string result;
  const bool ok = editor.RunInteractionAcceptance(directory, &result, error);
  editor.Destroy();
  if (!ok) return false;
  return path::WriteFileAtomic(directory / L"editor-interaction.json", result, error);
}

void App::OpenDataFolder() {
  std::filesystem::path directory = options_.data_dir;
  path::EnsureDirectory(directory, nullptr);
  ShellExecuteW(nullptr, L"open", directory.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

void App::OpenConfigFolder() {
  ShellExecuteW(nullptr, L"open", config_.config_dir.c_str(), nullptr, nullptr,
                SW_SHOWNORMAL);
}

void App::OpenPluginFolder() {
  ShellExecuteW(nullptr, L"open", options_.plugin_root.c_str(), nullptr, nullptr,
                SW_SHOWNORMAL);
}

bool App::ExportDiagnostics(std::string* path, std::string* error) {
  const std::filesystem::path target =
      options_.data_dir / L"diagnostics" /
      (L"diagnostics-export-" + std::to_wstring(NowUnixMs()) + L".json");
  if (!WriteDiagnostics(target)) {
    if (error) *error = "could not write diagnostics";
    return false;
  }
  if (path) *path = Utf16ToUtf8(target.wstring());
  return true;
}

void App::CopyDiagnostics() { CopyDiagnosticsToClipboard(); }

std::vector<PluginSummary> App::Plugins() const {
  std::vector<PluginSummary> result;
  if (!supervisor_) return result;
  for (const auto& package : supervisor_->catalog().packages()) {
    PluginSummary summary;
    summary.id = package.id.empty() ? package.name : package.id;
    summary.version = package.version;
    summary.status = i18n::T(i18n::S::kExtStatusReady);
    std::string capability;
    for (const auto& item : package.requested_capabilities) {
      if (!capability.empty()) capability += ", ";
      capability += item;
    }
    summary.capability = capability.empty() ? "scene" : capability;
    result.push_back(std::move(summary));
  }
  return result;
}

void App::ResetPluginCircuits() {
  if (!supervisor_) return;
  for (const auto& package : supervisor_->catalog().packages()) {
    supervisor_->ResetCircuit(package.id);
  }
  LogInfo("plugins.circuits.reset");
}

std::string App::Commit() const { return DW_GIT_COMMIT; }
std::string App::BuildType() const { return DW_BUILD_TYPE; }
std::string App::OsText() const { return OsVersionText(); }
std::string App::DataDir() const { return Utf16ToUtf8(options_.data_dir.wstring()); }
std::string App::ConfigDir() const { return Utf16ToUtf8(config_.config_dir.wstring()); }

std::string App::WallpaperStatus() const {
  if (wallpaper_.live_active()) return i18n::T(i18n::S::kWallpaperLive);
  const std::string code = wallpaper_.status_code();
  if (code == "active") return i18n::T(i18n::S::kWallpaperSource);
  if (code == "no_wallpaper") return i18n::T(i18n::S::kWallpaperNoWallpaper);
  if (code == "decode_failed") return i18n::T(i18n::S::kWallpaperDecodeFailed);
  if (code == "unsupported_target") return i18n::T(i18n::S::kWallpaperFallback);
  return i18n::T(i18n::S::kWallpaperDisabled);
}

CalendarView& App::CalendarViewFor(const std::string& id) {
  auto it = calendar_views_.find(id);
  if (it == calendar_views_.end()) {
    CalendarView view;
    const calendar::Date today = calendar::TodayLocal();
    view.year = today.year;
    view.month = today.month;
    view.selected = today;
    view.follow_today = true;
    it = calendar_views_.emplace(id, view).first;
  }
  if (!it->second.selected.valid()) {
    it->second.selected = calendar::TodayLocal();
  }
  return it->second;
}

bool App::WidgetUsesLightTheme() const {
  if (settings_.ui_theme == "light") return true;
  if (settings_.ui_theme == "dark") return false;
  if (settings_.ui_theme == "system") return !ui::SystemUsesDarkTheme();
  return config_.theme.id == "light";
}

config::Theme App::WidgetSceneTheme() const {
  config::Theme theme = config_.theme;
  if (!widget_high_contrast_) return theme;
  const auto color = [](int index) {
    const COLORREF rgb = GetSysColor(index);
    return config::Color{GetRValue(rgb) / 255.0f, GetGValue(rgb) / 255.0f,
                         GetBValue(rgb) / 255.0f, 1.0f};
  };
  theme.surface = color(COLOR_WINDOW);
  theme.text = color(COLOR_WINDOWTEXT);
  theme.muted = theme.text;
  theme.accent = theme.text;
  return theme;
}

// 功能：用组件当前档位与宿主已有的只读数据快照绘制编辑草稿。
void App::UpdateWidgetPreviewSize(config::Widget* draft) const {
  const auto* current = config_.FindWidget(draft->id);
  if (current && current->screen_id == draft->screen_id &&
      current->span_columns == draft->span_columns && current->span_rows == draft->span_rows &&
      current->placement == "placed") return;
  const auto monitors = window::EnumerateMonitors();
  layout::Metrics metrics;
  if (!layout_service::MetricsForScreen(config_, draft->screen_id, monitors, &metrics)) return;
  const auto rect = layout::CellRect(metrics, {0, 0, {draft->span_columns, draft->span_rows}});
  if (rect.width > 0 && rect.height > 0) {
    draft->width = rect.width;
    draft->height = rect.height;
  }
}

// 功能：用所选屏幕的实际网格尺寸和固定快照预览新组件，绘制期间只读。
LibraryPreview App::BuildLibraryPreview(config::WidgetType type, const std::string& screen_id,
                                        const layout::Span& span, const std::string& style) const {
  if (!widget::Supports(type, span)) return {};
  config::Widget draft = MakeNewWidget(type);
  ApplyLibraryStyle(draft,style);
  if (!screen_id.empty()) draft.screen_id = screen_id;
  draft.span_columns = span.columns;
  draft.span_rows = span.rows;
  draft.width = 68 * span.columns - 8;
  draft.height = 68 * span.rows - 8;
  UpdateWidgetPreviewSize(&draft);

  if (type == config::WidgetType::kText && draft.text.empty()) draft.text = i18n::T(i18n::S::kTypeText);
  draft.note_id = "sample-note";
  draft.list_id = "sample-list";
  const bool chinese = i18n::CurrentLocale() == i18n::Locale::kZhCN;
  const content::Store sample_content(
      {{"sample-note", chinese ? "\u968f\u624b\u8bb0" : "Quick note",
        chinese ? "\u8bb0\u4e0b\u4eca\u5929\u7684\u7075\u611f" : "Write down today's idea"}},
      {{"sample-list", chinese ? "\u4eca\u65e5\u5f85\u529e" : "Today"}},
      {{"sample-task-1", "sample-list", chinese ? "\u8bfb\u4e66" : "Read", false, 0, "2026-12-11"},
       {"sample-task-2", "sample-list", chinese ? "\u6563\u6b65" : "Take a walk", false, 1, "2026-12-11"}});
  data::Snapshot data;
  data.values[data::Key::kCpuUsage] = {true, 36, "%", 0, "ok"};
  data.values[data::Key::kMemoryUsage] = {true, 62, "%", 0, "ok"};
  data.values[data::Key::kNetRx] = {true, 1536000, "B/s", 0, "ok"};
  data::WeatherSnapshot weather;
  weather.status = data::WeatherStatus::kReady;
  weather.location = draft.weather_location;
  weather.temperature = 21;
  weather.daily_minimum = 16;
  weather.daily_maximum = 24;
  weather.hourly = {{"09:00", 20, 1}, {"10:00", 21, 2}, {"11:00", 22, 61},
                    {"12:00", 24, 0}, {"13:00", 23, 0}, {"14:00", 21, 3}};
  weather.daily = {{"12-11", 16, 24, 0}, {"12-12", 15, 22, 1}, {"12-13", 16, 23, 2},
                   {"12-14", 14, 18, 61}, {"12-15", 11, 17, 3}};
  system::MediaSnapshot media;
  media.has_session = true;
  media.can_play_pause = true;
  media.can_next = true;
  media.title = "Morning Light";
  media.artist = "Studio";
  SceneContext context;
  context.widget = &draft;
  const config::Theme theme = WidgetSceneTheme();
  context.theme = &theme;
  context.high_contrast = widget_high_contrast_;
  context.settings = &settings_;
  context.content = &sample_content;
  context.now_unix_ms = 1796947200000LL;
  context.card_tokens = widget_card_tokens_;
  context.widget_light_mode = WidgetUsesLightTheme();
  context.data_snapshot = &data;
  context.weather = &weather;
  context.media_snapshot = &media;
  return {BuildWidgetScene(context), draft.width, draft.height};
}

scene::Scene App::BuildWidgetPreview(const config::Widget& draft) {
  // 普通预览只画卡片，设置页的黑白折射样张仅由 BuildGlassPreview 使用。
  return BuildSceneForConfig(draft);
}

scene::Scene App::BuildGlassPreview(const config::Widget& style, int width, int height) {
  (void)style;
  scene::Scene output;
  config::Widget param_widget;
  param_widget.type = config::WidgetType::kRect;  // 强制读取全局材质
  auto params = window::WidgetWindow::GlassSettings(param_widget, &settings_.glass);
  params.light_mode = WidgetUsesLightTheme();
  auto backdrop = std::make_shared<scene::HostImage>();
  const float radius =
      std::max(ui::kWidgetCornerRadius, static_cast<float>(config_.theme.corner_radius));
  if (!wallpaper_.RenderGlassPreview(width, height, radius, params, backdrop.get(), nullptr)) {
    return output;
  }
  scene::Command image;
  image.op = scene::Op::kImage;
  image.width = static_cast<double>(width);
  image.height = static_cast<double>(height);
  image.opacity = 1.0;
  image.image_data = std::move(backdrop);
  output.commands.push_back(std::move(image));
  return output;
}

scene::Scene App::BuildSceneForWidget(const std::string& id,
                                     std::vector<widget::HitRegion>* hits,
                                     int64_t* next_update_ms) {
  const config::Widget* widget = config_.FindWidget(id);
  return widget ? BuildSceneForConfig(*widget, hits, next_update_ms) : scene::Scene{};
}

scene::Scene App::BuildSceneForConfig(const config::Widget& value,
                                     std::vector<widget::HitRegion>* hits,
                                     int64_t* next_update_ms) {
  scene::Scene output;
  const config::Widget* widget = &value;
  const std::string& id = value.id;
  SceneContext context;
  context.widget = widget;
  const config::Theme theme = WidgetSceneTheme();
  context.theme = &theme;
  context.high_contrast = widget_high_contrast_;
  context.widget_light_mode = WidgetUsesLightTheme();
  context.card_tokens = widget_card_tokens_;
  context.desktop_icons_visible = desktop_icons_visible_;
  context.data_snapshot = data_snapshot_.get();
  context.content = &content_;
  context.settings = &settings_;
  context.now_unix_ms = NowUnixMs();
  std::optional<config::Widget> focus_view;
  if (clock_loaded_ && !id.empty() && id == shared_stopwatch_) {
    if (const auto* sw = time_session_.FindSession("stopwatch")) {
      context.stopwatch_elapsed = time_session_.ElapsedMs(*sw, context.now_unix_ms);
      context.stopwatch_running = sw->state == runtime::SessionState::kRunning;
    }
  }
  if (clock_loaded_ && !id.empty() && id == shared_focus_) {
    if (const auto* focus = time_session_.FindSession("focus")) {
      focus_view = value;
      focus_view->pomodoro_running = focus->state == runtime::SessionState::kRunning;
      focus_view->pomodoro_phase = focus->phase;
      focus_view->pomodoro_deadline_unix_ms = focus->deadline_unix_ms;
      focus_view->pomodoro_remaining_ms = time_session_.RemainingMs(*focus, context.now_unix_ms);
      focus_view->pomodoro_completed_rounds = focus->round;
      context.widget = widget = &*focus_view;
    }
  }
  if (config::IsStack(widget->type) || widget->type == config::WidgetType::kGroup) {
    context.build_child = [this](const config::Widget& child) {
      widget::BuildResult result;
      result.scene = BuildSceneForConfig(child, &result.hits, &result.next_update_ms);
      return result;
    };
  }
  context.ai_view = &ai_view_;
  context.image_cache = image_cache_.get();
  std::shared_ptr<const system::AudioSnapshot> audio_snapshot;
  std::shared_ptr<const system::BrightnessSnapshot> brightness_snapshot;
  std::shared_ptr<const system::MediaSnapshot> media_snapshot;
  std::shared_ptr<const system::ClipboardSnapshot> clipboard_snapshot;
  std::shared_ptr<const system::FolderSnapshot> folder_snapshot;
  const widget::Settings settings(*widget);
  if (widget->type == config::WidgetType::kControlCenter ||
      widget->type == config::WidgetType::kToggle) {
    if (audio_service_) audio_snapshot = audio_service_->Snapshot();
  }
  if (widget->type == config::WidgetType::kControlCenter ||
      (widget->type == config::WidgetType::kToggle &&
       settings.GetString("kind", "", 24) == "brightness")) {
    if (brightness_service_) brightness_snapshot = brightness_service_->Snapshot();
  }
  if (widget->type == config::WidgetType::kMedia ||
      widget->type == config::WidgetType::kControlCenter) {
    if (media_service_) media_snapshot = media_service_->Snapshot();
  }
  if (widget->type == config::WidgetType::kClipboard && clipboard_service_) {
    clipboard_snapshot = clipboard_service_->Snapshot();
  }
  if (widget->type == config::WidgetType::kFolder && folder_service_) {
    folder_snapshot =
        folder_service_->Snapshot(settings.GetString("path", "", 1024));
  } else if (widget->type == config::WidgetType::kSlideshow && folder_service_) {
    folder_snapshot =
        folder_service_->Snapshot(settings.GetString("directory", "", 1024));
  }
  context.audio_snapshot = audio_snapshot.get();
  context.brightness_snapshot = brightness_snapshot.get();
  context.media_snapshot = media_snapshot.get();
  context.recent_tracks = &recent_tracks_;
  context.clipboard_snapshot = clipboard_snapshot.get();
  context.folder_snapshot = folder_snapshot.get();
  std::shared_ptr<const data::WeatherSnapshot> weather_snapshot;
  if (widget->type == config::WidgetType::kWeather && weather_provider_) {
    weather_snapshot = weather_provider_->Get(data::WeatherProvider::MakeKey(
        widget->weather_latitude, widget->weather_longitude, widget->weather_unit));
    context.weather = weather_snapshot.get();
  }
  if (widget->type == config::WidgetType::kCalendar) {
    context.calendar = CalendarViewFor(id);
  }
  if (widget->type == config::WidgetType::kTemplate) {
    const auto found = templates_.find(widget->template_id);
    if (found != templates_.end()) {
      editor::BuildTemplateScene(found->second, data_snapshot_.get(), NowUnixMs(),
                                 config_.theme, &output);
    } else {
      scene::Command text;
      text.op = scene::Op::kText;
      text.x = 12;
      text.y = 12;
      text.width = std::max(20.0, widget->width - 24);
      text.height = std::max(20.0, widget->height - 24);
      text.text = "模板缺失";
      text.color = scene::Color{1.0f, 0.5f, 0.5f, 1.0f};
      text.font_size = 14;
      output.commands.push_back(std::move(text));
    }
    return output;
  }
  context.wallpaper_backdrop = wallpaper_.available();
  if (widget->type == config::WidgetType::kGlass) {
    if (window::WidgetWindow* window = FindWindowById(id)) {
      context.glass_material_ok = window->glass_material_ok();
      context.glass_material_error = window->glass_material_error();
    }
  }
  return BuildWidgetScene(context, hits, next_update_ms);
}

bool App::CreateWindows() {
  for (const auto& widget : config_.widgets) CreateWindowForWidget(widget);
  UpdateTrayTooltip();
  return !windows_.empty() || config_.widgets.empty();
}

bool App::CreateWindowForWidget(const config::Widget& widget) {
  if (widget.type == config::WidgetType::kUnknown || widget.placement != "placed") {
    LogInfo("window.skipped", {{"widget", widget.id},
                               {"type", widget.type_name},
                               {"placement", widget.placement}});
    return false;
  }
  const std::vector<window::MonitorInfo> monitors = window::EnumerateMonitors();
  RECT rect{};
  if (!layout_service::WidgetWindowRect(config_, widget, monitors, &rect)) {
    LogWarn("window.grid.missing", {{"widget", widget.id},
                                    {"screen", widget.screen_id}});
    return false;
  }
  const window::MonitorInfo* monitor =
      layout_service::MonitorForScreen(config_, widget.screen_id, monitors);
  const UINT dpi = monitor ? monitor->dpi : 96;
  auto window = std::make_unique<window::WidgetWindow>();
  window::WindowCallbacks callbacks;
  callbacks.on_moved = [this](window::WidgetWindow* w, const RECT& r) {
    OnWidgetMoved(w, r);
  };
  callbacks.on_action = [this](window::WidgetWindow* w, const std::string& action) {
    if (action == "menu") {
      POINT point{};
      GetCursorPos(&point);
      ShowWidgetContextMenu(w->hwnd(), w->config().id, point);
    } else if (action == "toggle") {
      ToggleEditMode();
    } else {
      HandleWidgetAction(w, action);
    }
  };
  callbacks.on_surface_error = [this](window::WidgetWindow* w, long hr) {
    OnSurfaceError(w, hr);
  };
  callbacks.on_context_menu = [this](window::WidgetWindow* w, POINT point) {
    ShowWidgetContextMenu(w->hwnd(), w->config().id, point);
  };
  callbacks.on_pointer_event = [this](window::WidgetWindow* w, uint32_t type, double x,
                                      double y) {
    if (supervisor_) supervisor_->SendEvent(w->config().id, type, 0, x, y);
  };
  callbacks.on_hit_test = [this](window::WidgetWindow* w, double x, double y) {
    return OnWidgetHit(w, x, y);
  };
  callbacks.on_nudge = [this](window::WidgetWindow* w, int dx, int dy) {
    OnWidgetNudge(w, dx, dy);
  };
  std::string error;
  config::Widget desktop_widget = widget;
  desktop_widget.layer = config::LayerMode::kDesktop;
  desktop_widget.topmost = false;
  if (!window->Create(&render_device_, desktop_widget, config_.theme, rect, dpi, callbacks,
                      &error, false)) {
    LogError("window.create_failed", {{"widget", widget.id}, {"error", error}});
    return false;
  }
  window->SetWallpaper(&wallpaper_);
  window->SetLightMode(WidgetUsesLightTheme());
  window->SetGlobalGlass(settings_.glass);
  if (widget.type != config::WidgetType::kPlugin) {
    const std::string id = widget.id;
    window->SetSceneProvider([this, id](std::vector<widget::HitRegion>* hits, int64_t* refresh) {
      return BuildSceneForWidget(id, hits, refresh);
    });
  }
  if (widget.type == config::WidgetType::kTemplate) {
    const auto found = templates_.find(widget.template_id);
    if (found != templates_.end() && editor::NeedsClockRefresh(found->second)) {
      window->SetSceneRefreshInterval(1000);
    }
  }
  if (!desktop_layer_.Bind(window->hwnd())) {
    window->SetVisible(false);
    LogWarn("window.desktop.hidden",
            {{"widget", widget.id},
             {"reason", Utf16ToUtf8(desktop_layer_.last_error())}});
  } else {
    window->MarkDesktopAttached(desktop_layer_.parent());
    desktop_mode_ = "desktop";
    window->SetVisible(IsWidgetVisible(widget.id));
  }
  if (widget.type == config::WidgetType::kPlugin && supervisor_) {
    plugin::InstanceRequest request;
    request.widget_id = widget.id;
    request.plugin_id = widget.plugin_id;
    request.settings_json = widget.plugin_settings_json;
    request.width = widget.width;
    request.height = widget.height;
    request.dpi = static_cast<double>(GetDpiForWindow(window->hwnd()));
    std::string plugin_error;
    if (!supervisor_->CreateInstance(request, &plugin_error)) {
      LogWarn("window.plugin.instance_failed",
              {{"widget", widget.id}, {"error", plugin_error}});
      window->SetPluginStatus("error: " + plugin_error);
    }
  }
  if (edit_mode_) window->SetEditMode(true);
  if (!IsWidgetVisible(widget.id)) window->SetVisible(false);
  SyncAiChatInput(window.get(), widget);
  windows_.push_back(std::move(window));
  SyncDataSubscription(widget.id);
  if (widget.type == config::WidgetType::kWeather) RequestWeatherFor(widget, false);
  LogInfo("window.created", {{"widget", widget.id},
                             {"type", widget.type_name},
                             {"panel", widget.panel ? "true" : "false"},
                             {"span", std::to_string(widget.span_columns) + "x" +
                                          std::to_string(widget.span_rows)}});
  return true;
}

void App::DestroyWindowById(const std::string& id) {
  for (auto it = windows_.begin(); it != windows_.end(); ++it) {
    if ((*it)->config().id != id) continue;
    window::WidgetWindow* window = it->get();
    if (supervisor_ && window->config().type == config::WidgetType::kPlugin) {
      supervisor_->DestroyInstance(id);
    }
    if (desktop_layer_.bound(window->hwnd())) desktop_layer_.Unbind(window->hwnd());
    if (data_service_) data_service_->Release(id);
    if (panel_service_) panel_service_->CloseOwner(id);
    DetachAiChatInput(id);
    window->Destroy();
    windows_.erase(it);
    return;
  }
}

void App::DestroyWindows() {
  for (auto& window : windows_) {
    if (!window) continue;
    if (supervisor_ && window->config().type == config::WidgetType::kPlugin) {
      supervisor_->DestroyInstance(window->config().id);
    }
    if (desktop_layer_.bound(window->hwnd())) desktop_layer_.Unbind(window->hwnd());
    DetachAiChatInput(window->config().id);
    window->Destroy();
  }
  windows_.clear();
}

void App::ApplyRuntimePlacement(const config::Widget& widget, RECT* rect,
                                const window::MonitorInfo& monitor) const {
  (void)rect;
  (void)monitor;
  // 网格是权威位置；旧 runtime-state.json 不再覆盖配置位置。
  (void)widget;
}

void App::ReloadConfiguration() {
  if (shutting_down_) return;
  config::AppConfig candidate;
  const config::LoadResult result =
      config::Load(options_.config_dir, options_.schema_dir, &candidate);
  if (!result.ok) {
    std::string joined;
    for (const auto& error : result.errors) {
      LogError("config.reload.rejected", {{"error", error.ToString()}});
      if (!joined.empty()) joined += "; ";
      joined += error.ToString();
    }
    last_config_error_ = joined;
    LogWarn("config.reload.kept_previous");
    UpdateTrayTooltip();
    return;
  }
  std::string content_error;
  EnsureWidgetContentIds(&candidate, &content_error);
  config_ = std::move(candidate);
  config_valid_ = true;
  last_config_error_.clear();
  {
    const std::vector<window::MonitorInfo> monitors = window::EnumerateMonitors();
    layout_service::EnsureScreens(&config_, monitors);
    const bool legacy = config_.needs_layout_migration || config_.schema_version == 1;
    std::string layout_error;
    if (!layout_service::MigrateLayout(&config_, monitors, &layout_error)) {
      LogError("layout.migration.failed", {{"error", layout_error}});
      last_config_error_ = layout_error;
    } else if (legacy) {
      std::string save_error;
      if (!SaveConfigWithBackup(config_, &save_error)) {
        LogError("layout.migration.save_failed", {{"error", save_error}});
        last_config_error_ = save_error;
      }
    }
  }
  if (supervisor_) {
    std::string catalog_error;
    if (!supervisor_->ReloadCatalog(&catalog_error)) {
      LogWarn("config.reload.catalog_failed", {{"error", catalog_error}});
    }
  }
  render_device_.SetAssetRoot(config_.config_dir);
  ApplyConfigDiff(config_);
  LogInfo("config.reloaded", {{"widgets", std::to_string(config_.widgets.size())}});
}

void App::RebuildGpu(const char* reason) {
  if (shutting_down_) return;
  device_rebuild_pending_ = true;
  LogInfo("gfx.rebuild.begin",
          {{"reason", reason}, {"generation", std::to_string(render_device_.generation())}});
  SaveAllPositions();
  DestroyWindows();
  std::string error;
  if (!render_device_.Rebuild(&error)) {
    LogError("gfx.rebuild.failed", {{"error", error}});
    device_rebuild_pending_ = false;
    return;
  }
  render_device_.SetAssetRoot(config_.config_dir);
  wallpaper_.OnDeviceChanged();
  CreateWindows();
  // 设备代次变化后纹理必须重建；重新启动短周期准备，避免等待 5 秒轮询。
  SetTimer(message_window_, kTimerWallpaper, 200, nullptr);
  if (management_) management_->Invalidate();
  device_rebuild_pending_ = false;
  LogInfo("gfx.rebuild.done",
          {{"reason", reason}, {"generation", std::to_string(render_device_.generation())}});
}

void App::OnSurfaceError(window::WidgetWindow* window, long hresult) {
  LogWarn("window.surface_error",
          {{"widget", window ? window->config().id : std::string()},
           {"hresult", HresultText(hresult)}});
  if (hresult == static_cast<long>(DXGI_ERROR_DEVICE_REMOVED) ||
      hresult == static_cast<long>(DXGI_ERROR_DEVICE_RESET)) {
    if (!device_rebuild_pending_) {
      device_rebuild_pending_ = true;
      PostMessageW(message_window_, kMessageRebuild, 0, 0);
    }
  }
}

void App::OnData(std::shared_ptr<const data::Snapshot> snapshot) {
  data_snapshot_ = snapshot;
  for (auto& window : windows_) {
    if (window->config().type == config::WidgetType::kData) {
      window->SetData(snapshot);
    }
  }
  if (supervisor_ && snapshot) {
    for (auto& window : windows_) {
      if (window->config().type != config::WidgetType::kPlugin) continue;
      const std::string& id = window->config().id;
      auto send = [&](data::Key key, uint32_t kind) {
        const data::Value* value = snapshot->Get(key);
        if (!value) return;
        supervisor_->SendData(id, kind, value->valid, value->value, value->unit,
                              value->sample_time_unix_ms);
      };
      send(data::Key::kCpuUsage, 1);
      send(data::Key::kMemoryUsage, 2);
      send(data::Key::kNetRx, 4);
      send(data::Key::kNetTx, 5);
      send(data::Key::kBatteryPercent, 6);
      send(data::Key::kProcessCount, 7);
      send(data::Key::kUptime, 8);
    }
  }
}

void App::OnPluginEvent(const plugin::PluginEvent& event) {
  window::WidgetWindow* window = FindWindowById(event.widget_id);
  if (!window) return;
  if (event.scene) {
    window->SetPluginScene(event.scene, "ready", event.generation);
  } else {
    window->SetPluginStatus(event.status +
                            (event.message.empty() ? std::string() : ": " + event.message));
    LogInfo("plugin.state",
            {{"widget", event.widget_id},
             {"status", event.status},
             {"message", event.message}});
  }
  UpdateTrayTooltip();
}

void App::OnTrayCommand(int command) {
  switch (static_cast<TrayCommand>(command)) {
    case TrayCommand::kOpenManager:
      OpenManagerWindow(-1);
      break;
    case TrayCommand::kReloadConfig:
      PostMessageW(message_window_, kMessageReload, 0, 0);
      break;
    case TrayCommand::kToggleEditMode:
      PostMessageW(message_window_, kMessageToggleEdit, 0, 0);
      break;
    case TrayCommand::kResetPlugins:
      ResetPluginCircuits();
      break;
    case TrayCommand::kOpenConfig:
      OpenConfigFolder();
      break;
    case TrayCommand::kCopyDiagnostics:
      CopyDiagnosticsToClipboard();
      break;
    case TrayCommand::kShowAll:
      SetAllWidgetsVisible(true);
      break;
    case TrayCommand::kHideAll:
      SetAllWidgetsVisible(false);
      break;
    case TrayCommand::kFindOffscreen:
      FindOffscreen(nullptr);
      break;
    case TrayCommand::kAbout:
      OpenManagerWindow(5);
      break;
    case TrayCommand::kExit:
      RequestExit();
      break;
    case TrayCommand::kNone:
      break;
  }
}

void App::OnWidgetMoved(window::WidgetWindow* window, const RECT& rect) {
  if (!window) return;
  std::string error;
  if (!CommitPlacementFromRect(window, rect, &error)) {
    LogWarn("window.move.rejected", {{"widget", window->config().id}, {"error", error}});
    // 提交失败：窗口吸附回配置位置，保持可见状态不漂移。
    const config::Widget* widget = config_.FindWidget(window->config().id);
    const std::vector<window::MonitorInfo> monitors = window::EnumerateMonitors();
    RECT target{};
    if (widget && layout_service::WidgetWindowRect(config_, *widget, monitors, &target)) {
      const window::MonitorInfo* owner =
          layout_service::MonitorForScreen(config_, widget->screen_id, monitors);
      window->SetRect(target, owner ? owner->dpi : 96, true);
    }
    return;
  }
  const config::Widget* widget = config_.FindWidget(window->config().id);
  if (widget) RepositionPanelsForWidget(widget->id, window->window_rect());
  LogInfo("window.moved", {{"widget", window->config().id},
                           {"screen", widget ? widget->screen_id : ""},
                           {"column", widget ? std::to_string(widget->grid_column) : ""},
                           {"row", widget ? std::to_string(widget->grid_row) : ""}});
}

void App::OnWidgetNudge(window::WidgetWindow* window, int dx, int dy) {
  if (!window) return;
  const config::Widget* widget = config_.FindWidget(window->config().id);
  if (!widget || widget->placement != "placed") return;
  const layout::Span span{std::max(1, widget->span_columns),
                          std::max(1, widget->span_rows)};
  const layout::Placement target{widget->grid_column + dx, widget->grid_row + dy, span};
  std::string error;
  if (!SetWidgetPlacement(widget->id, widget->screen_id, widget->region_id, target, &error)) {
    LogDebug("window.nudge.rejected", {{"widget", widget->id}, {"error", error}});
  }
}

bool App::CommitPlacementFromRect(window::WidgetWindow* window, const RECT& rect,
                                  std::string* error) {
  if (!window) return false;
  const config::Widget* widget = config_.FindWidget(window->config().id);
  if (!widget) {
    if (error) *error = i18n::F(i18n::S::kErrWidgetMissing, window->config().id);
    return false;
  }
  const std::vector<window::MonitorInfo> monitors = window::EnumerateMonitors();
  const POINT center{rect.left + (rect.right - rect.left) / 2,
                     rect.top + (rect.bottom - rect.top) / 2};
  const HMONITOR handle = MonitorFromPoint(center, MONITOR_DEFAULTTONEAREST);
  const window::MonitorInfo* monitor = nullptr;
  for (const auto& item : monitors) {
    if (item.handle != handle) continue;
    monitor = &item;
    break;
  }
  if (!monitor) {
    if (error) *error = i18n::T(i18n::S::kLayoutNoSpace);
    return false;
  }
  const std::string screen_id = layout_service::ScreenIdFor(*monitor);
  config::AppConfig candidate = config_;
  // 目标显示器可能是刚接入的：先补齐屏幕区域，再计算有效网格。
  layout_service::EnsureScreens(&candidate, monitors);
  layout::Metrics metrics;
  if (!layout_service::MetricsForScreen(candidate, screen_id, monitors, &metrics)) {
    if (error) *error = i18n::T(i18n::S::kLayoutNoSpace);
    return false;
  }
  const double scale = std::max(0.5, static_cast<double>(monitor->dpi) / 96.0);
  const layout::Span span{std::max(1, widget->span_columns), std::max(1, widget->span_rows)};
  const auto placement = layout::NearestFitToCenter(
      metrics, layout_service::OccupantsFor(candidate, screen_id, "main"), span,
      (static_cast<double>(rect.left) + rect.right) / (2 * scale),
      (static_cast<double>(rect.top) + rect.bottom) / (2 * scale), widget->id);
  if (!placement) {
    if (error) *error = i18n::T(i18n::S::kLayoutNoSpace);
    return false;
  }
  if (widget->screen_id == screen_id && widget->grid_column == placement->column &&
      widget->grid_row == placement->row) {
    RECT target{};
    if (!layout_service::WidgetWindowRect(config_, *widget, monitors, &target)) return false;
    window->SetRect(target, monitor->dpi, true);
    return true;
  }
  const std::string id = widget->id;
  if (!ApplyCandidatePlacement(&candidate, id, screen_id, "main", *placement, error) ||
      !CommitConfig(candidate, error)) return false;
  const config::Widget* updated = config_.FindWidget(id);
  if (!updated) return false;
  config::Widget desktop_widget = *updated;
  desktop_widget.layer = config::LayerMode::kDesktop;
  desktop_widget.topmost = false;
  RECT target{};
  if (layout_service::WidgetWindowRect(config_, *updated, monitors, &target)) {
    window->SetRect(target, monitor->dpi, true);
  }
  window->ApplyWidget(desktop_widget, config_.theme);
  if (management_) management_->OnConfigChanged();
  return true;
}

bool App::RefreshGridSizes() {
  const std::vector<window::MonitorInfo> monitors = window::EnumerateMonitors();
  layout_service::EnsureScreens(&config_, monitors);
  layout_service::RefreshDerivedSizes(&config_, monitors);
  return true;
}

bool App::OnWidgetHit(window::WidgetWindow* window, double x, double y) {
  if (!window || edit_mode_) return false;
  const config::Widget* widget = config_.FindWidget(window->config().id);
  if (!widget) return false;
  // 功能：鼠标使用最后一次成功呈现的操作区域，避免更新中的数据改变目标。
  const std::string visible_action = window->SceneActionAt(x, y);
  if (!visible_action.empty()) {
    LogDebug("widget.hit", {{"widget", widget->id}, {"action", visible_action}});
    HandleWidgetAction(window, visible_action);
    return true;
  }
  if (widget::Handles(widget->type) || UsesDirectWidgetControls(widget->type)) return false;
  if (widget->span_columns <= 2 && widget->span_rows <= 2 &&
      widget->type != config::WidgetType::kRect) {
    POINT point{static_cast<LONG>(x * GetDpiForWindow(window->hwnd()) / 96.0),
                static_cast<LONG>(y * GetDpiForWindow(window->hwnd()) / 96.0)};
    ClientToScreen(window->hwnd(), &point);
    ShowWidgetContextMenu(window->hwnd(), widget->id, point);
    return true;
  }
  CalendarView view;
  if (widget->type == config::WidgetType::kCalendar) view = CalendarViewFor(widget->id);
  std::string action;
  if (!HitTestWidget(*widget, config_.theme, content_, settings_, view, x, y, &action)) {
    LogDebug("widget.hit.miss", {{"widget", widget->id}, {"x", FormatDouble(x)},
                                 {"y", FormatDouble(y)}});
    return false;
  }
  if (action.empty()) return false;
  LogDebug("widget.hit", {{"widget", widget->id}, {"action", action}});
  HandleWidgetAction(window, action);
  return true;
}

void App::HandleWidgetAction(window::WidgetWindow* window, const std::string& action) {
  if (!window) return;
  const std::string widget_id = window->config().id;
  if (action.rfind("metric:", 0) == 0 && window->config().type == config::WidgetType::kData) {
    data::Key key{};
    if (!data::ParseKey(action.substr(7), &key)) return;
    const auto snapshot = data_snapshot_;
    const auto* current = snapshot ? snapshot->Get(key) : nullptr;
    const auto format = [&](double v) {
      auto value = *current;
      value.value = v;
      return Utf8ToUtf16(FormatDataValue(value, key));
    };
    const bool zh = i18n::CurrentLocale() == i18n::Locale::kZhCN;
    std::vector<ui::MenuItem> rows;
    rows.push_back({Utf8ToUtf16(DataLabel(key)), current && current->valid ? format(current->value) : L"—", 1});
    if (current && current->valid && snapshot->history.count(key)) {
      const auto& samples = snapshot->history.at(key);
      if (!samples.empty()) {
        const auto [low, high] = std::minmax_element(samples.begin(), samples.end());
        rows.push_back({zh ? L"近期最低" : L"Recent low", format(*low), 2});
        rows.push_back({zh ? L"近期最高" : L"Recent high", format(*high), 3});
      }
    }
    POINT point{};
    GetCursorPos(&point);
    ui::PopupMenu menu;
    menu.Show(nullptr, point, std::move(rows), !WidgetUsesLightTheme(), true);
    return;
  }
  if (SharedTimerAction(widget_id, action)) return;
  if (action == "schedule.manage" || action == "date.open") return OpenWorkspace(1);
  if (action == "launch.configure") {
    OpenManagerForWidget(widget_id);
    if (management_) management_->FocusContentTab();
    return;
  }
  // 0.2.0 组件：先应用进程内状态转换（计时/游戏/习惯等），再处理系统动作。
  if (const config::Widget* current = config_.FindWidget(widget_id)) {
    if (widget::Handles(current->type)) {
      config::Widget updated = *current;
      std::string state_error;
      if (widget::ApplyStateAction(&updated, action, &state_error)) {
        std::string apply_error;
        if (!ApplyWidget(updated, &apply_error)) {
          MessageBoxW(window->hwnd(), Wide(apply_error.c_str()).c_str(),
                      Wide(i18n::T(i18n::S::kDlgErrorTitle)).c_str(), MB_OK | MB_ICONWARNING);
        }
        return;
      }
      if (widget::IsHostAction(action)) {
        std::string host_error;
        if (!HandleWidgetHostAction(window, action, &host_error) && !host_error.empty()) {
          MessageBoxW(window->hwnd(), Wide(host_error.c_str()).c_str(),
                      Wide(i18n::T(i18n::S::kDlgErrorTitle)).c_str(), MB_OK | MB_ICONWARNING);
        }
        return;
      }
    }
  }
  // 容器子项：服务/系统/打开/媒体动作需要宿主执行，不能只改子项 settings。
  if (const config::Widget* current = config_.FindWidget(widget_id)) {
    if (action.rfind("stack.child:", 0) == 0 ||
        action.rfind("group.child:", 0) == 0) {
      config::Widget child;
      std::string child_action;
      std::string resolve_error;
      if (!widget::ResolveContainerChild(*current, action, &child, &child_action,
                                         &resolve_error)) {
        MessageBoxW(window->hwnd(), Wide(resolve_error.c_str()).c_str(),
                    Wide(i18n::T(i18n::S::kDlgErrorTitle)).c_str(), MB_OK | MB_ICONWARNING);
        return;
      }
      if (child.type == config::WidgetType::kWeather) {
        if (child_action == "weather.details") ToggleWeatherPanel(widget_id, action);
        if (child_action == "weather.refresh") RequestWeatherFor(child, true);
        return;
      }
      if (child.type == config::WidgetType::kTodo) {
        if (child_action == "todo.details") {
          ToggleTodoPanel(widget_id, &child);
          return;
        }
        const content::TaskList* list = content_.FindList(child.list_id);
        if (!list) list = content_.DefaultList();
        if (child_action == "todo.add") {
          AddTaskForList(window->hwnd(), list ? list->id : std::string(), "");
          return;
        }
        if (StartsWith(child_action, "todo.toggle:") || StartsWith(child_action, "todo.up:") ||
            StartsWith(child_action, "todo.down:")) {
          const auto* task = content_.FindTask(child_action.substr(child_action.find(':') + 1));
          if (list && task && task->list_id == list->id) HandleWidgetAction(window, child_action);
          return;
        }
      }
      if (widget::IsHostAction(child_action)) {
        std::string host_error;
        if (!HandleWidgetHostAction(window, child_action, &host_error, &child,
                                    current->id) &&
            !host_error.empty()) {
          MessageBoxW(window->hwnd(), Wide(host_error.c_str()).c_str(),
                      Wide(i18n::T(i18n::S::kDlgErrorTitle)).c_str(), MB_OK | MB_ICONWARNING);
        }
      } else {
        MessageBoxW(window->hwnd(), L"容器子项动作没有可用的处理路径",
                    Wide(i18n::T(i18n::S::kDlgErrorTitle)).c_str(), MB_OK | MB_ICONWARNING);
      }
      return;
    }
  }
  if (action == "countdown.reset") {
    std::string error;
    if (!ApplyCountdownReset(widget_id, &error)) {
      MessageBoxW(window->hwnd(), Wide(error.c_str()).c_str(),
                  Wide(i18n::T(i18n::S::kDlgErrorTitle)).c_str(), MB_OK | MB_ICONWARNING);
    }
    return;
  }
  if (action.rfind("pomodoro.", 0) == 0) {
    std::string error;
    const std::string name = action.substr(std::string("pomodoro.").size());
    if (!ApplyPomodoroAction(widget_id, name, &error)) {
      MessageBoxW(window->hwnd(), Wide(error.c_str()).c_str(),
                  Wide(i18n::T(i18n::S::kDlgErrorTitle)).c_str(), MB_OK | MB_ICONWARNING);
    }
    return;
  }
  if (action.rfind("launch:", 0) == 0) {
    const std::string item_id = action.substr(std::string("launch:").size());
    std::string error;
    if (!LaunchShortcut(widget_id, item_id, &error)) {
      MessageBoxW(window->hwnd(), Wide(error.c_str()).c_str(),
                  Wide(i18n::T(i18n::S::kDlgErrorTitle)).c_str(), MB_OK | MB_ICONWARNING);
    }
    return;
  }
  if (action.rfind("note.open:", 0) == 0) {
    const auto* w = config_.FindWidget(widget_id);
    if (w && w->recent_notes && content_.FindNote(action.substr(10)))
      OpenNote(action.substr(10), w->content_readonly);
    return;
  }
  if (action == "note.edit") {
    const config::Widget* widget = config_.FindWidget(widget_id);
    if (widget && !widget->note_id.empty()) {
      std::string error;
      if (!BeginInlineNote(widget_id, &error)) {
        // 缺失内容由 OpenNote 进入回收站恢复或重新创建流程，不打开空库。
        OpenNote(widget->note_id, widget->content_readonly);
      }
    }
    return;
  }
  if (action.rfind("todo.toggle:", 0) == 0) {
    const std::string task_id = action.substr(std::string("todo.toggle:").size());
    const content::Task* task = content_.FindTask(task_id);
    if (!task) return;
    const content::Result result = content_.SetTaskDone(task_id, !task->done);
    if (result.ok()) {
      NotifyContentChanged();
    } else {
      ShowContentSaveError(result);
    }
    return;
  }
  if (action.rfind("todo.up:", 0) == 0 || action.rfind("todo.down:", 0) == 0) {
    const bool up = action.rfind("todo.up:", 0) == 0;
    const std::string prefix = up ? "todo.up:" : "todo.down:";
    const std::string task_id = action.substr(prefix.size());
    const content::Result result = content_.MoveTask(task_id, up ? -1 : 1);
    if (result.ok()) {
      NotifyContentChanged();
    } else {
      ShowContentSaveError(result);
    }
    return;
  }
  if (action == "todo.details") {
    ToggleTodoPanel(widget_id);
    return;
  }
  if (action == "todo.toggle_hide") {
    config::Widget widget = window->config();
    widget.hide_done = !widget.hide_done;
    std::string error;
    if (!ApplyWidget(widget, &error)) ShowContentSaveError({content::ResultCode::kSaveFailed,
                                                            error});
    return;
  }
  if (action == "todo.add") {
    const config::Widget* widget = config_.FindWidget(widget_id);
    std::string list_id = widget ? widget->list_id : content_.DefaultListId();
    if (list_id.empty()) list_id = content_.DefaultListId();
    AddTaskForList(window->hwnd(), list_id, widget_id);
    return;
  }
  if (action == "weather.details") {
    ToggleWeatherPanel(widget_id);
    return;
  }
  if (action == "weather.refresh") {
    const config::Widget* widget = config_.FindWidget(widget_id);
    if (widget) RequestWeatherFor(*widget, true);
    return;
  }
  if (action == "cal.prev" || action == "cal.next" || action == "cal.today" ||
      action.rfind("cal.select:", 0) == 0 || action == "cal.add") {
    CalendarView& view = CalendarViewFor(widget_id);
    const calendar::Date today = calendar::TodayLocal();
    if (action == "cal.prev") {
      const calendar::Date first = calendar::FirstOfMonth(view.year, view.month);
      const calendar::Date target = calendar::AddMonths(first, -1);
      view.year = target.year;
      view.month = target.month;
      view.selected = calendar::AddMonths(view.selected, -1);
      if (!view.selected.valid()) view.selected = target;
      view.follow_today = false;
    } else if (action == "cal.next") {
      const calendar::Date first = calendar::FirstOfMonth(view.year, view.month);
      const calendar::Date target = calendar::AddMonths(first, 1);
      view.year = target.year;
      view.month = target.month;
      view.selected = calendar::AddMonths(view.selected, 1);
      if (!view.selected.valid()) view.selected = target;
      view.follow_today = false;
    } else if (action == "cal.today") {
      view.year = today.year;
      view.month = today.month;
      view.selected = today;
      view.follow_today = true;
    } else if (action == "cal.add") {
      const config::Widget* widget = config_.FindWidget(widget_id);
      std::string preferred = content_.DefaultListId();
      auto choice = calendar_list_choice_.find(widget_id);
      if (choice != calendar_list_choice_.end() && content_.FindList(choice->second)) {
        preferred = choice->second;
      }
      (void)widget;
      std::string chosen;
      if (AddTaskForDate(window->hwnd(), calendar::FormatDate(view.selected), preferred,
                         &chosen) &&
          !chosen.empty()) {
        calendar_list_choice_[widget_id] = chosen;
      }
      return;
    } else {
      const std::string date = action.substr(std::string("cal.select:").size());
      calendar::Date parsed;
      if (!calendar::ParseDate(date, &parsed)) return;
      if (window->config().height < 190 && panel_service_) {
        if (!calendar::SameDate(view.selected, parsed)) {
          panel_service_->Close(widget_id, "calendar-day");
        }
        ToggleTodoPanel(widget_id, nullptr, date);
      }
      view.selected = parsed;
      view.year = parsed.year;
      view.month = parsed.month;
      view.follow_today = false;
    }
    window->RequestRender(0);
    return;
  }
  if (action == "menu") {
    POINT point{};
    GetCursorPos(&point);
    ShowWidgetContextMenu(window->hwnd(), widget_id, point);
    return;
  }
  LogInfo("widget.action", {{"widget", widget_id}, {"action", action}});
}

bool App::PromptCreateList(HWND owner, std::string* list_id) {
  if (!list_id) return false;
  std::vector<InputField> fields;
  fields.push_back({Wide(i18n::T(i18n::S::kPropTodoList)),
                    Utf8ToUtf16(i18n::T(i18n::S::kTodoDefaultList)), false, {}});
  if (!ShowInputDialog(owner, Wide(i18n::T(i18n::S::kTodoCreateList)), &fields)) return false;
  const std::string name = TrimAscii(Utf16ToUtf8(fields[0].value));
  if (name.empty()) {
    MessageBoxW(owner, Wide(i18n::T(i18n::S::kDlgNameEmpty)).c_str(),
                Wide(i18n::T(i18n::S::kDlgErrorTitle)).c_str(), MB_OK | MB_ICONWARNING);
    return false;
  }
  std::string created;
  const content::Result result = content_.CreateList(name, &created);
  if (!result.ok() && !result.save_failed()) {
    MessageBoxW(owner, Wide(i18n::F(i18n::S::kTodoCreateListFailed, result.message).c_str()).c_str(),
                Wide(i18n::T(i18n::S::kDlgErrorTitle)).c_str(), MB_OK | MB_ICONERROR);
    return false;
  }
  if (result.save_failed()) ShowContentSaveError(result);
  *list_id = created;
  NotifyContentChanged();
  return true;
}

bool App::OpenTarget(const std::string& target, std::string* error) {
  if (target.empty() || target.size() > 4096) {
    if (error) *error = "target is empty or too long";
    return false;
  }
  for (char c : target) {
    if (static_cast<unsigned char>(c) < 0x20) {
      if (error) *error = "target contains control characters";
      return false;
    }
  }
  const std::string lowered = ToLowerAscii(target);
  const size_t scheme = lowered.find("://");
  if (scheme != std::string::npos) {
    const std::string protocol = lowered.substr(0, scheme);
    if (protocol != "http" && protocol != "https" && protocol != "file") {
      if (error) *error = "unsupported URL scheme: " + protocol;
      return false;
    }
  } else if (lowered.rfind("javascript:", 0) == 0 || lowered.rfind("vbscript:", 0) == 0 ||
             lowered.rfind("data:", 0) == 0) {
    if (error) *error = "unsupported URL scheme";
    return false;
  }
  const std::wstring wide = Utf8ToUtf16(target);
  const HINSTANCE result =
      ShellExecuteW(nullptr, L"open", wide.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
  if (reinterpret_cast<INT_PTR>(result) <= 32) {
    if (error) *error = i18n::T(i18n::S::kCommonUnavailable);
    return false;
  }
  return true;
}

bool App::SetClipboardText(const std::string& text) {
  if (!OpenClipboard(message_window_)) return false;
  EmptyClipboard();
  const std::wstring wide = Utf8ToUtf16(text);
  const size_t bytes = (wide.size() + 1) * sizeof(wchar_t);
  HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes);
  bool ok = false;
  if (memory) {
    void* destination = GlobalLock(memory);
    if (destination) {
      std::memcpy(destination, wide.c_str(), bytes);
      GlobalUnlock(memory);
      if (SetClipboardData(CF_UNICODETEXT, memory)) {
        ok = true;
      } else {
        GlobalFree(memory);
      }
    } else {
      GlobalFree(memory);
    }
  }
  CloseClipboard();
  return ok;
}

bool App::HandleWidgetHostAction(window::WidgetWindow* window, const std::string& action,
                                 std::string* error, const config::Widget* child_context,
                                 const std::string& parent_id) {
  if (action == "game.expand" && window && !child_context) {
    return SetWidgetSpan(window->config().id, {4, 4}, error);
  }
  if (action.rfind("copy:", 0) == 0) {
    if (SetClipboardText(action.substr(5))) return true;
    if (error) *error = i18n::T(i18n::S::kCommonUnavailable);
    return false;
  }
  if (!window) return false;
  const config::Widget* current = child_context ? child_context
                                                : config_.FindWidget(window->config().id);
  if (!current) return false;
  const config::Widget* child_parent =
      child_context && !parent_id.empty() ? config_.FindWidget(parent_id) : nullptr;
  const widget::Settings settings(*current);
  const auto update_settings = [&](const std::function<void(cJSON*)>& mutate) {
    config::Widget updated = *current;
    json::Document document;
    std::string parse_error;
    if (!json::Document::Parse(updated.settings_json.empty() ? "{}" : updated.settings_json,
                               json::Limits{}, &document, &parse_error) ||
        !document.root() || !cJSON_IsObject(document.root())) {
      if (error) *error = parse_error;
      return false;
    }
    mutate(document.root());
    updated.settings_json = json::PrintUnformatted(document.root());
    if (child_parent) {
      config::Widget parent_copy = *child_parent;
      if (!widget::PersistContainerChild(&parent_copy, updated, error)) return false;
      std::string apply_error;
      if (!ApplyWidget(parent_copy, &apply_error)) {
        if (error) *error = apply_error;
        return false;
      }
      return true;
    }
    std::string apply_error;
    if (!ApplyWidget(updated, &apply_error)) {
      if (error) *error = apply_error;
      return false;
    }
    return true;
  };

  if (!action.empty() && action.rfind("ai.", 0) == 0) {
    return HandleAiAction(window, action, error);
  }
  if (action.rfind("open:", 0) == 0) {
    return OpenTarget(action.substr(5), error);
  }
  if (action == "links.manage") {
    OpenManagerWindow(0);
    if (management_) management_->FocusWidget(current->id);
    return true;
  }
  if (action == "conv.edit.from" || action == "conv.edit.to") {
    if (current->type != config::WidgetType::kConverter) return false;
    InputField value_field;
    const bool edit_source = action == "conv.edit.from";
    value_field.label = edit_source ? L"输入源单位数值" : L"输入目标单位数值";
    if (edit_source) {
      char number[64] = {};
      std::snprintf(number, sizeof(number), "%.10g", settings.GetNumber("value", 1.0,
                                                                        -1e9, 1e9));
      value_field.value = Utf8ToUtf16(number);
    }
    std::vector<InputField> fields{std::move(value_field)};
    if (!ShowInputDialog(window->hwnd(), L"单位换算", &fields)) return true;
    config::Widget updated = *current;
    const std::string state_action =
        std::string(edit_source ? "conv.set-input:" : "conv.set-output:") +
        Utf16ToUtf8(fields.front().value);
    if (!widget::ApplyStateAction(&updated, state_action, error)) return false;
    if (child_parent) {
      config::Widget parent = *child_parent;
      if (!widget::PersistContainerChild(&parent, updated, error)) return false;
      std::string apply_error;
      if (!ApplyWidget(parent, &apply_error)) {
        if (error) *error = apply_error;
        return false;
      }
      return true;
    }
    std::string apply_error;
    if (!ApplyWidget(updated, &apply_error)) {
      if (error) *error = apply_error;
      return false;
    }
    return true;
  }
  if (action == "search.open") {
    InputField query_field;
    query_field.label = L"搜索已登记的应用、文件和链接";
    query_field.value = L"";
    // ShowInputDialog接收调用者持有的表单，取回用户输入后只搜索此组件登记的入口。
    std::vector<InputField> query_fields{std::move(query_field)};
    if (!ShowInputDialog(window->hwnd(), L"搜索", &query_fields)) return true;
    const std::wstring query = query_fields.front().value;
    json::Document document;
    std::vector<std::pair<std::wstring, std::string>> matches;
    if (json::Document::Parse(current->settings_json.empty() ? "{}" : current->settings_json,
                              json::Limits{}, &document, nullptr) && document.root()) {
      const cJSON* items = cJSON_GetObjectItemCaseSensitive(document.root(), "items");
      if (items && cJSON_IsArray(items)) {
        const int count = std::min(cJSON_GetArraySize(items), 64);
        for (int i = 0; i < count; ++i) {
          const cJSON* item = cJSON_GetArrayItem(items, i);
          const cJSON* label = item ? cJSON_GetObjectItemCaseSensitive(item, "label") : nullptr;
          const cJSON* link = item ? cJSON_GetObjectItemCaseSensitive(item, "target") : nullptr;
          if (!cJSON_IsString(label) || !label->valuestring ||
              !cJSON_IsString(link) || !link->valuestring || !*link->valuestring) {
            continue;
          }
          const std::wstring wide_label = Utf8ToUtf16(label->valuestring);
          bool matched = query.empty();
          if (!matched && query.size() <= wide_label.size()) {
            for (size_t offset = 0; offset + query.size() <= wide_label.size(); ++offset) {
              if (CompareStringOrdinal(wide_label.data() + offset,
                                       static_cast<int>(query.size()), query.data(),
                                       static_cast<int>(query.size()), TRUE) == CSTR_EQUAL) {
                matched = true;
                break;
              }
            }
          }
          if (matched) {
            matches.emplace_back(wide_label, link->valuestring);
          }
        }
      }
    }
    if (matches.empty()) {
      MessageBoxW(window->hwnd(), L"没有匹配的已登记入口。请在组件设置中添加应用、文件或链接。",
                  L"搜索", MB_OK | MB_ICONINFORMATION);
      return true;
    }
    std::string target;
    if (matches.size() == 1) {
      target = matches.front().second;
    } else {
      InputField result_field;
      result_field.label = L"选择要打开的入口";
      for (const auto& match : matches) {
        result_field.choices.push_back(match.first + L" — " + Utf8ToUtf16(match.second));
      }
      result_field.value = result_field.choices.front();
      std::vector<InputField> result_fields{std::move(result_field)};
      if (!ShowInputDialog(window->hwnd(), L"搜索结果", &result_fields)) return true;
      const auto selected = std::find_if(matches.begin(), matches.end(), [&](const auto& match) {
        return (match.first + L" — " + Utf8ToUtf16(match.second)) ==
               result_fields.front().value;
      });
      if (selected == matches.end()) return false;
      target = selected->second;
    }
    return OpenTarget(target, error);
  }
  if (action.rfind("links.open:", 0) == 0) {
    const int index = std::atoi(action.c_str() + 11);
    json::Document document;
    std::string parse_error;
    if (!json::Document::Parse(current->settings_json, json::Limits{}, &document,
                               &parse_error)) {
      if (error) *error = parse_error;
      return false;
    }
    const cJSON* items = cJSON_GetObjectItemCaseSensitive(document.root(), "items");
    const cJSON* item = items && cJSON_IsArray(items) ? cJSON_GetArrayItem(items, index) : nullptr;
    const cJSON* url = item ? cJSON_GetObjectItemCaseSensitive(item, "url") : nullptr;
    if (!url || !cJSON_IsString(url) || !url->valuestring) {
      if (error) *error = i18n::T(i18n::S::kCommonUnavailable);
      return false;
    }
    return OpenTarget(url->valuestring, error);
  }
  if (action == "color.copy") {
    const std::string hex = settings.GetString("last_hex", "#000000", 16);
    if (!SetClipboardText(hex)) {
      if (error) *error = i18n::T(i18n::S::kCommonUnavailable);
      return false;
    }
    return true;
  }
  if (action == "glass.reset") {
    config::Widget updated = *current;
    if (!widget::ResetSettings(&updated)) return false;
    std::string apply_error;
    if (!ApplyWidget(updated, &apply_error)) {
      if (error) *error = apply_error;
      return false;
    }
    return true;
  }
  if (action == "glass.mode") {
    return update_settings([](cJSON* root) {
      const cJSON* mode = cJSON_GetObjectItemCaseSensitive(root, "mode");
      const bool plain = mode && cJSON_IsString(mode) && mode->valuestring &&
                         std::string(mode->valuestring) == "plain";
      cJSON_DeleteItemFromObjectCaseSensitive(root, "mode");
      cJSON_AddStringToObject(root, "mode", plain ? "glass" : "plain");
    });
  }
  if (action == "slideshow.next" || action == "slideshow.prev") {
    const bool forward = action == "slideshow.next";
    return update_settings([forward](cJSON* root) {
      const cJSON* index = cJSON_GetObjectItemCaseSensitive(root, "index");
      int value = index && cJSON_IsNumber(index) ? static_cast<int>(index->valuedouble) : 0;
      value = std::max(0, value + (forward ? 1 : -1));
      cJSON_DeleteItemFromObjectCaseSensitive(root, "index");
      cJSON_AddNumberToObject(root, "index", value);
    });
  }
  // 媒体控制、AI 与文件夹打开由各自服务处理；未接入时静默忽略而不是伪造成功。
  if (HandleSystemAction(window, action, error, child_context)) return true;
  return false;
}

void App::RefreshSystemServices() {
  if (!audio_service_ && !media_service_ && !folder_service_ && !clipboard_service_) return;
  std::vector<config::Widget> active_widgets;
  const auto now = NowUnixMs();
  bool watch_media = false;
  for (auto& widget : config_.widgets) {
    if (widget.placement != "placed" || !widget.enabled) continue;
    if (widget.type == config::WidgetType::kSmartStack && media_service_) {
      json::Document doc;
      bool subscribed = false;
      if (json::Document::Parse(widget.settings_json, json::Limits{}, &doc, nullptr)) {
        const cJSON* items = cJSON_GetObjectItemCaseSensitive(doc.root(), "children");
        const cJSON* item = nullptr;
        cJSON_ArrayForEach(item, items) {
          const auto* type = cJSON_GetObjectItemCaseSensitive(item, "type");
          if (cJSON_IsString(type) && std::string_view(type->valuestring) == "media")
            subscribed = true;
        }
      }
      watch_media |= subscribed;
      const auto playback = media_service_->Snapshot();
      const bool playing = subscribed && playback && playback->has_session && playback->playing;
      if (widget.stack_media_playing != playing) {
        widget.stack_media_playing = playing;
        if (auto* card = FindWindowById(widget.id)) card->RequestRender(0);
      }
    }
    active_widgets.push_back(widget);
    auto children = widget::VisibleContainerChildren(widget, now);
    for (auto& child : children) {
      if (child.type == config::WidgetType::kWeather) RequestWeatherFor(child, false);
      active_widgets.push_back(std::move(child));
    }
  }
  bool desktop_controls_needed = false;
  bool audio_needed = false;
  bool media_needed = watch_media;
  bool history_needed = false;
  bool clipboard_enabled = false;
  std::vector<std::string> folder_paths;
  for (const config::Widget& widget : active_widgets) {
    const widget::Settings settings(widget);
    switch (widget.type) {
      case config::WidgetType::kControlCenter:
        desktop_controls_needed = desktop_controls_needed ||
            (widget.span_columns >= 4 && !settings.GetBool("hide_desktop_icons", false));
        audio_needed = true;
        media_needed = true;
        break;
      case config::WidgetType::kToggle:
        audio_needed = true;
        break;
      case config::WidgetType::kMedia:
        history_needed |= widget.span_rows >= 4;
        media_needed = true;
        break;
      case config::WidgetType::kClipboard:
        clipboard_enabled = clipboard_enabled || settings.GetBool("enabled", false);
        break;
      case config::WidgetType::kFolder: {
        const std::string path = settings.GetString("path", "", 1024);
        if (!path.empty()) folder_paths.push_back(path);
        break;
      }
      case config::WidgetType::kSlideshow: {
        const std::string path = settings.GetString("directory", "", 1024);
        if (!path.empty()) folder_paths.push_back(path);
        break;
      }
      default:
        break;
    }
  }
  desktop_icons_visible_ = desktop_controls_needed ? desktop_layer_.IconsVisible() : std::nullopt;
  if (image_cache_) {
    const auto is_image = [](const std::string& name) {
      std::string lower = name;
      for (char& c : lower) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
      }
      return lower.size() > 4 &&
             (lower.rfind(".png") == lower.size() - 4 ||
              lower.rfind(".jpg") == lower.size() - 4 ||
              lower.rfind(".jpeg") == lower.size() - 5 ||
              lower.rfind(".bmp") == lower.size() - 4 ||
              lower.rfind(".gif") == lower.size() - 4 ||
              lower.rfind(".webp") == lower.size() - 5);
    };
    for (const config::Widget& widget : active_widgets) {
      const widget::Settings settings(widget);
      if (widget.type == config::WidgetType::kSlideshow && folder_service_) {
        const auto snapshot = folder_service_->Snapshot(
            settings.GetString("directory", "", 1024));
        if (snapshot) {
          std::vector<std::string> images;
          for (const system::FolderEntry& entry : snapshot->entries) {
            if (!entry.directory && is_image(entry.name)) images.push_back(entry.path);
          }
          if (!images.empty()) {
            image_cache_->Request(images[widget::SlideIndex(
                settings, widget.alternate_style ? now : 0, images.size())]);
          }
        }
      } else if (widget.type == config::WidgetType::kMedia && media_service_) {
        const auto media = media_service_->Snapshot();
        if (media && !media->cover_path.empty()) image_cache_->Request(media->cover_path);
      }
    }
  }
  if (audio_service_ && audio_needed) audio_service_->Refresh();
  if (!history_needed) recent_tracks_.clear();
  if (media_service_) {
    media_service_->SetActive(media_needed);
    const auto media = media_service_->Snapshot();
    if (history_needed && media && media->has_session && media->playing && !media->title.empty()) {
      const auto name =
          media->title + (media->artist.empty() ? std::string() : " · " + media->artist);
      if (recent_tracks_.empty() || recent_tracks_.front() != name) {
        std::erase(recent_tracks_, name);
        recent_tracks_.insert(recent_tracks_.begin(), name);
        if (recent_tracks_.size() > 4) recent_tracks_.resize(4);
      }
    }
  }
  if (clipboard_service_) clipboard_service_->SetEnabled(clipboard_enabled, nullptr);
  if (folder_service_) {
    std::string key;
    for (const std::string& path : folder_paths) {
      key += path;
      key += '\n';
    }
    if (key != folder_request_key_) {
      folder_request_key_ = key;
      for (const std::string& path : folder_paths) folder_service_->Request(path, false);
    }
  }
}

bool App::PickFolder(HWND owner, std::string* selected) {
  if (!selected) return false;
  Microsoft::WRL::ComPtr<IFileDialog> dialog;
  if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                              IID_PPV_ARGS(&dialog))) ||
      !dialog) {
    return false;
  }
  DWORD options = 0;
  if (SUCCEEDED(dialog->GetOptions(&options))) {
    dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
  }
  if (FAILED(dialog->Show(owner))) return false;
  Microsoft::WRL::ComPtr<IShellItem> item;
  if (FAILED(dialog->GetResult(&item)) || !item) return false;
  PWSTR path = nullptr;
  if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)) || !path) return false;
  *selected = Utf16ToUtf8(path);
  CoTaskMemFree(path);
  return true;
}

bool App::HandleSystemAction(window::WidgetWindow* window, const std::string& action,
                             std::string* error, const config::Widget* child) {
  if (!window) return false;
  const config::Widget* parent = config_.FindWidget(window->config().id);
  const config::Widget* current = child ? child : parent;
  if (!current) return false;
  const auto persist = [&](const std::function<void(cJSON*)>& mutate) {
    config::Widget updated = *current;
    json::Document document;
    std::string parse_error;
    if (!json::Document::Parse(updated.settings_json.empty() ? "{}" : updated.settings_json,
                               json::Limits{}, &document, &parse_error) ||
        !document.root() || !cJSON_IsObject(document.root())) {
      if (error) *error = parse_error;
      return false;
    }
    mutate(document.root());
    updated.settings_json = json::PrintUnformatted(document.root());
    std::string apply_error;
    if (child && parent) {
      config::Widget updated_parent = *parent;
      if (!widget::PersistContainerChild(&updated_parent, updated, error)) return false;
      return ApplyWidget(updated_parent, error);
    }
    if (!ApplyWidget(updated, &apply_error)) {
      if (error) *error = apply_error;
      return false;
    }
    return true;
  };
  if (current->type == config::WidgetType::kControlCenter &&
      (action.starts_with("control.volume:") || action.starts_with("brightness.set:"))) {
    const auto digits = action.substr(action.find(':') + 1);
    if (digits.empty() || digits.size() > 3 ||
        digits.find_first_not_of("0123456789") != std::string::npos)
      return false;
    const int level = std::stoi(digits);
    if (level > 100) return false;
    const bool ok =
        action.starts_with("control.")
            ? audio_service_ && audio_service_->SetVolume(static_cast<float>(level) / 100.0f, error)
            : brightness_service_ && brightness_service_->supported() &&
                  brightness_service_->SetPercent(level, error);
    if (ok) RefreshScenes(true);
    return ok;
  }
  if (action == "control.mute") {
    if (!audio_service_) {
      if (error) *error = i18n::T(i18n::S::kToggleUnsupported);
      return false;
    }
    if (!audio_service_->ToggleMute(error)) return false;
    RefreshScenes(true);
    return true;
  }
  if (action == "control.volume_up" || action == "control.volume_down") {
    if (!audio_service_) return false;
    const auto snapshot = audio_service_->Snapshot();
    const float delta = action == "control.volume_up" ? 0.05f : -0.05f;
    if (!audio_service_->SetVolume(std::clamp(snapshot->volume + delta, 0.0f, 1.0f), error)) {
      return false;
    }
    RefreshScenes(true);
    return true;
  }
  if (action == "control.settings") return OpenTarget("ms-settings:", error);
  if (action == "control.wifi") return OpenTarget("ms-settings:network-wifi", error);
  if (action == "control.bluetooth") return OpenTarget("ms-settings:bluetooth", error);
  if (action == "control.display") return OpenTarget("ms-settings:display", error);
  if (action == "control.sound") return OpenTarget("ms-settings:sound", error);
  if (action == "control.mic") return OpenTarget("ms-settings:sound-defaultinputproperties", error);
  if (action == "control.desktop_icons") {
    if (!desktop_layer_.ToggleIcons()) {
      if (error) *error = i18n::T(i18n::S::kCommonUnavailable);
      return false;
    }
    desktop_icons_visible_ = desktop_layer_.IconsVisible();
    RefreshScenes(true);
    return true;
  }
  if (action == "control.theme") {
    const bool light = WidgetUsesLightTheme();
    const std::string old_theme = settings_.ui_theme;
    settings_.ui_theme = light ? "dark" : "light";
    if (!SaveSettings(error)) {
      settings_.ui_theme = old_theme;
      return false;
    }
    NotifySettingsChanged();
    return true;
  }
  if (action == "brightness.up" || action == "brightness.down") {
    if (!brightness_service_ || !brightness_service_->supported()) return false;
    const int delta = action == "brightness.up" ? 10 : -10;
    if (!brightness_service_->Adjust(delta, error)) return false;
    RefreshScenes(true);
    return true;
  }
  if (action.rfind("toggle.flip:", 0) == 0) {
    const std::string kind = action.substr(12);
    if (kind == "wifi") return OpenTarget("ms-settings:network-wifi", error);
    if (kind == "bluetooth") return OpenTarget("ms-settings:bluetooth", error);
    bool ok = false;
    if ((kind == "mute" || kind == "volume") && audio_service_) {
      ok = audio_service_->ToggleMute(error);
    } else if (kind == "brightness" && brightness_service_ && brightness_service_->supported()) {
      const auto snapshot = brightness_service_->Snapshot();
      if (snapshot && snapshot->valid) {
        ok = brightness_service_->SetPercent(snapshot->percent > 50 ? 50 : 100, error);
      }
    }
    if (!ok && error && error->empty()) *error = i18n::T(i18n::S::kToggleUnsupported);
    if (ok) RefreshScenes(true);
    return ok;
  }
  if (action.rfind("media.", 0) == 0) {
    if (!media_service_) return false;
    if (action == "media.playpause") {
      media_service_->TogglePlayPause();
    } else if (action == "media.next") {
      media_service_->Next();
    } else if (action == "media.previous") {
      media_service_->Previous();
    } else if (action.rfind("media.seek:", 0) == 0) {
      media_service_->Seek(std::atof(action.c_str() + 11));
    } else {
      return false;
    }
    return true;
  }
  if (action == "clipboard.enable") {
    if (!clipboard_service_) return false;
    const widget::Settings settings(*current);
    const bool enabled = !settings.GetBool("enabled", false);
    if (!clipboard_service_->SetEnabled(enabled, error)) return false;
    const bool persisted = persist([&](cJSON* root) {
      cJSON_DeleteItemFromObjectCaseSensitive(root, "enabled");
      cJSON_AddBoolToObject(root, "enabled", enabled);
    });
    RefreshScenes(true);
    return persisted;
  }
  if (action == "clipboard.clear") {
    if (!clipboard_service_) return false;
    clipboard_service_->Clear();
    RefreshScenes(true);
    return true;
  }
  if (action.rfind("clipboard.copy:", 0) == 0) {
    if (!clipboard_service_) return false;
    const auto snapshot = clipboard_service_->Snapshot();
    if (!snapshot) return false;
    const std::string prefix = "clipboard.copy:" + std::to_string(snapshot->generation) + ":";
    if (!StartsWith(action, prefix)) {
      window->RequestRender(0);
      return false;
    }
    const int index = std::atoi(action.c_str() + prefix.size());
    if (index < 0 || index >= static_cast<int>(snapshot->items.size())) return false;
    return SetClipboardText(snapshot->items[static_cast<size_t>(index)]);
  }
  if (action == "folder.refresh") {
    if (!folder_service_) return false;
    const widget::Settings settings(*current);
    const std::string path = settings.GetString("path", "", 1024);
    if (path.empty()) return false;
    folder_service_->Request(path, true);
    return true;
  }
  if (action == "folder.up") {
    if (!folder_service_) return false;
    const widget::Settings settings(*current);
    const std::string path = settings.GetString("path", "", 1024);
    const std::string upper_path = system::FolderService::Parent(path);
    if (upper_path.empty() || upper_path == path) return false;
    const bool persisted = persist([&](cJSON* root) {
      cJSON_DeleteItemFromObjectCaseSensitive(root, "path");
      cJSON_AddStringToObject(root, "path", upper_path.c_str());
      cJSON_DeleteItemFromObjectCaseSensitive(root, "page");
      cJSON_AddNumberToObject(root, "page", 0);
    });
    RefreshSystemServices();
    return persisted;
  }
  if (action.rfind("folder.open:", 0) == 0) {
    if (!folder_service_) return false;
    const widget::Settings settings(*current);
    const std::string path = settings.GetString("path", "", 1024);
    const auto snapshot = folder_service_->Snapshot(path);
    if (!snapshot || snapshot->loading || !snapshot->error.empty()) return false;
    const std::string prefix = "folder.open:" + std::to_string(snapshot->generation) + ":";
    if (!StartsWith(action, prefix)) {
      window->RequestRender(0);
      return false;
    }
    const int index = std::atoi(action.c_str() + prefix.size());
    if (index < 0 || index >= static_cast<int>(snapshot->entries.size())) {
      return false;
    }
    return OpenTarget(snapshot->entries[static_cast<size_t>(index)].path, error);
  }
  if (action == "folder.choose" || action == "slideshow.choose") {
    std::string selected;
    if (!PickFolder(window->hwnd(), &selected) || selected.empty()) return true;
    const char* key = action == "folder.choose" ? "path" : "directory";
    const bool persisted = persist([&](cJSON* root) {
      cJSON_DeleteItemFromObjectCaseSensitive(root, key);
      cJSON_AddStringToObject(root, key, selected.c_str());
    });
    if (persisted && folder_service_) folder_service_->Request(selected, false);
    return persisted;
  }
  if (action == "translate.settings") {
    OpenManagerWindow(4);
    return true;
  }
  if (action == "translate.open") {
    OpenManagerWindow(0);
    if (management_) management_->FocusWidget(current->id);
    return true;
  }
  if (action == "translate.stop") {
    if (ai_service_) {
      const widget::Settings settings(*current);
      const std::string conversation_id = settings.GetString("conversation", "", 64);
      if (!conversation_id.empty()) ai_service_->StopConversation(conversation_id);
    }
    return true;
  }
  if (action == "translate.send") {
    if (!ai_service_) return false;
    const widget::Settings settings(*current);
    const std::string input = settings.GetString("input", "", 2048);
    if (input.empty()) {
      if (error) *error = i18n::T(i18n::S::kTranslateInput);
      return false;
    }
    const ai::Config& config = ai_service_->Config().config();
    if (config.connections.empty()) {
      OpenManagerWindow(4);
      if (error) *error = i18n::T(i18n::S::kAiNotConfigured);
      return false;
    }
    std::string connection_id = settings.GetString("connection", "", 64);
    bool valid = false;
    for (const ai::Connection& connection : config.connections) {
      if (connection.id == connection_id) valid = true;
    }
    if (!valid) connection_id = config.default_connection;
    if (connection_id.empty()) connection_id = config.connections.front().id;
    std::string conversation_id = settings.GetString("conversation", "", 64);
    if (conversation_id.empty() || !ai_service_->FindConversation(conversation_id)) {
      conversation_id = ai_service_->NewConversation(connection_id);
    }
    const bool persisted = persist([&](cJSON* root) {
      cJSON_DeleteItemFromObjectCaseSensitive(root, "conversation");
      cJSON_AddStringToObject(root, "conversation", conversation_id.c_str());
      cJSON_DeleteItemFromObjectCaseSensitive(root, "connection");
      cJSON_AddStringToObject(root, "connection", connection_id.c_str());
    });
    if (!persisted) return false;
    const std::string language = settings.GetString("target", "中文", 24);
    const std::string prompt =
        "Translate the following text into " + language +
        ". Return only the translation, without commentary.\n\n" + input;
    if (!ai_service_->Send(conversation_id, prompt, error)) return false;
    RefreshAiViews();
    return true;
  }
  if (action == "color.pick") {    if (color_picker_ && color_picker_->valid()) return true;
    color_picker_widget_ = current->id;
    color_picker_ = std::make_unique<ColorPickerWindow>();
    const std::string widget_id = current->id;
    const bool shown = color_picker_->Show(instance_, message_window_, [this, widget_id](uint32_t rgb) {
      color_picker_widget_.clear();
      const config::Widget* widget = config_.FindWidget(widget_id);
      if (!widget) return;
      config::Widget updated = *widget;
      json::Document document;
      if (!json::Document::Parse(updated.settings_json.empty() ? "{}" : updated.settings_json,
                                 json::Limits{}, &document, nullptr) ||
          !document.root() || !cJSON_IsObject(document.root())) {
        return;
      }
      char hex[16] = {};
      std::snprintf(hex, sizeof(hex), "#%02X%02X%02X", (rgb >> 16) & 0xFF,
                    (rgb >> 8) & 0xFF, rgb & 0xFF);
      cJSON_DeleteItemFromObjectCaseSensitive(document.root(), "last_hex");
      cJSON_AddStringToObject(document.root(), "last_hex", hex);
      cJSON_DeleteItemFromObjectCaseSensitive(document.root(), "last_rgb");
      cJSON_AddNumberToObject(document.root(), "last_rgb", static_cast<double>(rgb));
      updated.settings_json = json::PrintUnformatted(document.root());
      std::string apply_error;
      if (!ApplyWidget(updated, &apply_error)) {
        LogWarn("color.apply_failed", {{"error", apply_error}});
      }
      RefreshScenes(true);
    });
    if (!shown) color_picker_.reset();
    return shown;
  }
  return false;
}

bool App::AddTaskForDate(HWND owner, const std::string& date,
                         const std::string& preferred_list_id,
                         std::string* chosen_list_id) {
  if (content_.lists().empty()) {
    std::string created;
    if (!PromptCreateList(owner, &created)) return false;
  }
  std::vector<InputField> fields;
  fields.push_back({Wide(i18n::T(i18n::S::kTodoTaskTitle)), L"", false, {}});
  fields.push_back({Wide(i18n::T(i18n::S::kTodoDueDate)), Utf8ToUtf16(date), false, {}});
  std::vector<std::wstring> list_names;
  std::wstring preferred_name;
  for (const auto& list : content_.lists()) {
    list_names.push_back(Utf8ToUtf16(list.name));
    if (list.id == preferred_list_id) preferred_name = Utf8ToUtf16(list.name);
  }
  if (preferred_name.empty()) preferred_name = list_names.front();
  fields.push_back({Wide(i18n::T(i18n::S::kPropTodoList)), preferred_name, false, list_names});
  if (!ShowInputDialog(owner, Wide(i18n::T(i18n::S::kDlgNewTaskTitle)), &fields)) return false;
  const std::string title = Utf16ToUtf8(fields[0].value);
  const std::string due = TrimAscii(Utf16ToUtf8(fields[1].value));
  if (title.empty()) {
    MessageBoxW(owner, Wide(i18n::T(i18n::S::kDlgNameEmpty)).c_str(),
                Wide(i18n::T(i18n::S::kDlgErrorTitle)).c_str(), MB_OK | MB_ICONWARNING);
    return false;
  }
  if (!due.empty()) {
    calendar::Date parsed;
    if (!calendar::ParseDate(due, &parsed)) {
      MessageBoxW(owner, Wide(i18n::T(i18n::S::kDlgInvalidDate)).c_str(),
                  Wide(i18n::T(i18n::S::kDlgErrorTitle)).c_str(), MB_OK | MB_ICONWARNING);
      return false;
    }
  }
  std::string list_id = content_.DefaultListId();
  const std::wstring chosen = fields[2].value;
  for (const auto& list : content_.lists()) {
    if (Utf8ToUtf16(list.name) == chosen) {
      list_id = list.id;
      break;
    }
  }
  std::string task_id;
  const content::Result result = content_.CreateTask(list_id, title, due, &task_id);
  if (!result.ok() && !result.save_failed()) {
    ShowContentSaveError(result);
    return false;
  }
  if (result.save_failed()) ShowContentSaveError(result);
  if (chosen_list_id) *chosen_list_id = list_id;
  NotifyContentChanged();
  return true;
}

bool App::AddTaskForList(HWND owner, const std::string& list_id,
                         const std::string& widget_id) {
  std::string target_list = list_id;
  const bool target_valid = !target_list.empty() && content_.FindList(target_list) != nullptr;
  std::vector<InputField> fields;
  fields.push_back({Wide(i18n::T(i18n::S::kTodoTaskTitle)), L"", false, {}});
  fields.push_back({Wide(i18n::T(i18n::S::kTodoDueDate)), L"", false, {}});
  std::wstring chosen_list_name;
  const bool choose_list = !target_valid && !content_.lists().empty();
  if (!target_valid) {
    if (content_.lists().empty()) {
      if (!PromptCreateList(owner, &target_list)) return false;
    } else {
      std::vector<std::wstring> names;
      for (const auto& list : content_.lists()) names.push_back(Utf8ToUtf16(list.name));
      names.push_back(Wide(i18n::T(i18n::S::kTodoCreateNewList)));
      fields.push_back({Wide(i18n::T(i18n::S::kPropTodoList)), names.front(), false, names});
    }
  }
  if (!ShowInputDialog(owner, Wide(i18n::T(i18n::S::kDlgNewTaskTitle)), &fields)) return false;
  const std::string title = Utf16ToUtf8(fields[0].value);
  const std::string due = TrimAscii(Utf16ToUtf8(fields[1].value));
  if (title.empty()) {
    MessageBoxW(owner, Wide(i18n::T(i18n::S::kDlgNameEmpty)).c_str(),
                Wide(i18n::T(i18n::S::kDlgErrorTitle)).c_str(), MB_OK | MB_ICONWARNING);
    return false;
  }
  if (!due.empty()) {
    calendar::Date parsed;
    if (!calendar::ParseDate(due, &parsed)) {
      MessageBoxW(owner, Wide(i18n::T(i18n::S::kDlgInvalidDate)).c_str(),
                  Wide(i18n::T(i18n::S::kDlgErrorTitle)).c_str(), MB_OK | MB_ICONWARNING);
      return false;
    }
  }
  if (choose_list) {
    chosen_list_name = fields[2].value;
    if (chosen_list_name == Wide(i18n::T(i18n::S::kTodoCreateNewList))) {
      if (!PromptCreateList(owner, &target_list)) return false;
    } else {
      for (const auto& list : content_.lists()) {
        if (Utf8ToUtf16(list.name) == chosen_list_name) {
          target_list = list.id;
          break;
        }
      }
    }
  }
  if (target_list.empty() || !content_.FindList(target_list)) {
    MessageBoxW(owner, Wide(i18n::T(i18n::S::kTodoNoLists)).c_str(),
                Wide(i18n::T(i18n::S::kDlgInfoTitle)).c_str(), MB_OK | MB_ICONINFORMATION);
    return false;
  }
  std::string task_id;
  content::Result result = content_.CreateTask(target_list, title, due, &task_id);
  if (!result.ok() && !result.save_failed()) {
    ShowContentSaveError(result);
    return false;
  }
  if (result.save_failed()) ShowContentSaveError(result);
  if (!widget_id.empty()) {
    const config::Widget* widget = config_.FindWidget(widget_id);
    if (widget && widget->type == config::WidgetType::kTodo &&
        widget->list_id != target_list) {
      config::Widget updated = *widget;
      updated.list_id = target_list;
      std::string error;
      if (!ApplyWidget(updated, &error)) LogWarn("todo.bind_failed", {{"error", error}});
    }
  }
  NotifyContentChanged();
  return true;
}

void App::ShowContentSaveError(const content::Result& result) {
  if (result.ok()) return;
  const std::string message =
      i18n::F(i18n::S::kErrSaveContent, result.message.empty() ? "write failed" : result.message);
  MessageBoxW(nullptr, Wide(message.c_str()).c_str(),
              Wide(i18n::T(i18n::S::kDlgErrorTitle)).c_str(), MB_OK | MB_ICONWARNING);
  if (management_) management_->OnContentChanged();
}

void App::ShowTrayMenu(POINT point) {
  using i18n::S;
  const auto L = [](S id) { return Utf8ToUtf16(std::string(i18n::T(id))); };
  std::vector<ui::MenuItem> add_items;
  const struct {
    S label;
    config::WidgetType type;
  } types[] = {
      {S::kTypeNote, config::WidgetType::kNote},
      {S::kTypeTodo, config::WidgetType::kTodo},
      {S::kTypeCalendar, config::WidgetType::kCalendar},
      {S::kTypeClock, config::WidgetType::kClock},
      {S::kTypeData, config::WidgetType::kData},
      {S::kTypeCountdown, config::WidgetType::kCountdown},
      {S::kTypePomodoro, config::WidgetType::kPomodoro},
      {S::kTypeQuickLaunch, config::WidgetType::kQuickLaunch},
  };
  for (size_t i = 0; i < sizeof(types) / sizeof(types[0]); ++i) {
    ui::MenuItem item;
    item.label = L(types[i].label);
    item.command = kMenuAddWidgetBase + static_cast<int>(i);
    add_items.push_back(std::move(item));
  }
  std::vector<ui::MenuItem> items;
  items.push_back({L(S::kTrayOpenManager), L"", static_cast<int>(TrayCommand::kOpenManager)});
  items.push_back({L(S::kCalWindowTitle), L"", 5101});
  items.push_back({L(S::kTodoWindowTitle), L"", 5102});
  items.push_back({L(S::kNotesWindowTitle), L"", 5103});
  items.push_back({i18n::CurrentLocale() == i18n::Locale::kZhCN ? L"快速记录" : L"Quick note", L"", 5105});
  items.push_back({L(S::kClockWindowTitle), L"", 5104});
  ui::MenuItem add;
  add.label = L(S::kMenuAddWidget);
  add.submenu = std::move(add_items);
  items.push_back(std::move(add));
  items.push_back({edit_mode_ ? L(S::kTrayExitEditMode) : L(S::kTrayEditMode), L"",
                   static_cast<int>(TrayCommand::kToggleEditMode)});
  items.push_back({L(S::kMenuGlobalVisibility), L"", 0, false, false, false,
                   {{L(S::kMenuShowAllWidgets), L"",
                     static_cast<int>(TrayCommand::kShowAll)},
                    {L(S::kMenuHideAllWidgets), L"",
                     static_cast<int>(TrayCommand::kHideAll)}}});
  items.push_back({L(S::kTrayFindOffscreen), L"",
                   static_cast<int>(TrayCommand::kFindOffscreen)});
  items.push_back({L"", L"", 0, false, false, true, {}});
  items.push_back({L(S::kMenuReloadConfig), L"",
                   static_cast<int>(TrayCommand::kReloadConfig)});
  items.push_back({L(S::kMenuResetPlugins), L"",
                   static_cast<int>(TrayCommand::kResetPlugins)});
  items.push_back({L(S::kMenuDiagnostics), L"", 0, false, false, false,
                   {{L(S::kTrayOpenConfig), L"",
                     static_cast<int>(TrayCommand::kOpenConfig)},
                    {L(S::kTrayCopyDiagnostics), L"",
                     static_cast<int>(TrayCommand::kCopyDiagnostics)},
                    {L(S::kMenuAboutDiagnostics), L"",
                     static_cast<int>(TrayCommand::kAbout)}}});
  items.push_back({L"", L"", 0, false, false, true, {}});
  items.push_back({L(S::kTrayExit), L"", static_cast<int>(TrayCommand::kExit)});
  ui::PopupMenu menu;
  const int command = menu.Show(message_window_, point, std::move(items),
                                settings_.ui_theme == "dark" ||
                                    (settings_.ui_theme.empty() && config_.theme.id != "light"));
  if (command == 0) return;
  if (command == 5105) {
    OpenWorkspace(3);
    if (notes_window_ && notes_window_->hwnd()) notes_window_->NewNote();
    return;
  }
  if (command >= 5101 && command <= 5104) return OpenWorkspace(command - 5100);
  if (command >= kMenuAddWidgetBase &&
      command < kMenuAddWidgetBase + static_cast<int>(sizeof(types) / sizeof(types[0]))) {
    std::string error;
    if (!AddWidget(types[command - kMenuAddWidgetBase].type, &error)) {
      MessageBoxW(nullptr, Wide(error.c_str()).c_str(),
                  Wide(i18n::T(i18n::S::kDlgErrorTitle)).c_str(), MB_OK | MB_ICONWARNING);
    }
    return;
  }
  OnTrayCommand(command);
}

void App::OpenManagerForWidget(const std::string& widget_id) {
  OpenManagerWindow(0);
  if (management_) management_->FocusWidget(widget_id);
}

void App::ShowWidgetContextMenu(HWND owner, const std::string widget_id, POINT point) {
  using i18n::S;
  const auto L = [](S id) { return Utf8ToUtf16(std::string(i18n::T(id))); };
  const config::Widget* widget = config_.FindWidget(widget_id);
  if (!widget) return;
  std::vector<ui::MenuItem> items;
  // 能力决定菜单：便签和待办有“编辑内容”，所有组件都有“组件设置”，
  // 两者使用独立 command ID，绝不共用或跳到无关页面。
  if (widget->type == config::WidgetType::kNote ||
      widget->type == config::WidgetType::kTodo) {
    items.push_back({L(S::kMenuEditContent), L"", kMenuWidgetEditContent});
  }
  using Type = config::WidgetType;
  if (widget->type == Type::kCalendar || widget->type == Type::kSchedule || widget->type == Type::kDate)
    items.push_back({L(S::kCalWindowTitle), L"", 5101});
  if (widget->type == Type::kClock || widget->type == Type::kStopwatch || widget->type == Type::kPomodoro)
    items.push_back({L(S::kClockWindowTitle), L"", 5104});
  constexpr const char* views[] = {"auto", "current", "hourly", "daily", "rain"};
  if (widget->type == config::WidgetType::kWeather) {
    const bool en = i18n::CurrentLocale() == i18n::Locale::kEnUS;
    std::vector<ui::MenuItem> summary;
    const auto current=weather_provider_?weather_provider_->Get(data::WeatherProvider::MakeKey(
        widget->weather_latitude,widget->weather_longitude,widget->weather_unit)):nullptr;
    if (current && (current->status==data::WeatherStatus::kReady || current->status==data::WeatherStatus::kStale)) {
      std::wstring line=Utf8ToUtf16(widget->weather_location)+L"  "+
          std::to_wstring(std::lround(current->temperature))+L"°  "+
          Utf8ToUtf16(data::WeatherProvider::CodeText(current->code,!en));
      if (current->status==data::WeatherStatus::kStale) line+=en?L" (Cached)":L"（缓存）";
      summary.push_back({line,L"",0,true});
      if (!current->daily.empty() && current->daily.front().slot==0)
        summary.push_back({(en?L"High ":L"最高 ")+std::to_wstring(std::lround(current->daily_maximum))+
            (en?L"°   Low ":L"°   最低 ")+std::to_wstring(std::lround(current->daily_minimum))+L"°",L"",0,true});
    } else summary.push_back({en?L"No forecast":L"暂无预报",L"",0,true});
    summary.push_back({en?L"Open weather":L"打开天气",L"",6145});
    items.push_back({en?L"Weather summary":L"天气摘要",L"",0,false,false,false,std::move(summary)});
    constexpr const wchar_t* zh_names[] = {L"自动", L"实况", L"逐小时", L"多日预报", L"降水与风速"};
    constexpr const wchar_t* en_names[] = {L"Automatic", L"Current", L"Hourly", L"Daily", L"Rain and wind"};
    std::vector<ui::MenuItem> choices;
    for (int i = 0; i < 5; ++i)
      choices.push_back({en ? en_names[i] : zh_names[i], L"", 6140 + i, false, widget->weather_view == views[i]});
    items.push_back({en ? L"Weather view" : L"天气样式", L"", 0, false, false, false, std::move(choices)});
    items.push_back({L(S::kWeatherRefresh), L"", kRefreshForecast});
  }
  items.push_back({L(S::kMenuEditSettings), L"", kMenuWidgetSettings});
  constexpr const char* modes[] = {"follow", "auto", "glass", "tinted", "solid", "plain"};
  const bool en_material = i18n::CurrentLocale() == i18n::Locale::kEnUS;
  constexpr const wchar_t* en_labels[] = {L"Follow global", L"Automatic", L"Liquid glass", L"Tinted glass", L"Solid", L"Gaussian blur"};
  constexpr const wchar_t* zh_labels[] = {L"\u8ddf\u968f\u5168\u5c40", L"\u81ea\u52a8", L"\u6db2\u6001\u73bb\u7483", L"\u4e3b\u9898\u73bb\u7483", L"\u5b9e\u8272", L"\u9ad8\u65af\u6a21\u7cca"};
  if (widget->panel)
    items.push_back({en_material ? L"Glass when desktop is inactive" : L"桌面失焦时使用单色玻璃", L"", 6097, false, widget->focus_glass});
  std::vector<ui::MenuItem> materials;
  for (int i = 0; i < 6; ++i)
    materials.push_back({en_material ? en_labels[i] : zh_labels[i], L"", 6090 + i, false, widget->material == modes[i]});
  if (widget->panel && !config::UsesNativeSurface(widget->type) &&
      widget->type != config::WidgetType::kGlass)
    items.push_back({en_material ? L"Background" : L"\u80cc\u666f\u6750\u8d28", L"", 0, false, false, false, std::move(materials)});
  if (widget->type == config::WidgetType::kNote)
    items.push_back({en_material ? L"Recent notes" : L"\u6700\u8fd1\u4fbf\u7b7e", L"", 6096, false, widget->recent_notes});
  std::vector<ui::MenuItem> sizes;
  for (size_t index = 0; index < layout::kSpans.size(); ++index) {
    const layout::Span& span = layout::kSpans[index];
    if (!widget::Supports(widget->type, span)) continue;
    sizes.push_back({std::to_wstring(span.columns) + L" × " +
                         std::to_wstring(span.rows),
                     L"", kMenuWidgetSizeBase + static_cast<int>(index), false,
                     widget->span_columns == span.columns &&
                         widget->span_rows == span.rows});
  }
  if (!sizes.empty()) {
    items.insert(items.end(), sizes.begin(), sizes.end());
  }
  items.push_back({L"", L"", 0, false, false, true, {}});
  items.push_back({L(S::kMenuLockPosition), L"", kMenuWidgetLock, false,
                   !widget->draggable});
  std::vector<ui::MenuItem> monitors;
  monitors.push_back({L(S::kCommonPrimaryMonitor), L"", kMenuWidgetMonitorBase, false,
                      widget->monitor.empty() || widget->monitor == "primary"});
  const auto monitor_list = window::EnumerateMonitors();
  for (size_t i = 0; i < monitor_list.size(); ++i) {
    if (monitor_list[i].primary) continue;
    monitors.push_back({monitor_list[i].device_name, L"",
                        kMenuWidgetMonitorBase + static_cast<int>(i) + 1, false,
                        widget->monitor == Utf16ToUtf8(monitor_list[i].device_name)});
  }
  if (monitor_list.size() < 2) monitors.clear();
  items.push_back(
      {L(S::kMenuMoveMonitor), L"", 0, monitors.empty(), false, false, std::move(monitors)});
  items.push_back({L(S::kMenuDuplicate), L"", kMenuWidgetDuplicate});
  items.push_back({IsWidgetVisible(widget_id) ? L(S::kMenuHide) : L(S::kMenuShow), L"",
                   kMenuWidgetVisibility});
  items.push_back({L(S::kMenuRemove), L"", kMenuWidgetRemove});
  items.push_back({L"", L"", 0, false, false, true, {}});
  items.push_back({L(S::kMenuExitProgram), L"", kMenuWidgetExit});
  ui::PopupMenu menu;
  const int command =
      menu.Show(nullptr, point, std::move(items), !WidgetUsesLightTheme(), true);
  if (command == 0) return;
  if (command == kMenuWidgetExit) {
    RequestExit();
    return;
  }
  widget = config_.FindWidget(widget_id);
  if (!widget) return;
  if (command >= 6090 && command <= 6097) {
    config::Widget copy = *widget;
    if (command == 6097) copy.focus_glass = !copy.focus_glass;
    else if (command == 6096) copy.recent_notes = !copy.recent_notes;
    else copy.material = modes[command - 6090];
    std::string error;
    if (!ApplyWidget(copy, &error)) LogWarn("widget.style.failed", {{"error", error}});
    return;
  }
  if (command >= 6140 && command <= 6144 && widget->type == config::WidgetType::kWeather) {
    auto updated = *widget;
    updated.weather_view = views[command - 6140];
    std::string failure;
    if (!ApplyWidget(updated, &failure)) LogWarn("weather.view.failed", {{"error",failure}});
    return;
  }
  if (command==6145 && widget->type==config::WidgetType::kWeather) { ToggleWeatherPanel(widget_id); return; }
  if (command == kRefreshForecast) { RequestWeatherFor(*widget, true); return; }
  if (command == 5101) return OpenWorkspace(1);
  if (command == 5104) return OpenWorkspace(4, widget->type == Type::kPomodoro ? "focus" :
      widget->type == Type::kStopwatch ? "stopwatch" : "");
  if (command == kMenuWidgetEditContent) {
    if (widget->type == config::WidgetType::kNote) {
      OpenNote(widget->note_id, widget->content_readonly);
    } else if (widget->type == config::WidgetType::kTodo) {
      OpenWorkspace(2, widget->list_id);
    }
    return;
  }
  if (command == kMenuWidgetSettings) {
    const bool has_preview = widget::HasSettingsPreview(widget->type);
    OpenManagerForWidget(widget_id);
    if (management_ && has_preview) management_->FocusContentTab();
    return;
  }
  if (command == kMenuWidgetDuplicate) {
    std::string error;
    if (!DuplicateWidget(widget_id, &error)) {
      MessageBoxW(owner, Wide(error.c_str()).c_str(),
                  Wide(i18n::T(i18n::S::kDlgErrorTitle)).c_str(), MB_OK | MB_ICONWARNING);
    }
    return;
  }
  if (command == kMenuWidgetVisibility) {
    std::string error;
    if (!SetWidgetVisible(widget_id, !IsWidgetVisible(widget_id), &error)) {
      MessageBoxW(owner, Wide(error.c_str()).c_str(),
                  Wide(i18n::T(i18n::S::kDlgErrorTitle)).c_str(), MB_OK | MB_ICONWARNING);
    }
    return;
  }
  if (command == kMenuWidgetRemove) {
    const std::wstring message =
        Utf8ToUtf16(i18n::F(i18n::S::kDeskRemoveConfirm,
                            DefaultWidgetName(*widget)));
    if (MessageBoxW(owner, message.c_str(), Wide(i18n::T(i18n::S::kDlgDeleteTitle)).c_str(),
                    MB_YESNO | MB_ICONQUESTION) != IDYES) {
      return;
    }
    std::string error;
    if (!RemoveWidget(widget_id, &error)) {
      MessageBoxW(owner, Wide(error.c_str()).c_str(),
                  Wide(i18n::T(i18n::S::kDlgErrorTitle)).c_str(), MB_OK | MB_ICONWARNING);
    }
    return;
  }
  std::string error;
  config::Widget updated = *widget;
  if (command >= kMenuWidgetSizeBase &&
      command < kMenuWidgetSizeBase + static_cast<int>(layout::kSpans.size())) {
    const layout::Span span = layout::kSpans[static_cast<size_t>(command - kMenuWidgetSizeBase)];
    if (!widget::Supports(widget->type, span)) return;
    if (!SetWidgetSpan(widget_id, span, &error)) {
      MessageBoxW(owner, Wide(error.c_str()).c_str(),
                  Wide(i18n::T(i18n::S::kDlgErrorTitle)).c_str(),
                  MB_OK | MB_ICONWARNING);
    }
    return;
  } else if (command == kMenuWidgetLock) {
    updated.draggable = !updated.draggable;
  } else if (command >= kMenuWidgetMonitorBase &&
             command < kMenuWidgetMonitorBase + 64) {
    const int index = command - kMenuWidgetMonitorBase;
    if (index == 0) {
      updated.monitor = "primary";
    } else if (index <= static_cast<int>(monitor_list.size())) {
      updated.monitor = Utf16ToUtf8(monitor_list[static_cast<size_t>(index - 1)].device_name);
    }
  } else {
    return;
  }
  if (!ApplyWidget(updated, &error)) {
    MessageBoxW(owner, Wide(error.c_str()).c_str(),
                Wide(i18n::T(i18n::S::kDlgErrorTitle)).c_str(), MB_OK | MB_ICONWARNING);
  }
}

void App::RequestExit() {
  if (!ConfirmDiscardOrSaveDrafts()) return;
  PostQuitMessage(0);
}

bool App::ConfirmDiscardOrSaveDrafts() {
  if (notes_window_ && !notes_window_->CommitPending()) return false;
  // 保存失败时保持运行和草稿；只有成功或用户明确放弃才继续。
  if (inline_note_editor_ && inline_note_editor_->active()) {
    if (!inline_note_editor_->CommitPending()) {
      MessageBoxW(nullptr, Wide(i18n::T(i18n::S::kNoteDraftKept)).c_str(),
                  Wide(i18n::T(i18n::S::kNoteSaveFailedTitle)).c_str(),
                  MB_OK | MB_ICONWARNING);
      return false;
    }
  }
  if (note_editor_ && note_editor_->open()) {
    if (!note_editor_->CommitPending()) return false;
  }
  if (editor_shell_ && editor_shell_->HasUnsavedChanges()) {
    const int choice =
        MessageBoxW(nullptr, L"组件编辑器还有未保存的模板。选择“是”保存后退出，"
                             L"“否”放弃修改，“取消”返回继续编辑。",
                    Wide(i18n::T(i18n::S::kEditorShellTitle)).c_str(),
                    MB_YESNOCANCEL | MB_ICONWARNING | MB_DEFBUTTON3);
    if (choice == IDCANCEL) return false;
    if (choice == IDYES) {
      std::string error;
      if (!editor_shell_->SaveForExit(&error)) {
        MessageBoxW(nullptr, Wide(error.c_str()).c_str(),
                    Wide(i18n::T(i18n::S::kNoteSaveFailedTitle)).c_str(),
                    MB_OK | MB_ICONERROR);
        return false;
      }
    }
  }
  if (management_ && management_->HasUnsavedDrafts()) {
    const int choice =
        MessageBoxW(nullptr, L"管理中心还有未保存的修改。选择“是”保存后退出，"
                             L"“否”放弃修改退出，“取消”返回继续编辑。",
                    Wide(i18n::T(i18n::S::kDlgErrorTitle)).c_str(),
                    MB_YESNOCANCEL | MB_ICONWARNING | MB_DEFBUTTON3);
    if (choice == IDCANCEL) return false;
    if (choice == IDYES) {
      std::string error;
      if (!management_->SaveAllDrafts(&error)) {
        MessageBoxW(nullptr, Wide(error.c_str()).c_str(),
                    Wide(i18n::T(i18n::S::kNoteSaveFailedTitle)).c_str(),
                    MB_OK | MB_ICONERROR);
        return false;
      }
    } else {
      management_->DiscardAllDrafts();
    }
  }
  return true;
}

void App::SetEditMode(bool enabled) { SetEditModeInternal(enabled); }

void App::SetEditModeInternal(bool enabled) {
  if (edit_mode_ == enabled) return;
  edit_mode_ = enabled;
  for (auto& window : windows_) window->SetEditMode(edit_mode_);
  for (auto& window : windows_) SyncAiChatInput(window.get(), window->config());
  if (tray_) tray_->SetEditMode(edit_mode_);
  LogInfo("app.edit_mode", {{"enabled", edit_mode_ ? "true" : "false"}});
  UpdateTrayTooltip();
}

void App::ToggleEditMode() { SetEditModeInternal(!edit_mode_); }

void App::RecheckDesktop() {
  bool has_desktop_widget = false;
  for (const auto& window : windows_) {
    if (window->config().layer == config::LayerMode::kDesktop) {
      has_desktop_widget = true;
      break;
    }
  }
  if (!has_desktop_widget) {
    desktop_mode_ = "desktop";
    return;
  }
  // Explorer 退出可能销毁子 HWND。由当前布局重建已失效的窗口。
  std::vector<std::string> lost;
  for (const auto& window : windows_) {
    if (!window->hwnd()) lost.push_back(window->config().id);
  }
  for (const auto& id : lost) {
    DestroyWindowById(id);
    if (const auto* widget = config_.FindWidget(id)) CreateWindowForWidget(*widget);
  }
  if (!desktop_layer_.EnsureBound()) {
    LogWarn("desktop.rebind.failed", {{"error", Utf16ToUtf8(desktop_layer_.last_error())}});
    desktop_mode_ = "unavailable";
    for (auto& window : windows_) {
      if (window->config().layer != config::LayerMode::kDesktop) continue;
      window->MarkDesktopDetached();
      window->SetVisible(false);
    }
  } else if (!windows_.empty()) {
    for (auto& window : windows_) {
      if (window->config().layer == config::LayerMode::kDesktop) {
        window->MarkDesktopAttached(desktop_layer_.parent());
        window->SetVisible(IsWidgetVisible(window->config().id));
      }
    }
    desktop_mode_ = "desktop";
    UpdateTrayTooltip();
  }
}

void App::ReflowForDisplayChange() {
  const std::vector<window::MonitorInfo> monitors = window::EnumerateMonitors();
  layout_service::EnsureScreens(&config_, monitors);
  layout_service::RefreshDerivedSizes(&config_, monitors);
  std::set<std::string> wanted;
  for (const config::Widget& widget : config_.widgets) {
    if (widget.placement != "placed" || widget.type == config::WidgetType::kUnknown) {
      DestroyWindowById(widget.id);
      continue;
    }
    RECT rect{};
    if (!layout_service::WidgetWindowRect(config_, widget, monitors, &rect)) continue;
    wanted.insert(widget.id);
    const window::MonitorInfo* monitor =
        layout_service::MonitorForScreen(config_, widget.screen_id, monitors);
    const UINT dpi = monitor ? monitor->dpi : 96;
    window::WidgetWindow* existing = FindWindowById(widget.id);
    if (!existing) {
      CreateWindowForWidget(widget);
      continue;
    }
    config::Widget desktop_widget = widget;
    desktop_widget.layer = config::LayerMode::kDesktop;
    desktop_widget.topmost = false;
    existing->ApplyWidget(desktop_widget, config_.theme);
    existing->SetLightMode(WidgetUsesLightTheme());
    existing->SetRect(rect, dpi, true);
  }
  for (auto it = windows_.begin(); it != windows_.end();) {
    if (wanted.count((*it)->config().id) == 0) {
      window::WidgetWindow* window = it->get();
      if (supervisor_ && window->config().type == config::WidgetType::kPlugin) {
        supervisor_->DestroyInstance(window->config().id);
      }
      if (desktop_layer_.bound(window->hwnd())) desktop_layer_.Unbind(window->hwnd());
      window->Destroy();
      it = windows_.erase(it);
    } else {
      ++it;
    }
  }
  SyncAllDataSubscriptions();
  if (management_) management_->OnConfigChanged();
  RecheckDesktop();
  LogInfo("app.display.reflow", {{"monitors", std::to_string(monitors.size())}});
}

void App::RefreshCalendarViewsForNewDay() {
  const std::string today = calendar::FormatDate(calendar::TodayLocal());
  if (today == today_cache_) return;
  const std::string previous = today_cache_;
  today_cache_ = today;
  calendar::Date today_date = calendar::TodayLocal();
  for (auto& entry : calendar_views_) {
    CalendarView& view = entry.second;
    if (view.follow_today) {
      view.year = today_date.year;
      view.month = today_date.month;
      view.selected = today_date;
    } else if (!view.selected.valid()) {
      view.selected = today_date;
    }
  }
  RefreshScenes(false);
  LogInfo("app.day_changed", {{"previous", previous}, {"today", today}});
}

void App::RefreshScenes(bool include_clock) {
  for (auto& window : windows_) {
    if (window->config().type == config::WidgetType::kPlugin) continue;
    if (!include_clock && window->config().type == config::WidgetType::kClock) continue;
    window->RequestRender(0);
  }
}

bool App::RefreshWallpaperState() {
  bool changed = wallpaper_.Prepare();
  // 没有可见组件或会话锁定时不值得持续抓取动态壁纸：省掉 PCIe 读回和 C# 材质重算。
  bool any_visible = false;
  for (const auto& window : windows_) {
    if (window->visible()) {
      any_visible = true;
      break;
    }
  }
  if (options_.live_wallpaper && any_visible && !session_locked_ &&
      wallpaper_.UpdateLiveWallpaper()) {
    changed = true;
  }
  if (wallpaper_.settled()) {
    // 静态来源稳定后不再高频轮询；动态壁纸保持约 8 帧/秒的抓取节奏，找不到
    // 宿主时降低到退避周期，避免空转。用户禁用动态壁纸时完全停止定时器。
    if (!options_.live_wallpaper) {
      KillTimer(message_window_, kTimerWallpaper);
    } else {
      const UINT interval = std::string_view(wallpaper_.live_status_code()) == "static" ? 1000u : 120u;
      SetTimer(message_window_, kTimerWallpaper, interval, nullptr);
    }
  }
  return changed;
}

bool App::CaptureLiveWallpaperEvidence(const std::filesystem::path& directory) {
  std::string error;
  const bool ok = wallpaper_.CaptureLiveDiagnostics(directory, &error);
  if (!ok) {
    LogWarn("wallpaper.live.evidence_failed", {{"error", error}});
  } else {
    LogInfo("wallpaper.live.evidence",
            {{"dir", Utf16ToUtf8(directory.wstring())},
             {"frames", std::to_string(wallpaper_.live_frame_count())}});
  }
  return ok;
}

void App::SyncDataSubscription(const std::string& id) {
  if (!data_service_) return;
  const config::Widget* widget = config_.FindWidget(id);
  if (!widget || (widget->type != config::WidgetType::kData &&
                  widget->type != config::WidgetType::kPlugin)) {
    data_service_->Release(id);
    return;
  }
  window::WidgetWindow* window = FindWindowById(id);
  const bool active = window && window->visible() && !IsIconic(window->hwnd()) &&
                      !session_locked_;
  if (active) {
    data_service_->Acquire(id);
  } else {
    data_service_->Release(id);
  }
}

void App::SyncAllDataSubscriptions() {
  if (!data_service_) return;
  std::set<std::string> consumers;
  for (const auto& widget : config_.widgets) {
    if (widget.type == config::WidgetType::kData ||
        widget.type == config::WidgetType::kPlugin) {
      consumers.insert(widget.id);
    }
  }
  for (const auto& id : consumers) SyncDataSubscription(id);
  // 配置中已删除的 owner 也要释放，避免残留租约让采样线程继续运行。
  for (auto& window : windows_) {
    if (consumers.count(window->config().id) == 0) {
      data_service_->Release(window->config().id);
    }
  }
}

void App::ShowNotification(const std::wstring& title, const std::wstring& body) {
  if (tray_) tray_->ShowNotification(title, body);
}

void App::TickTimedWidgets(int64_t now_ms) {
  TickWorkspace(now_ms);
  last_tick_wall_ms_ = now_ms;
  config::AppConfig candidate = config_;
  bool changed = false;
  std::vector<std::pair<std::wstring, std::wstring>> notifications;
  for (auto& widget : candidate.widgets) {
    if (widget.type == config::WidgetType::kCountdown) {
      if (widget.countdown_target_unix_ms <= 0 || !widget.countdown_remind) continue;
      // 到期按绝对截止时间对账；错过超过五分钟只更新标记，不在启动后补弹旧提醒。
      const runtime::DeadlineOutcome outcome = runtime::EvaluateDeadline(
          now_ms, widget.countdown_target_unix_ms, widget.countdown_reminded_target,
          5 * 60 * 1000);
      if (outcome == runtime::DeadlineOutcome::kNone) continue;
      if (outcome == runtime::DeadlineOutcome::kNotify) {
        const std::string title = widget.text.empty() ? i18n::T(i18n::S::kTypeCountdown)
                                                      : widget.text;
        notifications.emplace_back(
            Utf8ToUtf16(title),
            Utf8ToUtf16(i18n::F(i18n::S::kCountdownTarget,
                                FormatLocalDateTimeMs(widget.countdown_target_unix_ms, false))));
      }
      widget.countdown_reminded_target = widget.countdown_target_unix_ms;
      changed = true;
      continue;
    }
    if (config::IsStack(widget.type) || widget.type == config::WidgetType::kGroup) {
      changed |= widget::AdvanceContainerTimers(widget, now_ms);
      continue;
    }
    if (clock_loaded_ && widget.id == shared_focus_) continue;
    if (!widget::AdvancePomodoro(widget, now_ms)) continue;
    notifications.emplace_back(Utf8ToUtf16(i18n::T(i18n::S::kPomodoroNotifyTitle)),
                               Utf8ToUtf16(i18n::T(i18n::S::kPomodoroNotifyBody)));
    changed = true;
    LogInfo("pomodoro.phase_complete",
            {{"widget", widget.id},
             {"finished", widget.pomodoro_notified_phase},
             {"next", widget.pomodoro_phase},
             {"rounds", std::to_string(widget.pomodoro_completed_rounds)},
             {"auto_start", widget.pomodoro_auto_start ? "true" : "false"}});
  }
  if (changed) {
    std::string error;
    if (!CommitConfig(candidate, &error)) {
      LogWarn("timed.commit_failed", {{"error", error}});
      return;
    }
    ApplyConfigDiff(config_);
    if (management_) management_->OnConfigChanged();
  }
  for (const auto& notification : notifications) {
    ShowNotification(notification.first, notification.second);
  }
}

bool App::ApplyPomodoroAction(const std::string& widget_id, const std::string& action,
                              std::string* error) {
  const config::Widget* existing = config_.FindWidget(widget_id);
  if (!existing || existing->type != config::WidgetType::kPomodoro) {
    if (error) *error = i18n::F(i18n::S::kErrWidgetMissing, widget_id);
    return false;
  }
  config::Widget widget = *existing;
  if (!widget::ChangePomodoro(widget, action, NowUnixMs(), error)) return false;
  return ApplyWidget(widget, error);
}

bool App::ApplyCountdownReset(const std::string& widget_id, std::string* error) {
  const config::Widget* existing = config_.FindWidget(widget_id);
  if (!existing || existing->type != config::WidgetType::kCountdown) {
    if (error) *error = i18n::F(i18n::S::kErrWidgetMissing, widget_id);
    return false;
  }
  config::Widget widget = *existing;
  const int64_t now = NowUnixMs();
  const int64_t duration =
      widget.countdown_duration_ms > 0 ? widget.countdown_duration_ms : 24 * 3600 * 1000;
  widget.countdown_duration_ms = duration;
  widget.countdown_target_unix_ms = now + duration;
  widget.countdown_reminded_target = 0;
  return ApplyWidget(widget, error);
}

bool App::LaunchShortcut(const std::string& widget_id, const std::string& item_id,
                         std::string* error) {
  const config::Widget* widget = config_.FindWidget(widget_id);
  if (!widget || widget->type != config::WidgetType::kQuickLaunch) {
    if (error) *error = i18n::F(i18n::S::kErrWidgetMissing, widget_id);
    return false;
  }
  const config::LaunchItem* item = nullptr;
  for (const auto& candidate : widget->launches) {
    if (candidate.id == item_id) item = &candidate;
  }
  if (!item) {
    if (error) *error = i18n::T(i18n::S::kLaunchInvalid);
    return false;
  }
  const std::string lowered = ToLowerAscii(item->target);
  SHELLEXECUTEINFOW info{};
  info.cbSize = sizeof(info);
  info.fMask = SEE_MASK_NOASYNC | SEE_MASK_NOCLOSEPROCESS;
  info.nShow = SW_SHOWNORMAL;
  std::wstring parameters;
  if (item->kind == "url") {
    if (!StartsWith(lowered, "https://") && !StartsWith(lowered, "http://")) {
      if (error) *error = i18n::T(i18n::S::kLaunchUrlScheme);
      return false;
    }
  } else {
    const std::filesystem::path target(Utf8ToUtf16(item->target));
    std::error_code ec;
    if (!std::filesystem::exists(target, ec)) {
      if (error) *error = i18n::F(i18n::S::kLaunchMissing, item->target);
      return false;
    }
    if (item->kind == "folder" && !std::filesystem::is_directory(target, ec)) {
      if (error) *error = i18n::F(i18n::S::kLaunchMissing, item->target);
      return false;
    }
    if ((item->kind == "file" || item->kind == "app") &&
        !std::filesystem::is_regular_file(target, ec)) {
      if (error) *error = i18n::F(i18n::S::kLaunchMissing, item->target);
      return false;
    }
    parameters = Utf8ToUtf16(item->arguments);
    info.lpParameters = parameters.empty() ? nullptr : parameters.c_str();
  }
  const std::wstring target = Utf8ToUtf16(item->target);
  info.lpFile = target.c_str();
  info.lpVerb = L"open";
  if (!ShellExecuteExW(&info)) {
    if (error) *error = i18n::F(i18n::S::kLaunchFailed, Win32ErrorText(GetLastError()));
    return false;
  }
  if (info.hProcess) CloseHandle(info.hProcess);
  LogInfo("launch.open", {{"widget", widget_id}, {"item", item_id}, {"kind", item->kind}});
  return true;
}

void App::OpenManagerWindow(int page) {
  if (!management_) management_ = std::make_unique<ManagementWindow>();
  std::string error;
  if (!management_->Show(message_window_, this, &render_device_, page, &error)) {
    LogError("management.show_failed", {{"error", error}});
    MessageBoxW(nullptr, Wide(error.c_str()).c_str(),
                Wide(i18n::T(i18n::S::kDlgErrorTitle)).c_str(), MB_OK | MB_ICONERROR);
  }
}

void App::UpdateTrayTooltip() {
  if (!tray_) return;
  size_t plugin_ready = 0;
  for (const auto& window : windows_) {
    if (window->config().type == config::WidgetType::kPlugin &&
        window->plugin_status() == "ready") {
      ++plugin_ready;
    }
  }
  std::wstring tooltip = Utf8ToUtf16(i18n::F(
      i18n::S::kTrayTooltip, Version(), std::to_string(windows_.size()),
      std::to_string(plugin_ready)));
  if (!last_config_error_.empty()) {
    tooltip += L" · " + Utf8ToUtf16(i18n::T(i18n::S::kTrayConfigError));
  }
  if (!last_content_warning_.empty()) {
    tooltip += L" · " + Utf8ToUtf16(i18n::T(i18n::S::kStatusError));
  }
  tray_->UpdateTooltip(tooltip);
  tray_->SetEditMode(edit_mode_);
}

void App::SavePosition(window::WidgetWindow* window, const RECT& rect,
                       bool retry_on_conflict) {
  // 网格拖动在松开时经 CommitPlacementFromRect 提交；这里不再写自由像素位置。
  (void)window;
  (void)rect;
  (void)retry_on_conflict;
}

void App::SaveAllPositions() {
  // 自由位置持久化已移除。保留入口给设备重建路径，不再读取窗口像素坐标。
}

window::WidgetWindow* App::FindWindowById(const std::string& id) const {
  for (const auto& window : windows_) {
    if (window->config().id == id) return window.get();
  }
  return nullptr;
}

void App::CopyDiagnosticsToClipboard() {
  const std::filesystem::path path =
      options_.data_dir / L"diagnostics" /
      (L"diagnostics-" + std::to_wstring(NowUnixMs()) + L".json");
  if (!WriteDiagnostics(path)) {
    LogWarn("diagnostics.write_failed");
    return;
  }
  std::string text;
  std::string error;
  if (!path::ReadFileToString(path, 8 * 1024 * 1024, &text, &error)) return;
  const std::wstring wide = Utf8ToUtf16(text);
  if (!OpenClipboard(message_window_)) return;
  EmptyClipboard();
  const size_t bytes = (wide.size() + 1) * sizeof(wchar_t);
  HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes);
  if (memory) {
    void* target = GlobalLock(memory);
    if (target) {
      memcpy(target, wide.c_str(), bytes);
      GlobalUnlock(memory);
      SetClipboardData(CF_UNICODETEXT, memory);
    } else {
      GlobalFree(memory);
    }
  }
  CloseClipboard();
  LogInfo("diagnostics.copied", {{"path", Utf16ToUtf8(path.wstring())}});
}

bool App::WriteDiagnostics(const std::filesystem::path& path) const {
  std::string output = "{\n  \"version\": \"";
  output += JsonEscape(version_);
  output += "\",\n  \"commit\": \"";
  output += JsonEscape(DW_GIT_COMMIT);
  output += "\",\n  \"generated\": \"";
  output += NowIso8601();
  output += "\",\n  \"os\": \"";
  output += JsonEscape(OsVersionText());
  output += "\",\n  \"locale\": \"";
  output += i18n::LocaleCode(settings_.locale);
  output += "\",\n  \"config_dir\": \"";
  output += JsonEscape(Utf16ToUtf8(config_.config_dir.wstring()));
  output += "\",\n  \"data_dir\": \"";
  output += JsonEscape(Utf16ToUtf8(options_.data_dir.wstring()));
  output += "\",\n  \"desktop_mode\": \"";
  output += JsonEscape(desktop_mode_);
  output += "\",\n  \"content\": {\"revision\": ";
  output += std::to_string(content_.revision());
  output += ", \"saved_revision\": ";
  output += std::to_string(content_.saved_revision());
  output += ", \"notes\": ";
  output += std::to_string(content_.notes().size());
  output += ", \"lists\": ";
  output += std::to_string(content_.lists().size());
  output += ", \"tasks\": ";
  output += std::to_string(content_.tasks().size());
  output += ", \"warning\": \"";
  output += JsonEscape(last_content_warning_);
  output += "\"},\n  \"device\": {\"adapter\": \"";
  output += JsonEscape(Utf16ToUtf8(render_device_.adapter_name()));
  output += "\", \"warp\": ";
  output += render_device_.warp() ? "true" : "false";
  output += ", \"generation\": ";
  output += std::to_string(render_device_.generation());
  output += "},\n  \"wallpaper\": {\"status\": \"";
  output += JsonEscape(wallpaper_.status_code());
  output += "\", \"live_status\": \"";
  output += JsonEscape(wallpaper_.live_status_code());
  output += "\", \"live_frames\": ";
  output += std::to_string(wallpaper_.live_frame_count());
  output += ", \"live_error\": \"";
  output += JsonEscape(wallpaper_.live_error());
  output += "\"},\n  \"windows\": [";
  bool first = true;
  for (const auto& window : windows_) {
    if (!first) output += ",";
    first = false;
    RECT rect{};
    GetWindowRect(window->hwnd(), &rect);
    output += "\n    {\"id\": \"";
    output += JsonEscape(window->config().id);
    output += "\", \"type\": \"";
    output += JsonEscape(window->config().type_name);
    output += "\", \"backend\": \"";
    output += JsonEscape(window->backend_name());
    output += "\", \"hwnd\": \"";
    output += Format("%p", reinterpret_cast<void*>(window->hwnd()));
    output += "\", \"rect\": [";
    output += std::to_string(rect.left) + "," + std::to_string(rect.top) + "," +
              std::to_string(rect.right - rect.left) + "," +
              std::to_string(rect.bottom - rect.top);
    output += "], \"presents\": ";
    output += std::to_string(window->present_count());
    output += ", \"frames\": ";
    output += std::to_string(window->frame_count());
    output += ", \"visible\": ";
    output += window->visible() ? "true" : "false";
    output += ", \"last_ok\": ";
    output += window->last_draw_ok() ? "true" : "false";
    output += ", \"plugin_status\": \"";
    output += JsonEscape(window->plugin_status());
    output += "\"}";
  }
  output += "\n  ],\n  \"plugins\": ";
  output += supervisor_ ? supervisor_->DiagnosticsJson() : "{\"workers\":[],\"packages\":[]}";
  output += ",\n  \"data\": {";
  if (data_snapshot_) {
    bool first_key = true;
    for (const auto& entry : data_snapshot_->values) {
      if (!first_key) output += ",";
      first_key = false;
      output += "\n    \"";
      output += JsonEscape(data::KeyName(entry.first));
      output += "\": {\"valid\": ";
      output += entry.second.valid ? "true" : "false";
      output += ", \"value\": ";
      output += FormatDouble(entry.second.value);
      output += ", \"unit\": \"";
      output += JsonEscape(entry.second.unit);
      output += "\", \"status\": \"";
      output += JsonEscape(entry.second.status);
      output += "\"}";
    }
    if (!first_key) output += "\n  ";
  }
  output += "}\n}\n";
  std::string error;
  const bool ok = path::WriteFileAtomic(path, output, &error);
  if (!ok) LogWarn("diagnostics.write_failed", {{"error", error}});
  return ok;
}

void App::WriteEnvironmentFile() {
  const std::filesystem::path path = options_.data_dir / L"environment.json";
  std::string output = "{\"version\":\"";
  output += JsonEscape(version_);
  output += "\",\"commit\":\"";
  output += JsonEscape(DW_GIT_COMMIT);
  output += "\",\"build_type\":\"";
  output += JsonEscape(DW_BUILD_TYPE);
  output += "\",\"compiler_msc\":";
  output += std::to_string(_MSC_VER);
  output += ",\"built\":\"";
  output += JsonEscape(std::string(__DATE__) + " " + __TIME__);
  output += "\",\"os\":\"";
  output += JsonEscape(OsVersionText());
  output += "\",\"locale\":\"";
  output += i18n::LocaleCode(settings_.locale);
  output += "\",\"process_arch\":\"";
  SYSTEM_INFO info{};
  GetNativeSystemInfo(&info);
  output += info.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_AMD64 ? "x64" : "other";
  output += "\",\"started\":\"";
  output += NowIso8601();
  output += "\",\"content_revision\":";
  output += std::to_string(content_.revision());
  output += ",\"device\":{\"adapter\":\"";
  output += JsonEscape(Utf16ToUtf8(render_device_.adapter_name()));
  output += "\",\"warp\":";
  output += render_device_.warp() ? "true" : "false";
  output += ",\"generation\":";
  output += std::to_string(render_device_.generation());
  output += "},\"monitors\":[";
  const std::vector<window::MonitorInfo> monitors = window::EnumerateMonitors();
  bool first = true;
  for (const auto& monitor : monitors) {
    if (!first) output += ",";
    first = false;
    output += "{\"device\":\"";
    output += JsonEscape(Utf16ToUtf8(monitor.device_name));
    output += "\",\"primary\":";
    output += monitor.primary ? "true" : "false";
    output += ",\"dpi\":";
    output += std::to_string(monitor.dpi);
    output += ",\"work\":[";
    output += std::to_string(monitor.work.left) + "," + std::to_string(monitor.work.top) +
              "," + std::to_string(monitor.work.right - monitor.work.left) + "," +
              std::to_string(monitor.work.bottom - monitor.work.top);
    output += "]}";
  }
  output += "],\"input_modes\":[\"none\",\"drag\",\"interactive\",\"local\"],";
  output += "\"plugin_isolation\":\"separate worker process + Job object\",";
  output += "\"sandbox\":\"process/Job isolation only; AppContainer not enabled\",";
  output += "\"locales\":[\"zh-CN\",\"en-US\"],";
  output += "\"widget_types\":[\"rect\",\"text\",\"clock\",\"image\",\"data\",\"plugin\",\"note\",\"todo\",\"calendar\"]}";
  std::string error;
  path::WriteFileAtomic(path, output, &error);
}

LRESULT CALLBACK App::MessageWindowProc(HWND hwnd, UINT message, WPARAM wparam,
                                        LPARAM lparam) {
  if (message == WM_NCCREATE) {
    auto* create = reinterpret_cast<CREATESTRUCTW*>(lparam);
    auto* self = static_cast<App*>(create->lpCreateParams);
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
  }
  auto* self = reinterpret_cast<App*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  if (self) return self->HandleMessage(hwnd, message, wparam, lparam);
  return DefWindowProcW(hwnd, message, wparam, lparam);
}

LRESULT App::HandleMessage(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
  switch (message) {
    case kMessageData: {
      std::unique_ptr<PostedData> posted(reinterpret_cast<PostedData*>(lparam));
      if (posted) OnData(posted->snapshot);
      return 0;
    }
    case kMessagePlugin: {
      std::unique_ptr<PostedPlugin> posted(reinterpret_cast<PostedPlugin*>(lparam));
      if (posted) OnPluginEvent(posted->event);
      return 0;
    }
    case kMessageWeather:
      // 天气工作线程只投递合并通知；这里读取已发布快照并重绘本地卡片/面板。
      for (auto& window : windows_) {
        if (window->config().type == config::WidgetType::kWeather || config::IsStack(window->config().type) ||
            window->config().type == config::WidgetType::kGroup) {
          window->RequestRender(0);
        }
      }
      if (panel_service_) panel_service_->RefreshAll();
      return 0;
    case kMessageAi:
      if (ai_service_) ai_service_->Poll();
      RefreshAiViews();
      if (management_) management_->Invalidate();
      return 0;
    case kMessageSystem:
      RefreshSystemServices();
      RefreshScenes(true);
      if (management_) management_->Invalidate();
      return 0;
    case WM_CLIPBOARDUPDATE:
      if (clipboard_service_ && clipboard_service_->HandleMessage(message)) return 0;
      return 0;
    case kMessageWallpaperReady:
      // 完成通知与定时器都只推进一次；相同内容键不会重建 GPU 位图。
      if (RefreshWallpaperState()) {
        for (auto& window : windows_) window->RequestRender(0);
        if (management_) management_->Invalidate();
      }
      return 0;
    case kMessageReload:
      ReloadConfiguration();
      return 0;
    case kMessageRebuild:
      RebuildGpu("device-lost");
      return 0;
    case kMessageToggleEdit:
      ToggleEditMode();
      return 0;
    case kMessageReflow:
      ReflowForDisplayChange();
      return 0;
    case kMessageOpenManager:
      OpenManagerWindow(-1);
      return 0;
    case kMessageRefreshContent:
      NotifyContentChanged();
      return 0;
    case WM_HOTKEY:
      if (wparam == kHotkeyEditMode) {
        ToggleEditMode();
        return 0;
      }
      break;
    case WM_TIMER:
      if (wparam == kTimerAttention) {
        HWND active = GetForegroundWindow();
        if (!active) return 0;
        wchar_t name[128]{};
        GetClassNameW(active, name, 128);
        if (!wcscmp(name, L"Shell_TrayWnd") || !wcscmp(name, L"Shell_SecondaryTrayWnd") ||
            !wcscmp(name, L"#32768")) return 0;
        bool desktop = active == GetShellWindow() || !wcscmp(name, L"WorkerW") ||
                       !wcscmp(name, L"Progman") || IsIconic(active);
        for (const auto& card : windows_)
          if (active == card->hwnd() || IsChild(card->hwnd(), active)) desktop = true;
        for (auto it = active_by_monitor_.begin(); it != active_by_monitor_.end();) {
          HWND tracked = it->second;
          if (!IsWindowVisible(tracked) || IsIconic(tracked) ||
              MonitorFromWindow(tracked, MONITOR_DEFAULTTONULL) != it->first)
            it = active_by_monitor_.erase(it);
          else ++it;
        }
        if (desktop) {
          POINT cursor{};
          if (active != last_focus_ && GetCursorPos(&cursor))
            active_by_monitor_.erase(MonitorFromPoint(cursor, MONITOR_DEFAULTTONULL));
        } else if (HMONITOR screen = MonitorFromWindow(active, MONITOR_DEFAULTTONULL)) {
          active_by_monitor_[screen] = active;
        }
        last_focus_ = active;
        for (auto& card : windows_)
          card->SetAttentionAway(active_by_monitor_.count(MonitorFromWindow(card->hwnd(), MONITOR_DEFAULTTONULL)) != 0);
        return 0;
      }
      if (wparam == kTimerWallpaper) {
        // 只在这里推进来源和 GPU 纹理，绘制回调不再触发查询、解码或模糊。
        if (RefreshWallpaperState()) {
          for (auto& window : windows_) window->RequestRender(0);
          if (management_) management_->Invalidate();
        }
      } else if (wparam == kTimerDesktop) {
        RecheckDesktop();
        if (RefreshWallpaperState()) {
          for (auto& window : windows_) window->RequestRender(0);
          if (management_) management_->Invalidate();
        }
      } else if (wparam == kTimerLiveWallpaperEvidence) {
        KillTimer(hwnd, kTimerLiveWallpaperEvidence);
        std::string live_error;
        const bool ok = wallpaper_.CaptureLiveDiagnostics(
            options_.capture_live_wallpaper_dir, &live_error);
        LogInfo("wallpaper.live.evidence",
                {{"ok", ok ? "true" : "false"}, {"error", live_error}});
        PostQuitMessage(ok ? 0 : 1);
      } else if (wparam == kTimerCaptureWidgetScenes) {
        KillTimer(hwnd, kTimerCaptureWidgetScenes);
        std::error_code ec;
        std::filesystem::create_directories(options_.capture_widget_scenes_dir, ec);
        for (auto& window : windows_) {
          std::vector<uint8_t> pixels;
          UINT width = 0;
          UINT height = 0;
          std::string capture_error;
          const std::filesystem::path path =
              options_.capture_widget_scenes_dir /
              (Utf8ToUtf16(window->config().id) + L".png");
          // 只回读场景本身：窗口抓取在桌面遮挡或系统不支持 WGC 时不可用，
          // 场景回读仍能核对紧凑卡片的排版与文字。
          if (!window->CaptureSceneBgra(&pixels, &width, &height, &capture_error) ||
              !gfx::EncodeBgraPng(pixels, width, height, path.wstring(), &capture_error)) {
            LogWarn("widget.capture_scene.failed",
                    {{"widget", window->config().id}, {"error", capture_error}});
          }
        }
        LogInfo("widget.capture_scene.done",
                {{"dir", Utf16ToUtf8(options_.capture_widget_scenes_dir.wstring())}});
      } else if (wparam == kTimerExit) {
        KillTimer(hwnd, kTimerExit);
        PostQuitMessage(0);
      } else if (wparam == kTimerRebuild) {
        KillTimer(hwnd, kTimerRebuild);
        LogInfo("gfx.rebuild.controlled", {{"note", "test hook, not a real driver removal"}});
        RebuildGpu("controlled-test-hook");
      } else if (wparam == kTimerReflow) {
        KillTimer(hwnd, kTimerReflow);
        ReflowForDisplayChange();
      } else if (wparam == kTimerDayCheck) {
        RefreshCalendarViewsForNewDay();
      } else if (wparam == kTimerTimedWidgets) {
        TickTimedWidgets(NowUnixMs());
      } else if (wparam == kTimerAi) {
        if (ai_service_) ai_service_->Poll();
      } else if (wparam == kTimerSystem) {
        RefreshSystemServices();
      } else if (wparam == kTimerUiSelfTest) {
        KillTimer(hwnd, kTimerUiSelfTest);
        std::string self_test_error;
        const bool ok =
            management_ && management_->RunInteractionSelfTest(&self_test_error);
        LogInfo("ui.self_test",
                {{"ok", ok ? "true" : "false"}, {"error", self_test_error}});
        PostQuitMessage(ok ? 0 : 1);
      } else if (wparam == kTimerAiSelfTest) {
        const auto status = ai_service_->state().status;
        const bool terminal = status == ai::ChatStatus::kCompleted ||
                              status == ai::ChatStatus::kFailed ||
                              status == ai::ChatStatus::kCancelled;
        if (!terminal && NowUnixMs() - ai_self_test_started_ms_ < 45000) {
          break;
        }
        KillTimer(hwnd, kTimerAiSelfTest);
        const ai::Conversation* conversation =
            ai_service_->FindConversation(ai_self_test_conversation_);
        size_t length = 0;
        if (conversation && !conversation->messages.empty() &&
            conversation->messages.back().role == "assistant") {
          length = conversation->messages.back().content.size();
        }
        const bool ok = status == ai::ChatStatus::kCompleted && length > 0;
        LogInfo("ai.self_test",
                {{"ok", ok ? "true" : "false"},
                 {"status", std::to_string(static_cast<int>(status))},
                 {"length", std::to_string(length)},
                 {"error", ai_service_->state().error}});
        PostQuitMessage(ok ? 0 : 1);
      } else if (wparam == kTimerAiProbe) {
        const ai::ProbeState probe = ai_service_->probe();
        if (probe.running && NowUnixMs() - ai_probe_started_ms_ < 30000) {
          break;
        }
        KillTimer(hwnd, kTimerAiProbe);
        LogInfo("ai.probe_self_test",
                {{"ok", probe.ok ? "true" : "false"},
                 {"status", std::to_string(probe.status)},
                 {"models", std::to_string(probe.models.size())},
                 {"message", probe.message}});
        PostQuitMessage(probe.ok ? 0 : 1);
      } else if (wparam == kTimerCaptureWidgets) {
        KillTimer(hwnd, kTimerCaptureWidgets);
        std::error_code ec;
        std::filesystem::create_directories(options_.capture_widgets_dir, ec);
        for (auto& window : windows_) {
          std::vector<uint8_t> pixels;
          UINT width = 0;
          UINT height = 0;
          std::string capture_error;
          const std::filesystem::path path =
              options_.capture_widgets_dir /
              (Utf8ToUtf16(window->config().id) + L".png");
          // 优先抓取窗口合成结果（含 DirectComposition、壁纸背景与液态玻璃），
          // 失败再回退到场景回读，明确区分两种证据。
          std::string window_capture_error;
          if (CaptureWindowPng(window->hwnd(), &render_device_, path,
                               &window_capture_error)) {
            continue;
          }
          LogDebug("widget.capture.window_failed",
                   {{"widget", window->config().id}, {"error", window_capture_error}});
          std::string screen_capture_error;
          if (CaptureScreenRegionPng(window->hwnd(), &render_device_, path,
                                     &screen_capture_error)) {
            continue;
          }
          LogDebug("widget.capture.screen_failed",
                   {{"widget", window->config().id}, {"error", screen_capture_error}});
          if (window->CaptureSceneBgra(&pixels, &width, &height, &capture_error)) {
            gfx::EncodeBgraPng(pixels, width, height, path.wstring(), &capture_error);
          } else {
            LogWarn("widget.capture.failed",
                    {{"widget", window->config().id}, {"error", capture_error}});
          }
        }
        LogInfo("widget.capture.done",
                {{"dir", Utf16ToUtf8(options_.capture_widgets_dir.wstring())}});
      } else if (wparam == kTimerCaptureMenu) {
        KillTimer(hwnd, kTimerCaptureMenu);
        std::error_code ec;
        std::filesystem::create_directories(options_.capture_menu_dir, ec);
        std::string menu_error;
        ui::PopupMenu menu;
        const bool dark_ok =
            menu.CapturePreview(options_.capture_menu_dir / L"menu-dark.png", true, &menu_error);
        const bool light_ok =
            menu.CapturePreview(options_.capture_menu_dir / L"menu-light.png", false, &menu_error);
        if (!dark_ok || !light_ok) {
          LogError("menu.capture.failed", {{"error", menu_error}});
          exit_code_ = 8;
        } else {
          LogInfo("menu.capture.done", {{"dir", Utf16ToUtf8(options_.capture_menu_dir.wstring())}});
        }
        PostQuitMessage(0);
      } else if (wparam == kTimerWeather) {
        // TTL 由 provider 判断；同地点多卡不会重复请求。
        for (const auto& widget : config_.widgets) {
          if (widget.type == config::WidgetType::kWeather) RequestWeatherFor(widget, false);
        }
      } else if (wparam == kTimerWeatherAcceptance) {
        KillTimer(hwnd, kTimerWeatherAcceptance);
        std::string test_error;
        if (!RunWeatherAcceptance(options_.test_weather_dir, &test_error)) {
          LogError("weather.acceptance_failed", {{"error", test_error}});
          exit_code_ = 14;
        }
        PostQuitMessage(0);
      } else if (wparam == kTimerTodoPanel) {
        KillTimer(hwnd, kTimerTodoPanel);
        std::string test_error;
        if (!RunTodoPanelAcceptance(options_.test_todo_panel_dir, &test_error)) {
          LogError("todo.panel.acceptance_failed", {{"error", test_error}});
          exit_code_ = 13;
        }
        PostQuitMessage(0);
      } else if (wparam == kTimerEditorInteraction) {
        KillTimer(hwnd, kTimerEditorInteraction);
        std::string test_error;
        if (!RunEditorInteractionAcceptance(options_.test_editor_interaction_dir,
                                            &test_error)) {
          LogError("editor.interaction.acceptance_failed", {{"error", test_error}});
          exit_code_ = 12;
        }
        PostQuitMessage(0);
      } else if (wparam == kTimerWinD) {
        KillTimer(hwnd, kTimerWinD);
        std::string test_error;
        if (!RunWinDAcceptance(options_.test_win_d_dir, &test_error)) {
          LogError("wind.acceptance_failed", {{"error", test_error}});
          exit_code_ = 11;
        }
        PostQuitMessage(0);
      } else if (wparam == kTimerInlineNoteAcceptance) {
        KillTimer(hwnd, kTimerInlineNoteAcceptance);
        std::string test_error;
        if (!RunInlineNoteAcceptance(options_.test_inline_note_dir, &test_error)) {
          LogError("note.inline.acceptance_failed", {{"error", test_error}});
          exit_code_ = 9;
        }
        PostQuitMessage(0);
      } else if (wparam == kTimerEditorAcceptance) {
        KillTimer(hwnd, kTimerEditorAcceptance);
        std::string test_error;
        if (!RunEditorAcceptance(options_.test_editor_dir, &test_error)) {
          LogError("editor.acceptance.failed", {{"error", test_error}});
          exit_code_ = 7;
        }
        PostQuitMessage(0);
      } else if (wparam == kTimerCaptureInlineNote) {
        KillTimer(hwnd, kTimerCaptureInlineNote);
        std::filesystem::path target_dir = options_.capture_inline_note_dir;
        std::error_code ec;
        std::filesystem::create_directories(target_dir, ec);
        window::WidgetWindow* note_window = nullptr;
        for (auto& window : windows_) {
          if (window->config().type == config::WidgetType::kNote && !window->config().note_id.empty()) {
            note_window = window.get();
            break;
          }
        }
        std::string capture_error;
        if (note_window) {
          note_window->RenderNow();
          std::vector<uint8_t> pixels;
          UINT width = 0;
          UINT height = 0;
          if (note_window->CaptureBgra(&pixels, &width, &height, &capture_error) &&
              width > 2 && height > 2) {
            const auto alpha_at = [&](UINT x, UINT y) {
              const size_t index =
                  (static_cast<size_t>(y) * width + x) * 4 + 3;
              return index < pixels.size() ? static_cast<int>(pixels[index]) : -1;
            };
            LogInfo("note.inline.corners",
                    {{"top_left", std::to_string(alpha_at(0, 0))},
                     {"top_right", std::to_string(alpha_at(width - 1, 0))},
                     {"bottom_left", std::to_string(alpha_at(0, height - 1))},
                     {"center", std::to_string(alpha_at(width / 2, height / 2))}});
          }
        }
        if (!note_window || !BeginInlineNote(note_window->config().id, &capture_error)) {
          LogError("note.inline.capture_open_failed", {{"error", capture_error}});
          exit_code_ = 5;
        } else {
          const std::filesystem::path output = target_dir / "inline-note.png";
          if (!CaptureWindowPng(note_window->hwnd(), &render_device_, output, &capture_error)) {
            LogWarn("note.inline.capture_failed", {{"error", capture_error}});
            // 当前会话可能不允许 Windows.Graphics.Capture 抓取窗口；至少把
            // 原位输入宿主本身（普通子 HWND）单独留证，避免把环境限制当成功。
            const HWND host = inline_note_editor_ ? inline_note_editor_->host_window() : nullptr;
            const std::filesystem::path host_output = target_dir / "inline-note-host.png";
            if (host && CaptureGdiWindowPng(host, host_output, &capture_error)) {
              LogInfo("note.inline.host_capture_done",
                      {{"path", Utf16ToUtf8(host_output.wstring())}});
            } else {
              LogError("note.inline.host_capture_failed", {{"error", capture_error}});
              exit_code_ = 6;
            }
            RECT screen_rect{};
            GetWindowRect(note_window->hwnd(), &screen_rect);
            const std::filesystem::path screen_output = target_dir / "inline-note-screen.png";
            if (CaptureScreenRegionPng(screen_rect, screen_output, &capture_error)) {
              LogInfo("note.inline.screen_capture_done",
                      {{"path", Utf16ToUtf8(screen_output.wstring())}});
            } else {
              LogWarn("note.inline.screen_capture_failed", {{"error", capture_error}});
            }
          } else {
            LogInfo("note.inline.capture_done", {{"path", Utf16ToUtf8(output.wstring())}});
          }
        }
        PostQuitMessage(0);
      } else if (wparam == kTimerCaptureUi) {
        KillTimer(hwnd, kTimerCaptureUi);
        std::string capture_error;
        if (!management_ || !management_->CapturePages(options_.capture_ui_dir, &capture_error)) {
          LogError("ui.capture.failed", {{"error", capture_error}});
          exit_code_ = 4;
        } else {
          OpenEditorShell();
          if (editor_shell_) {
            const i18n::Locale saved_locale = i18n::CurrentLocale();
            const ui::ThemePreference themes[] = {ui::ThemePreference::kDark,
                                                  ui::ThemePreference::kLight};
            const char* theme_names[] = {"dark", "light"};
            const i18n::Locale locales[] = {i18n::Locale::kZhCN, i18n::Locale::kEnUS};
            const char* locale_names[] = {"zh", "en"};
            for (int t = 0; t < 2 && capture_error.empty(); ++t) {
              for (int l = 0; l < 2 && capture_error.empty(); ++l) {
                i18n::SetLocale(locales[l]);
                editor_shell_->OnLanguageChanged();
                editor_shell_->ApplyPreferences(themes[t], settings_.ui_accent);
                const std::filesystem::path path =
                    options_.capture_ui_dir /
                    (std::string("editor-shell-") + theme_names[t] + "-" + locale_names[l] +
                     ".png");
                if (!editor_shell_->CaptureToPng(path, &capture_error)) {
                  LogError("ui.capture.editor_failed", {{"error", capture_error}});
                  exit_code_ = 4;
                }
              }
            }
            i18n::SetLocale(saved_locale);
            editor_shell_->OnLanguageChanged();
          }
          if (exit_code_ == 0) {
            LogInfo("ui.capture.done",
                    {{"dir", Utf16ToUtf8(options_.capture_ui_dir.wstring())}});
          }
        }
        PostQuitMessage(0);
      }
      return 0;
    case WM_TIMECHANGE: {
      // 系统时间跳变不改变番茄钟剩余时长：按本次跳变量平移运行中的截止时刻，
      // 再重绘时钟和重新计算秒/分钟边界。倒计时目标是绝对时刻，不平移。
      const int64_t now_ms = NowUnixMs();
      const int64_t delta = last_tick_wall_ms_ > 0 ? now_ms - last_tick_wall_ms_ : 0;
      if (delta != 0) {
        config::AppConfig candidate = config_;
        bool adjusted = false;
        for (auto& widget : candidate.widgets) {
          if (widget.type != config::WidgetType::kPomodoro || !widget.pomodoro_running) {
            continue;
          }
          widget.pomodoro_deadline_unix_ms += delta;
          adjusted = true;
        }
        if (adjusted) {
          std::string error;
          if (CommitConfig(candidate, &error)) {
            ApplyConfigDiff(config_);
          } else {
            LogWarn("app.time_change.adjust_failed", {{"error", error}});
          }
        }
      }
      RefreshScenes(true);
      TickTimedWidgets(now_ms);
      LogInfo("app.time_changed");
      return 0;
    }
    case WM_WTSSESSION_CHANGE:
      if (wparam == WTS_SESSION_LOCK) {
        session_locked_ = true;
        for (auto& window : windows_) window->SetSessionLocked(true);
        SyncAllDataSubscriptions();
        LogInfo("app.session.locked");
      } else if (wparam == WTS_SESSION_UNLOCK) {
        session_locked_ = false;
        for (auto& window : windows_) {
          window->SetSessionLocked(false);
          window->RequestRender(0);
        }
        RefreshScenes(true);
        SyncAllDataSubscriptions();
        LogInfo("app.session.unlocked");
      }
      return 0;
    case WM_POWERBROADCAST:
      if (wparam == PBT_APMRESUMEAUTOMATIC || wparam == PBT_APMRESUMESUSPEND) {
        for (auto& window : windows_) window->RequestRender(0);
        RefreshScenes(true);
        TickTimedWidgets(NowUnixMs());
        LogInfo("app.power.resume");
      }
      return TRUE;
    case WM_DISPLAYCHANGE:
      SetTimer(hwnd, kTimerReflow, 250, nullptr);
      return 0;
    case WM_SYSCOLORCHANGE:
    case WM_SETTINGCHANGE:
      widget_high_contrast_ = ui::SystemHighContrastEnabled();
      RefreshScenes(true);
      if (wparam == SPI_SETWORKAREA) SetTimer(hwnd, kTimerReflow, 250, nullptr);
      if (settings_.ui_theme == "system") {
        const bool light = WidgetUsesLightTheme();
        for (auto& window : windows_) window->SetLightMode(light);
      }
      return 0;
    case WM_CLOSE:
      PostQuitMessage(0);
      return 0;
    case WM_QUERYENDSESSION:
      return TRUE;
    case WM_ENDSESSION:
      if (wparam) PostQuitMessage(0);
      return 0;
    default:
      break;
  }
  return DefWindowProcW(hwnd, message, wparam, lparam);
}

void App::Shutdown() {
  if (shutting_down_) return;
  shutting_down_ = true;
  LogInfo("app.shutdown.begin");
  // AI 会话窗口先关闭：停止窗口计时器；网络 worker 由服务析构时 join。
  for (auto& entry : chat_windows_) {
    if (entry.second) entry.second->Destroy();
  }
  chat_windows_.clear();
  if (color_picker_) color_picker_.reset();
  if (ai_service_) ai_service_->Stop();
  if (clipboard_service_) clipboard_service_->SetEnabled(false, nullptr);
  if (folder_service_) folder_service_->Stop();
  if (media_service_) media_service_->Stop();
  if (image_cache_) image_cache_->Stop();
  if (panel_service_) {
    panel_service_->CloseAll();
    panel_service_.reset();
  }
  if (message_window_) {
    KillTimer(message_window_, kTimerAttention);
    KillTimer(message_window_, kTimerDesktop);
    KillTimer(message_window_, kTimerWallpaper);
    KillTimer(message_window_, kTimerWeather);
    KillTimer(message_window_, kTimerExit);
    KillTimer(message_window_, kTimerRebuild);
    KillTimer(message_window_, kTimerReflow);
    KillTimer(message_window_, kTimerDayCheck);
    KillTimer(message_window_, kTimerCaptureUi);
    KillTimer(message_window_, kTimerTimedWidgets);
    KillTimer(message_window_, kTimerAi);
    KillTimer(message_window_, kTimerSystem);
    if (hotkey_registered_) {
      UnregisterHotKey(message_window_, kHotkeyEditMode);
      hotkey_registered_ = false;
    }
  }
  if (config_watcher_) config_watcher_->Stop();
  if (data_service_) data_service_->Stop();
  if (inline_note_editor_ && inline_note_editor_->active()) {
    InlineNoteDraft draft;
    if (inline_note_editor_->SnapshotDraft(&draft) && draft.dirty) {
      inline_drafts_[inline_note_editor_->widget_id()] = draft;
    }
    if (!inline_note_editor_->CommitPending()) {
      LogWarn("note.inline.shutdown_unsaved", {{"note", inline_note_editor_->note_id()}});
    }
    inline_note_editor_->DetachForWindowDestroy();
    inline_note_editor_.reset();
  }
  if (note_editor_) {
    note_editor_->Close();
    note_editor_.reset();
  }
  if (editor_shell_) {
    editor_shell_->Destroy();
    editor_shell_.reset();
  }
  if (management_) {
    management_->Close();
    management_.reset();
  }
  if (tray_) tray_->Destroy();
  SaveAllPositions();
  if (!options_.data_dir.empty()) {
    std::string state_error;
    runtime_state_.Save(&state_error);
    if (content_ready_ && content_.saved_revision() != content_.revision()) {
      const content::Result result = content_.RetrySave();
      if (!result.ok()) LogWarn("content.shutdown.save_failed", {{"error", result.message}});
    }
    if (!options_.diagnostics_path.empty()) WriteDiagnostics(options_.diagnostics_path);
  }
  DestroyWindows();
  if (supervisor_) {
    supervisor_->Shutdown();
    supervisor_.reset();
  }
  desktop_layer_.UnbindAll();
  if (session_notifications_ && message_window_) {
    WTSUnRegisterSessionNotification(message_window_);
    session_notifications_ = false;
  }
  // 先停止后台服务和完成回调，再销毁消息窗口，避免晚到通知指向已销毁 HWND。
  if (weather_provider_) {
    weather_provider_->Stop();
    weather_provider_.reset();
  }
  wallpaper_.Shutdown();
  if (message_window_) {
    DestroyWindow(message_window_);
    message_window_ = nullptr;
  }
  render_device_.Shutdown();
  if (instance_mutex_) {
    CloseHandle(instance_mutex_);
    instance_mutex_ = nullptr;
  }
  if (com_initialized_) {
    CoUninitialize();
    com_initialized_ = false;
  }
  LogInfo("app.shutdown.done");
  Logger::Get().Flush();
}

std::string App::DiagnosticsJson() const {
  const std::filesystem::path temporary =
      options_.data_dir / L"diagnostics" / L"diagnostics-current.json";
  WriteDiagnostics(temporary);
  std::string content;
  std::string error;
  if (!path::ReadFileToString(temporary, 8 * 1024 * 1024, &content, &error)) return "{}";
  return content;
}

bool App::WriteValidateResult(const std::filesystem::path& path, bool ok,
                              const std::vector<std::string>& errors) const {
  std::string output = "{\"ok\":";
  output += ok ? "true" : "false";
  output += ",\"errors\":[";
  bool first = true;
  for (const auto& error : errors) {
    if (!first) output += ",";
    first = false;
    output += "\"";
    output += JsonEscape(error);
    output += "\"";
  }
  output += "]}\n";
  std::string error;
  return path::WriteFileAtomic(path, output, &error);
}

bool ParseCommandLine(int argc, wchar_t** argv, AppOptions* options, std::string* error) {
  if (!options) return false;
  const std::filesystem::path exe_dir = path::ExecutableDirectory();
  options->config_dir = FindConfigDirectory(exe_dir);
  options->schema_dir = FindSchemaDirectory(options->config_dir, exe_dir);
  options->plugin_root = FindPluginRoot(exe_dir);
  options->worker_path = exe_dir / L"plugin_worker.exe";
  options->data_dir = LocalAppDataDirectory();
  for (int i = 1; i < argc; ++i) {
    const std::wstring arg = argv[i];
    auto next_value = [&](std::wstring* value) {
      if (i + 1 >= argc) return false;
      *value = argv[++i];
      return true;
    };
    auto next_path = [&](std::filesystem::path* value) {
      std::wstring text;
      if (!next_value(&text)) return false;
      *value = path::GetFullPath(text);
      return true;
    };
    if (arg == L"--config") {
      if (!next_path(&options->config_dir)) return false;
      options->config_explicit = true;
      options->schema_dir = FindSchemaDirectory(options->config_dir, exe_dir);
    } else if (arg == L"--data-dir") {
      if (!next_path(&options->data_dir)) return false;
    } else if (arg == L"--schemas") {
      if (!next_path(&options->schema_dir)) return false;
    } else if (arg == L"--plugins") {
      if (!next_path(&options->plugin_root)) return false;
    } else if (arg == L"--worker") {
      if (!next_path(&options->worker_path)) return false;
    } else if (arg == L"--log") {
      if (!next_path(&options->log_path)) return false;
    } else if (arg == L"--diagnostics") {
      if (!next_path(&options->diagnostics_path)) return false;
    } else if (arg == L"--exit-after") {
      std::wstring value;
      if (!next_value(&value)) return false;
      int64_t parsed = 0;
      if (!ParseInt64Strict(Utf16ToUtf8(value), &parsed) || parsed < 0 ||
          parsed > 3600000) {
        return false;
      }
      options->exit_after_ms = static_cast<int>(parsed);
    } else if (arg == L"--log-level") {
      std::wstring value;
      if (!next_value(&value)) return false;
      if (!ParseLogLevel(Utf16ToUtf8(value), &options->log_level)) return false;
    } else if (arg == L"--no-tray") {
      options->no_tray = true;
    } else if (arg == L"--no-live-wallpaper") {
      options->live_wallpaper = false;
    } else if (arg == L"--capture-live-wallpaper") {
      if (!next_path(&options->capture_live_wallpaper_dir)) return false;
    } else if (arg == L"--ignore-runtime-state") {
      options->ignore_runtime_state = true;
    } else if (arg == L"--simulate-device-rebuild") {
      options->simulate_device_rebuild = true;
    } else if (arg == L"--try-sandbox") {
      options->try_sandbox = true;
    } else if (arg == L"--open-manager") {
      options->open_manager = true;
    } else if (arg == L"--test-fail-content-writes") {
      options->fail_content_writes = true;
    } else if (arg == L"--ui-self-test") {
      options->ui_self_test = true;
      options->open_manager = true;
    } else if (arg == L"--ai-self-test") {
      options->ai_self_test = true;
    } else if (arg == L"--ai-probe-self-test") {
      options->ai_probe_self_test = true;
    } else if (arg == L"--capture-workspaces") {
      if (!next_path(&options->capture_workspaces)) return false;
    } else if (arg == L"--calendar") {
      options->workspace = 1;
    } else if (arg == L"--todo") {
      options->workspace = 2;
    } else if (arg == L"--notes") {
      options->workspace = 3;
    } else if (arg == L"--clock") {
      options->workspace = 4;
    } else if (arg == L"--capture-ui") {
      if (!next_path(&options->capture_ui_dir)) return false;
    } else if (arg == L"--capture-widgets") {
      if (!next_path(&options->capture_widgets_dir)) return false;
    } else if (arg == L"--capture-widget-scenes") {
      if (!next_path(&options->capture_widget_scenes_dir)) return false;
    } else if (arg == L"--capture-inline-note") {
      if (!next_path(&options->capture_inline_note_dir)) return false;
    } else if (arg == L"--test-editor") {
      if (!next_path(&options->test_editor_dir)) return false;
    } else if (arg == L"--capture-menu") {
      if (!next_path(&options->capture_menu_dir)) return false;
    } else if (arg == L"--test-inline-note") {
      if (!next_path(&options->test_inline_note_dir)) return false;
    } else if (arg == L"--test-win-d") {
      if (!next_path(&options->test_win_d_dir)) return false;
    } else if (arg == L"--test-editor-interaction") {
      if (!next_path(&options->test_editor_interaction_dir)) return false;
    } else if (arg == L"--test-todo-panel") {
      if (!next_path(&options->test_todo_panel_dir)) return false;
    } else if (arg == L"--test-weather") {
      if (!next_path(&options->test_weather_dir)) return false;
    } else if (arg == L"--autostart") {
      // Accepted so the per-user startup entry can launch normally.
    } else if (arg == L"--validate") {
      options->validate_only = true;
    } else if (arg == L"--capabilities") {
      options->list_capabilities = true;
    } else if (arg == L"--version") {
      WriteStdout(std::string(DW_VERSION) + " (" + DW_GIT_COMMIT + ")\n");
      return false;
    } else if (arg == L"--help" || arg == L"-h") {
      WriteStdout(
          "desktop_widget [--config DIR] [--data-dir DIR] [--schemas DIR] [--plugins DIR]\n"
          "  [--worker PATH] [--log PATH] [--log-level LEVEL] [--no-tray]\n"
          "  [--ignore-runtime-state] [--simulate-device-rebuild] [--try-sandbox]\n"
          "  [--open-manager] [--test-fail-content-writes] [--autostart]\n"
          "  [--capture-ui DIR] [--capture-widgets DIR] [--capture-widget-scenes DIR]\n"
          "  [--capture-live-wallpaper DIR]\n"
          "  [--capture-inline-note DIR] [--test-editor DIR]\n"
          "  [--capture-menu DIR] [--test-inline-note DIR] [--test-win-d DIR]\n"
          "  [--test-editor-interaction DIR] [--test-todo-panel DIR] [--test-weather DIR]\n"
          "  [--ui-self-test] [--ai-self-test] [--ai-probe-self-test] [--no-live-wallpaper]\n"
          "  [--exit-after MS] [--diagnostics PATH] [--validate] [--capabilities]\n"
          "  [--version]\n");
      return false;
    } else {
      if (error) *error = "unknown command line option";
      return false;
    }
  }
  return true;
}

int RunValidate(const AppOptions& options) {
  std::vector<std::string> errors;
  config::AppConfig config;
  const config::LoadResult result = config::Load(options.config_dir, options.schema_dir, &config);
  if (!result.ok) {
    for (const auto& load_error : result.errors) errors.push_back(load_error.ToString());
  } else {
    plugin::Catalog catalog;
    std::string catalog_error;
    if (!catalog.Load(options.plugin_root, options.schema_dir, &catalog_error)) {
      errors.push_back(catalog_error);
    }
    if (!catalog.last_error().empty()) errors.push_back(catalog.last_error());
  }
  const bool ok = errors.empty();
  std::string output = ok ? "configuration is valid\n" : "configuration is invalid\n";
  for (const auto& error : errors) output += "  - " + error + "\n";
  WriteStdout(output);
  if (!options.diagnostics_path.empty()) {
    std::string json = "{\"ok\":";
    json += ok ? "true" : "false";
    json += ",\"errors\":[";
    bool first = true;
    for (const auto& error : errors) {
      if (!first) json += ",";
      first = false;
      json += "\"" + JsonEscape(error) + "\"";
    }
    json += "],\"command\":\"--validate\"}\n";
    std::string write_error;
    path::WriteFileAtomic(options.diagnostics_path, json, &write_error);
  }
  return ok ? 0 : 2;
}

int RunListCapabilities(const AppOptions& options) {
  const std::string output =
      "{\n"
      "  \"version\": \"" DW_VERSION "\",\n"
      "  \"backends\": [\"directcomposition\", \"layered-updatelayeredwindow\"],\n"
      "  \"default_backend\": \"directcomposition\",\n"
      "  \"input_modes\": [\"none\", \"drag\", \"interactive\", \"local\"],\n"
      "  \"locales\": [\"zh-CN\", \"en-US\"],\n"
      "  \"widget_types\": [\"rect\", \"text\", \"clock\", \"analog-clock\", \"date\", "
      "\"image\", \"data\", \"battery\", \"plugin\", \"note\", \"todo\", \"calendar\", "
      "\"schedule\", \"countdown\", \"stopwatch\", \"pomodoro\", \"habit\", \"timetable\", "
      "\"goal\", \"weather\", \"control-center\", \"toggle\", \"folder\", \"media\", "
      "\"clipboard\", \"quick-launch\", \"links\", \"search\", \"slideshow\", \"quote\", "
      "\"calculator\", \"converter\", \"color-picker\", \"translate\", \"ai-chat\", "
      "\"dice\", \"game-2048\", \"minesweeper\", \"tic-tac-toe\", \"stack\", \"group\", "
      "\"glass\", \"template\"],\n"
      "  \"grid_spans\": [[1,1],[1,2],[2,1],[2,2],[2,4],[4,2],[4,4]],\n"
      "  \"plugin_isolation\": \"separate plugin_worker process per package + Job object\",\n"
      "  \"sandbox\": \"not implemented (process/Job isolation only)\",\n"
      "  \"script_host\": \"not implemented\",\n"
      "  \"windows11_24h2_verified\": false\n"
      "}\n";
  WriteStdout(output);
  if (!options.diagnostics_path.empty()) {
    std::string write_error;
    path::WriteFileAtomic(options.diagnostics_path, output, &write_error);
  }
  return 0;
}

int RunApp(HINSTANCE instance, const AppOptions& options) {
  App app;
  return app.Run(instance, options);
}

}  // namespace dw::app
