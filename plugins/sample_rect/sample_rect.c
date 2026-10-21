#ifndef WIDGET_PLUGIN_BUILD
#define WIDGET_PLUGIN_BUILD
#endif
#include "desktop_widget/plugin/widget_plugin.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

struct WInstance {
  WHostAPI host;
  float width;
  float height;
  float dpi;
};

static WResult WIDGET_PLUGIN_CALL sample_create(const WHostAPI* host,
                                                const WCreateInfo* info,
                                                WInstance** out_instance) {
  if (!out_instance) return W_E_ARGUMENT;
  *out_instance = NULL;
  if (!host || host->struct_size < sizeof(*host) || host->abi_major != WIDGET_PLUGIN_ABI_MAJOR ||
      !host->fill_rect || !host->draw_round_rect || !host->draw_text) {
    return W_E_ABI;
  }
  if (!info || info->struct_size < sizeof(*info) || info->width_dip < 1 ||
      info->height_dip < 1 || !isfinite(info->dpi) || info->dpi <= 0) {
    return W_E_ARGUMENT;
  }
  WInstance* instance = (WInstance*)calloc(1, sizeof(*instance));
  if (!instance) return W_E_MEMORY;
  instance->host = *host;
  instance->width = info->width_dip;
  instance->height = info->height_dip;
  instance->dpi = info->dpi;
  *out_instance = instance;
  return W_OK;
}

static void WIDGET_PLUGIN_CALL sample_destroy(WInstance* instance) { free(instance); }

static WResult WIDGET_PLUGIN_CALL sample_render(WInstance* instance, const WFrame* frame) {
  if (!instance || !frame || frame->struct_size < sizeof(*frame)) return W_E_ARGUMENT;
  const float width = frame->width_dip;
  const float height = frame->height_dip;
  if (!isfinite(width) || !isfinite(height) || width < 32 || height < 32) return W_E_ARGUMENT;
  const WColor panel = {0.08f, 0.12f, 0.20f, 0.88f};
  const WColor accent = {0.30f, 0.64f, 1.0f, 1.0f};
  const WColor text = {0.95f, 0.97f, 1.0f, 1.0f};
  WRect outer = {0, 0, width, height};
  if (instance->host.draw_round_rect(instance->host.host_ctx, &outer, 12, &panel) != W_OK) {
    return W_E_STATE;
  }
  WRect stripe = {12, 14, 6, height - 28};
  if (instance->host.fill_rect(instance->host.host_ctx, &stripe, &accent) != W_OK) {
    return W_E_STATE;
  }
  const char* label = "C plugin";
  WTextStyle style;
  memset(&style, 0, sizeof(style));
  style.struct_size = sizeof(style);
  style.font_family_utf8 = "Segoe UI";
  style.font_size_dip = 16.0f;
  style.font_weight = 600;
  style.align = W_TEXT_ALIGN_LEFT;
  style.color = text;
  WRect label_rect = {30, height * 0.5f - 18, width - 42, 36};
  if (instance->host.draw_text(instance->host.host_ctx, &label_rect, label, &style) != W_OK) {
    return W_E_STATE;
  }
  if (instance->host.draw_circle) {
    const WColor dot = {0.30f, 0.90f, 0.55f, 1.0f};
    if (instance->host.draw_circle(instance->host.host_ctx, width - 22, 22, 4, &dot) != W_OK) {
      return W_E_STATE;
    }
  }
  return W_OK;
}

static WResult WIDGET_PLUGIN_CALL sample_resize(WInstance* instance, float width, float height,
                                                float dpi) {
  if (!instance || !isfinite(width) || !isfinite(height) || !isfinite(dpi) || width < 1 ||
      height < 1 || dpi <= 0) {
    return W_E_ARGUMENT;
  }
  instance->width = width;
  instance->height = height;
  instance->dpi = dpi;
  return W_OK;
}

WResult WIDGET_PLUGIN_CALL widget_get_plugin(uint32_t abi_major, uint32_t host_minor,
                                             uint32_t capacity, WPluginAPI* out_api) {
  (void)host_minor;
  if (abi_major != WIDGET_PLUGIN_ABI_MAJOR) return W_E_ABI;
  if (!out_api || capacity < sizeof(WPluginAPI)) return W_E_ARGUMENT;
  WPluginAPI api;
  memset(&api, 0, sizeof(api));
  api.struct_size = sizeof(api);
  api.abi_major = WIDGET_PLUGIN_ABI_MAJOR;
  api.abi_minor = WIDGET_PLUGIN_ABI_MINOR;
  api.plugin_id = "org.example.rect";
  api.create = sample_create;
  api.destroy = sample_destroy;
  api.render = sample_render;
  api.resize = sample_resize;
  api.update_data = NULL;
  api.on_event = NULL;
  api.configure = NULL;
  *out_api = api;
  return W_OK;
}
