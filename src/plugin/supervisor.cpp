// 插件工作进程启动、通信和故障恢复。主要接口为 NowMs、QuoteArg、CurrentUserSid。
#include "plugin/supervisor.h"

#include <windows.h>
#include <sddl.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <map>
#include <mutex>
#include <thread>
#include <vector>

#include "common/log.h"
#include "common/path.h"
#include "common/strings.h"
#include "ipc/frame.h"
#include "ipc/pipe.h"
#include "plugin/messages.h"

namespace dw::plugin {
namespace {

struct HostInstance {
  InstanceRequest request;
  uint64_t generation = 0;
  bool created = false;
  bool pending_create = false;
  int64_t create_deadline_ms = 0;
  bool pending_render = false;
  bool render_wanted = false;
  int64_t render_deadline_ms = 0;
  std::shared_ptr<const scene::Scene> scene;
  std::string status = "starting";
};

struct Command {
  enum class Type { kCreate, kResize, kRender, kData, kEvent, kConfigure, kDestroy } type;
  std::string widget_id;
  double width = 0;
  double height = 0;
  double dpi = 0;
  uint32_t data_kind = 0;
  bool data_valid = false;
  double data_value = 0;
  std::string unit;
  int64_t sample_time_ms = 0;
  uint32_t event_type = 0;
  uint32_t event_button = 0;
  double event_x = 0;
  double event_y = 0;
  std::string settings;
};

int64_t NowMs() { return NowUnixMs(); }

std::wstring QuoteArg(const std::wstring& argument) {
  if (argument.find_first_of(L" \t\"") == std::wstring::npos) return argument;
  std::wstring output = L"\"";
  size_t backslashes = 0;
  for (wchar_t c : argument) {
    if (c == L'\\') {
      ++backslashes;
      continue;
    }
    if (c == L'"') {
      output.append(backslashes * 2 + 1, L'\\');
      output.push_back(L'"');
      backslashes = 0;
      continue;
    }
    output.append(backslashes, L'\\');
    backslashes = 0;
    output.push_back(c);
  }
  output.append(backslashes * 2, L'\\');
  output.push_back(L'"');
  return output;
}

bool CurrentUserSid(std::wstring* sid, std::string* error) {
  HANDLE token = nullptr;
  if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
    if (error) *error = "OpenProcessToken failed: " + Win32ErrorText(GetLastError());
    return false;
  }
  DWORD size = 0;
  GetTokenInformation(token, TokenUser, nullptr, 0, &size);
  std::vector<uint8_t> buffer(size);
  if (!GetTokenInformation(token, TokenUser, buffer.data(), size, &size)) {
    const std::string message = "GetTokenInformation failed: " + Win32ErrorText(GetLastError());
    CloseHandle(token);
    if (error) *error = message;
    return false;
  }
  auto* user = reinterpret_cast<TOKEN_USER*>(buffer.data());
  LPWSTR sid_text = nullptr;
  if (!ConvertSidToStringSidW(user->User.Sid, &sid_text)) {
    const std::string message = "ConvertSidToStringSidW failed: " + Win32ErrorText(GetLastError());
    CloseHandle(token);
    if (error) *error = message;
    return false;
  }
  *sid = sid_text;
  LocalFree(sid_text);
  CloseHandle(token);
  return true;
}

class JobLimits {
 public:
  bool Create(std::string* error) {
    handle_ = CreateJobObjectW(nullptr, nullptr);
    if (!handle_) {
      if (error) *error = "CreateJobObject failed: " + Win32ErrorText(GetLastError());
      return false;
    }
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION info{};
    info.BasicLimitInformation.LimitFlags =
        JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_ACTIVE_PROCESS |
        JOB_OBJECT_LIMIT_PROCESS_MEMORY | JOB_OBJECT_LIMIT_DIE_ON_UNHANDLED_EXCEPTION;
    info.BasicLimitInformation.ActiveProcessLimit = 1;
    info.ProcessMemoryLimit = 512ull * 1024ull * 1024ull;
    if (!SetInformationJobObject(handle_, JobObjectExtendedLimitInformation, &info,
                                 sizeof(info))) {
      if (error) *error = "SetInformationJobObject failed: " + Win32ErrorText(GetLastError());
      Close();
      return false;
    }
    JOBOBJECT_BASIC_UI_RESTRICTIONS ui{};
    ui.UIRestrictionsClass = JOB_OBJECT_UILIMIT_HANDLES | JOB_OBJECT_UILIMIT_READCLIPBOARD |
                             JOB_OBJECT_UILIMIT_WRITECLIPBOARD |
                             JOB_OBJECT_UILIMIT_SYSTEMPARAMETERS |
                             JOB_OBJECT_UILIMIT_DISPLAYSETTINGS |
                             JOB_OBJECT_UILIMIT_GLOBALATOMS | JOB_OBJECT_UILIMIT_DESKTOP |
                             JOB_OBJECT_UILIMIT_EXITWINDOWS;
    if (!SetInformationJobObject(handle_, JobObjectBasicUIRestrictions, &ui, sizeof(ui))) {
      LogWarn("plugin.job.ui_limits_failed", {{"error", Win32ErrorText(GetLastError())}});
    }
    return true;
  }
  bool Assign(HANDLE process, std::string* error) {
    if (!handle_) return true;
    if (!AssignProcessToJobObject(handle_, process)) {
      if (error) *error = "AssignProcessToJobObject failed: " + Win32ErrorText(GetLastError());
      return false;
    }
    return true;
  }
  HANDLE get() const { return handle_; }
  HANDLE Release() {
    HANDLE handle = handle_;
    handle_ = nullptr;
    return handle;
  }
  void Close() {
    if (handle_) {
      CloseHandle(handle_);
      handle_ = nullptr;
    }
  }
  ~JobLimits() { Close(); }

