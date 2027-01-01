/*
 * 功能：宿主生命周期、窗口/内容/插件/数据服务编排与管理入口。
 * 主要函数：Run、Initialize、ApplyConfigDiff、OnData、OpenManagerWindow。
 * 生命周期：App 在 UI 线程拥有配置、内容存储、GPU 设备、窗口与子窗口；
 * 数据线程只发布不可变快照，逐帧绘制不读取文件或采样系统数据。
 */
#include "widget/content_labels.h"
#include "i18n/localization.h"
#include "app/app.h"
#include "workspace/schedule/course_window.h"
#include "widget/offline_translation.h"
#include "app/profile/autostart.h"
#include "app/profile/profile_paths.h"
#include "app/profile/startup_modes.h"
#include "app/ai/offline_worker.h"
#include "content/organizer_store.h"
#include "app/organizer/organizer_ui.h"
#include <shlobj.h>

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

#include "workspace/chat_window.h"
#include "app/ai/ai_chat_input.h"
#include "workspace/tools/color_picker.h"
#include "workspace/shared/input_dialog.h"
#include "app/desktop/layout_service.h"
#include "widget/scene_builder.h"
#include "workspace/schedule/todo_panel.h"
#include "app/desktop/tray.h"
#include "workspace/weather/weather_panel.h"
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
constexpr UINT kMessagePreferences = WM_APP + 13;
#ifdef DW_ACCEPTANCE_HOST
constexpr UINT_PTR kTimerEditorAcceptance = 10;
constexpr UINT_PTR kTimerWinD = 14;
constexpr UINT_PTR kTimerEditorInteraction = 15;
constexpr UINT_PTR kTimerTodoPanel = 17;
constexpr UINT_PTR kTimerWeatherAcceptance = 19;
constexpr UINT_PTR kTimerUiSelfTest = 22;
constexpr UINT_PTR kTimerAiSelfTest = 23;
constexpr UINT_PTR kTimerAiProbe = 24;
#endif
constexpr UINT_PTR kTimerAttention = 173;
constexpr UINT_PTR kTimerDesktop = 1;
constexpr UINT_PTR kTimerCaptureUi = 7;
constexpr UINT_PTR kTimerExit = 2;
constexpr UINT_PTR kTimerRebuild = 3;
constexpr UINT_PTR kTimerReflow = 4;
constexpr UINT_PTR kTimerDayCheck = 5;
constexpr UINT_PTR kTimerTimedWidgets = 8;
constexpr UINT_PTR kTimerCaptureMenu = 11;
constexpr UINT_PTR kTimerWallpaper = 16;
constexpr UINT_PTR kTimerWeather = 18;
constexpr UINT_PTR kTimerQuotes = 0x5132;
constexpr UINT_PTR kTimerAi = 13;
constexpr UINT_PTR kTimerCaptureWidgets = 20;
constexpr UINT_PTR kTimerSystem = 21;
constexpr UINT_PTR kTimerLiveWallpaperEvidence = 25;
constexpr UINT_PTR kTimerCaptureWidgetScenes = 26;
constexpr int kHotkeyEditMode = 1;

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

