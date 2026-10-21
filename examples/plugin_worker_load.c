/* Fragment for use INSIDE plugin_worker.exe only. Never link/call this in the
   main widget UI process for community DLLs. Not a process sandbox or IPC. */
#include "widget_plugin.h"
#include <windows.h>
#include <string.h>
typedef struct LoadedPlugin {
    HMODULE module;
    WPluginAPI api;
} LoadedPlugin;
/* SetDefaultDllDirectories policy belongs to the worker startup, before load.
   Caller must verify the canonical package path and architecture first.
   DllMain executes before this function can check plugin ABI. */
WResult worker_load_example(const wchar_t *absolute_path,LoadedPlugin *out) {
    if (!absolute_path || !out) return W_E_ARGUMENT;
    memset(out,0,sizeof(*out));
    HMODULE module=LoadLibraryExW(absolute_path,NULL,
        LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!module) return W_E_ARGUMENT;
    FARPROC symbol=GetProcAddress(module,"widget_get_plugin");
    WGetPlugin get=NULL;
    _Static_assert(sizeof(get)==sizeof(symbol),"Windows function pointer representation");
    memcpy(&get,&symbol,sizeof(get));
    if (!get || get(W_ABI_MAJOR,W_ABI_MINOR,sizeof(out->api),&out->api)!=W_OK ||
        out->api.struct_size<sizeof(out->api) || out->api.abi_major!=W_ABI_MAJOR ||
        !out->api.create || !out->api.destroy || !out->api.render || !out->api.resize) {
        FreeLibrary(module);
        memset(out,0,sizeof(*out));
        return W_E_ABI;
    }
    out->module=module;
    return W_OK;
}
/* Only call after destroying instances, cancelling callbacks and joining
   plugin-owned work. If a worker is hung, the supervisor ends the process. */
void worker_unload_example(LoadedPlugin *p) {
    if (p && p->module) { FreeLibrary(p->module); memset(p,0,sizeof(*p)); }
}
