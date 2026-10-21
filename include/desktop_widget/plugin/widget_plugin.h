#ifndef DESKTOP_WIDGET_PLUGIN_ABI_H
#define DESKTOP_WIDGET_PLUGIN_ABI_H

/*
 * Desktop Widget native plugin ABI, version 1.0.
 *
 * Rules for plugin authors:
 *  - Only x64 Windows, default structure alignment. Never use #pragma pack(1).
 *  - struct_size is the byte size of the caller's structure. Always check it
 *    before reading fields; minor versions only append fields.
 *  - Strings are UTF-8, NUL-terminated, borrowed for the duration of the call
 *    unless stated otherwise. The host owns host-provided memory; the plugin
 *    owns memory it allocates and returns only through its own destroy path.
 *  - Never pass C++ objects, STL containers, exceptions or COM interfaces.
 *  - All callbacks for one instance are serialized in the worker; do not call
 *    back into the host from another thread.
 *  - The worker process, not the host, loads this DLL. DllMain must not block.
 */

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define WIDGET_PLUGIN_ABI_MAJOR 1u
#define WIDGET_PLUGIN_ABI_MINOR 0u
#define WIDGET_PLUGIN_ENTRY_NAME "widget_get_plugin"
#define WIDGET_PLUGIN_CALL __cdecl

typedef int32_t WResult;
#define W_OK ((WResult)0)
#define W_E_ABI ((WResult)-1)
#define W_E_ARGUMENT ((WResult)-2)
#define W_E_MEMORY ((WResult)-3)
#define W_E_STATE ((WResult)-4)
#define W_E_UNSUPPORTED ((WResult)-5)
#define W_E_INTERNAL ((WResult)-6)

typedef struct WInstance WInstance;

typedef struct WRect {
  float x;
  float y;
  float width;
  float height;
} WRect;

/* Non-premultiplied RGBA in the range 0..1. */
typedef struct WColor {
  float r;
  float g;
  float b;
  float a;
} WColor;

typedef enum WTextAlign {
  W_TEXT_ALIGN_LEFT = 0,
  W_TEXT_ALIGN_CENTER = 1,
  W_TEXT_ALIGN_RIGHT = 2
} WTextAlign;

typedef struct WTextStyle {
  uint32_t struct_size;
  uint32_t reserved;
  const char* font_family_utf8; /* borrowed for the call; may be NULL */
  float font_size_dip;
  int32_t font_weight;
  int32_t align; /* WTextAlign */
  WColor color;
} WTextStyle;

/*
 * Callbacks used by a plugin to append draw commands to the scene that the
 * worker will serialize back to the host. Coordinates are DIP. The host
 * re-validates every command. Return W_E_ARGUMENT for rejected input.
 */
typedef struct WHostAPI {
  uint32_t struct_size;
  uint32_t abi_major;
  uint32_t abi_minor;
  uint32_t reserved;
  void* host_ctx;
  uint64_t instance_generation;
  WResult(WIDGET_PLUGIN_CALL* fill_rect)(void* host_ctx, const WRect* rect,
                                         const WColor* color);
  WResult(WIDGET_PLUGIN_CALL* draw_round_rect)(void* host_ctx, const WRect* rect,
                                               float radius, const WColor* color);
  WResult(WIDGET_PLUGIN_CALL* draw_text)(void* host_ctx, const WRect* rect,
                                         const char* utf8_text, const WTextStyle* style);
  WResult(WIDGET_PLUGIN_CALL* draw_image)(void* host_ctx, const WRect* rect,
                                          const char* relative_utf8_path, float opacity);
  WResult(WIDGET_PLUGIN_CALL* draw_line)(void* host_ctx, float x1, float y1, float x2,
                                         float y2, float width_dip, const WColor* color);
  WResult(WIDGET_PLUGIN_CALL* draw_circle)(void* host_ctx, float center_x_dip,
                                           float center_y_dip, float radius_dip,
                                           const WColor* color);
  WResult(WIDGET_PLUGIN_CALL* set_clear_color)(void* host_ctx, const WColor* color);
} WHostAPI;

typedef struct WCreateInfo {
  uint32_t struct_size;
  uint32_t reserved;
  float width_dip;
  float height_dip;
  float dpi;
  const char* instance_id_utf8;   /* borrowed for the call */
  const char* settings_json_utf8; /* borrowed for the call; never NULL */
} WCreateInfo;

typedef struct WFrame {
  uint32_t struct_size;
  uint32_t reserved;
  uint64_t sequence;
  float width_dip;
  float height_dip;
  float dpi;
} WFrame;

typedef enum WDataKind {
  W_DATA_NONE = 0,
  W_DATA_CPU_USAGE = 1,
  W_DATA_MEMORY_USAGE = 2,
  W_DATA_MEMORY_USED = 3,
  W_DATA_NET_RX_RATE = 4,
  W_DATA_NET_TX_RATE = 5,
  W_DATA_BATTERY_PERCENT = 6,
  W_DATA_PROCESS_COUNT = 7,
  W_DATA_UPTIME_SECONDS = 8
} WDataKind;

