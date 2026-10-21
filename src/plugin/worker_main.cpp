// plugin_worker.exe: the only process that loads a community plugin DLL.
// It speaks the bounded named-pipe protocol, calls the C ABI, converts plugin
// draw calls into validated scene commands, and never touches host COM objects.
#include <windows.h>

#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "common/log.h"
#include "common/path.h"
#include "common/strings.h"
#include "desktop_widget/plugin/widget_plugin.h"
#include "ipc/frame.h"
#include "ipc/pipe.h"
#include "plugin/messages.h"
#include "scene/scene.h"

namespace {

using dw::ipc::MessageType;
using dw::ipc::PipeConnection;
using dw::scene::Command;
using dw::scene::Op;
using dw::scene::Scene;

constexpr uint64_t kMaxCommands = 4096;
constexpr size_t kMaxStringBytes = 64 * 1024;

struct Options {
  std::wstring pipe_name;
  std::wstring plugin_path;
  std::wstring log_path;
  std::string expected_id;
  uint32_t session = 0;
  bool sandboxed = false;
  bool valid = false;
};

Options ParseOptions(int argc, wchar_t** argv) {
  Options options;
  for (int i = 1; i < argc; ++i) {
    const std::wstring arg = argv[i];
    auto next = [&](std::wstring* value) {
      if (i + 1 >= argc) return false;
      *value = argv[++i];
      return true;
    };
    if (arg == L"--pipe") {
      if (!next(&options.pipe_name)) return options;
    } else if (arg == L"--plugin") {
      if (!next(&options.plugin_path)) return options;
    } else if (arg == L"--log") {
      if (!next(&options.log_path)) return options;
    } else if (arg == L"--expected-id") {
      std::wstring value;
      if (!next(&value)) return options;
      options.expected_id = dw::Utf16ToUtf8(value);
    } else if (arg == L"--session") {
      std::wstring value;
      if (!next(&value)) return options;
      int64_t parsed = 0;
      if (!dw::ParseInt64Strict(dw::Utf16ToUtf8(value), &parsed) || parsed < 0 ||
          parsed > 4294967295LL) {
        return options;
      }
      options.session = static_cast<uint32_t>(parsed);
    } else if (arg == L"--sandboxed") {
      options.sandboxed = true;
    }
  }
  options.valid = !options.pipe_name.empty() && !options.plugin_path.empty() &&
                  !options.expected_id.empty();
  return options;
}

struct InstanceState {
  std::string id;
  uint64_t generation = 0;
  float width = 240;
  float height = 120;
  float dpi = 96;
  WInstance* instance = nullptr;
  std::vector<Command> commands;
  dw::scene::Color clear{0, 0, 0, 0};
  std::string last_error;
};

class Worker {
 public:
  Worker(const Options& options, const WPluginAPI& api, PipeConnection* pipe,
         uint32_t session, uint64_t initial_sequence)
      : options_(options), api_(api), pipe_(pipe), session_(session),
        sequence_(initial_sequence) {}

  uint64_t NextSequence() { return ++sequence_; }

  bool Send(MessageType type, const std::string& payload, std::string* error) {
    return pipe_->SendFrame(type, NextSequence(), payload, 3000, error);
  }

  bool SendError(const std::string& stage, const std::string& code,
                 const std::string& message) {
    dw::plugin::Writer writer;
    writer.Unsigned("session", session_)
        .String("stage", stage)
        .String("code", code)
        .String("message", message);
    std::string error;
    return Send(MessageType::kError, writer.Finish(), &error);
  }

