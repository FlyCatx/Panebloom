#ifndef WIDGET_PLUGIN_BUILD
#define WIDGET_PLUGIN_BUILD
#endif
#include "desktop_widget/plugin/widget_plugin.h"

#include <math.h>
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
  (void)frame;
  if (!instance) return W_E_ARGUMENT;
  for (int i = 0; i < 5000; ++i) {
    WRect rect = {(float)i, NAN, 10, 10};
    WColor color = {1, 1, 1, 1};
    instance->host.fill_rect(instance->host.host_ctx, &rect, &color);
  }
  const WRect huge = {0, 0, 1e30f, 1e30f};
  const WColor color = {2, -1, 0, 1};
  instance->host.fill_rect(instance->host.host_ctx, &huge, &color);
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
  api.plugin_id = "org.test.badscene";
  api.create = create;
  api.destroy = destroy;
  api.render = render;
  api.resize = resize;
  *out = api;
  return W_OK;
}