typedef struct WDataValue {
  uint32_t struct_size;
  uint32_t kind;  /* WDataKind */
  uint32_t valid; /* 1 when value/unit are meaningful */
  uint32_t reserved;
  double value;
  uint64_t sample_time_unix_ms;
  const char* unit_utf8; /* borrowed for the call */
} WDataValue;

typedef enum WEventType {
  W_EVENT_NONE = 0,
  W_EVENT_POINTER_DOWN = 1,
  W_EVENT_POINTER_UP = 2,
  W_EVENT_POINTER_MOVE = 3,
  W_EVENT_KEY_DOWN = 4,
  W_EVENT_WHEEL = 5,
  W_EVENT_ACTION = 6
} WEventType;

typedef struct WEvent {
  uint32_t struct_size;
  uint32_t type; /* WEventType */
  uint32_t reserved;
  uint32_t button;
  float x_dip;
  float y_dip;
} WEvent;

/*
 * Host-provided callback table for one plugin DLL. All fields through
 * `resize` are required in ABI 1.0. Appended fields are optional for the
 * plugin (the host accepts a table whose struct_size ends at any known
 * boundary), but every field the plugin does publish must be non-NULL.
 */
typedef struct WPluginAPI {
  uint32_t struct_size;
  uint32_t abi_major;
  uint32_t abi_minor;
  uint32_t reserved;
  const char* plugin_id; /* static UTF-8 string, valid until DLL unload */
  WResult(WIDGET_PLUGIN_CALL* create)(const WHostAPI* host, const WCreateInfo* info,
                                     WInstance** out_instance);
  void(WIDGET_PLUGIN_CALL* destroy)(WInstance* instance);
  WResult(WIDGET_PLUGIN_CALL* render)(WInstance* instance, const WFrame* frame);
  WResult(WIDGET_PLUGIN_CALL* resize)(WInstance* instance, float width_dip, float height_dip,
                                      float dpi);
  WResult(WIDGET_PLUGIN_CALL* update_data)(WInstance* instance, const WDataValue* value);
  WResult(WIDGET_PLUGIN_CALL* on_event)(WInstance* instance, const WEvent* event);
  WResult(WIDGET_PLUGIN_CALL* configure)(WInstance* instance, const char* settings_json_utf8);
} WPluginAPI;

typedef WResult(WIDGET_PLUGIN_CALL* WGetPlugin)(uint32_t abi_major, uint32_t host_minor,
                                               uint32_t capacity, WPluginAPI* out_api);

#ifdef WIDGET_PLUGIN_BUILD
__declspec(dllexport)
#endif
WResult WIDGET_PLUGIN_CALL widget_get_plugin(uint32_t abi_major, uint32_t host_minor,
                                             uint32_t capacity, WPluginAPI* out_api);

#ifdef __cplusplus
} /* extern "C" */

static_assert(sizeof(WRect) == 16, "WRect layout");
static_assert(sizeof(WColor) == 16, "WColor layout");
static_assert(sizeof(WTextStyle) == 48, "WTextStyle layout");
static_assert(sizeof(WHostAPI) == 88, "WHostAPI layout");
static_assert(sizeof(WCreateInfo) == 40, "WCreateInfo layout");
static_assert(sizeof(WFrame) == 32, "WFrame layout");
static_assert(sizeof(WDataValue) == 40, "WDataValue layout");
static_assert(sizeof(WEvent) == 24, "WEvent layout");
static_assert(sizeof(WPluginAPI) == 80, "WPluginAPI layout");
static_assert(offsetof(WPluginAPI, create) == 24, "WPluginAPI::create offset");
static_assert(offsetof(WPluginAPI, configure) == 72, "WPluginAPI::configure offset");
#else
_Static_assert(sizeof(WRect) == 16, "WRect layout");
_Static_assert(sizeof(WColor) == 16, "WColor layout");
_Static_assert(sizeof(WTextStyle) == 48, "WTextStyle layout");
_Static_assert(sizeof(WHostAPI) == 88, "WHostAPI layout");
_Static_assert(sizeof(WCreateInfo) == 40, "WCreateInfo layout");
_Static_assert(sizeof(WFrame) == 32, "WFrame layout");
_Static_assert(sizeof(WDataValue) == 40, "WDataValue layout");
_Static_assert(sizeof(WEvent) == 24, "WEvent layout");
_Static_assert(sizeof(WPluginAPI) == 80, "WPluginAPI layout");
_Static_assert(offsetof(WPluginAPI, create) == 24, "WPluginAPI::create offset");
_Static_assert(offsetof(WPluginAPI, configure) == 72, "WPluginAPI::configure offset");
#endif

#endif /* DESKTOP_WIDGET_PLUGIN_ABI_H */