  bool Create(const dw::plugin::Reader& reader) {
    std::string instance_id;
    std::string settings;
    double generation = 0;
    double width = 0;
    double height = 0;
    double dpi = 0;
    std::string error;
    if (!reader.String("instance", &instance_id, &error) ||
        !reader.Number("generation", &generation, &error) ||
        !reader.Number("width", &width, &error) ||
        !reader.Number("height", &height, &error) ||
        !reader.Number("dpi", &dpi, &error) ||
        !reader.String("settings", &settings, &error)) {
      SendError("create", "bad-message", error);
      return false;
    }
    if (!dw::IsValidUtf8(instance_id) || instance_id.size() > 128) {
      SendError("create", "bad-instance", "invalid instance id");
      return false;
    }
    if (generation < 0 || generation > 9007199254740991.0 || width < 1 || width > 16384 ||
        height < 1 || height > 16384 || dpi < 48 || dpi > 480) {
      SendError("create", "bad-argument", "invalid create geometry");
      return false;
    }
    if (settings.size() > 64 * 1024) {
      SendError("create", "bad-settings", "settings exceed 64 KiB");
      return false;
    }
    if (instances_.count(instance_id)) {
      SendError("create", "duplicate-instance", "instance already exists");
      return false;
    }
    auto state = std::make_unique<InstanceState>();
    state->id = instance_id;
    state->generation = static_cast<uint64_t>(generation);
    state->width = static_cast<float>(width);
    state->height = static_cast<float>(height);
    state->dpi = static_cast<float>(dpi);
    WHostAPI host = MakeHostApi(state.get());
    WCreateInfo info{};
    info.struct_size = sizeof(info);
    info.width_dip = state->width;
    info.height_dip = state->height;
    info.dpi = state->dpi;
    const std::string id_utf8 = state->id;
    info.instance_id_utf8 = id_utf8.c_str();
    info.settings_json_utf8 = settings.c_str();
    WResult result = W_E_INTERNAL;
    try {
      result = api_.create(&host, &info, &state->instance);
    } catch (...) {
      SendError("create", "exception", "plugin create threw an exception");
      return false;
    }
    if (result != W_OK || !state->instance) {
      SendError("create", "create-failed",
                "plugin create returned " + std::to_string(result));
      return false;
    }
    dw::plugin::Writer writer;
    writer.Unsigned("session", session_)
        .String("instance", instance_id)
        .Unsigned("generation", state->generation)
        .Boolean("ok", true);
    std::string send_error;
    Send(MessageType::kCreateResult, writer.Finish(), &send_error);
    instances_[instance_id] = std::move(state);
    dw::LogInfo("worker.instance.created",
                {{"instance", instance_id}, {"generation", std::to_string(generation)}});
    return true;
  }

  bool Render(const dw::plugin::Reader& reader) {
    std::string instance_id;
    double generation = 0;
    std::string error;
    if (!reader.String("instance", &instance_id, &error) ||
        !reader.Number("generation", &generation, &error)) {
      SendError("render", "bad-message", error);
      return false;
    }
    auto it = instances_.find(instance_id);
    if (it == instances_.end()) {
      SendError("render", "unknown-instance", "instance is not created");
      return false;
    }
    InstanceState& state = *it->second;
    if (static_cast<uint64_t>(generation) != state.generation) {
      SendError("render", "stale-generation", "generation mismatch");
      return false;
    }
    state.commands.clear();
    state.clear = dw::scene::Color{0, 0, 0, 0};
    WFrame frame{};
    frame.struct_size = sizeof(frame);
    frame.sequence = NextSequence();
    frame.width_dip = state.width;
    frame.height_dip = state.height;
    frame.dpi = state.dpi;
    WResult result = W_OK;
    try {
      result = api_.render(state.instance, &frame);
    } catch (...) {
      SendError("render", "exception", "plugin render threw an exception");
      return false;
    }
    if (result != W_OK) {
      SendError("render", "render-failed", "plugin render returned " + std::to_string(result));
      return false;
    }
    dw::scene::Envelope envelope;
    envelope.session = session_;
    envelope.instance_id = state.id;
    envelope.generation = state.generation;
    envelope.scene.clear = state.clear;
    envelope.scene.commands = state.commands;
    dw::scene::Limits limits;
    std::string scene_json = dw::scene::SerializeEnvelope(envelope, limits, &error);
    if (scene_json.empty()) {
      SendError("render", "scene-too-large", error);
      return false;
    }
    std::string send_error;
    if (!Send(MessageType::kScene, scene_json, &send_error)) {
      dw::LogError("worker.scene.send_failed", {{"error", send_error}});
      return false;
    }
    return true;
  }