 private:
  HANDLE handle_ = nullptr;
};

}  // namespace

struct Supervisor::Impl {
  SupervisorOptions options;
  Catalog catalog;
  EventCallback callback;
  mutable std::mutex mutex;
  std::map<std::string, std::shared_ptr<class Worker>> workers;
  ~Impl();
  void Emit(const PluginEvent& event);
  Worker* EnsureWorker(const std::string& plugin_id, std::string* error);
  void ResetAllCircuits();
};

class Worker {
 public:
  Worker(Supervisor::Impl* owner, PluginPackage package, const SupervisorOptions& options)
      : owner_(owner), package_(std::move(package)), options_(options) {}
  ~Worker() { Stop(); }

  void Start() { thread_ = std::thread([this] { Run(); }); }
  void Stop();

  void AddInstance(const InstanceRequest& request);
  void RemoveInstance(const std::string& widget_id);
  void ResizeInstance(const std::string& widget_id, double width, double height, double dpi);
  void RequestRender(const std::string& widget_id);
  void SendData(const std::string& widget_id, uint32_t kind, bool valid, double value,
                const std::string& unit, int64_t sample_time_ms);
  void SendEvent(const std::string& widget_id, uint32_t type, uint32_t button, double x,
                 double y);
  void Configure(const std::string& widget_id, const std::string& settings);
  void ResetCircuit();
  std::string DiagnosticsJson() const;

 private:
  void Run();
  bool Launch(std::string* error);
  bool Serve();
  bool Send(dw::ipc::MessageType type, const dw::plugin::Writer& writer, std::string* error);
  bool Execute(const Command& command);
  void SendCreate(const Command& command);
  void HandleScene(const std::string& payload, std::string* error);
  void HandleResult(const std::string& payload);
  void HandleError(const std::string& payload);
  void MarkAllRestarting(const std::string& message);
  void CleanupProcess();
  void RecordFailure(const std::string& message);
  void Emit(const PluginEvent& event);
  bool IsStop() const { return stop_.load(); }
  void WaitUntil(int64_t time_ms);

  Supervisor::Impl* owner_;
  PluginPackage package_;
  SupervisorOptions options_;
  std::thread thread_;
  mutable std::mutex mutex_;
  std::condition_variable wake_;
  std::atomic<bool> stop_{false};
  std::deque<Command> queue_;
  std::map<std::string, HostInstance> instances_;
  bool ready_ = false;
  bool disabled_ = false;
  int64_t next_attempt_ms_ = 0;
  std::vector<int64_t> failure_times_;
  std::string last_error_;
  HANDLE process_ = nullptr;
  HANDLE job_ = nullptr;
  DWORD pid_ = 0;
  dw::ipc::PipeConnection pipe_;
  uint32_t session_ = 0;
  uint64_t out_sequence_ = 0;
  uint64_t last_in_sequence_ = 0;
  int64_t last_heartbeat_ms_ = 0;
  uint64_t generation_counter_ = 0;
  bool sandboxed_ = false;
};

Supervisor::Impl::~Impl() {
  for (auto& entry : workers) entry.second->Stop();
  workers.clear();
}

void Supervisor::Impl::Emit(const PluginEvent& event_value) {
  EventCallback callback_copy;
  {
    std::lock_guard<std::mutex> lock(mutex);
    callback_copy = callback;
  }
  if (callback_copy) callback_copy(event_value);
}

Worker* Supervisor::Impl::EnsureWorker(const std::string& plugin_id, std::string* error) {
  std::lock_guard<std::mutex> lock(mutex);
  auto it = workers.find(plugin_id);
  if (it != workers.end()) return it->second.get();
  const PluginPackage* package = catalog.Find(plugin_id);
  if (!package) {
    if (error) *error = "plugin package not found: " + plugin_id;
    return nullptr;
  }
  auto worker = std::make_shared<Worker>(this, *package, options);
  worker->Start();
  workers[plugin_id] = worker;
  return worker.get();
}

void Supervisor::Impl::ResetAllCircuits() {
  std::lock_guard<std::mutex> lock(mutex);
  for (auto& entry : workers) entry.second->ResetCircuit();
}

void Worker::Stop() {
  stop_.store(true);
  wake_.notify_all();
  pipe_.Cancel();
  if (thread_.joinable()) thread_.join();
  CleanupProcess();
}