// 窗口消息携带后台发布的快照，由接收端释放。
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
    return std::filesystem::path(L".") / L"PaneBloom";
  }
  return std::filesystem::path(std::wstring(buffer, length)) / L"PaneBloom";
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
  system_accent_=ui::SystemAccentColor();
  options_ = options;
  instance_ = instance;
  version_ = DW_VERSION;
  started_at_ = std::chrono::steady_clock::now();
  if (!Initialize()) {
    Shutdown();
    return duplicate_instance_ ? 0 : (exit_code_ != 0 ? exit_code_ : 2);
  }
  // 仅向本次更新指定的程序目录一次性回执写入已启动的版本号。
  wchar_t ack[32768]{};
  DWORD ackLength=GetEnvironmentVariableW(L"PANEBLOOM_UPDATE_ACK",ack,32768);
  if(ackLength && ackLength<32768 && !settings_.read_only && content_ready_){
    const std::filesystem::path file(ack);
    auto leaf=file.filename().wstring();
    constexpr std::wstring_view prefix=L".panebloom-ack-";
    if(file.parent_path()==path::ExecutableDirectory() && leaf.starts_with(prefix) &&
       leaf.size()==prefix.size()+32 && leaf.find_first_not_of(L"0123456789abcdef",prefix.size())==leaf.npos){
      auto h=CreateFileW(ack,GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
      if(h!=INVALID_HANDLE_VALUE){
        DWORD bytes=0;
        WriteFile(h,version_.data(),static_cast<DWORD>(version_.size()),&bytes,nullptr);
        CloseHandle(h);
      }
    }
    SetEnvironmentVariableW(L"PANEBLOOM_UPDATE_ACK",nullptr);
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
  if(!pending_profile_.empty()){
    namespace fs=std::filesystem;
    std::error_code ec;
    auto backup=options_.data_dir;
    backup+=L".backup-"+std::to_wstring(NowUnixMs());
    fs::rename(options_.data_dir,backup,ec);
    if(!ec){
      fs::rename(pending_profile_,options_.data_dir,ec);
      if(ec){
        std::error_code restored;
        fs::rename(backup,options_.data_dir,restored);
      }
    }
    if(ec){
      ShowAlert(nullptr,i18n::TW(i18n::S::kImportFailed),L"PaneBloom",MB_ICONERROR);
      return 2;
    }
    ShellExecuteW(nullptr,L"open",path::ExecutablePath().c_str(),L"--open-manager",nullptr,SW_SHOWNORMAL);
  }
  return exit_code_ != 0 ? exit_code_ : result;
}

bool App::Initialize() {
  std::string directory_error;
  options_.data_dir=path::GetFullPath(options_.data_dir);
  const auto mutex_name=L"Local\\PaneBloom.Instance."+profile::Id(options_.data_dir);
  instance_mutex_ = CreateMutexW(nullptr, FALSE, mutex_name.c_str());
  if (!instance_mutex_) {
    LogError("app.mutex.failed", {{"error", Win32ErrorText(GetLastError())}});
    exit_code_ = 2;
    return false;
  }
  if (GetLastError() == ERROR_ALREADY_EXISTS) {
    duplicate_instance_ = true;
    exit_code_ = 0;
    return false;
  }

  try {
    namespace fs=std::filesystem;
    wchar_t language[32]{};
    GetPrivateProfileStringW(L"Install",L"Language",L"zh-CN",language,32,
      (path::ExecutableDirectory()/L"installed.ini").c_str());
    if(!_wcsicmp(language,L"en-US"))settings_.locale=i18n::Locale::kEnUS;
    i18n::SetLocale(settings_.locale);
    auto src=options_.import_from;
    if(src.empty()&&!options_.explicit_data_dir&&!options_.config_explicit&&!options_.no_tray&&!fs::exists(options_.data_dir)){
      auto old=LocalAppDataDirectory();
      if(!profile::HasData(old))old=old.parent_path()/L"DesktopWidget";
      if(profile::HasData(old)){
        auto msg=std::wstring(i18n::TW(i18n::S::kImportLegacy))+L"\n"+old.wstring()+L"\n→ "+options_.data_dir.wstring();
        auto choice=ShowAlert(nullptr,msg.c_str(),L"PaneBloom",MB_YESNOCANCEL|MB_DEFBUTTON2);
        if(choice==IDCANCEL)return false;
        if(choice==IDYES)src=old;
      }
    }
    if(!src.empty()&&!profile::Import(src,options_.data_dir))throw std::runtime_error("import");
  }catch(const std::exception&){
    if(!options_.no_tray)ShowAlert(nullptr,i18n::TW(i18n::S::kImportFailed),L"PaneBloom",MB_ICONERROR);
    exit_code_=2;return false;
  }
  if(!path::EnsureDirectory(options_.data_dir,&directory_error)){exit_code_=2;return false;}
  if (options_.config_dir.empty()) options_.config_dir = FindConfigDirectory(path::ExecutableDirectory());
  options_.config_dir = path::GetFullPath(options_.config_dir);
  if (options_.schema_dir.empty()) {
    options_.schema_dir = FindSchemaDirectory(options_.config_dir, path::ExecutableDirectory());
  }
  options_.schema_dir = path::GetFullPath(options_.schema_dir);
  packaged_config_dir_ = options_.config_dir;
  const auto& design = ui::LoadTokensOnce(
      path::ExecutableDirectory() / L"resources" / L"design_tokens.json", nullptr);
  widget_card_tokens_ = &design.widget_card;
  wallpaper_.SetGlassEdgeStyle(design.glass_edge);
  if (options_.log_path.empty()) {
    options_.log_path = options_.data_dir / L"logs" / L"panebloom.log";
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

  const HRESULT com = OleInitialize(nullptr);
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
  SetSheetDevice(&render_device_, &wallpaper_);
  ui::Window::shared_device=&render_device_;
  ui::PopupMenu::SetContextTheme([this] {
    return settings_.ui_theme == "dark" ||
           (settings_.ui_theme != "light" && ui::SystemUsesDarkTheme());
  });
  ui::PopupMenu::SetContextGlass([this, glassBlur=design.context_menu.glass_blur_dip,
                                plainBlur=design.popup_edge.gaussian_blur_dip](
      const RECT& bounds, float dpi, float radius, ui::MenuMaterial mode, const ui::Color& fill) {
    config::Widget card;
    card.type=config::WidgetType::kRect;
    const bool plain=mode==ui::MenuMaterial::Blur;
    card.material=plain?"plain":"glass";
    auto params=window::WidgetWindow::GlassSettings(card,&settings_.glass);
    params.blur=plain?plainBlur:glassBlur;
    params.background_opacity=1.f;
    return wallpaper_.PrepareGlass(bounds,dpi,radius,params,nullptr,
                                   plain?ui::Color{0,0,0,0}:fill);
  }, [this] {
    if (settings_.menu_material=="solid") return ui::MenuMaterial::Solid;
    if (settings_.menu_material=="blur") return ui::MenuMaterial::Blur;
    return ui::MenuMaterial::Glass;
  });
  static gfx::WallpaperBackdrop* background=nullptr;
  background=&wallpaper_;
  ui::Window::wallpaper=[](ID2D1RenderTarget* target,HWND hwnd,float dpi){
    RECT r{}; GetClientRect(hwnd,&r);
    MapWindowPoints(hwnd,nullptr,reinterpret_cast<POINT*>(&r),2);
    if(auto view=static_cast<ui::Window*>(GetPropW(hwnd,L"DW.Workspace")))view->MarkWallpaperUsed();
    return background->Draw(target,r,dpi,nullptr);
  };
  // 工作线程完成后只投递合并通知；UI 线程取走快照并准备 GPU 位图。
  wallpaper_.SetCompletionCallback([recipient=message_window_] {
    PostMessageW(recipient, kMessageWallpaperReady, 0, 0);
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
  } else {
    LogInfo("plugin.catalog.ready", {{"packages", std::to_string(supervisor_->catalog().packages().size())},
                                    {"worker_policy","on_demand"}});
  }

  std::filesystem::path desktop;
#ifdef DW_ACCEPTANCE_HOST
  // 测试宿主的收纳只使用隔离桌面，包括异常退出后的恢复。
  desktop=options_.data_dir/L"test-desktop";
  std::error_code desktop_error;
  std::filesystem::create_directories(desktop,desktop_error);
  if(desktop_error)return false;
#else
  PWSTR desktopPath=nullptr;
  if(SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Desktop,0,nullptr,&desktopPath))){
    desktop=desktopPath;
    CoTaskMemFree(desktopPath);
  }
#endif
  if(!desktop.empty()){
    organizer::store.Load(options_.data_dir/L"organizer",desktop);
    if(!organizer::store.Sync([this](const std::string& id){
      auto* card=config_.FindWidget(id);return card&&card->type==config::WidgetType::kOrganizer;
    }))LogWarn("organizer.recovery.failed");
  }
  if (!CreateWindows()) LogError("app.windows.none");

  data_service_ = std::make_unique<data::Service>();
  data_service_->history_file=options_.data_dir/L"monitor"/L"metrics.bin";
  atlas::Start(message_window_, options_.data_dir);
  weather_provider_ = std::make_unique<data::WeatherProvider>();
#ifdef DW_ACCEPTANCE_HOST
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
#endif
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
#ifdef DW_ACCEPTANCE_HOST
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
#endif

  audio_service_ = std::make_unique<system::AudioService>();
  if (!audio_service_->Initialize(&log_error)) {
    LogWarn("system.audio.unavailable", {{"error", log_error}});
  }
  brightness_service_ = std::make_unique<system::BrightnessService>();
  if (!brightness_service_->Initialize(&log_error)) {
    LogWarn("system.brightness.unavailable", {{"error", log_error}});
  }
  monitor_window_=std::make_unique<MonitorWindow>(*data_service_,audio_service_.get(),brightness_service_.get());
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
    atlas::Request(widget);
    if (widget.type == config::WidgetType::kWeather) RequestWeatherFor(widget, false);
  }
  SetTimer(message_window_, kTimerWeather, 60000, nullptr);
  SetTimer(message_window_, kTimerQuotes, 30000, nullptr);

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
  last_icons_=desktop_layer_.IconsVisible();
  SetTimer(message_window_,0x5142,250,nullptr);
  // 首帧先使用实色回退；后台来源就绪后短周期推进，稳定后停止快速轮询。
  SetTimer(message_window_, kTimerWallpaper, 200, nullptr);
  SetTimer(message_window_, kTimerDayCheck, 30000, nullptr);
  SetTimer(message_window_, kTimerTimedWidgets, 1000, nullptr);
  SetTimer(message_window_, kTimerSystem, 1000, nullptr);
  TickTimedWidgets(NowUnixMs());
  if (options_.workspace==6 || options_.workspace==7) OpenAtlas(options_.workspace==6, "");
  else if (options_.workspace==8) OpenAiChat({});
  else if (options_.workspace==14) {config::Widget card;card.id="standalone";OpenCalculator(card);}
  else if (options_.workspace==5) OpenMonitor();
  else if (options_.workspace) OpenWorkspace(options_.workspace);
  if (!options_.capture_workspaces.empty()) {
    std::filesystem::create_directories(options_.capture_workspaces);
    for (int page = 1; page <= 5; ++page) {
      OpenWorkspace(page==5?9:page);
      ui::Window* views[] = {calendar_window_.get(), todo_window_.get(), notes_window_.get(), clock_window_.get(), courses_.get()};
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
  if (!options_.no_tray && !options_.config_explicit &&
      !options_.explicit_data_dir &&
      (settings_.read_only || settings_.autostart))
    PostMessageW(message_window_, kMessagePreferences, 0, 0);
  const bool guide = fresh_data_ && !options_.config_explicit && !options_.no_tray &&
                     !options_.workspace && options_.capture_ui_dir.empty();
  if (guide || options_.open_manager || settings_.open_manager_on_start ||
      !options_.capture_ui_dir.empty()) {
    PostMessageW(message_window_, kMessageOpenManager, guide, 0);
  }
  if (!options_.capture_ui_dir.empty()) {
    SetTimer(message_window_, kTimerCaptureUi, 1500, nullptr);
  }
#ifdef DW_ACCEPTANCE_HOST
  if (options_.ui_self_test) {
    SetTimer(message_window_, kTimerUiSelfTest, 1200, nullptr);
  }
#endif
  if (!options_.capture_widgets_dir.empty()) {
    SetTimer(message_window_, kTimerCaptureWidgets, 2200, nullptr);
  }
  if (!options_.capture_widget_scenes_dir.empty()) {
    SetTimer(message_window_, kTimerCaptureWidgetScenes, 2200, nullptr);
  }
  if (!options_.capture_live_wallpaper_dir.empty()) {
    SetTimer(message_window_, kTimerLiveWallpaperEvidence, 6000, nullptr);
  }
#ifdef DW_ACCEPTANCE_HOST
  if (!options_.test_editor_dir.empty()) {
    SetTimer(message_window_, kTimerEditorAcceptance, 1500, nullptr);
  }
#endif
  if (!options_.capture_menu_dir.empty()) {
    SetTimer(message_window_, kTimerCaptureMenu, 800, nullptr);
  }
#ifdef DW_ACCEPTANCE_HOST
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
#endif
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
  fresh_data_ = !path::PathExists(options_.data_dir / L"settings.json") &&
                !path::PathExists(options_.data_dir / L"content" / L"content.json") &&
                !path::PathExists(options_.data_dir / L"config" / L"widget.json");
  settings_.Load(options_.data_dir, &error);
  if(!options_.explicit_data_dir&&!options_.no_tray)startup::Observe(path::ExecutablePath(),settings_);
  layout_service::SetWidgetScale(settings_.widget_scale);
  if (!error.empty()) LogWarn("settings.load_warning", {{"error", error}});
  i18n::SetLocale(settings_.locale);
  SetSheetPreferences(settings_.ui_material,WidgetUsesLightTheme());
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

  content_.Load(options_.data_dir, &error);
  content_ready_ = true;
  if (!error.empty()) {
    last_content_warning_ = error;
    LogWarn("content.load_warning", {{"error", error}});
  } else if (!content_.load_warning().empty()) {
    last_content_warning_ = content_.load_warning();
    LogWarn("content.recovered", {{"detail", content_.load_warning()}});
  }
#ifdef DW_ACCEPTANCE_HOST
  if (options_.fail_content_writes) content_.SetFailWritesForTest(true);
#endif
  SeedUserContent();

  if (!LoadConfiguration(true)) {
    if (!options_.no_tray && !options_.config_explicit && !options_.exit_after_ms)
      ShowAlert(nullptr, i18n::TW(i18n::S::kConfigRecovery), i18n::TW(i18n::S::kBrandName),
                MB_OK | MB_ICONERROR);
    exit_code_ = 2;
    return false;
  }
  if (!EnsureWidgetContentIds(&config_, &error)) {
    LogWarn("config.content_ids.failed", {{"error", error}});
    if (!options_.no_tray && !options_.config_explicit && !options_.exit_after_ms)
      ShowAlert(nullptr, Wide(error.c_str()).c_str(), i18n::TW(i18n::S::kBrandName),
                MB_OK | MB_ICONWARNING);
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
  const bool first_run = fresh_data_ && !settings_.welcome_note_created;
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

bool App::ApplyConfigDiff(const config::AppConfig& candidate) {
  const auto hasBox=[this](const std::string& id){
    const auto* card=config_.FindWidget(id);
    return card && card->type==config::WidgetType::kOrganizer;
  };
  const auto& entries=organizer::store.entries;
  if(std::any_of(entries.begin(),entries.end(),[&](const auto& e){return !hasBox(e.box);})){
    const bool restored=organizer::store.Sync(hasBox);
    organizer::RefreshViews();
    if(!restored){
      LogWarn("organizer.restore.failed");
      ShowAlert(nullptr,i18n::TW(i18n::S::kUiBoxAgain),i18n::TW(i18n::S::kTypeOrganizer),MB_OK);
    }
  }
  for (const auto& card : candidate.widgets) atlas::Request(card);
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
  LocalizeClock();
  ui::Window::RefreshOpenWindows();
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
  const bool was_registered = hotkey_registered_;
  const UINT previous_modifiers = hotkey_modifiers_, previous_key = hotkey_virtual_key_;
  const auto previous_text = settings_.edit_shortcut;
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
  const auto shortcut = config::FormatShortcut(modifiers, virtual_key);
  if (settings_.edit_shortcut != shortcut) {
    settings_.edit_shortcut = shortcut;
    std::string save_error;
    if (!settings_.Save(&save_error)) {
      LogWarn("settings.save_failed", {{"error", save_error}});
      UnregisterHotKey(message_window_, kHotkeyEditMode);
      hotkey_modifiers_ = previous_modifiers;
      hotkey_virtual_key_ = previous_key;
      settings_.edit_shortcut = previous_text;
      hotkey_registered_ = was_registered && RegisterHotKey(
          message_window_, kHotkeyEditMode, previous_modifiers, previous_key);
      if (error) *error = save_error;
      return false;
    }
  }
  LogInfo("app.hotkey.registered", {{"shortcut", settings_.edit_shortcut}});
  return true;
}

bool App::SetAutostart(bool enabled, std::string* error) {
  if(!enabled){
    auto exe=path::ExecutablePath();
    if(settings_.read_only||startup::RemoveStartup(exe)!=0){
      startup::Observe(exe,settings_);
      if(error)*error=i18n::T(i18n::S::kStartupVerify);
      return false;
    }
    settings_.autostart=false;
    if(settings_.Save(error))return true;
    std::string rollback;
    if(!SetAutostart(true,&rollback))startup::Observe(exe,settings_);
    return false;
  }
  if(settings_.startup_method!="registry"){
    std::string reason;
    auto exe=path::ExecutablePath();
    if(!startup::Alternative(exe,settings_.startup_method,enabled,&reason)){if(error)*error=reason;return false;}
    bool old=settings_.autostart;settings_.autostart=enabled;
    if(settings_.Save(error))return true;
    settings_.autostart=old;
    if(!startup::Alternative(exe,settings_.startup_method,!enabled,&reason)&&error)*error+=" / "+reason;
    return false;
  }
  HKEY key = nullptr;
  const auto rc = RegCreateKeyExW(HKEY_CURRENT_USER, startup::kKey, 0, nullptr, 0,
                                  KEY_QUERY_VALUE | KEY_SET_VALUE, nullptr, &key, nullptr);
  if (rc != ERROR_SUCCESS) {
    if (error) *error = Win32ErrorText(static_cast<unsigned long>(rc));
    return false;
  }
  const bool ok = startup::Apply(key, path::ExecutablePath(), settings_, enabled, error, startup::RunName(key,path::ExecutablePath()).c_str());
  RegCloseKey(key);
  if (!ok) return false;
  LogInfo("settings.autostart", {{"enabled", enabled ? "true" : "false"}});
  return true;
}

void App::NotifyContentChanged() {
  if (calendar_window_) calendar_window_->Refresh();
  if(courses_)courses_->Refresh();
  if (todo_window_) todo_window_->Refresh();
  if (notes_window_) notes_window_->Refresh();
  RefreshScenes(false);
  if (panel_service_) panel_service_->RefreshAll();
  if (management_) management_->OnContentChanged();
}

void App::RefreshUsageCards() {
  for(const auto& item:windows_)if(item->config().type==config::WidgetType::kScreenTime)item->RequestRender(0);
}

void App::NotifySettingsChanged() {
  if(std::abs(layout_service::WidgetScale()-settings_.widget_scale)>.0001){
    layout_service::SetWidgetScale(settings_.widget_scale);
    ReflowForDisplayChange();
  }
  if(chat_window_) {
    ui::ThemePreference pref=ui::ThemePreference::kSystem;
    ui::ParseThemePreference(settings_.ui_theme,&pref);
    chat_window_->SetTheme(pref,settings_.ui_accent);
  }
  ui::ThemePreference currentTheme=ui::ThemePreference::kSystem;
  ui::ParseThemePreference(settings_.ui_theme,&currentTheme);
  for(auto& item:calculators_) if(item.second->hwnd())item.second->SetTheme(currentTheme,settings_.ui_accent);
  if(monitor_window_) {
    if(monitor_window_->hwnd())monitor_window_->SetTheme(currentTheme,settings_.ui_accent);
    monitor_window_->SetActivity(settings_.task_style=="activity");
  }
  SetSheetPreferences(settings_.ui_material,WidgetUsesLightTheme());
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

#ifdef DW_ACCEPTANCE_HOST
#include "gui/app_panels_acceptance.inc"
#endif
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

#ifdef DW_ACCEPTANCE_HOST
#include "gui/app_acceptance.inc"
#endif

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
  if (management_ && !IsIconic(management_->hwnd())) management_->Invalidate();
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

void App::OpenAtlas(bool map, std::string id, std::string code) {
  ui::ThemePreference theme=ui::ThemePreference::kSystem;
  ui::ParseThemePreference(settings_.ui_theme,&theme);
  (map?maps_:stocks_).Open(id,code,theme,settings_.ui_accent);
}

void App::OpenCalculator(const config::Widget& card) {
  auto& view=calculators_[card.id];
  if(!view) {
    view=std::make_unique<CalculatorWindow>();
    view->copy=[this](const std::string& text){SetClipboardText(text);};
    widget::Settings initial(card);
    auto expr=initial.GetString("expression","",64);
    if(!expr.empty() && expr.find_first_not_of("0123456789.eE+-*/()")==std::string::npos) {
      view->model.entry=expr;view->model.fresh=false;
    }
  }
  if(!view->hwnd()) {
    ui::Window::Options spec;
    spec.class_name=L"PaneBloomCalculator";spec.title=i18n::TW(i18n::S::kUiCalcLabel);spec.inset_sidebar=true;
    spec.width_dip=322;spec.height_dip=550;spec.min_width_dip=300;spec.min_height_dip=450;
    spec.close_hides=true;
    std::string error;
    if(!view->Create(nullptr,spec,&error)) {ShowAlert(nullptr,Utf8ToUtf16(error).c_str(),i18n::TW(i18n::S::kUiCalcLabel),MB_OK);return;}
  }
  ui::ThemePreference pref=ui::ThemePreference::kSystem;
  ui::ParseThemePreference(settings_.ui_theme,&pref);
  view->SetTheme(pref,settings_.ui_accent);
  ShowWindow(view->hwnd(),IsIconic(view->hwnd())?SW_RESTORE:SW_SHOW);
  SetForegroundWindow(view->hwnd());
}

void App::OpenMonitor() {
  if(!monitor_window_) return;
  auto& view=*monitor_window_;
  if(!view.hwnd()) {
    ui::Window::Options spec;
    spec.class_name=L"DesktopWidgetMonitorWindow";spec.double_click=true;
    spec.title=i18n::TW(i18n::S::kTypeData);
    spec.width_dip=960;spec.height_dip=660;spec.min_width_dip=790;spec.min_height_dip=560;
    spec.inset_sidebar=true;
    std::string err;
    if(!view.Create(nullptr,spec,&err)) {ShowAlert(nullptr,Wide(err.c_str()).c_str(),i18n::TW(i18n::S::kTypeData),MB_OK);return;}
  }
  ui::ThemePreference theme=ui::ThemePreference::kSystem;
  ui::ParseThemePreference(settings_.ui_theme,&theme);
  view.SetTheme(theme,settings_.ui_accent);
  ShowWindow(view.hwnd(),IsIconic(view.hwnd())?SW_RESTORE:SW_SHOW);
  SetForegroundWindow(view.hwnd());
  view.SetActivity(settings_.task_style=="activity");
  view.Sync(session_locked_);
}

void App::OnData(std::shared_ptr<const data::Snapshot> snapshot) {
  data_snapshot_ = snapshot;
  if(monitor_window_) monitor_window_->Update(snapshot);
  static ULONGLONG nextUsage=0;
  if (GetTickCount64()>=nextUsage) {
    nextUsage=GetTickCount64()+10000;
    RefreshUsageCards();
    if(management_) management_->RefreshUsage();
  }
  for (auto& window : windows_) {
    if (window->config().type == config::WidgetType::kData || window->config().type == config::WidgetType::kBattery) {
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
      OpenManagerWindow(8);
      break;
    case TrayCommand::kExit:
      RequestExit();
      break;
    case TrayCommand::kNone:
      break;
  }
}

// 在关闭前完成源数据校验。运行目录的切换留到正常退出并关闭全部文件后。
void App::ImportProfile(){
  if(options_.explicit_data_dir||options_.config_explicit)return;
  using i18n::S;
  std::vector<InputField> fields{{i18n::TW(S::kOldFolder),LocalAppDataDirectory().wstring(),false,{}}};
  if(!ShowInputDialog(nullptr,i18n::TW(S::kOldImport),&fields))return;
  if(ShowAlert(nullptr,i18n::TW(S::kOldRestart),L"PaneBloom",MB_YESNO|MB_DEFBUTTON2)!=IDYES)return;
  try{
    auto src=std::filesystem::canonical(fields.front().value);
    auto stage=options_.data_dir;
    stage+=L".new-"+std::to_wstring(NowUnixMs());
    if(profile::Id(src)!=profile::Id(options_.data_dir)&&profile::Import(src,stage)){
      if(ExitForUpdate()){pending_profile_=stage;PostQuitMessage(0);}
      return;
    }
  }catch(const std::exception&){}
  ShowAlert(nullptr,i18n::TW(S::kImportFailed),L"PaneBloom",MB_OK|MB_ICONWARNING);
}

bool App::ExitForUpdate(){
  if(!ConfirmDiscardOrSaveDrafts() || (!organizer::store.entries.empty()&&!organizer::store.Sync([](const std::string&){return false;},true)))return false;
  return true;
}

void App::RequestExit() {
  if (!ConfirmDiscardOrSaveDrafts()) return;
  PostQuitMessage(0);
}

bool App::ConfirmDiscardOrSaveDrafts() {
  if (notes_window_ && !notes_window_->CommitPending()) return false;
  // 保存失败时保持运行和草稿；只有成功或用户明确放弃才继续。
  if (note_editor_ && note_editor_->open()) {
    if (!note_editor_->CommitPending()) return false;
  }
  if (editor_shell_ && editor_shell_->HasUnsavedChanges()) {
    const int choice =
        ShowAlert(nullptr, i18n::TW(i18n::S::kAppSavePendingChangesBeforeExiting),
                    Wide(i18n::T(i18n::S::kEditorShellTitle)).c_str(),
                    MB_YESNOCANCEL | MB_ICONWARNING | MB_DEFBUTTON3);
    if (choice == IDCANCEL) return false;
    if (choice == IDYES) {
      std::string error;
      if (!editor_shell_->SaveForExit(&error)) {
        ShowAlert(nullptr, Wide(error.c_str()).c_str(),
                    Wide(i18n::T(i18n::S::kNoteSaveFailedTitle)).c_str(),
                    MB_OK | MB_ICONERROR);
        return false;
      }
    }
  }
  if (management_ && management_->HasUnsavedDrafts()) {
    const int choice =
        ShowAlert(nullptr, i18n::TW(i18n::S::kAppSavePendingChangesBeforeExiting2),
                    Wide(i18n::T(i18n::S::kDlgErrorTitle)).c_str(),
                    MB_YESNOCANCEL | MB_ICONWARNING | MB_DEFBUTTON3);
    if (choice == IDCANCEL) return false;
    if (choice == IDYES) {
      std::string error;
      if (!management_->SaveAllDrafts(&error)) {
        ShowAlert(nullptr, Wide(error.c_str()).c_str(),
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
  for(const auto& screen:config_.screens){
    layout::Metrics metrics;
    if(layout_service::MetricsForScreen(config_,screen.id,monitors,&metrics))
      layout_service::ReflowRegion(&config_,screen.id,metrics);
  }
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
      CreateWindowForWidget(widget, monitors);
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
  // 工作区和弹窗也可单独订阅所在屏幕。最小化或关闭时释放订阅。
  std::vector<RECT> visible;
  visible.reserve(windows_.size());
  if(!session_locked_)for(auto& w:windows_){
    RECT r{};
    if(w->visible()&&w->UsesWallpaper()&&GetWindowRect(w->hwnd(),&r))visible.push_back(r);
  }
  std::vector<HWND> surfaces;
  if(!session_locked_)EnumThreadWindows(GetCurrentThreadId(),[](HWND w,LPARAM data)->BOOL {
    if(!IsWindowVisible(w)||IsIconic(w))return TRUE;
    auto* view=static_cast<ui::Window*>(GetPropW(w,L"DW.Workspace"));
    if((view && view->NeedsWallpaperFrame()) || GetPropW(w,L"DW.GaussianSheet"))
      reinterpret_cast<std::vector<HWND>*>(data)->push_back(w);
    return TRUE;
  },reinterpret_cast<LPARAM>(&surfaces));
  const auto widget_count=visible.size();
  for(HWND w:surfaces){
    RECT r{};
    if(GetWindowRect(w,&r))visible.push_back(r);
  }
  // 菜单按自身区域准备折射切片，不需要工作区的整屏高斯底图。
  const auto blur_end=visible.size();
  if (!session_locked_) ui::PopupMenu::AppendWallpaperAreas(visible);
  bool changed=wallpaper_.Prepare(&visible);
  if(options_.live_wallpaper&&wallpaper_.UpdateLiveWallpaper(visible))changed=true;
  if (wallpaper_.settled()) {
    // 静态来源稳定后不再高频轮询；动态壁纸轮询已就绪帧，找不到
    // 宿主时降低到退避周期，避免空转。用户禁用动态壁纸时完全停止定时器。
    if (!options_.live_wallpaper) {
      KillTimer(message_window_, kTimerWallpaper);
    } else {
      const UINT interval = visible.empty() ? 200u : std::string_view(wallpaper_.live_status_code()) == "static" ? 1000u : 15u;
      SetTimer(message_window_, kTimerWallpaper, interval, nullptr);
    }
  }
  for(auto i=widget_count;i<blur_end;++i)wallpaper_.PrepareWindowBlur(visible[i]);
  if(changed) {
    if (visible.size()>blur_end) ui::PopupMenu::RequestWallpaperFrames();
    for(auto& window:windows_)window->RequestWallpaperFrame();
    for(HWND w:surfaces){
      if(GetPropW(w,L"DW.GaussianSheet"))
        RequestSheetFrame(w);
      else InvalidateRect(w,nullptr,FALSE);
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
  if (!widget || (widget->type != config::WidgetType::kData && widget->type != config::WidgetType::kBattery &&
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
  if(monitor_window_) monitor_window_->Sync(session_locked_);
  if (!data_service_) return;
  data_service_->card_processes=!session_locked_ && std::any_of(config_.widgets.begin(),config_.widgets.end(),[this](const auto& item){
    if(item.type!=config::WidgetType::kData || item.span_columns<4 || item.span_rows<4) return false;
    const auto win=FindWindowById(item.id);
    return win && win->visible();
  });
  std::set<std::string> consumers;
  for (const auto& widget : config_.widgets) {
    if (widget.type == config::WidgetType::kData || widget.type == config::WidgetType::kBattery ||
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
    ShowAlert(nullptr, Wide(error.c_str()).c_str(),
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
  output += ", \"minimized_ticks\": "+std::to_string(minimized_ticks_);
  output += ", \"minimized_presents\": "+std::to_string(minimized_presents_);
  output += ", \"active_sessions\": "+std::to_string(wallpaper_.active_sessions());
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
    case atlas::ready:
      atlas::Drain();
      if (wparam) {
        maps_.ReloadTiles();
        if (weather_panel_ && weather_panel_->open()) weather_panel_->RequestAir();
        for (const auto& win:windows_)
          if (win->config().type==config::WidgetType::kWeather) RequestWeatherFor(win->config(),true);
          else if (win->config().type==config::WidgetType::kMap || win->config().type==config::WidgetType::kStocks)
            atlas::Request(win->config(),true);
        stocks_.ReloadPrices();
      }
      if (weather_panel_ && weather_panel_->open()) weather_panel_->Refresh();
      maps_.Refresh();
      stocks_.Refresh();
      for (auto& w:windows_) {
        const auto t=w->config().type;
        if(t==config::WidgetType::kMap || t==config::WidgetType::kStocks) w->RequestRender(0);
      }
      if(management_ && management_->visible()) management_->RefreshAtlas();
      return 0;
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
      // 只有流式请求需要轮询网络队列。终态或取消后停止唤醒。
      if (ai_service_ && ai_service_->busy()) SetTimer(message_window_, kTimerAi, 60, nullptr);
      else KillTimer(message_window_, kTimerAi);
      RefreshAiViews();
      if (management_ && !IsIconic(management_->hwnd())) management_->Invalidate();
      return 0;
    case kMessageSystem:
      RefreshSystemServices();
      RefreshScenes(true);
      if (management_ && !IsIconic(management_->hwnd())) management_->Invalidate();
      return 0;
    case WM_CLIPBOARDUPDATE:
      if (clipboard_service_ && clipboard_service_->HandleMessage(message)) return 0;
      return 0;
    case kMessageWallpaperReady:
      // 完成通知与定时器都只推进一次；相同内容键不会重建 GPU 位图。
      RefreshWallpaperState();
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
    case kMessagePreferences: {
      using i18n::S;
      if (settings_.read_only) {
        ShowAlert(nullptr,i18n::TW(S::kInvalidSettings),i18n::TW(S::kBrandName),MB_OK|MB_ICONWARNING);
        return 0;
      }
      return 0;
    }
    case kMessageOpenManager:
      OpenManagerWindow(wparam ? 1 : -1);
      if (wparam && management_) management_->ShowGuide();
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
      if(wparam==kTimerTranslation){
        for(auto it=local_jobs_.begin();it!=local_jobs_.end();){
          auto& job=it->second;
          if(job.answer.wait_for(std::chrono::milliseconds(0))!=std::future_status::ready){++it;continue;}
          auto result=job.answer.get();
          if(auto* target=FindWindowById(job.owner)){
            auto parent=target->config();
            auto edited=parent;
            const bool nested=job.owner!=it->first;
            if((!nested||widget::RuntimeChild(parent,it->first,&edited))&&edited.type==config::WidgetType::kTranslate){
              widget::Settings state(edited);
              json::Document data;
              if(state.GetString("input","",2048)==job.input&&state.GetString("engine","offline",16)==job.engine&&
                 state.GetString("target","中文",24)==job.target&&
                 json::Document::Parse(edited.settings_json,json::Limits{},&data,nullptr)){
                cJSON_DeleteItemFromObjectCaseSensitive(data.root(),"output");
                cJSON_AddStringToObject(data.root(),"output",result.c_str());
                edited.settings_json=json::PrintUnformatted(data.root());
                if(!nested)target->SetRuntimeSettings(edited.settings_json);
                else if(widget::PersistContainerChild(&parent,edited,nullptr))target->SetRuntimeSettings(parent.settings_json);
              }
            }
          }
          it=local_jobs_.erase(it);
        }
        if(local_jobs_.empty())KillTimer(hwnd,kTimerTranslation);
        return 0;
      }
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
        RefreshWallpaperState();
      } else if(wparam==0x5142){
        const auto icons=desktop_layer_.IconsVisible();
        if(icons&&!last_icons_)last_icons_=icons;
        if(icons&&icons!=last_icons_){
          last_icons_=icons;desktop_icons_visible_=icons;
          for(auto& w:windows_)if(w->hwnd()&&IsWindowVisible(w->hwnd())){
            RedrawWindow(w->hwnd(),nullptr,nullptr,RDW_INVALIDATE|RDW_ERASE|RDW_FRAME);
            w->RequestRender(0);
          }
        }
      } else if (wparam == kTimerDesktop) {
        RecheckDesktop();
        RefreshWallpaperState();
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
        if(management_&&IsIconic(management_->hwnd())){
          ++minimized_ticks_;
          uint64_t total=0;
          for(auto& w:windows_)total+=w->present_count();
          if(previous_minimized_total_ && total>previous_minimized_total_)minimized_presents_+=total-previous_minimized_total_;
          previous_minimized_total_=total;
        }else previous_minimized_total_=0;
        TickTimedWidgets(NowUnixMs());
      } else if (wparam == kTimerAi) {
        if (ai_service_) ai_service_->Poll();
      } else if (wparam == kTimerSystem) {
        RefreshSystemServices();
#ifdef DW_ACCEPTANCE_HOST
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
#endif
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
      } else if (wparam == kTimerQuotes) {
        if (!session_locked_) for (const auto& win:windows_)
          if (win->visible() && win->config().type==config::WidgetType::kStocks)
            atlas::Request(win->config());
      } else if (wparam == kTimerWeather) {
        // TTL 由 provider 判断；同地点多卡不会重复请求。
        for (const auto& widget : config_.widgets) {
          if (widget.type==config::WidgetType::kMap) atlas::Request(widget,true);
          if (widget.type == config::WidgetType::kWeather) RequestWeatherFor(widget, false);
        }
#ifdef DW_ACCEPTANCE_HOST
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
      } else if (wparam == kTimerEditorAcceptance) {
        KillTimer(hwnd, kTimerEditorAcceptance);
        std::string test_error;
        if (!RunEditorAcceptance(options_.test_editor_dir, &test_error)) {
          LogError("editor.acceptance.failed", {{"error", test_error}});
          exit_code_ = 7;
        }
        PostQuitMessage(0);
#endif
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
        SetTimer(hwnd, kTimerReflow, 250, nullptr);
        LogInfo("app.session.unlocked");
      }
      return 0;
    case WM_POWERBROADCAST:
      if (wparam == PBT_APMRESUMEAUTOMATIC || wparam == PBT_APMRESUMESUSPEND) {
        for (auto& window : windows_) window->RequestRender(0);
        RefreshScenes(true);
        if(management_&&IsIconic(management_->hwnd())){
          ++minimized_ticks_;
          uint64_t total=0;
          for(auto& w:windows_)total+=w->present_count();
          if(previous_minimized_total_ && total>previous_minimized_total_)minimized_presents_+=total-previous_minimized_total_;
          previous_minimized_total_=total;
        }else previous_minimized_total_=0;
        TickTimedWidgets(NowUnixMs());
        SetTimer(hwnd, kTimerReflow, 250, nullptr);
        LogInfo("app.power.resume");
      }
      return TRUE;
    case WM_DISPLAYCHANGE:
      SetTimer(hwnd, kTimerReflow, 250, nullptr);
      return 0;
    case WM_SYSCOLORCHANGE:
    case WM_SETTINGCHANGE:
      widget_high_contrast_ = ui::SystemHighContrastEnabled();
      system_accent_=ui::SystemAccentColor();
      RefreshScenes(true);
      if (wparam == SPI_SETWORKAREA) SetTimer(hwnd, kTimerReflow, 250, nullptr);
      SetSheetPreferences(settings_.ui_material, WidgetUsesLightTheme());
      if (settings_.ui_theme == "system") {
        const bool light = WidgetUsesLightTheme();
        if(chat_window_ && chat_window_->valid())chat_window_->SetTheme(ui::ThemePreference::kSystem,settings_.ui_accent);
        for (auto& window : windows_) window->SetLightMode(light);
      }
      return 0;
    case kPrepareUninstall:
      if (!ExitForUpdate()) return FALSE;
      PostQuitMessage(0);
      return TRUE;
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
  ui::PopupMenu::SetContextGlass({});
  ui::PopupMenu::SetContextTheme({});
  LogInfo("app.shutdown.begin");
  if(!organizer::store.entries.empty()&&!organizer::store.Sync([](const std::string&){return false;},true)){
    LogWarn("organizer.exit.restore.failed");
    ShowAlert(nullptr,i18n::TW(i18n::S::kBoxHeld),i18n::TW(i18n::S::kTypeOrganizer),MB_OK);
  }
  // AI 会话窗口先关闭：停止窗口计时器；网络 worker 由服务析构时 join。
  if (notes_window_ && !notes_window_->CommitPending()) LogWarn("notes.shutdown.save_failed");
  if (notes_window_) { notes_window_->Destroy(); notes_window_.reset(); }
  if (todo_window_) { todo_window_->Destroy(); todo_window_.reset(); }
  if(courses_){courses_->Destroy();courses_.reset();}
  if (calendar_window_) { calendar_window_->Destroy(); calendar_window_.reset(); }
  if (clock_window_) { clock_window_->Destroy(); clock_window_.reset(); }
  chat_window_.reset();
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
    KillTimer(message_window_, kTimerQuotes);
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
  maps_.Destroy(); stocks_.Destroy(); atlas::Stop();
  calculators_.clear();
  if(monitor_window_) { monitor_window_->Flush(); monitor_window_->Destroy(); monitor_window_.reset(); }
  if (data_service_) data_service_->Stop();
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
  if (config_valid_ && !options_.data_dir.empty()) {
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
  ui::Window::shared_device=nullptr;
  ui::Window::wallpaper=nullptr;
  SetSheetDevice(nullptr);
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
    OleUninitialize();
    com_initialized_ = false;
  }
  if(restart_requested_){
    restart_requested_=false;
    std::wstring args=GetCommandLineW();
    wchar_t exe[32768]{};
    STARTUPINFOW si{};si.cb=sizeof(si);
    PROCESS_INFORMATION child{};
    if(GetModuleFileNameW(nullptr,exe,32768) && CreateProcessW(exe,args.data(),nullptr,nullptr,FALSE,0,nullptr,nullptr,&si,&child)){
      CloseHandle(child.hThread);CloseHandle(child.hProcess);
    } else LogError("app.restart.failed",{{"error",Win32ErrorText(GetLastError())}});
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
  options->data_dir = profile::Root(exe_dir,LocalAppDataDirectory());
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
    } else if(arg==L"--import-from") {
      if(!next_path(&options->import_from))return false;
    } else if (arg == L"--data-dir") {
      options->explicit_data_dir=true;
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
#ifdef DW_ACCEPTANCE_HOST
    } else if (arg == L"--test-fail-content-writes") {
      options->fail_content_writes = true;
    } else if (arg == L"--ui-self-test") {
      options->ui_self_test = true;
      options->open_manager = true;
    } else if (arg == L"--ai-self-test") {
      options->ai_self_test = true;
    } else if (arg == L"--ai-probe-self-test") {
      options->ai_probe_self_test = true;
#endif
    } else if (arg == L"--capture-workspaces") {
      if (!next_path(&options->capture_workspaces)) return false;
    } else if (arg == L"--map" || arg == L"--stocks") {
      options->workspace=arg==L"--map"?6:7;
    } else if (arg == L"--chat") {
      options->workspace=8;
    } else if (arg == L"--timetable") {
      options->workspace=9;
    } else if (arg == L"--calendar") {
      options->workspace = 1;
    } else if (arg == L"--todo") {
      options->workspace = 2;
    } else if (arg == L"--notes") {
      options->workspace = 3;
    } else if (arg == L"--monitor") {
      options->workspace=5;
    } else if(arg==L"--calculator") {
      options->workspace=14;
    } else if (arg == L"--clock") {
      options->workspace = 4;
    } else if (arg == L"--capture-ui") {
      if (!next_path(&options->capture_ui_dir)) return false;
    } else if (arg == L"--capture-widgets") {
      if (!next_path(&options->capture_widgets_dir)) return false;
    } else if (arg == L"--capture-widget-scenes") {
      if (!next_path(&options->capture_widget_scenes_dir)) return false;
#ifdef DW_ACCEPTANCE_HOST
    } else if (arg == L"--test-editor") {
      if (!next_path(&options->test_editor_dir)) return false;
#endif
    } else if (arg == L"--capture-menu") {
      if (!next_path(&options->capture_menu_dir)) return false;
#ifdef DW_ACCEPTANCE_HOST
    } else if (arg == L"--test-win-d") {
      if (!next_path(&options->test_win_d_dir)) return false;
    } else if (arg == L"--test-editor-interaction") {
      if (!next_path(&options->test_editor_interaction_dir)) return false;
    } else if (arg == L"--test-todo-panel") {
      if (!next_path(&options->test_todo_panel_dir)) return false;
    } else if (arg == L"--test-weather") {
      if (!next_path(&options->test_weather_dir)) return false;
#endif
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
          "panebloom.exe [--config DIR] [--data-dir DIR] [--schemas DIR] [--plugins DIR]\n"
          "  [--worker PATH] [--log PATH] [--log-level LEVEL] [--no-tray]\n"
          "  [--ignore-runtime-state] [--simulate-device-rebuild] [--try-sandbox]\n"
          "  [--open-manager] [--autostart]\n"
          "  [--capture-ui DIR] [--capture-widgets DIR] [--capture-widget-scenes DIR]\n"
          "  [--capture-live-wallpaper DIR]\n"
          "  [--chat] [--monitor] [--calculator] [--map] [--stocks]\n"
          "  [--capture-menu DIR]\n"
          "  [--no-live-wallpaper]\n"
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
      "\"calculator\", \"converter\", \"color-picker\", \"translate\", \"ai-chat\", \"screen-time\", "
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