  bool Resize(const dw::plugin::Reader& reader) {
    std::string instance_id;
    double generation = 0;
    double width = 0;
    double height = 0;
    double dpi = 0;
    std::string error;
    if (!reader.String("instance", &instance_id, &error) ||
        !reader.Number("generation", &generation, &error) ||
        !reader.Number("width", &width, &error) ||
        !reader.Number("height", &height, &error) ||
        !reader.Number("dpi", &dpi, &error)) {
      SendError("resize", "bad-message", error);
      return false;
    }
    auto it = instances_.find(instance_id);
    if (it == instances_.end()) {
      SendError("resize", "unknown-instance", "instance is not created");
      return false;
    }
    InstanceState& state = *it->second;
    if (static_cast<uint64_t>(generation) != state.generation || width < 1 || height < 1 ||
        dpi < 48 || dpi > 480) {
      SendError("resize", "bad-argument", "invalid resize");
      return false;
    }
    state.width = static_cast<float>(width);
    state.height = static_cast<float>(height);
    state.dpi = static_cast<float>(dpi);
    if (api_.resize) {
      WResult result = W_OK;
      try {
        result = api_.resize(state.instance, state.width, state.height, state.dpi);
      } catch (...) {
        SendError("resize", "exception", "plugin resize threw an exception");
        return false;
      }
      if (result != W_OK) {
        SendError("resize", "resize-failed", "plugin resize returned " + std::to_string(result));
        return false;
      }
    }
    return true;
  }

  bool UpdateData(const dw::plugin::Reader& reader) {
    std::string instance_id;
    std::string unit;
    double kind = 0;
    double value = 0;
    double time_ms = 0;
    bool valid = false;
    std::string error;
    if (!reader.String("instance", &instance_id, &error) ||
        !reader.Number("kind", &kind, &error) ||
        !reader.Boolean("valid", &valid, &error) ||
        !reader.Number("value", &value, &error) ||
        !reader.Number("time_ms", &time_ms, &error) ||
        !reader.String("unit", &unit, &error)) {
      SendError("data", "bad-message", error);
      return false;
    }
    auto it = instances_.find(instance_id);
    if (it == instances_.end()) return true;
    if (!api_.update_data) return true;
    WDataValue data{};
    data.struct_size = sizeof(data);
    data.kind = static_cast<uint32_t>(kind);
    data.valid = valid ? 1 : 0;
    data.value = value;
    data.sample_time_unix_ms = static_cast<uint64_t>(time_ms < 0 ? 0 : time_ms);
    data.unit_utf8 = unit.c_str();
    try {
      api_.update_data(it->second->instance, &data);
    } catch (...) {
      SendError("data", "exception", "plugin update_data threw an exception");
      return false;
    }
    return true;
  }

  bool Event(const dw::plugin::Reader& reader) {
    std::string instance_id;
    double type = 0;
    double button = 0;
    double x = 0;
    double y = 0;
    std::string error;
    if (!reader.String("instance", &instance_id, &error) ||
        !reader.Number("type", &type, &error) ||
        !reader.Number("button", &button, &error) ||
        !reader.Number("x", &x, &error) || !reader.Number("y", &y, &error)) {
      SendError("event", "bad-message", error);
      return false;
    }
    auto it = instances_.find(instance_id);
    if (it == instances_.end()) return true;
    if (!api_.on_event) return true;
    WEvent event{};
    event.struct_size = sizeof(event);
    event.type = static_cast<uint32_t>(type);
    event.button = static_cast<uint32_t>(button);
    event.x_dip = static_cast<float>(x);
    event.y_dip = static_cast<float>(y);
    try {
      api_.on_event(it->second->instance, &event);
    } catch (...) {
      SendError("event", "exception", "plugin on_event threw an exception");
      return false;
    }
    return true;
  }

  bool Configure(const dw::plugin::Reader& reader) {
    std::string instance_id;
    std::string settings;
    std::string error;
    if (!reader.String("instance", &instance_id, &error) ||
        !reader.String("settings", &settings, &error)) {
      SendError("configure", "bad-message", error);
      return false;
    }
    if (settings.size() > 64 * 1024) {
      SendError("configure", "bad-settings", "settings exceed 64 KiB");
      return false;
    }
    auto it = instances_.find(instance_id);
    if (it == instances_.end()) return true;
    if (!api_.configure) return true;
    try {
      api_.configure(it->second->instance, settings.c_str());
    } catch (...) {
      SendError("configure", "exception", "plugin configure threw an exception");
      return false;
    }
    return true;
  }