void Worker::WaitUntil(int64_t time_ms) {
  std::unique_lock<std::mutex> lock(mutex_);
  const int64_t now = NowMs();
  if (time_ms > now) {
    wake_.wait_for(lock, std::chrono::milliseconds(time_ms - now),
                   [this] { return stop_.load(); });
  }
}

void Worker::AddInstance(const InstanceRequest& request) {
  bool disabled = false;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = instances_.find(request.widget_id);
    if (it != instances_.end()) return;
    disabled = disabled_;
    HostInstance instance;
    instance.request = request;
    instance.generation = ++generation_counter_;
    instance.status = disabled ? "disabled" : "starting";
    instances_[request.widget_id] = std::move(instance);
    if (!disabled) {
      Command command;
      command.type = Command::Type::kCreate;
      command.widget_id = request.widget_id;
      queue_.push_back(std::move(command));
    }
  }
  wake_.notify_all();
  PluginEvent event;
  event.widget_id = request.widget_id;
  event.plugin_id = package_.id;
  event.status = disabled ? "disabled" : "starting";
  event.message = disabled ? "plugin worker circuit breaker is open" : "queued for plugin worker";
  Emit(event);
}

void Worker::RemoveInstance(const std::string& widget_id) {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = instances_.find(widget_id);
    if (it == instances_.end()) return;
    if (it->second.created) {
      Command command;
      command.type = Command::Type::kDestroy;
      command.widget_id = widget_id;
      queue_.push_back(std::move(command));
    }
    instances_.erase(it);
  }
  wake_.notify_all();
}

void Worker::ResizeInstance(const std::string& widget_id, double width, double height,
                            double dpi) {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = instances_.find(widget_id);
    if (it == instances_.end()) return;
    it->second.request.width = width;
    it->second.request.height = height;
    it->second.request.dpi = dpi;
    if (it->second.created) {
      Command command;
      command.type = Command::Type::kResize;
      command.widget_id = widget_id;
      command.width = width;
      command.height = height;
      command.dpi = dpi;
      queue_.push_back(std::move(command));
    }
  }
  wake_.notify_all();
}

void Worker::RequestRender(const std::string& widget_id) {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = instances_.find(widget_id);
    if (it == instances_.end()) return;
    it->second.render_wanted = true;
    if (it->second.created && !it->second.pending_render) {
      Command command;
      command.type = Command::Type::kRender;
      command.widget_id = widget_id;
      queue_.push_back(std::move(command));
    }
  }
  wake_.notify_all();
}

void Worker::SendData(const std::string& widget_id, uint32_t kind, bool valid, double value,
                      const std::string& unit, int64_t sample_time_ms) {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = instances_.find(widget_id);
    if (it == instances_.end() || !it->second.created) return;
    Command command;
    command.type = Command::Type::kData;
    command.widget_id = widget_id;
    command.data_kind = kind;
    command.data_valid = valid;
    command.data_value = value;
    command.unit = unit;
    command.sample_time_ms = sample_time_ms;
    queue_.push_back(std::move(command));
  }
  wake_.notify_all();
}

void Worker::SendEvent(const std::string& widget_id, uint32_t type, uint32_t button, double x,
                       double y) {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = instances_.find(widget_id);
    if (it == instances_.end() || !it->second.created) return;
    Command command;
    command.type = Command::Type::kEvent;
    command.widget_id = widget_id;
    command.event_type = type;
    command.event_button = button;
    command.event_x = x;
    command.event_y = y;
    queue_.push_back(std::move(command));
  }
  wake_.notify_all();
}

void Worker::Configure(const std::string& widget_id, const std::string& settings) {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = instances_.find(widget_id);
    if (it == instances_.end() || !it->second.created) return;
    Command command;
    command.type = Command::Type::kConfigure;
    command.widget_id = widget_id;
    command.settings = settings;
    queue_.push_back(std::move(command));
  }
  wake_.notify_all();
}

void Worker::ResetCircuit() {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    disabled_ = false;
    failure_times_.clear();
    next_attempt_ms_ = 0;
  }
  wake_.notify_all();
}

void Worker::Emit(const PluginEvent& event_value) {
  PluginEvent event = event_value;
  event.plugin_id = package_.id;
  owner_->Emit(event);
}

void Worker::Run() {
  while (!IsStop()) {
    {
      std::unique_lock<std::mutex> lock(mutex_);
      if (disabled_) {
        // Wait in short slices so Stop and ResetCircuit are responsive.
        wake_.wait_for(lock, std::chrono::milliseconds(250),
                       [this] { return stop_.load() || !disabled_; });
        continue;
      }
    }
    if (NowMs() < next_attempt_ms_) {
      WaitUntil(next_attempt_ms_);
      continue;
    }
    CleanupProcess();
    last_error_.clear();
    std::string launch_error;
    if (!Launch(&launch_error)) {
      if (IsStop()) break;
      last_error_ = launch_error;
      RecordFailure(launch_error);
      MarkAllRestarting(launch_error);
      continue;
    }
    {
      std::lock_guard<std::mutex> lock(mutex_);
      ready_ = true;
      last_heartbeat_ms_ = NowMs();
      queue_.clear();
      for (auto& entry : instances_) {
        entry.second.generation = ++generation_counter_;
        entry.second.created = false;
        entry.second.pending_create = false;
        entry.second.pending_render = false;
        entry.second.render_wanted = false;
        entry.second.scene.reset();
        entry.second.status = "starting";
        Command command;
        command.type = Command::Type::kCreate;
        command.widget_id = entry.first;
        queue_.push_back(std::move(command));
      }
    }
    LogInfo("plugin.worker.ready",
            {{"plugin", package_.id},
             {"pid", std::to_string(pid_)},
             {"sandboxed", sandboxed_ ? "true" : "false"}});
    const bool served = Serve();
    {
      std::lock_guard<std::mutex> lock(mutex_);
      ready_ = false;
      if (!served && last_error_.empty()) last_error_ = "worker connection closed";
    }
    if (IsStop()) break;
    RecordFailure(last_error_);
    MarkAllRestarting(last_error_);
  }
  CleanupProcess();
}

