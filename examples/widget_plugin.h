#ifndef WIDGET_PLUGIN_H
#define WIDGET_PLUGIN_H
#include <stdint.h>
#include <stddef.h>
#define W_CALL __cdecl
#define W_ABI_MAJOR 1u
#define W_ABI_MINOR 0u
typedef int32_t WResult;
#define W_OK ((WResult)0)
#define W_E_ABI ((WResult)-1)
#define W_E_ARGUMENT ((WResult)-2)
#define W_E_MEMORY ((WResult)-3)
typedef struct WInstance WInstance;
typedef struct WRect { float x,y,width,height; } WRect;
typedef struct WColor { float r,g,b,a; } WColor;
typedef struct WFrame {
    uint32_t struct_size, reserved;
    uint64_t sequence;
    float width_dip,height_dip;
} WFrame;
typedef struct WHostAPI {
    uint32_t struct_size, abi_major, abi_minor, reserved;
    void *host_ctx;
    /* Copies values into worker-owned scene commands; no COM pointers here. */
    WResult (W_CALL *fill_rect)(void *,const WRect *,const WColor *);
} WHostAPI;
typedef struct WCreateInfo {
    uint32_t struct_size, reserved;
    float width_dip,height_dip;
} WCreateInfo;
typedef struct WPluginAPI {
    uint32_t struct_size, abi_major, abi_minor, reserved;
    const char *plugin_id; /* static UTF-8, borrowed until DLL unload */
    WResult (W_CALL *create)(const WHostAPI *,const WCreateInfo *,WInstance **);
    void (W_CALL *destroy)(WInstance *);
    WResult (W_CALL *render)(WInstance *,const WFrame *);
    WResult (W_CALL *resize)(WInstance *,float width_dip,float height_dip,float dpi);
} WPluginAPI;
typedef WResult (W_CALL *WGetPlugin)(uint32_t,uint32_t,uint32_t,WPluginAPI *);
#ifdef __cplusplus
extern "C" {
#endif
#ifdef WIDGET_PLUGIN_BUILD
__declspec(dllexport)
#endif
WResult W_CALL widget_get_plugin(uint32_t major,uint32_t host_minor,
                                uint32_t capacity,WPluginAPI *out);
#ifdef __cplusplus
}
static_assert(sizeof(WPluginAPI)==56,"Windows x64 default alignment required");
#else
_Static_assert(sizeof(WPluginAPI)==56,"Windows x64 default alignment required");
#endif
#endif
