#include "app/app.h"

#include <windows.h>
#include <dbghelp.h>
#include <shellapi.h>
#include <shellscalingapi.h>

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
#include "config/config.h"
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
constexpr UINT_PTR kTimerExit = 2;
constexpr UINT_PTR kTimerRebuild = 3;
constexpr UINT_PTR kTimerReflow = 4;
constexpr UINT_PTR kTimerDayCheck = 5;
constexpr UINT_PTR kTimerRestoreClick = 6;
constexpr int kHotkeyEditMode = 1;
constexpr wchar_t kMessageClass[] = L"DesktopWidget.AppHost";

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
    }
  }
  UpdateTrayTooltip();

  SetTimer(message_window_, kTimerDesktop, 5000, nullptr);
  SetTimer(message_window_, kTimerDayCheck, 30000, nullptr);
  if (options_.exit_after_ms > 0) {
    SetTimer(message_window_, kTimerExit, static_cast<UINT>(options_.exit_after_ms), nullptr);
  }
  if (options_.simulate_device_rebuild) {
    SetTimer(message_window_, kTimerRebuild, 1500, nullptr);
  }
  RegisterEditHotkey(settings_.edit_shortcut, nullptr);
  if (options_.open_manager || settings_.open_manager_on_start) {
    PostMessageW(message_window_, kMessageOpenManager, 0, 0);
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
  return true;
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

void App::SuspendClickThrough() {
  if (click_through_suspended_) {
    for (auto& window : windows_) {
      window->SetClickThrough(
          window->config().click_through ||
          window->config().input == config::InputMode::kNone ||
          window->config().input == config::InputMode::kLocal);
    }
    click_through_suspended_ = false;
    if (message_window_) KillTimer(message_window_, kTimerRestoreClick);
    LogInfo("input.click_through.restored");
  } else {
    for (auto& window : windows_) {
      if (window->click_through()) window->SetClickThrough(false);
    }
    click_through_suspended_ = true;
    if (message_window_) SetTimer(message_window_, kTimerRestoreClick, 120000, nullptr);
    LogInfo("input.click_through.suspended", {{"timeout_ms", "120000"}});
  }
  if (tray_) tray_->SetClickThroughSuspended(click_through_suspended_);
}

void App::RestoreClickThroughIfSuspended() {
  if (!click_through_suspended_) return;
  SuspendClickThrough();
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
}

void App::OpenNote(const std::string& note_id, bool read_only) {
  if (!content_.FindNote(note_id)) {
    MessageBoxW(nullptr, Wide(i18n::F(i18n::S::kErrNoteMissing, note_id).c_str()).c_str(),
                Wide(i18n::T(i18n::S::kDlgErrorTitle)).c_str(), MB_OK | MB_ICONWARNING);
    return;
  }
  if (!note_editor_) note_editor_ = std::make_unique<NoteEditor>();
  HWND owner = message_window_;
  for (auto& window : windows_) {
    if (window->config().note_id == note_id) {
      owner = window->hwnd();
      break;
    }
  }
  std::string error;
  if (!note_editor_->Show(
          owner, &content_, note_id, read_only,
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
      ShowContextMenu(point);
    } else if (action == "toggle") {
      ToggleEditMode();
    } else {
      HandleWidgetAction(w, action);
    }
  };
  callbacks.on_surface_error = [this](window::WidgetWindow* w, long hr) {
    OnSurfaceError(w, hr);
  };
  callbacks.on_context_menu = [this](window::WidgetWindow*) {
    POINT point{};
    GetCursorPos(&point);
    ShowContextMenu(point);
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
  if (widget.type != config::WidgetType::kPlugin) {
    const std::string id = widget.id;
    window->SetSceneProvider([this, id] { return BuildSceneForWidget(id); });
  }
  if (widget.layer == config::LayerMode::kDesktop) {
    if (!desktop_layer_.Bind(window->hwnd())) {
      LogWarn("window.desktop.fallback",
              {{"widget", widget.id},
               {"reason", Utf16ToUtf8(desktop_layer_.last_error())}});
    } else {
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
  CreateWindows();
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
    case TrayCommand::kToggleClickThrough:
      ToggleClickThroughSuspension();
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
      PostQuitMessage(0);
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
  if (action == "note.edit") {
    const config::Widget* widget = config_.FindWidget(widget_id);
    if (widget && !widget->note_id.empty()) {
      OpenNote(widget->note_id, widget->content_readonly);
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
    AddTaskForList(window->hwnd(), list_id);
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
    ShowContextMenu(point);
    return;
  }
  LogInfo("widget.action", {{"widget", widget_id}, {"action", action}});
}

bool App::AddTaskForDate(HWND owner, const std::string& date,
                         const std::string& preferred_list_id,
                         std::string* chosen_list_id) {
  if (content_.lists().empty()) {
    MessageBoxW(owner, Wide(i18n::T(i18n::S::kCalNoLists)).c_str(),
                Wide(i18n::T(i18n::S::kDlgInfoTitle)).c_str(), MB_OK | MB_ICONINFORMATION);
    OpenManagerWindow(0);
    return false;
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

bool App::AddTaskForList(HWND owner, const std::string& list_id) {
  if (list_id.empty() || !content_.FindList(list_id)) {
    MessageBoxW(owner, Wide(i18n::T(i18n::S::kTodoNoLists)).c_str(),
                Wide(i18n::T(i18n::S::kDlgInfoTitle)).c_str(), MB_OK | MB_ICONINFORMATION);
    OpenManagerWindow(0);
    return false;
  }
  std::vector<InputField> fields;
  fields.push_back({Wide(i18n::T(i18n::S::kTodoTaskTitle)), L"", false, {}});
  fields.push_back({Wide(i18n::T(i18n::S::kTodoDueDate)), L"", false, {}});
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
  std::string task_id;
  const content::Result result = content_.CreateTask(list_id, title, due, &task_id);
  if (!result.ok() && !result.save_failed()) {
    ShowContentSaveError(result);
    return false;
  }
  if (result.save_failed()) ShowContentSaveError(result);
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

void App::ShowContextMenu(POINT point) {
  if (tray_) tray_->ShowMenu(point);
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
        window->DetachFromDesktop();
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

void App::OpenManagerWindow(int page) {
  if (!management_) management_ = std::make_unique<ManagementWindow>();
  std::string error;
  if (!management_->Show(message_window_, this, page, &error)) {
    LogError("management.show_failed", {{"error", error}});
    MessageBoxW(nullptr, Wide(error.c_str()).c_str(),
                Wide(i18n::T(i18n::S::kDlgErrorTitle)).c_str(), MB_OK | MB_ICONERROR);
  }
}

void App::ToggleClickThroughSuspension() { SuspendClickThrough(); }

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
  tray_->SetClickThroughSuspended(click_through_suspended_);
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
      } else if (wparam == kTimerRestoreClick) {
        KillTimer(hwnd, kTimerRestoreClick);
        RestoreClickThroughIfSuspended();
      }
      return 0;
    case WM_POWERBROADCAST:
      if (wparam == PBT_APMRESUMEAUTOMATIC || wparam == PBT_APMRESUMESUSPEND) {
        for (auto& window : windows_) window->RequestRender(0);
        RefreshScenes(true);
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
    KillTimer(message_window_, kTimerRestoreClick);
    if (hotkey_registered_) {
      UnregisterHotKey(message_window_, kHotkeyEditMode);
      hotkey_registered_ = false;
    }
  }
  if (config_watcher_) config_watcher_->Stop();
  if (data_service_) data_service_->Stop();
  if (note_editor_) {
    note_editor_->Close();
    note_editor_.reset();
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