bool Worker::Launch(std::string* error) {
  session_ = static_cast<uint32_t>(RandomUint64() & 0xFFFFFFFFu);
  if (session_ == 0) session_ = 1;
  out_sequence_ = 0;
  last_in_sequence_ = 0;
  sandboxed_ = false;
  if (options_.try_sandbox) {
    LogWarn("plugin.sandbox.unavailable",
            {{"plugin", package_.id},
             {"detail", "AppContainer launch is not enabled in this build; process and Job isolation only"}});
  }

  std::wstring user_sid;
  std::string sid_error;
  if (!CurrentUserSid(&user_sid, &sid_error)) {
    if (error) *error = sid_error;
    return false;
  }
  const std::wstring sddl = L"D:(A;;GA;;;SY)(A;;GA;;;BA)(A;;GA;;;" + user_sid + L")";
  dw::ipc::PipeSecurity security;
  if (!security.FromSddl(sddl, error)) return false;
  const std::wstring pipe_prefix = L"DesktopWidget.Worker." + Utf8ToUtf16(package_.id);
  const std::wstring pipe_name = dw::ipc::MakePipeName(pipe_prefix);
  if (!pipe_.CreateServer(pipe_name, security.attributes(), error)) return false;

  std::filesystem::path log_directory = options_.data_dir / L"plugin-logs";
  std::string directory_error;
  path::EnsureDirectory(log_directory, &directory_error);
  const std::filesystem::path log_path =
      log_directory / (Utf8ToUtf16(package_.id) + L"." + Utf8ToUtf16(options_.run_id) + L".log");

  const std::wstring command_line =
      QuoteArg(options_.worker_path.wstring()) + L" --pipe " + QuoteArg(pipe_name) +
      L" --plugin " + QuoteArg(package_.dll_path.wstring()) + L" --session " +
      std::to_wstring(session_) + L" --expected-id " + QuoteArg(Utf8ToUtf16(package_.id)) +
      L" --log " + QuoteArg(log_path.wstring());

  JobLimits job;
  std::string job_error;
  if (!job.Create(&job_error)) {
    LogWarn("plugin.job.create_failed", {{"error", job_error}});
  }
  std::vector<wchar_t> mutable_command(command_line.begin(), command_line.end());
  mutable_command.push_back(L'\0');
  STARTUPINFOW startup{};
  startup.cb = sizeof(startup);
  PROCESS_INFORMATION process{};
  const std::wstring working_directory = options_.data_dir.wstring();
  const BOOL created = CreateProcessW(
      options_.worker_path.c_str(), mutable_command.data(), nullptr, nullptr, FALSE,
      CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT, nullptr,
      working_directory.empty() ? nullptr : working_directory.c_str(), &startup, &process);
  if (!created) {
    if (error) *error = "CreateProcessW(plugin_worker) failed: " + Win32ErrorText(GetLastError());
    pipe_.Close();
    return false;
  }
  CloseHandle(process.hThread);
  process_ = process.hProcess;
  pid_ = process.dwProcessId;
  if (job_error.empty()) {
    std::string assign_error;
    if (!job.Assign(process_, &assign_error)) {
      LogWarn("plugin.job.assign_failed", {{"error", assign_error}});
    } else {
      job_ = job.Release();
    }
  }
  if (!pipe_.Connect(static_cast<DWORD>(options_.handshake_timeout_ms), error)) {
    CleanupProcess();
    return false;
  }

  dw::ipc::Header header;
  std::string payload;
  if (!pipe_.ReceiveFrame(&header, &payload, static_cast<DWORD>(options_.handshake_timeout_ms),
                          error)) {
    CleanupProcess();
    return false;
  }
  if (header.type != dw::ipc::MessageType::kHello) {
    if (error) *error = "expected HELLO from worker";
    CleanupProcess();
    return false;
  }
  last_in_sequence_ = header.sequence;
  {
    dw::plugin::Reader reader;
    std::string hello_error;
    double abi_major = 0;
    double worker_pid = 0;
    std::string version;
    if (!reader.Parse(payload, &hello_error) ||
        !reader.CheckSession(session_, &hello_error) ||
        !reader.Number("abi_major", &abi_major, &hello_error) ||
        !reader.Number("pid", &worker_pid, &hello_error) ||
        !reader.String("version", &version, &hello_error)) {
      if (error) *error = "bad worker HELLO: " + hello_error;
      CleanupProcess();
      return false;
    }
    if (static_cast<uint32_t>(abi_major) != 1 || static_cast<DWORD>(worker_pid) != pid_) {
      if (error) *error = "worker HELLO ABI or PID mismatch";
      CleanupProcess();
      return false;
    }
  }
  dw::plugin::Writer ack;
  ack.Unsigned("session", session_)
      .Unsigned("host_minor", 0)
      .Unsigned("max_payload", dw::ipc::kMaxPayloadBytes);
  if (!Send(dw::ipc::MessageType::kHelloAck, ack, error)) {
    CleanupProcess();
    return false;
  }
  if (!pipe_.ReceiveFrame(&header, &payload, static_cast<DWORD>(options_.handshake_timeout_ms),
                          error) ||
      header.type != dw::ipc::MessageType::kReady) {
    if (error && error->empty()) *error = "expected READY from worker";
    CleanupProcess();
    return false;
  }
  if (header.sequence <= last_in_sequence_) {
    if (error) *error = "worker READY sequence is not increasing";
    CleanupProcess();
    return false;
  }
  last_in_sequence_ = header.sequence;
  {
    dw::plugin::Reader reader;
    std::string ready_error;
    std::string plugin_id;
    double abi_major = 0;
    if (!reader.Parse(payload, &ready_error) ||
        !reader.CheckSession(session_, &ready_error) ||
        !reader.String("plugin_id", &plugin_id, &ready_error) ||
        !reader.Number("abi_major", &abi_major, &ready_error)) {
      if (error) *error = "bad worker READY: " + ready_error;
      CleanupProcess();
      return false;
    }
    if (plugin_id != package_.id || static_cast<uint32_t>(abi_major) != 1) {
      if (error) *error = "worker READY plugin id or ABI mismatch";
      CleanupProcess();
      return false;
    }
  }
  LogInfo("plugin.worker.started",
          {{"plugin", package_.id}, {"pid", std::to_string(pid_)}});
  return true;
}

