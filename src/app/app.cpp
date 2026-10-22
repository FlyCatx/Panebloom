/*
 * 功能：宿主生命周期、窗口/内容/插件/数据服务编排与管理入口。
 * 主要函数：Run、Initialize、ApplyConfigDiff、OnData、OpenManagerWindow。
 * 生命周期：App 在 UI 线程拥有配置、内容存储、GPU 设备、窗口与子窗口；
 * 数据线程只发布不可变快照，逐帧绘制不读取文件或采样系统数据。
 */
#include "app/app.h"

#include <windows.h>
#include <dbghelp.h>
#include <shellapi.h>
#include <shellscalingapi.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fstream>
#include <set>
#include <sstream>

#include "app/input_dialog.h"
#include "app/scene_builder.h"
#include "app/tray.h"
#include "common/json.h"
#include "common/path.h"
#include "common/schema.h"
#include "common/strings.h"
#include "common/time_util.h"
#include "config/config.h"
#include "gfx/window_capture.h"
#include "ui/menu.h"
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
constexpr int kHotkeyEditMode = 1;
constexpr int kMenuAddWidgetBase = 5000;
constexpr int kMenuWidgetEditContent = 6000;
constexpr int kMenuWidgetSettings = 6003;
constexpr int kMenuWidgetExit = 6004;
constexpr int kMenuWidgetLock = 6001;
constexpr int kMenuWidgetLayerBase = 6010;
constexpr int kMenuWidgetMonitorBase = 6020;
constexpr int kMenuWidgetDuplicate = 6040;
constexpr int kMenuWidgetVisibility = 6041;
constexpr int kMenuWidgetRemove = 6042;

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

  if (!InitializeUserState()) return false;
  if (!render_device_.Initialize(&log_error)) {
    LogError("app.render_device.failed", {{"error", log_error}});
    exit_code_ = 3;
    return false;
  }
  render_device_.SetAssetRoot(config_.config_dir);
  render_device_.SetCacheRoot(options_.data_dir / L"cache");
  wallpaper_.Initialize(&render_device_);
  wallpaper_.RefreshIfDue();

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
  if (!data_service_->Start(
          [this](std::shared_ptr<const data::Snapshot> snapshot) {
            auto* posted = new PostedData{std::move(snapshot)};
            if (!PostMessageW(message_window_, kMessageData, 0,
                              reinterpret_cast<LPARAM>(posted))) {
              delete posted;
            }
          },
          1000, &log_error)) {
    LogWarn("app.data.start_failed", {{"error", log_error}});
  }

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

  SetTimer(message_window_, kTimerDesktop, 5000, nullptr);
  SetTimer(message_window_, kTimerDayCheck, 30000, nullptr);
  SetTimer(message_window_, kTimerTimedWidgets, 1000, nullptr);
  TickTimedWidgets(NowUnixMs());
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
      if (widget.note_id.empty()) {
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
  SaveAllPositions();
  std::set<std::string> wanted;
  for (const auto& widget : config_.widgets) wanted.insert(widget.id);
  for (auto it = windows_.begin(); it != windows_.end();) {
    if (wanted.count((*it)->config().id) == 0) {
      window::WidgetWindow* window = it->get();
      if (supervisor_ && window->config().type == config::WidgetType::kPlugin) {
        supervisor_->DestroyInstance(window->config().id);
      }
      if (desktop_layer_.bound(window->hwnd())) desktop_layer_.Unbind(window->hwnd());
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
                          old.layer != widget.layer ||
                          (widget.type == config::WidgetType::kPlugin &&
                           old.plugin_id != widget.plugin_id);
    if (recreate) {
      DestroyWindowById(widget.id);
      CreateWindowForWidget(widget);
      continue;
    }
    const bool monitor_changed = old.monitor != widget.monitor;
    const bool anchor_changed = old.anchor != widget.anchor;
    const bool offset_changed =
        std::fabs(old.offset_x - widget.offset_x) > 0.01 ||
        std::fabs(old.offset_y - widget.offset_y) > 0.01;
    const bool size_changed =
        std::fabs(old.width - widget.width) > 0.01 ||
        std::fabs(old.height - widget.height) > 0.01;
    if (monitor_changed || anchor_changed || offset_changed) {
      std::string clear_error;
      runtime_state_.ClearPosition(widget.id, &clear_error);
      runtime_revisions_.erase(widget.id);
    }
    const auto monitors = window::EnumerateMonitors();
    const window::MonitorInfo* monitor = window::ResolveMonitor(widget.monitor, monitors);
    if (!monitor) monitor = window::ResolveMonitor("primary", monitors);
    if (monitor &&
        (monitor_changed || anchor_changed || offset_changed || size_changed)) {
      RECT rect = existing->window_rect();
      if (monitor_changed || anchor_changed || offset_changed) {
        rect = window::PlaceWidget(widget, *monitor);
      } else {
        const RECT size_rect =
            window::DipToPhysicalRect(0, 0, widget.width, widget.height, *monitor);
        rect.right = rect.left + (size_rect.right - size_rect.left);
        rect.bottom = rect.top + (size_rect.bottom - size_rect.top);
        rect = window::ClampRectToWorkArea(rect, monitor->work);
      }
      existing->SetRect(rect, monitor->dpi, true);
    }
    existing->ApplyWidget(widget, config_.theme);
    existing->SetVisible(widget.enabled);
    if (widget.type == config::WidgetType::kPlugin && supervisor_) {
      if (old.plugin_settings_json != widget.plugin_settings_json) {
        supervisor_->Configure(widget.id, widget.plugin_settings_json);
      }
    }
    existing->SetTopmost(widget.topmost &&
                         widget.layer == config::LayerMode::kOverlay);
  }
  for (auto& window : windows_) {
    if (window->config().enabled) window->SetVisible(true);
  }
  UpdateTrayTooltip();
  if (management_) management_->OnConfigChanged();
  LogInfo("config.applied", {{"widgets", std::to_string(windows_.size())}});
  return true;
}

bool App::ApplyWidget(const config::Widget& widget, std::string* error) {
  const int index = [&]() {
    for (size_t i = 0; i < config_.widgets.size(); ++i) {
      if (config_.widgets[i].id == widget.id) return static_cast<int>(i);
    }
    return -1;
  }();
  if (index < 0) {
    if (error) *error = i18n::F(i18n::S::kErrWidgetMissing, widget.id);
    return false;
  }
  config::AppConfig candidate = config_;
  candidate.widgets[static_cast<size_t>(index)] = widget;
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
  widget.layer = config::LayerMode::kOverlay;
  widget.topmost = false;
  widget.input = config::InputMode::kInteractive;
  widget.draggable = true;
  widget.no_activate = true;
  widget.enabled = true;
  widget.panel = true;
  widget.align = config::TextAlign::kLeft;
  switch (type) {
    case config::WidgetType::kNote:
      widget.width = 300;
      widget.height = 220;
      widget.max_fps = 2;
      widget.font_size = 13;
      break;
    case config::WidgetType::kTodo:
      widget.width = 300;
      widget.height = 250;
      widget.max_fps = 2;
      widget.font_size = 13;
      break;
    case config::WidgetType::kCalendar:
      widget.width = 360;
      widget.height = 340;
      widget.max_fps = 2;
      widget.font_size = 12;
      break;
    case config::WidgetType::kClock:
      widget.width = 280;
      widget.height = 120;
      widget.max_fps = 10;
      widget.font_size = 34;
      widget.align = config::TextAlign::kCenter;
      widget.clock_show_date = true;
      widget.clock_show_weekday = true;
      widget.clock_24h = true;
      widget.clock_show_seconds = true;
      break;
    case config::WidgetType::kData:
      widget.width = 280;
      widget.height = 210;
      widget.max_fps = 4;
      widget.font_size = 13;
      widget.rows = {"cpu.usage", "memory.usage", "net.rx", "net.tx", "battery.percent"};
      widget.data_layout = "detailed";
      break;
    case config::WidgetType::kCountdown:
      widget.width = 320;
      widget.height = 160;
      widget.max_fps = 2;
      widget.font_size = 14;
      widget.text = "";
      widget.countdown_remind = true;
      break;
    case config::WidgetType::kPomodoro:
      widget.width = 300;
      widget.height = 190;
      widget.max_fps = 2;
      widget.font_size = 14;
      widget.pomodoro_phase = "focus";
      widget.pomodoro_remaining_ms = 25 * 60000;
      widget.pomodoro_running = false;
      break;
    case config::WidgetType::kQuickLaunch:
      widget.width = 330;
      widget.height = 220;
      widget.max_fps = 2;
      widget.font_size = 13;
      break;
    default:
      widget.width = 240;
      widget.height = 120;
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

void App::CascadePlacement(config::Widget* widget) const {
  if (!widget) return;
  const auto monitors = window::EnumerateMonitors();
  const window::MonitorInfo* monitor = window::ResolveMonitor("primary", monitors);
  if (!monitor) return;
  const double scale = static_cast<double>(monitor->dpi) / 96.0;
  const double work_width = (monitor->work.right - monitor->work.left) / scale;
  const double work_height = (monitor->work.bottom - monitor->work.top) / scale;
  const int count = static_cast<int>(config_.widgets.size());
  double x = 24.0 + (count % 6) * 28.0;
  double y = 24.0 + (count % 6) * 28.0;
  x = std::min(x, std::max(8.0, work_width - widget->width - 16.0));
  y = std::min(y, std::max(8.0, work_height - widget->height - 16.0));
  widget->monitor = "primary";
  widget->anchor = config::Anchor::kTopLeft;
  widget->offset_x = x;
  widget->offset_y = y;
}

bool App::AddWidget(config::WidgetType type, std::string* error) {
  if (config_.widgets.size() >= 20) {
    if (error) *error = i18n::T(i18n::S::kDeskMaxWidgets);
    return false;
  }
  config::Widget widget = MakeNewWidget(type);
  if (type == config::WidgetType::kNote) {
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
  CascadePlacement(&widget);
  config::AppConfig candidate = config_;
  candidate.widgets.push_back(std::move(widget));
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
  if (!CommitConfig(candidate, error)) return false;
  ApplyConfigDiff(config_);
  return true;
}

bool App::DuplicateWidget(const std::string& id, std::string* error) {
  const config::Widget* source = config_.FindWidget(id);
  if (!source) {
    if (error) *error = i18n::F(i18n::S::kErrWidgetMissing, id);
    return false;
  }
  if (config_.widgets.size() >= 20) {
    if (error) *error = i18n::T(i18n::S::kDeskMaxWidgets);
    return false;
  }
  config::Widget copy = *source;
  copy.id = NewWidgetId(copy.type);
  const std::string base = source->display_name.empty()
                               ? DefaultWidgetName(*source)
                               : source->display_name;
  copy.display_name = base + " " + i18n::T(i18n::S::kDeskDuplicateSuffix);
  copy.offset_x += 24;
  copy.offset_y += 24;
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
  if (!CommitConfig(candidate, error)) return false;
  ApplyConfigDiff(config_);
  NotifyContentChanged();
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
  RefreshScenes(false);
  if (management_) management_->OnContentChanged();
}

void App::NotifySettingsChanged() {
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

scene::Scene App::BuildSceneForWidget(const std::string& id) {
  scene::Scene output;
  const config::Widget* widget = config_.FindWidget(id);
  if (!widget) return output;
  SceneContext context;
  context.widget = widget;
  context.theme = &config_.theme;
  context.data_snapshot = data_snapshot_.get();
  context.content = &content_;
  context.settings = &settings_;
  context.now_unix_ms = NowUnixMs();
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
  const std::string wallpaper_status = wallpaper_.status_code();
  context.wallpaper_backdrop =
      wallpaper_status != "disabled" && wallpaper_status != "no_wallpaper";
  return BuildWidgetScene(context);
}

bool App::CreateWindows() {
  for (const auto& widget : config_.widgets) CreateWindowForWidget(widget);
  UpdateTrayTooltip();
  return !windows_.empty() || config_.widgets.empty();
}

bool App::CreateWindowForWidget(const config::Widget& widget) {
  const std::vector<window::MonitorInfo> monitors = window::EnumerateMonitors();
  const window::MonitorInfo* monitor = window::ResolveMonitor(widget.monitor, monitors);
  if (!monitor) {
    monitor = window::ResolveMonitor("primary", monitors);
    LogWarn("window.monitor.fallback",
            {{"widget", widget.id}, {"requested", widget.monitor}});
  }
  if (!monitor) return false;
  RECT rect = window::PlaceWidget(widget, *monitor);
  ApplyRuntimePlacement(widget, &rect, *monitor);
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
  callbacks.on_context_menu = [this](window::WidgetWindow* w) {
    POINT point{};
    GetCursorPos(&point);
    ShowWidgetContextMenu(w->hwnd(), w->config().id, point);
  };
  callbacks.on_pointer_event = [this](window::WidgetWindow* w, uint32_t type, double x,
                                      double y) {
    if (supervisor_) supervisor_->SendEvent(w->config().id, type, 0, x, y);
  };
  callbacks.on_hit_test = [this](window::WidgetWindow* w, double x, double y) {
    return OnWidgetHit(w, x, y);
  };
  std::string error;
  if (!window->Create(&render_device_, widget, config_.theme, rect, monitor->dpi, callbacks,
                      &error)) {
    LogError("window.create_failed", {{"widget", widget.id}, {"error", error}});
    return false;
  }
  window->SetWallpaper(&wallpaper_);
  if (widget.type != config::WidgetType::kPlugin) {
    const std::string id = widget.id;
    window->SetSceneProvider([this, id] { return BuildSceneForWidget(id); });
  }
  if (widget.type == config::WidgetType::kTemplate) {
    const auto found = templates_.find(widget.template_id);
    if (found != templates_.end() && editor::NeedsClockRefresh(found->second)) {
      window->SetSceneRefreshInterval(1000);
    }
  }
  if (widget.layer == config::LayerMode::kDesktop) {
    if (!desktop_layer_.Bind(window->hwnd())) {
      LogWarn("window.desktop.fallback",
              {{"widget", widget.id},
               {"reason", Utf16ToUtf8(desktop_layer_.last_error())}});
    } else {
      window->MarkDesktopAttached(desktop_layer_.parent());
      desktop_mode_ = "desktop";
    }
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
  if (!widget.enabled) window->SetVisible(false);
  windows_.push_back(std::move(window));
  LogInfo("window.created", {{"widget", widget.id}, {"type", widget.type_name}});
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
    window->Destroy();
  }
  windows_.clear();
}

void App::ApplyRuntimePlacement(const config::Widget& widget, RECT* rect,
                                const window::MonitorInfo& monitor) const {
  if (!rect || options_.ignore_runtime_state) return;
  const config::RuntimePosition* position = runtime_state_.Find(widget.id);
  if (!position || !position->present) return;
  RECT restored = window::DipToPhysicalRect(position->x, position->y, widget.width,
                                            widget.height, monitor);
  *rect = window::ClampRectToWorkArea(restored, monitor.work);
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
  SavePosition(window, rect, true);
  LogInfo("window.moved",
          {{"widget", window->config().id},
           {"left", std::to_string(rect.left)},
           {"top", std::to_string(rect.top)}});
}

bool App::OnWidgetHit(window::WidgetWindow* window, double x, double y) {
  if (!window || edit_mode_) return false;
  const config::Widget* widget = config_.FindWidget(window->config().id);
  if (!widget) return false;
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

void App::ShowWidgetContextMenu(HWND owner, const std::string& widget_id, POINT point) {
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
  items.push_back({L(S::kMenuEditSettings), L"", kMenuWidgetSettings});
  items.push_back({L"", L"", 0, false, false, true, {}});
  items.push_back({L(S::kMenuLockPosition), L"", kMenuWidgetLock, false,
                   !widget->draggable});
  items.push_back({L(S::kMenuLayer), L"", 0, false, false, false,
                   {{L(S::kPropLayerOverlay), L"", kMenuWidgetLayerBase,
                     false,
                     widget->layer == config::LayerMode::kOverlay && !widget->topmost},
                    {L(S::kPropLayerTopmost), L"", kMenuWidgetLayerBase + 1, false,
                     widget->layer == config::LayerMode::kOverlay && widget->topmost},
                    {L(S::kPropLayerDesktop), L"", kMenuWidgetLayerBase + 2, false,
                     widget->layer == config::LayerMode::kDesktop}}});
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
  items.push_back({L(S::kMenuMoveMonitor), L"", 0, false, false, false,
                   std::move(monitors)});
  items.push_back({L(S::kMenuDuplicate), L"", kMenuWidgetDuplicate});
  items.push_back({IsWidgetVisible(widget_id) ? L(S::kMenuHide) : L(S::kMenuShow), L"",
                   kMenuWidgetVisibility});
  items.push_back({L(S::kMenuRemove), L"", kMenuWidgetRemove});
  items.push_back({L"", L"", 0, false, false, true, {}});
  items.push_back({L(S::kMenuExitProgram), L"", kMenuWidgetExit});
  ui::PopupMenu menu;
  const int command =
      menu.Show(owner, point, std::move(items),
                settings_.ui_theme == "dark" ||
                    (settings_.ui_theme.empty() && config_.theme.id != "light"));
  if (command == 0) return;
  if (command == kMenuWidgetExit) {
    RequestExit();
    return;
  }
  if (command == kMenuWidgetEditContent) {
    if (widget->type == config::WidgetType::kNote) {
      OpenNote(widget->note_id, widget->content_readonly);
    } else if (widget->type == config::WidgetType::kTodo) {
      OpenManagerForWidget(widget_id);
      if (management_) management_->FocusContentTab();
    }
    return;
  }
  if (command == kMenuWidgetSettings) {
    OpenManagerForWidget(widget_id);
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
  config::Widget updated = *widget;
  if (command == kMenuWidgetLock) {
    updated.draggable = !updated.draggable;
  } else if (command >= kMenuWidgetLayerBase && command < kMenuWidgetLayerBase + 3) {
    const int index = command - kMenuWidgetLayerBase;
    updated.layer = index == 2 ? config::LayerMode::kDesktop : config::LayerMode::kOverlay;
    updated.topmost = index == 1;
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
  std::string error;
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
    desktop_mode_ = "overlay";
    return;
  }
  if (!desktop_layer_.EnsureBound()) {
    if (desktop_mode_ == "desktop") {
      LogWarn("desktop.rebind.failed", {{"error", Utf16ToUtf8(desktop_layer_.last_error())}});
      desktop_mode_ = "overlay";
      const std::vector<window::MonitorInfo> monitors = window::EnumerateMonitors();
      for (auto& window : windows_) {
        if (window->config().layer != config::LayerMode::kDesktop) continue;
        desktop_layer_.Unbind(window->hwnd());
        window->MarkDesktopDetached();
        const window::MonitorInfo* monitor =
            window::ResolveMonitor(window->config().monitor, monitors);
        if (!monitor) monitor = window::ResolveMonitor("primary", monitors);
        if (!monitor) continue;
        RECT rect = window::PlaceWidget(window->config(), *monitor);
        ApplyRuntimePlacement(window->config(), &rect, *monitor);
        window->SetRect(rect, monitor->dpi, true);
        window->SetTopmost(window->config().topmost);
      }
      UpdateTrayTooltip();
    }
  } else if (!windows_.empty()) {
    for (auto& window : windows_) {
      if (window->config().layer == config::LayerMode::kDesktop) {
        window->MarkDesktopAttached(desktop_layer_.parent());
      }
    }
    desktop_mode_ = "desktop";
  }
}

void App::ReflowForDisplayChange() {
  const std::vector<window::MonitorInfo> monitors = window::EnumerateMonitors();
  for (auto& window : windows_) {
    const window::MonitorInfo* monitor =
        window::ResolveMonitor(window->config().monitor, monitors);
    if (!monitor) monitor = window::ResolveMonitor("primary", monitors);
    if (!monitor) continue;
    RECT rect = window::PlaceWidget(window->config(), *monitor);
    ApplyRuntimePlacement(window->config(), &rect, *monitor);
    window->SetRect(rect, monitor->dpi, true);
    if (window->config().layer == config::LayerMode::kOverlay) {
      window->SetTopmost(window->config().topmost);
    }
  }
  if (!desktop_layer_.EnsureBound()) desktop_mode_ = "overlay";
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

int64_t App::PomodoroDurationMs(const config::Widget& widget, const std::string& phase) const {
  const int minutes = phase == "short" ? widget.pomodoro_short_minutes
                                       : (phase == "long" ? widget.pomodoro_long_minutes
                                                          : widget.pomodoro_focus_minutes);
  return std::max(1, minutes) * static_cast<int64_t>(60000);
}

void App::ShowNotification(const std::wstring& title, const std::wstring& body) {
  if (tray_) tray_->ShowNotification(title, body);
}

void App::TickTimedWidgets(int64_t now_ms) {
  last_tick_wall_ms_ = now_ms;
  config::AppConfig candidate = config_;
  bool changed = false;
  std::vector<std::pair<std::wstring, std::wstring>> notifications;
  for (auto& widget : candidate.widgets) {
    if (widget.type == config::WidgetType::kCountdown) {
      if (widget.countdown_target_unix_ms <= 0 || !widget.countdown_remind) continue;
      if (now_ms < widget.countdown_target_unix_ms) continue;
      if (widget.countdown_reminded_target == widget.countdown_target_unix_ms) continue;
      // 错过超过五分钟的到期事件只标记，不在启动后补弹一次旧提醒。
      if (now_ms - widget.countdown_target_unix_ms <= 5 * 60 * 1000) {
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
    if (widget.type != config::WidgetType::kPomodoro || !widget.pomodoro_running ||
        widget.pomodoro_deadline_unix_ms <= 0) {
      continue;
    }
    if (now_ms < widget.pomodoro_deadline_unix_ms) continue;
    const std::string finished_phase = widget.pomodoro_phase;
    if (finished_phase == "focus") {
      widget.pomodoro_completed_rounds = std::min(1000000, widget.pomodoro_completed_rounds + 1);
      const int interval = std::max(2, widget.pomodoro_rounds_before_long);
      widget.pomodoro_phase =
          (widget.pomodoro_completed_rounds % interval == 0) ? "long" : "short";
    } else {
      widget.pomodoro_phase = "focus";
    }
    const int64_t duration = PomodoroDurationMs(widget, widget.pomodoro_phase);
    widget.pomodoro_remaining_ms = duration;
    widget.pomodoro_running = widget.pomodoro_auto_start;
    widget.pomodoro_deadline_unix_ms =
        widget.pomodoro_running ? now_ms + duration : 0;
    widget.pomodoro_notified_phase = finished_phase + ":" +
                                     std::to_string(widget.pomodoro_completed_rounds);
    notifications.emplace_back(Utf8ToUtf16(i18n::T(i18n::S::kPomodoroNotifyTitle)),
                               Utf8ToUtf16(i18n::T(i18n::S::kPomodoroNotifyBody)));
    changed = true;
    LogInfo("pomodoro.phase_complete",
            {{"widget", widget.id},
             {"finished", finished_phase},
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
  const int64_t now = NowUnixMs();
  if (action == "toggle") {
    if (widget.pomodoro_running) {
      const int64_t remaining = std::max<int64_t>(
          0, widget.pomodoro_deadline_unix_ms - now);
      widget.pomodoro_remaining_ms = remaining > 0 ? remaining
                                                   : PomodoroDurationMs(widget, widget.pomodoro_phase);
      widget.pomodoro_running = false;
      widget.pomodoro_deadline_unix_ms = 0;
    } else {
      const int64_t remaining =
          widget.pomodoro_remaining_ms > 0 ? widget.pomodoro_remaining_ms
                                           : PomodoroDurationMs(widget, widget.pomodoro_phase);
      widget.pomodoro_remaining_ms = remaining;
      widget.pomodoro_deadline_unix_ms = now + remaining;
      widget.pomodoro_running = true;
    }
  } else if (action == "skip") {
    const int interval = std::max(2, widget.pomodoro_rounds_before_long);
    if (widget.pomodoro_phase == "focus") {
      widget.pomodoro_phase =
          ((widget.pomodoro_completed_rounds + 1) % interval == 0) ? "long" : "short";
    } else {
      widget.pomodoro_phase = "focus";
    }
    const int64_t duration = PomodoroDurationMs(widget, widget.pomodoro_phase);
    widget.pomodoro_remaining_ms = duration;
    widget.pomodoro_running = widget.pomodoro_auto_start;
    widget.pomodoro_deadline_unix_ms = widget.pomodoro_running ? now + duration : 0;
    widget.pomodoro_notified_phase.clear();
  } else if (action == "reset") {
    widget.pomodoro_phase = "focus";
    widget.pomodoro_completed_rounds = 0;
    widget.pomodoro_running = false;
    widget.pomodoro_deadline_unix_ms = 0;
    widget.pomodoro_remaining_ms = PomodoroDurationMs(widget, "focus");
    widget.pomodoro_notified_phase.clear();
  } else {
    if (error) *error = "unknown pomodoro action";
    return false;
  }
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
  if (!window) return;
  const std::string& id = window->config().id;
  const std::vector<window::MonitorInfo> monitors = window::EnumerateMonitors();
  const window::MonitorInfo* monitor = window::MonitorForRect(rect, monitors);
  if (!monitor) monitor = window::ResolveMonitor("primary", monitors);
  if (!monitor) return;
  double x = 0;
  double y = 0;
  window::PhysicalRectToDip(rect, *monitor, &x, &y);
  uint64_t expected = runtime_revisions_[id];
  std::string error;
  if (!runtime_state_.SetPosition(id, x, y, expected, &error)) {
    LogWarn("runtime.position.conflict", {{"widget", id}, {"error", error}});
    if (!retry_on_conflict) return;
    runtime_state_.Load(options_.data_dir / L"runtime-state.json", nullptr);
    const config::RuntimePosition* position = runtime_state_.Find(id);
    expected = position ? position->revision : 0;
    if (!runtime_state_.SetPosition(id, x, y, expected, &error)) {
      LogError("runtime.position.save_failed", {{"widget", id}, {"error", error}});
      return;
    }
  }
  const config::RuntimePosition* position = runtime_state_.Find(id);
  if (position) runtime_revisions_[id] = position->revision;
}

void App::SaveAllPositions() {
  for (auto& window : windows_) {
    if (!window) continue;
    RECT rect{};
    if (GetWindowRect(window->hwnd(), &rect)) SavePosition(window.get(), rect, false);
  }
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
  output += "},\n  \"windows\": [";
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
      if (wparam == kTimerDesktop) {
        RecheckDesktop();
        if (wallpaper_.RefreshIfDue()) {
          for (auto& window : windows_) window->RequestRender(0);
          if (management_) management_->Invalidate();
        }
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
    case WM_SETTINGCHANGE:
      if (wparam == SPI_SETWORKAREA) SetTimer(hwnd, kTimerReflow, 250, nullptr);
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
  if (message_window_) {
    KillTimer(message_window_, kTimerDesktop);
    KillTimer(message_window_, kTimerExit);
    KillTimer(message_window_, kTimerRebuild);
    KillTimer(message_window_, kTimerReflow);
    KillTimer(message_window_, kTimerDayCheck);
    KillTimer(message_window_, kTimerCaptureUi);
    KillTimer(message_window_, kTimerTimedWidgets);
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
  if (message_window_) {
    DestroyWindow(message_window_);
    message_window_ = nullptr;
  }
  wallpaper_.Shutdown();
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
    } else if (arg == L"--capture-ui") {
      if (!next_path(&options->capture_ui_dir)) return false;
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
          "  [--capture-ui DIR] [--capture-inline-note DIR] [--test-editor DIR]\n"
          "  [--capture-menu DIR] [--test-inline-note DIR] [--test-win-d DIR]\n"
          "  [--test-editor-interaction DIR]\n"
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
      "  \"widget_types\": [\"rect\", \"text\", \"clock\", \"image\", \"data\", \"plugin\", \"note\", \"todo\", \"calendar\"],\n"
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
