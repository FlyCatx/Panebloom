#ifndef WIDGET_PLUGIN_BUILD
#define WIDGET_PLUGIN_BUILD
#endif
#include "desktop_widget/plugin/widget_plugin.h"

#include <cmath>
#include <cstring>
#include <memory>
#include <string>

namespace {

struct Instance {
  WHostAPI host{};
  float width = 240;
  float height = 120;
  float dpi = 96;
  std::string label = "C++ plugin";
};

WResult Render(Instance& instance) {
  const float width = instance.width;
  const float height = instance.height;
  if (!std::isfinite(width) || !std::isfinite(height) || width < 32 || height < 32) {
    return W_E_ARGUMENT;
  }
  const WColor panel{0.10f, 0.07f, 0.18f, 0.90f};
  const WColor accent{0.85f, 0.45f, 1.0f, 1.0f};
  const WColor text{1.0f, 0.97f, 1.0f, 1.0f};
  const WRect outer{0, 0, width, height};
  if (instance.host.draw_round_rect(instance.host.host_ctx, &outer, 14, &panel) != W_OK) {
    return W_E_STATE;
  }
  const WRect line{16, height - 22, width - 32, 3};
  if (instance.host.draw_line(instance.host.host_ctx, line.x, line.y, line.x + line.width,
                              line.y, line.height, &accent) != W_OK) {
    return W_E_STATE;
  }
  WTextStyle style{};
  style.struct_size = sizeof(style);
  style.font_family_utf8 = "Segoe UI";
  style.font_size_dip = 18.0f;
  style.font_weight = 500;
  style.align = W_TEXT_ALIGN_CENTER;
  style.color = text;
  const WRect label{12, 12, width - 24, height - 44};
  if (instance.host.draw_text(instance.host.host_ctx, &label, instance.label.c_str(), &style) !=
      W_OK) {
    return W_E_STATE;
  }
  if (instance.host.draw_circle) {
    const WColor dot{0.85f, 0.45f, 1.0f, 0.9f};
    if (instance.host.draw_circle(instance.host.host_ctx, width - 24, 24, 5, &dot) != W_OK) {
      return W_E_STATE;
    }
  }
  return W_OK;
}

}  // namespace

extern "C" {

static WResult WIDGET_PLUGIN_CALL CppCreate(const WHostAPI* host, const WCreateInfo* info,
                                            WInstance** out_instance) {
  try {
    if (!out_instance) return W_E_ARGUMENT;
    *out_instance = nullptr;
    if (!host || host->struct_size < sizeof(*host) ||
        host->abi_major != WIDGET_PLUGIN_ABI_MAJOR || !host->fill_rect ||
        !host->draw_round_rect || !host->draw_text) {
      return W_E_ABI;
    }
    if (!info || info->struct_size < sizeof(*info) || info->width_dip < 1 ||
        info->height_dip < 1 || !std::isfinite(info->dpi) || info->dpi <= 0) {
      return W_E_ARGUMENT;
    }
    auto instance = std::make_unique<Instance>();
    instance->host = *host;
    instance->width = info->width_dip;
    instance->height = info->height_dip;
    instance->dpi = info->dpi;
    *out_instance = reinterpret_cast<WInstance*>(instance.release());
    return W_OK;
  } catch (...) {
    return W_E_INTERNAL;
  }
}

static void WIDGET_PLUGIN_CALL CppDestroy(WInstance* instance) {
  try {
    delete reinterpret_cast<Instance*>(instance);
  } catch (...) {
  }
}

static WResult WIDGET_PLUGIN_CALL CppRender(WInstance* instance, const WFrame* frame) {
  try {
    if (!instance || !frame || frame->struct_size < sizeof(*frame)) return W_E_ARGUMENT;
    return Render(*reinterpret_cast<Instance*>(instance));
  } catch (...) {
    return W_E_INTERNAL;
  }
}

static WResult WIDGET_PLUGIN_CALL CppResize(WInstance* instance, float width, float height,
                                            float dpi) {
  try {
    if (!instance || !std::isfinite(width) || !std::isfinite(height) || !std::isfinite(dpi) ||
        width < 1 || height < 1 || dpi <= 0) {
      return W_E_ARGUMENT;
    }
    auto* value = reinterpret_cast<Instance*>(instance);
    value->width = width;
    value->height = height;
    value->dpi = dpi;
    return W_OK;
  } catch (...) {
    return W_E_INTERNAL;
  }
}

static WResult WIDGET_PLUGIN_CALL CppConfigure(WInstance* instance, const char* settings_json) {
  try {
    if (!instance || !settings_json) return W_E_ARGUMENT;
    auto* value = reinterpret_cast<Instance*>(instance);
    if (std::strlen(settings_json) > 65536) return W_E_ARGUMENT;
    value->label = "C++ plugin";
    return W_OK;
  } catch (...) {
    return W_E_INTERNAL;
  }
}

WResult WIDGET_PLUGIN_CALL widget_get_plugin(uint32_t abi_major, uint32_t host_minor,
                                             uint32_t capacity, WPluginAPI* out_api) {
  try {
    (void)host_minor;
    if (abi_major != WIDGET_PLUGIN_ABI_MAJOR) return W_E_ABI;
    if (!out_api || capacity < sizeof(WPluginAPI)) return W_E_ARGUMENT;
    WPluginAPI api{};
    api.struct_size = sizeof(api);
    api.abi_major = WIDGET_PLUGIN_ABI_MAJOR;
    api.abi_minor = WIDGET_PLUGIN_ABI_MINOR;
    api.plugin_id = "org.example.cpp";
    api.create = CppCreate;
    api.destroy = CppDestroy;
    api.render = CppRender;
    api.resize = CppResize;
    api.update_data = nullptr;
    api.on_event = nullptr;
    api.configure = CppConfigure;
    *out_api = api;
    return W_OK;
  } catch (...) {
    return W_E_INTERNAL;
  }
}

}  // extern "C"
