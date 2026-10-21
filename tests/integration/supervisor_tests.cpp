#include "support/test_harness.h"

#include <windows.h>
#include <tlhelp32.h>

#include <condition_variable>
#include <mutex>
#include <set>
#include <thread>
#include <vector>

#include "common/json.h"
#include "common/path.h"
#include "common/strings.h"
#include "cJSON.h"
#include "plugin/supervisor.h"

using namespace dw;
using namespace test;

namespace {

class Collector {
 public:
  void Add(const plugin::PluginEvent& event) {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      events_.push_back(event);
    }
    wake_.notify_all();
  }

  bool WaitFor(const std::function<bool(const plugin::PluginEvent&)>& predicate,
               int timeout_ms, plugin::PluginEvent* output = nullptr) {
    std::unique_lock<std::mutex> lock(mutex_);
    return wake_.wait_for(lock, std::chrono::milliseconds(timeout_ms), [&] {
      for (const auto& event : events_) {
        if (predicate(event)) return true;
      }
      return false;
    }) && [&] {
      for (const auto& event : events_) {
        if (predicate(event)) {
          if (output) *output = event;
          return true;
        }
      }
      return false;
    }();
  }

  size_t Count() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return events_.size();
  }

 private:
  mutable std::mutex mutex_;
  std::condition_variable wake_;
  std::vector<plugin::PluginEvent> events_;
};

std::vector<std::wstring> Modules(DWORD process_id) {
  std::vector<std::wstring> modules;
  HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32,
                                            process_id);
  if (snapshot == INVALID_HANDLE_VALUE) return modules;
  MODULEENTRY32W entry{};
  entry.dwSize = sizeof(entry);
  if (Module32FirstW(snapshot, &entry)) {
    do {
      modules.push_back(entry.szModule);
    } while (Module32NextW(snapshot, &entry));
  }
  CloseHandle(snapshot);
  return modules;
}

bool HasModule(const std::vector<std::wstring>& modules, const wchar_t* name) {
  for (const auto& module : modules) {
    if (_wcsicmp(module.c_str(), name) == 0) return true;
  }
  return false;
}

uint32_t WorkerPid(const std::string& diagnostics) {
  json::Document document;
  json::Limits limits;
  limits.max_bytes = 1024 * 1024;
  std::string error;
  if (!json::Document::Parse(diagnostics, limits, &document, &error)) return 0;
  const cJSON* workers = cJSON_GetObjectItemCaseSensitive(document.root(), "workers");
  if (!cJSON_IsArray(workers)) return 0;
  const cJSON* first = cJSON_GetArrayItem(workers, 0);
  if (!first) return 0;
  const cJSON* pid = cJSON_GetObjectItemCaseSensitive(first, "pid");
  if (!cJSON_IsNumber(pid) || pid->valuedouble <= 0) return 0;
  return static_cast<uint32_t>(pid->valuedouble);
}

struct SupervisorFixture {
  Collector collector;
  plugin::Supervisor supervisor;
  plugin::SupervisorOptions options;
  std::filesystem::path data_dir;

  bool Start(const std::string& name, int max_restarts, int handshake_ms = 2500,
             int command_ms = 2500) {
    options.worker_path = BinDir() / L"plugin_worker.exe";
    options.plugin_root = BinDir() / L"plugins";
    options.schema_dir = SourceDir() / L"schemas";
    data_dir = WorkDir() / (L"supervisor-" + Utf8ToUtf16(name) + L"-" +
                            Utf8ToUtf16(RandomHex(4)));
    options.data_dir = data_dir;
    options.run_id = name;
    options.handshake_timeout_ms = handshake_ms;
    options.command_timeout_ms = command_ms;
    options.render_timeout_ms = 4000;
    options.max_restarts = max_restarts;
    options.circuit_window_ms = 60000;
    supervisor.SetEventCallback(
        [this](const plugin::PluginEvent& event) { collector.Add(event); });
    std::string error;
    return supervisor.Initialize(options, &error);
  }

  bool Create(const std::string& widget_id, const std::string& plugin_id) {
    plugin::InstanceRequest request;
    request.widget_id = widget_id;
    request.plugin_id = plugin_id;
    request.settings_json = "{}";
    request.width = 240;
    request.height = 120;
    request.dpi = 96;
    std::string error;
    return supervisor.CreateInstance(request, &error);
  }
};

}  // namespace

