#ifndef WIDGET_PLUGIN_BUILD
#define WIDGET_PLUGIN_BUILD
#endif
#include "desktop_widget/plugin/widget_plugin.h"

WResult WIDGET_PLUGIN_CALL widget_get_plugin(uint32_t abi_major, uint32_t host_minor,
                                             uint32_t capacity, WPluginAPI* out_api) {
  (void)abi_major;
  (void)host_minor;
  (void)capacity;
  (void)out_api;
  return W_E_ABI;
}