bool Worker::Send(dw::ipc::MessageType type, const dw::plugin::Writer& writer,
                  std::string* error) {
  return pipe_.SendFrame(type, ++out_sequence_, writer.Finish(),
                         static_cast<DWORD>(options_.command_timeout_ms), error);
}

void Worker::SendCreate(const Command& command) {
  bool send_failed = false;
  std::string send_error;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = instances_.find(command.widget_id);
    if (it == instances_.end() || it->second.created || it->second.pending_create) return;
    HostInstance& instance = it->second;
    dw::plugin::Writer writer;
    writer.Unsigned("session", session_)
        .String("instance", instance.request.widget_id)
        .Unsigned("generation", instance.generation)
        .Number("width", instance.request.width)
        .Number("height", instance.request.height)
        .Number("dpi", instance.request.dpi)
        .String("settings", instance.request.settings_json);
    if (!Send(dw::ipc::MessageType::kCreate, writer, &send_error)) {
      send_failed = true;
    } else {
      instance.pending_create = true;
      instance.create_deadline_ms = NowMs() + options_.command_timeout_ms;
    }
  }
  if (send_failed) {
    last_error_ = send_error;
    std::lock_guard<std::mutex> lock(mutex_);
    queue_.clear();
  }
}

bool Worker::Execute(const Command& command) {
  switch (command.type) {
    case Command::Type::kCreate:
      SendCreate(command);
      return true;
    case Command::Type::kDestroy: {
      dw::plugin::Writer writer;
      writer.Unsigned("session", session_).String("instance", command.widget_id);
      std::string error;
      return Send(dw::ipc::MessageType::kDestroy, writer, &error);
    }
    case Command::Type::kResize: {
      std::lock_guard<std::mutex> lock(mutex_);
      auto it = instances_.find(command.widget_id);
      if (it == instances_.end() || !it->second.created) return true;
      dw::plugin::Writer writer;
      writer.Unsigned("session", session_)
          .String("instance", command.widget_id)
          .Unsigned("generation", it->second.generation)
          .Number("width", command.width)
          .Number("height", command.height)
          .Number("dpi", command.dpi);
      std::string error;
      return Send(dw::ipc::MessageType::kResize, writer, &error);
    }
    case Command::Type::kRender: {
      std::lock_guard<std::mutex> lock(mutex_);
      auto it = instances_.find(command.widget_id);
      if (it == instances_.end() || !it->second.created || it->second.pending_render) {
        return true;
      }
      dw::plugin::Writer writer;
      writer.Unsigned("session", session_)
          .String("instance", command.widget_id)
          .Unsigned("generation", it->second.generation);
      std::string error;
      if (!Send(dw::ipc::MessageType::kRender, writer, &error)) {
        last_error_ = error;
        return false;
      }
      it->second.pending_render = true;
      it->second.render_deadline_ms = NowMs() + options_.render_timeout_ms;
      it->second.render_wanted = false;
      return true;
    }
    case Command::Type::kData: {
      dw::plugin::Writer writer;
      writer.Unsigned("session", session_)
          .String("instance", command.widget_id)
          .Unsigned("kind", command.data_kind)
          .Boolean("valid", command.data_valid)
          .Number("value", command.data_value)
          .Number("time_ms", static_cast<double>(command.sample_time_ms))
          .String("unit", command.unit);
      std::string error;
      return Send(dw::ipc::MessageType::kUpdateData, writer, &error);
    }
    case Command::Type::kEvent: {
      dw::plugin::Writer writer;
      writer.Unsigned("session", session_)
          .String("instance", command.widget_id)
          .Unsigned("type", command.event_type)
          .Unsigned("button", command.event_button)
          .Number("x", command.event_x)
          .Number("y", command.event_y);
      std::string error;
      return Send(dw::ipc::MessageType::kEvent, writer, &error);
    }
    case Command::Type::kConfigure: {
      dw::plugin::Writer writer;
      writer.Unsigned("session", session_)
          .String("instance", command.widget_id)
          .String("settings", command.settings);
      std::string error;
      return Send(dw::ipc::MessageType::kConfigure, writer, &error);
    }
  }
  return true;
}