TEST_CASE(SupervisorRunsSamplePluginAndIsolatesModule) {
  SupervisorFixture fixture;
  CHECK(fixture.Start("sample", 3));
  CHECK(fixture.Create("w1", "org.example.rect"));
  plugin::PluginEvent scene_event;
  CHECK(fixture.collector.WaitFor(
      [](const plugin::PluginEvent& event) { return event.scene != nullptr; }, 20000,
      &scene_event));
  CHECK(scene_event.scene != nullptr);
  CHECK(scene_event.scene->commands.size() > 0);
  CHECK_EQ(scene_event.widget_id, std::string("w1"));

  const uint32_t worker_pid = WorkerPid(fixture.supervisor.DiagnosticsJson());
  CHECK(worker_pid != 0);
  const std::vector<std::wstring> host_modules = Modules(GetCurrentProcessId());
  const std::vector<std::wstring> worker_modules = Modules(worker_pid);
  CHECK(!HasModule(host_modules, L"sample_rect.dll"));
  CHECK(HasModule(worker_modules, L"sample_rect.dll"));

  fixture.supervisor.DestroyInstance("w1");
  fixture.supervisor.Shutdown();
  HANDLE process = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE,
                               worker_pid);
  if (process) {
    const DWORD wait = WaitForSingleObject(process, 5000);
    CloseHandle(process);
    CHECK(wait == WAIT_OBJECT_0);
  }
}

TEST_CASE(SupervisorRunsCppPlugin) {
  SupervisorFixture fixture;
  CHECK(fixture.Start("cpp", 3));
  CHECK(fixture.Create("w1", "org.example.cpp"));
  plugin::PluginEvent scene_event;
  CHECK(fixture.collector.WaitFor(
      [](const plugin::PluginEvent& event) { return event.scene != nullptr; }, 20000,
      &scene_event));
  CHECK(scene_event.scene != nullptr);
  CHECK(scene_event.scene->commands.size() >= 3);
  fixture.supervisor.DestroyInstance("w1");
  fixture.supervisor.Shutdown();
}

TEST_CASE(SupervisorRejectsTooSmallAbiStruct) {
  SupervisorFixture fixture;
  CHECK(fixture.Start("badsize", 1, 1500, 1500));
  CHECK(fixture.Create("w1", "org.test.badsize"));
  CHECK(fixture.collector.WaitFor(
      [](const plugin::PluginEvent& event) { return event.status == "disabled"; }, 15000));
  fixture.supervisor.Shutdown();
}

TEST_CASE(SupervisorRejectsWrongAbiWithoutCrashing) {
  SupervisorFixture fixture;
  CHECK(fixture.Start("badabi", 1, 1500, 1500));
  CHECK(fixture.Create("w1", "org.test.badmajor"));
  CHECK(fixture.collector.WaitFor(
      [](const plugin::PluginEvent& event) { return event.status == "disabled"; }, 15000));
  CHECK_EQ(fixture.supervisor.catalog().Find("org.test.badmajor") != nullptr, true);
  fixture.supervisor.Shutdown();
}

TEST_CASE(SupervisorSurvivesRenderCrashAndCircuitBreaks) {
  SupervisorFixture fixture;
  CHECK(fixture.Start("crashrender", 1, 2500, 2500));
  CHECK(fixture.Create("w1", "org.test.crashrender"));
  CHECK(fixture.collector.WaitFor(
      [](const plugin::PluginEvent& event) { return event.status == "disabled"; }, 20000));
  fixture.supervisor.Shutdown();
}

TEST_CASE(SupervisorSurvivesDllMainHang) {
  SupervisorFixture fixture;
  CHECK(fixture.Start("hangdll", 1, 1000, 1000));
  CHECK(fixture.Create("w1", "org.test.hangdllmain"));
  CHECK(fixture.collector.WaitFor(
      [](const plugin::PluginEvent& event) { return event.status == "disabled"; }, 20000));
  fixture.supervisor.Shutdown();
}

TEST_CASE(SupervisorRejectsBadSceneAndKeepsWorker) {
  SupervisorFixture fixture;
  CHECK(fixture.Start("badscene", 3, 2500, 2500));
  CHECK(fixture.Create("w1", "org.test.badscene"));
  CHECK(fixture.collector.WaitFor(
      [](const plugin::PluginEvent& event) {
        return event.status == "error";
      },
      15000));
  const std::string diagnostics = fixture.supervisor.DiagnosticsJson();
  CHECK(diagnostics.find("badscene") != std::string::npos);
  fixture.supervisor.DestroyInstance("w1");
  fixture.supervisor.Shutdown();
}

TEST_CASE(SupervisorHandlesFloodScene) {
  SupervisorFixture fixture;
  CHECK(fixture.Start("flood", 2, 2500, 2500));
  CHECK(fixture.Create("w1", "org.test.flood"));
  plugin::PluginEvent scene_event;
  CHECK(fixture.collector.WaitFor(
      [](const plugin::PluginEvent& event) { return event.scene != nullptr; }, 20000,
      &scene_event));
  CHECK_EQ(scene_event.scene->commands.size(), static_cast<size_t>(4096));
  for (int i = 0; i < 50; ++i) fixture.supervisor.RequestRender("w1");
  std::this_thread::sleep_for(std::chrono::milliseconds(500));
  fixture.supervisor.DestroyInstance("w1");
  fixture.supervisor.Shutdown();
}
