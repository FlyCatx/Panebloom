#ifndef WIDGET_PLUGIN_BUILD
#define WIDGET_PLUGIN_BUILD
#endif
#include "desktop_widget/plugin/widget_plugin.h"

#include <string.h>

WResult WIDGET_PLUGIN_CALL widget_get_plugin(uint32_t major, uint32_t minor, uint32_t capacity,
                                             WPluginAPI* out) {
  (void)major;
  (void)minor;
  if (!out || capacity < sizeof(WPluginAPI)) return W_E_ARGUMENT;
  memset(out, 0, sizeof(*out));
  out->struct_size = 8;  // deliberately too small: the host must reject it
  return W_OK;
}
