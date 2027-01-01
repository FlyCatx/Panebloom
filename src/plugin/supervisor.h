// 插件工作进程启动、通信和故障恢复。主要接口为 Initialize、SetEventCallback、Shutdown。
#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>

#include "plugin/catalog.h"
#include "scene/scene.h"

namespace dw::plugin {

struct SupervisorOptions {
  std::filesystem::path worker_path;
  std::filesystem::path plugin_root;
  std::filesystem::path schema_dir;
  std::filesystem::path data_dir;
  std::string run_id;
  bool try_sandbox = false;  // AppContainer + restricted token when available
  int handshake_timeout_ms = 5000;
  int command_timeout_ms = 5000;
  int render_timeout_ms = 5000;
  int max_restarts = 3;
  int circuit_window_ms = 60000;
};

struct InstanceRequest {
  std::string widget_id;
  std::string plugin_id;
  std::string settings_json = "{}";
  double width = 240;
  double height = 120;
  double dpi = 96;
};

struct PluginEvent {
  std::string widget_id;
  std::string plugin_id;
  std::string status;  // starting|ready|error|timeout|restarting|disabled|scene
  std::string message;
  uint64_t generation = 0;
  std::shared_ptr<const scene::Scene> scene;
};

using EventCallback = std::function<void(const PluginEvent&)>;

// One worker process per plugin package; instances of the same package share
// the worker and therefore share its failure domain (documented behavior).
class Supervisor {
 public:
  Supervisor();
  ~Supervisor();
  Supervisor(const Supervisor&) = delete;
  Supervisor& operator=(const Supervisor&) = delete;

  bool Initialize(const SupervisorOptions& options, std::string* error);
  void SetEventCallback(EventCallback callback);
  void Shutdown();

  bool CreateInstance(const InstanceRequest& request, std::string* error);
  void DestroyInstance(const std::string& widget_id);
  void ResizeInstance(const std::string& widget_id, double width, double height, double dpi);
  void RequestRender(const std::string& widget_id);
  void SendData(const std::string& widget_id, uint32_t kind, bool valid, double value,
                const std::string& unit, int64_t sample_time_ms);
  void SendEvent(const std::string& widget_id, uint32_t type, uint32_t button, double x,
                 double y);
  void Configure(const std::string& widget_id, const std::string& settings_json);

  bool ReloadCatalog(std::string* error);
  void ResetCircuit(const std::string& plugin_id);
  std::string DiagnosticsJson() const;
  const Catalog& catalog() const;

  struct Impl;

 private:
  std::unique_ptr<Impl> impl_;
};

}  // namespace dw::plugin
