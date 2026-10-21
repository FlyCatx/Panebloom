#define WIDGET_PLUGIN_BUILD
#include "widget_plugin.h"
#include <stdlib.h>
#include <string.h>
#include <math.h>
struct WInstance { WHostAPI host; };
static WResult W_CALL create(const WHostAPI *h,const WCreateInfo *info,WInstance **out) {
    if (!out) return W_E_ARGUMENT;
    *out=NULL;
    if (!h || h->struct_size<sizeof(*h) || h->abi_major!=W_ABI_MAJOR || !h->fill_rect ||
        !info || info->struct_size<sizeof(*info)) return W_E_ABI;
    WInstance *p=(WInstance *)calloc(1,sizeof(*p));
    if (!p) return W_E_MEMORY;
    p->host=*h; *out=p;
    return W_OK;
}
static void W_CALL destroy(WInstance *p) { free(p); }
static WResult W_CALL render(WInstance *p,const WFrame *f) {
    if (!p || !f || f->struct_size<sizeof(*f) ||
        !isfinite(f->width_dip) || !isfinite(f->height_dip) ||
        f->width_dip<=32 || f->height_dip<=32) return W_E_ARGUMENT;
    WRect r={16,16,f->width_dip-32,f->height_dip-32};
    WColor c={0.2f,0.6f,1.0f,0.5f};
    return p->host.fill_rect(p->host.host_ctx,&r,&c);
}
static WResult W_CALL resize(WInstance *p,float w,float h,float dpi) {
    return p && isfinite(w) && isfinite(h) && isfinite(dpi) && w>32 && h>32 && dpi>0
        ? W_OK:W_E_ARGUMENT;
}
WResult W_CALL widget_get_plugin(uint32_t major,uint32_t minor,uint32_t cap,WPluginAPI *out) {
    (void)minor;
    if (major!=W_ABI_MAJOR) return W_E_ABI;
    if (!out || cap<sizeof(*out)) return W_E_ARGUMENT;
    WPluginAPI api={sizeof(api),W_ABI_MAJOR,W_ABI_MINOR,0,
                   "org.example.rectangle",create,destroy,render,resize};
    memcpy(out,&api,sizeof(api));
    return W_OK;
}