void Worker::HandleScene(const std::string& payload, std::string* error) {
  scene::Limits limits;
  scene::Envelope envelope;
  if (!scene::ParseEnvelope(payload, limits, &envelope, error)) return;
  if (envelope.session != session_) {
    if (error) *error = "scene session mismatch";
    return;
  }
  std::shared_ptr<const scene::Scene> scene_copy;
  uint64_t generation = 0;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = instances_.find(envelope.instance_id);
    if (it == instances_.end()) {
      if (error) *error = "scene for unknown instance";
      return;
    }
    if (envelope.generation != it->second.generation) {
      if (error) *error = "stale scene generation";
      return;
    }
    it->second.pending_render = false;
    it->second.created = true;
    it->second.status = "ready";
    scene_copy = std::make_shared<const scene::Scene>(std::move(envelope.scene));
    it->second.scene = scene_copy;
    generation = it->second.generation;
  }
  PluginEvent event;
  event.widget_id = envelope.instance_id;
  event.status = "scene";
  event.generation = generation;
  event.scene = scene_copy;
  Emit(event);
}

void Worker::HandleResult(const std::string& payload) {
  dw::plugin::Reader reader;
  std::string error;
  std::string instance_id;
  std::string action;
  bool ok = false;
  if (!reader.Parse(payload, &error) || !reader.CheckSession(session_, &error) ||
      !reader.String("instance", &instance_id, &error, false) ||
      !reader.Boolean("ok", &ok, &error) || !reader.String("action", &action, &error, false)) {
    LogWarn("plugin.result.invalid", {{"error", error}});
    return;
  }
  if (action == "destroy") {
    std::lock_guard<std::mutex> lock(mutex_);
    instances_.erase(instance_id);
    return;
  }
  if (action == "shutdown") {
    std::lock_guard<std::mutex> lock(mutex_);
    ready_ = false;
    return;
  }
  (void)ok;
}

void Worker::HandleError(const std::string& payload) {
  dw::plugin::Reader reader;
  std::string error;
  std::string stage;
  std::string code;
  std::string message;
  if (!reader.Parse(payload, &error) || !reader.CheckSession(session_, &error) ||
      !reader.String("stage", &stage, &error) || !reader.String("code", &code, &error) ||
      !reader.String("message", &message, &error)) {
    LogWarn("plugin.error.invalid", {{"error", error}});
    return;
  }
  LogWarn("plugin.worker.error",
          {{"plugin", package_.id}, {"stage", stage}, {"code", code}, {"message", message}});
  last_error_ = stage + ": " + code + ": " + message;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& entry : instances_) {
      if (stage == "create" || stage == "render" || stage == "resize" ||
          stage == "data" || stage == "event" || stage == "configure" ||
          stage == "destroy") {
        entry.second.status = "error";
        entry.second.pending_create = false;
        entry.second.pending_render = false;
      }
    }
  }
  PluginEvent event;
  event.status = "error";
  event.message = stage + ": " + code + ": " + message;
  owner_->Emit(event);
}