  bool Destroy(const dw::plugin::Reader& reader) {
    std::string instance_id;
    std::string error;
    if (!reader.String("instance", &instance_id, &error)) {
      SendError("destroy", "bad-message", error);
      return false;
    }
    auto it = instances_.find(instance_id);
    if (it == instances_.end()) return true;
    try {
      api_.destroy(it->second->instance);
    } catch (...) {
      SendError("destroy", "exception", "plugin destroy threw an exception");
      return false;
    }
    instances_.erase(it);
    dw::plugin::Writer writer;
    writer.Unsigned("session", session_)
        .String("instance", instance_id)
        .Boolean("ok", true)
        .String("action", "destroy");
    std::string send_error;
    Send(MessageType::kResult, writer.Finish(), &send_error);
    return true;
  }

  void DestroyAll() {
    for (auto& entry : instances_) {
      if (api_.destroy) {
        try {
          api_.destroy(entry.second->instance);
        } catch (...) {
        }
      }
    }
    instances_.clear();
  }

  void Shutdown() {
    DestroyAll();
    dw::plugin::Writer writer;
    writer.Unsigned("session", session_).Boolean("ok", true).String("action", "shutdown");
    std::string error;
    Send(MessageType::kResult, writer.Finish(), &error);
  }

  static WHostAPI MakeHostApi(InstanceState* state);

