#ifndef WIDGET_PLUGIN_BUILD
#define WIDGET_PLUGIN_BUILD
#endif
#include "desktop_widget/plugin/widget_plugin.h"

#include <stdlib.h>

struct WInstance {
  WHostAPI host;
};

static WResult WIDGET_PLUGIN_CALL create(const WHostAPI* host, const WCreateInfo* info,
                                         WInstance** out) {
  if (!host || !out || !info) return W_E_ARGUMENT;
  *out = (WInstance*)calloc(1, sizeof(WInstance));
  if (!*out) return W_E_MEMORY;
  (*out)->host = *host;
  return W_OK;
}
static void WIDGET_PLUGIN_CALL destroy(WInstance* instance) { free(instance); }
static WResult WIDGET_PLUGIN_CALL render(WInstance* instance, const WFrame* frame) {
  if (!instance || !frame) return W_E_ARGUMENT;
  const WColor color = {0.2f, 0.8f, 0.3f, 1.0f};
  for (int i = 0; i < 4096; ++i) {
    WRect rect = {(float)(i % 64) * 3.0f, (float)(i / 64) * 3.0f, 2, 2};
    if (instance->host.fill_rect(instance->host.host_ctx, &rect, &color) != W_OK) {
      return W_E_MEMORY;
    }
  }
  return W_OK;
}
static WResult WIDGET_PLUGIN_CALL resize(WInstance* instance, float w, float h, float dpi) {
  (void)instance;
  return (w > 0 && h > 0 && dpi > 0) ? W_OK : W_E_ARGUMENT;
}

WResult WIDGET_PLUGIN_CALL widget_get_plugin(uint32_t major, uint32_t minor, uint32_t capacity,
                                             WPluginAPI* out) {
  (void)minor;
  if (major != WIDGET_PLUGIN_ABI_MAJOR) return W_E_ABI;
  if (!out || capacity < sizeof(WPluginAPI)) return W_E_ARGUMENT;
  WPluginAPI api = {0};
  api.struct_size = sizeof(api);
  api.abi_major = WIDGET_PLUGIN_ABI_MAJOR;
  api.abi_minor = WIDGET_PLUGIN_ABI_MINOR;
  api.plugin_id = "org.test.flood";
  api.create = create;
  api.destroy = destroy;
  api.render = render;
  api.resize = resize;
  *out = api;
  return W_OK;
}