bool Worker::Serve() {
  int64_t next_heartbeat = NowMs() + 5000;
  for (;;) {
    if (IsStop()) return false;
    std::deque<Command> pending;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      pending.swap(queue_);
    }
    for (const Command& command : pending) {
      if (!Execute(command)) return false;
    }
    {
      std::lock_guard<std::mutex> lock(mutex_);
      const int64_t now = NowMs();
      for (auto& entry : instances_) {
        HostInstance& instance = entry.second;
        if (instance.pending_create && now > instance.create_deadline_ms) {
          last_error_ = "create timeout for " + entry.first;
          return false;
        }
        if (instance.pending_render && now > instance.render_deadline_ms) {
          last_error_ = "render timeout for " + entry.first;
          return false;
        }
        if (instance.render_wanted && instance.created && !instance.pending_render) {
          Command command;
          command.type = Command::Type::kRender;
          command.widget_id = entry.first;
          queue_.push_back(std::move(command));
        }
      }
    }
    if (NowMs() >= next_heartbeat) {
      dw::plugin::Writer writer;
      writer.Unsigned("session", session_).Unsigned("time_ms", NowMs());
      std::string error;
      if (!Send(dw::ipc::MessageType::kPing, writer, &error)) return false;
      next_heartbeat = NowMs() + 5000;
    }
    dw::ipc::Header header;
    std::string payload;
    std::string error;
    if (!pipe_.ReceiveFrame(&header, &payload, 50, &error)) {
      if (error == "pipe read timed out") continue;
      last_error_ = error;
      return false;
    }
    if (header.sequence <= last_in_sequence_) {
      last_error_ = "worker sequence is not increasing";
      return false;
    }
    last_in_sequence_ = header.sequence;
    if (header.type == dw::ipc::MessageType::kScene) {
      // Scene payloads are parsed by the scene validator (which also checks the
      // session). A rejected scene is dropped without killing an otherwise
      // healthy worker or losing the last valid scene.
      std::string scene_error;
      HandleScene(payload, &scene_error);
      if (!scene_error.empty()) {
        LogWarn("plugin.scene.rejected", {{"error", scene_error}});
      }
      continue;
    }
    dw::plugin::Reader reader;
    if (!reader.Parse(payload, &error) || !reader.CheckSession(session_, &error)) {
      last_error_ = "invalid worker payload: " + error;
      return false;
    }
    switch (header.type) {
      case dw::ipc::MessageType::kScene:
        break;
      case dw::ipc::MessageType::kCreateResult: {
        std::string instance_id;
        double generation = 0;
        bool ok = false;
        if (!reader.String("instance", &instance_id, &error) ||
            !reader.Number("generation", &generation, &error) ||
            !reader.Boolean("ok", &ok, &error)) {
          last_error_ = "bad create result: " + error;
          return false;
        }
        {
          std::lock_guard<std::mutex> lock(mutex_);
          auto it = instances_.find(instance_id);
          if (it != instances_.end() && static_cast<uint64_t>(generation) == it->second.generation) {
            it->second.pending_create = false;
            if (ok) {
              it->second.created = true;
              it->second.status = "ready";
              it->second.render_wanted = true;
            } else {
              it->second.status = "error";
            }
          }
        }
        if (ok) {
          PluginEvent event;
          event.widget_id = instance_id;
          event.status = "ready";
          event.generation = static_cast<uint64_t>(generation);
          Emit(event);
        }
        break;
      }
      case dw::ipc::MessageType::kResult:
        HandleResult(payload);
        break;
      case dw::ipc::MessageType::kError:
        HandleError(payload);
        if (last_error_.rfind("load:", 0) == 0) {
          return false;
        }
        break;
      case dw::ipc::MessageType::kPong:
      case dw::ipc::MessageType::kHeartbeat:
        break;
      default:
        LogWarn("plugin.worker.unexpected_message",
                {{"type", dw::ipc::MessageTypeName(header.type)}});
        break;
    }
  }
}

void Worker::MarkAllRestarting(const std::string& message) {
  bool disabled = false;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    ready_ = false;
    disabled = disabled_;
    queue_.clear();
    for (auto& entry : instances_) {
      entry.second.created = false;
      entry.second.pending_create = false;
      entry.second.pending_render = false;
      entry.second.status = disabled ? "disabled" : "restarting";
    }
  }
  PluginEvent event;
  event.status = disabled ? "disabled" : "restarting";
  event.message = message;
  owner_->Emit(event);
}

void Worker::RecordFailure(const std::string& message) {
  const int64_t now = NowMs();
  size_t failure_count = 0;
  bool disabled = false;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    failure_times_.push_back(now);
    const int64_t cutoff = now - options_.circuit_window_ms;
    failure_times_.erase(
        std::remove_if(failure_times_.begin(), failure_times_.end(),
                       [cutoff](int64_t value) { return value < cutoff; }),
        failure_times_.end());
    failure_count = failure_times_.size();
    if (static_cast<int>(failure_times_.size()) >= options_.max_restarts) {
      disabled = true;
      disabled_ = true;
      next_attempt_ms_ = 0;
    } else {
      const int exponent = std::max(0, static_cast<int>(failure_times_.size()) - 1);
      const int64_t delay = std::min<int64_t>(8000, 500LL << exponent);
      next_attempt_ms_ = now + delay;
    }
  }
  LogWarn("plugin.worker.failure",
          {{"plugin", package_.id},
           {"message", message},
           {"failures", std::to_string(failure_count)},
           {"disabled", disabled ? "true" : "false"}});
}

void Worker::CleanupProcess() {
  pipe_.Close();
  if (process_) {
    DWORD exit_code = 0;
    if (GetExitCodeProcess(process_, &exit_code) && exit_code == STILL_ACTIVE) {
      TerminateProcess(process_, 1);
      WaitForSingleObject(process_, 1000);
    }
    CloseHandle(process_);
    process_ = nullptr;
  }
  if (job_) {
    CloseHandle(job_);
    job_ = nullptr;
  }
  pid_ = 0;
}