 private:
  const Options& options_;
  const WPluginAPI& api_;
  PipeConnection* pipe_;
  uint32_t session_;
  uint64_t sequence_ = 0;
  std::map<std::string, std::unique_ptr<InstanceState>> instances_;
};

WResult WIDGET_PLUGIN_CALL HostFillRect(void* ctx, const WRect* rect, const WColor* color) {
  if (!ctx || !rect || !color) return W_E_ARGUMENT;
  auto* state = static_cast<InstanceState*>(ctx);
  if (state->commands.size() >= kMaxCommands) return W_E_MEMORY;
  Command command;
  command.op = Op::kRect;
  command.x = rect->x;
  command.y = rect->y;
  command.width = rect->width;
  command.height = rect->height;
  command.color = {color->r, color->g, color->b, color->a};
  state->commands.push_back(std::move(command));
  return W_OK;
}

WResult WIDGET_PLUGIN_CALL HostRoundRect(void* ctx, const WRect* rect, float radius,
                                         const WColor* color) {
  if (!ctx || !rect || !color) return W_E_ARGUMENT;
  auto* state = static_cast<InstanceState*>(ctx);
  if (state->commands.size() >= kMaxCommands) return W_E_MEMORY;
  Command command;
  command.op = Op::kRoundRect;
  command.x = rect->x;
  command.y = rect->y;
  command.width = rect->width;
  command.height = rect->height;
  command.radius = radius;
  command.color = {color->r, color->g, color->b, color->a};
  state->commands.push_back(std::move(command));
  return W_OK;
}

WResult WIDGET_PLUGIN_CALL HostDrawText(void* ctx, const WRect* rect, const char* text,
                                       const WTextStyle* style) {
  if (!ctx || !rect || !text || !style) return W_E_ARGUMENT;
  if (style->struct_size < offsetof(WTextStyle, color) + sizeof(WColor)) return W_E_ABI;
  const size_t length = std::strlen(text);
  if (length > kMaxStringBytes || !dw::IsValidUtf8(text, length)) return W_E_ARGUMENT;
  if (!std::isfinite(style->font_size_dip) || style->font_size_dip < 1 ||
      style->font_size_dip > 512) {
    return W_E_ARGUMENT;
  }
  if (style->font_weight < 100 || style->font_weight > 900) return W_E_ARGUMENT;
  if (style->align < 0 || style->align > 2) return W_E_ARGUMENT;
  auto* state = static_cast<InstanceState*>(ctx);
  if (state->commands.size() >= kMaxCommands) return W_E_MEMORY;
  Command command;
  command.op = Op::kText;
  command.x = rect->x;
  command.y = rect->y;
  command.width = rect->width;
  command.height = rect->height;
  command.text = text;
  if (style->font_family_utf8) {
    if (std::strlen(style->font_family_utf8) > 128) return W_E_ARGUMENT;
    command.font_family = style->font_family_utf8;
  }
  command.font_size = style->font_size_dip;
  command.font_weight = style->font_weight;
  command.align = style->align == 1 ? "center" : (style->align == 2 ? "right" : "left");
  command.color = {style->color.r, style->color.g, style->color.b, style->color.a};
  state->commands.push_back(std::move(command));
  return W_OK;
}

WResult WIDGET_PLUGIN_CALL HostDrawImage(void* ctx, const WRect* rect,
                                         const char* relative_path, float opacity) {
  if (!ctx || !rect || !relative_path) return W_E_ARGUMENT;
  if (!std::isfinite(opacity) || opacity < 0 || opacity > 1) return W_E_ARGUMENT;
  const size_t length = std::strlen(relative_path);
  if (length > 240 || !dw::IsValidUtf8(relative_path, length)) return W_E_ARGUMENT;
  std::filesystem::path relative;
  std::string path_error;
  if (!dw::path::SafeRelativePath(relative_path, &relative, &path_error)) return W_E_ARGUMENT;
  auto* state = static_cast<InstanceState*>(ctx);
  if (state->commands.size() >= kMaxCommands) return W_E_MEMORY;
  Command command;
  command.op = Op::kImage;
  command.x = rect->x;
  command.y = rect->y;
  command.width = rect->width;
  command.height = rect->height;
  command.image = relative_path;
  command.opacity = opacity;
  state->commands.push_back(std::move(command));
  return W_OK;
}

WResult WIDGET_PLUGIN_CALL HostDrawLine(void* ctx, float x1, float y1, float x2, float y2,
                                        float width, const WColor* color) {
  if (!ctx || !color) return W_E_ARGUMENT;
  if (!std::isfinite(width) || width <= 0) return W_E_ARGUMENT;
  auto* state = static_cast<InstanceState*>(ctx);
  if (state->commands.size() >= kMaxCommands) return W_E_MEMORY;
  Command command;
  command.op = Op::kLine;
  command.x = x1;
  command.y = y1;
  command.center_x = x2;
  command.center_y = y2;
  command.line_width = width;
  command.color = {color->r, color->g, color->b, color->a};
  state->commands.push_back(std::move(command));
  return W_OK;
}

WResult WIDGET_PLUGIN_CALL HostDrawCircle(void* ctx, float cx, float cy, float radius,
                                         const WColor* color) {
  if (!ctx || !color) return W_E_ARGUMENT;
  if (!std::isfinite(radius) || radius <= 0) return W_E_ARGUMENT;
  auto* state = static_cast<InstanceState*>(ctx);
  if (state->commands.size() >= kMaxCommands) return W_E_MEMORY;
  Command command;
  command.op = Op::kCircle;
  command.center_x = cx;
  command.center_y = cy;
  command.radius = radius;
  command.color = {color->r, color->g, color->b, color->a};
  state->commands.push_back(std::move(command));
  return W_OK;
}

WResult WIDGET_PLUGIN_CALL HostSetClearColor(void* ctx, const WColor* color) {
  if (!ctx || !color) return W_E_ARGUMENT;
  auto* state = static_cast<InstanceState*>(ctx);
  state->clear = {color->r, color->g, color->b, color->a};
  return W_OK;
}

WHostAPI Worker::MakeHostApi(InstanceState* state) {
  WHostAPI api{};
  api.struct_size = sizeof(api);
  api.abi_major = WIDGET_PLUGIN_ABI_MAJOR;
  api.abi_minor = WIDGET_PLUGIN_ABI_MINOR;
  api.host_ctx = state;
  api.instance_generation = state->generation;
  api.fill_rect = HostFillRect;
  api.draw_round_rect = HostRoundRect;
  api.draw_text = HostDrawText;
  api.draw_image = HostDrawImage;
  api.draw_line = HostDrawLine;
  api.draw_circle = HostDrawCircle;
  api.set_clear_color = HostSetClearColor;
  return api;
}

bool SendSimpleMessage(PipeConnection* pipe, MessageType type, uint64_t sequence,
                       const std::string& payload, std::string* error) {
  return pipe->SendFrame(type, sequence, payload, 3000, error);
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
  const Options options = ParseOptions(argc, argv);
  if (!options.valid) {
    std::fwprintf(stderr,
                  L"usage: plugin_worker --pipe <name> --plugin <dll> --session <u32> "
                  L"--expected-id <id> [--sandboxed] [--log <path>]\n");
    return 2;
  }
  if (!options.log_path.empty()) {
    std::string log_error;
    dw::Logger::Get().Open(options.log_path, dw::LogLevel::kDebug, false, &log_error);
  }
  dw::LogInfo("worker.start",
              {{"plugin", dw::Utf16ToUtf8(options.plugin_path)},
               {"sandboxed", options.sandboxed ? "true" : "false"},
               {"session", std::to_string(options.session)}});

  dw::ipc::PipeConnection pipe;
  std::string error;
  if (!pipe.OpenClient(options.pipe_name, 10000, &error)) {
    dw::LogError("worker.pipe.connect_failed", {{"error", error}});
    return 2;
  }

  uint64_t sequence = 0;
  dw::plugin::Writer hello;
  hello.Unsigned("session", options.session)
      .String("version", "0.0.0")
      .Unsigned("pid", GetCurrentProcessId())
      .Unsigned("abi_major", WIDGET_PLUGIN_ABI_MAJOR)
      .Unsigned("abi_minor", WIDGET_PLUGIN_ABI_MINOR)
      .Boolean("sandboxed", options.sandboxed);
  if (!pipe.SendFrame(MessageType::kHello, ++sequence, hello.Finish(), 5000, &error)) {
    dw::LogError("worker.hello.send_failed", {{"error", error}});
    return 4;
  }
  dw::ipc::Header header;
  std::string payload;
  if (!pipe.ReceiveFrame(&header, &payload, 5000, &error) ||
      header.type != MessageType::kHelloAck) {
    dw::LogError("worker.hello.ack_failed", {{"error", error}});
    return 4;
  }
  {
    dw::plugin::Reader reader;
    uint32_t host_minor = 0;
    if (!reader.Parse(payload, &error) || !reader.CheckSession(options.session, &error) ||
        !reader.UInt32("host_minor", &host_minor, &error, true)) {
      dw::LogError("worker.hello.bad_ack", {{"error", error}});
      return 4;
    }
  }

  // The load happens only after the handshake, so a blocking DllMain is a
  // supervisor-visible startup timeout rather than an unexplained hang.
  HMODULE module = LoadLibraryExW(options.plugin_path.c_str(), nullptr,
                                  LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR |
                                      LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
  if (!module) {
    const std::string stage_error = "LoadLibrary failed: " + dw::Win32ErrorText(GetLastError());
    dw::plugin::Writer writer;
    writer.Unsigned("session", options.session).String("stage", "load")
        .String("code", "load-failed").String("message", stage_error);
    pipe.SendFrame(MessageType::kError, ++sequence, writer.Finish(), 3000, &error);
    dw::LogError("worker.load.failed", {{"error", stage_error}});
    return 3;
  }
  using GetPluginFn = WResult(WIDGET_PLUGIN_CALL*)(uint32_t, uint32_t, uint32_t, WPluginAPI*);
  auto get_plugin = reinterpret_cast<GetPluginFn>(
      GetProcAddress(module, WIDGET_PLUGIN_ENTRY_NAME));
  if (!get_plugin) {
    dw::plugin::Writer writer;
    writer.Unsigned("session", options.session).String("stage", "load")
        .String("code", "entry-missing").String("message", "widget_get_plugin export missing");
    pipe.SendFrame(MessageType::kError, ++sequence, writer.Finish(), 3000, &error);
    FreeLibrary(module);
    return 3;
  }
  WPluginAPI api{};
  api.struct_size = sizeof(api);
  const WResult abi_result = get_plugin(WIDGET_PLUGIN_ABI_MAJOR, WIDGET_PLUGIN_ABI_MINOR,
                                        sizeof(api), &api);
  bool abi_ok = abi_result == W_OK && api.struct_size >= offsetof(WPluginAPI, configure) + sizeof(void*) &&
                api.abi_major == WIDGET_PLUGIN_ABI_MAJOR && api.plugin_id && api.create &&
                api.destroy && api.render && api.resize;
  if (abi_ok) {
    const size_t id_length = std::strlen(api.plugin_id);
    abi_ok = id_length <= 128 && dw::IsValidUtf8(api.plugin_id, id_length) &&
             options.expected_id == api.plugin_id;
  }
  if (!abi_ok) {
    std::string reason = "plugin ABI validation failed (result " +
                         std::to_string(abi_result) + ", struct_size " +
                         std::to_string(api.struct_size) + ")";
    if (api.plugin_id && options.expected_id != api.plugin_id) {
      reason += ", plugin id mismatch";
    }
    dw::plugin::Writer writer;
    writer.Unsigned("session", options.session).String("stage", "load")
        .String("code", "abi-rejected").String("message", reason);
    pipe.SendFrame(MessageType::kError, ++sequence, writer.Finish(), 3000, &error);
    FreeLibrary(module);
    return 3;
  }

  dw::plugin::Writer ready;
  ready.Unsigned("session", options.session)
      .String("plugin_id", api.plugin_id)
      .Unsigned("abi_major", api.abi_major)
      .Unsigned("abi_minor", api.abi_minor)
      .String("entry", WIDGET_PLUGIN_ENTRY_NAME);
  if (!pipe.SendFrame(MessageType::kReady, ++sequence, ready.Finish(), 5000, &error)) {
    FreeLibrary(module);
    return 4;
  }

  Worker worker(options, api, &pipe, options.session, sequence);
  uint64_t last_sequence = 0;
  bool running = true;
  while (running) {
    if (!pipe.ReceiveFrame(&header, &payload, 30000, &error)) {
      dw::LogWarn("worker.read.failed", {{"error", error}});
      break;
    }
    if (header.sequence <= last_sequence) {
      dw::plugin::Writer writer;
      writer.Unsigned("session", options.session).String("stage", "protocol")
          .String("code", "sequence").String("message", "sequence is not increasing");
      pipe.SendFrame(MessageType::kError, worker.NextSequence(), writer.Finish(), 3000, &error);
      continue;
    }
    last_sequence = header.sequence;
    dw::plugin::Reader reader;
    if (!reader.Parse(payload, &error) || !reader.CheckSession(options.session, &error)) {
      dw::plugin::Writer writer;
      writer.Unsigned("session", options.session).String("stage", "protocol")
          .String("code", "bad-payload").String("message", error);
      pipe.SendFrame(MessageType::kError, worker.NextSequence(), writer.Finish(), 3000, &error);
      continue;
    }
    bool ok = true;
    switch (header.type) {
      case MessageType::kCreate: ok = worker.Create(reader); break;
      case MessageType::kRender: ok = worker.Render(reader); break;
      case MessageType::kResize: ok = worker.Resize(reader); break;
      case MessageType::kUpdateData: ok = worker.UpdateData(reader); break;
      case MessageType::kEvent: ok = worker.Event(reader); break;
      case MessageType::kConfigure: ok = worker.Configure(reader); break;
      case MessageType::kDestroy: ok = worker.Destroy(reader); break;
      case MessageType::kPing: {
        dw::plugin::Writer writer;
        writer.Unsigned("session", options.session).Unsigned("time_ms", dw::NowUnixMs());
        pipe.SendFrame(MessageType::kPong, worker.NextSequence(), writer.Finish(), 3000, &error);
        break;
      }
      case MessageType::kHeartbeat: break;
      case MessageType::kShutdown:
        worker.Shutdown();
        running = false;
        break;
      default:
        worker.SendError("protocol", "unknown-type", "unexpected message type");
        break;
    }
    if (!ok) {
      dw::LogWarn("worker.command.failed", {{"type", dw::ipc::MessageTypeName(header.type)}});
    }
  }
  worker.DestroyAll();
  pipe.Close();
  FreeLibrary(module);
  dw::LogInfo("worker.exit");
  return 0;
}
