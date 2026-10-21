#include "widget_plugin.h"
static_assert(offsetof(WPluginAPI,render)==40,"x64 ABI offset");
static_assert(sizeof(WHostAPI)==32,"x64 host ABI size");