std::string Worker::DiagnosticsJson() const {
  std::lock_guard<std::mutex> lock(mutex_);
  std::string output = "{\"plugin\":\"";
  output += JsonEscape(package_.id);
  output += "\",\"pid\":";
  output += std::to_string(pid_);
  output += ",\"ready\":";
  output += ready_ ? "true" : "false";
  output += ",\"disabled\":";
  output += disabled_ ? "true" : "false";
  output += ",\"sandboxed\":";
  output += sandboxed_ ? "true" : "false";
  output += ",\"failures\":";
  output += std::to_string(failure_times_.size());
  output += ",\"last_error\":\"";
  output += JsonEscape(last_error_);
  output += "\",\"instances\":[";
  bool first = true;
  for (const auto& entry : instances_) {
    if (!first) output += ",";
    first = false;
    output += "{\"id\":\"";
    output += JsonEscape(entry.first);
    output += "\",\"generation\":";
    output += std::to_string(entry.second.generation);
    output += ",\"status\":\"";
    output += JsonEscape(entry.second.status);
    output += "\"}";
  }
  output += "]}";
  return output;
}

Supervisor::Supervisor() : impl_(std::make_unique<Impl>()) {}
Supervisor::~Supervisor() = default;

bool Supervisor::Initialize(const SupervisorOptions& options, std::string* error) {
  impl_->options = options;
  if (!path::IsDirectory(options.worker_path.parent_path())) {
    if (error) *error = "plugin_worker directory is missing";
    return false;
  }
  return impl_->catalog.Load(options.plugin_root, options.schema_dir, error);
}

void Supervisor::SetEventCallback(EventCallback callback) {
  std::lock_guard<std::mutex> lock(impl_->mutex);
  impl_->callback = std::move(callback);
}

void Supervisor::Shutdown() {
  std::map<std::string, std::shared_ptr<Worker>> workers;
  {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    workers = impl_->workers;
    impl_->workers.clear();
  }
  for (auto& entry : workers) entry.second->Stop();
}

bool Supervisor::CreateInstance(const InstanceRequest& request, std::string* error) {
  if (request.widget_id.empty() || request.settings_json.size() > 64 * 1024) {
    if (error) *error = "invalid plugin instance request";
    return false;
  }
  Worker* worker = impl_->EnsureWorker(request.plugin_id, error);
  if (!worker) return false;
  worker->AddInstance(request);
  return true;
}

void Supervisor::DestroyInstance(const std::string& widget_id) {
  std::lock_guard<std::mutex> lock(impl_->mutex);
  for (auto& entry : impl_->workers) entry.second->RemoveInstance(widget_id);
}

void Supervisor::ResizeInstance(const std::string& widget_id, double width, double height,
                                double dpi) {
  std::lock_guard<std::mutex> lock(impl_->mutex);
  for (auto& entry : impl_->workers) entry.second->ResizeInstance(widget_id, width, height, dpi);
}

void Supervisor::RequestRender(const std::string& widget_id) {
  std::lock_guard<std::mutex> lock(impl_->mutex);
  for (auto& entry : impl_->workers) entry.second->RequestRender(widget_id);
}

void Supervisor::SendData(const std::string& widget_id, uint32_t kind, bool valid,
                          double value, const std::string& unit, int64_t sample_time_ms) {
  std::lock_guard<std::mutex> lock(impl_->mutex);
  for (auto& entry : impl_->workers) {
    entry.second->SendData(widget_id, kind, valid, value, unit, sample_time_ms);
  }
}

void Supervisor::SendEvent(const std::string& widget_id, uint32_t type, uint32_t button,
                           double x, double y) {
  std::lock_guard<std::mutex> lock(impl_->mutex);
  for (auto& entry : impl_->workers) entry.second->SendEvent(widget_id, type, button, x, y);
}

void Supervisor::Configure(const std::string& widget_id, const std::string& settings_json) {
  std::lock_guard<std::mutex> lock(impl_->mutex);
  for (auto& entry : impl_->workers) entry.second->Configure(widget_id, settings_json);
}

bool Supervisor::ReloadCatalog(std::string* error) {
  return impl_->catalog.Load(impl_->options.plugin_root, impl_->options.schema_dir, error);
}

void Supervisor::ResetCircuit(const std::string& plugin_id) {
  std::lock_guard<std::mutex> lock(impl_->mutex);
  auto it = impl_->workers.find(plugin_id);
  if (it != impl_->workers.end()) it->second->ResetCircuit();
}

std::string Supervisor::DiagnosticsJson() const {
  std::lock_guard<std::mutex> lock(impl_->mutex);
  std::string output = "{\"workers\":[";
  bool first = true;
  for (const auto& entry : impl_->workers) {
    if (!first) output += ",";
    first = false;
    output += entry.second->DiagnosticsJson();
  }
  output += "],\"packages\":[";
  first = true;
  for (const auto& package : impl_->catalog.packages()) {
    if (!first) output += ",";
    first = false;
    output += "{\"id\":\"";
    output += JsonEscape(package.id);
    output += "\",\"version\":\"";
    output += JsonEscape(package.version);
    output += "\"}";
  }
  output += "]}";
  return output;
}

const Catalog& Supervisor::catalog() const { return impl_->catalog; }

}  // namespace dw::plugin
