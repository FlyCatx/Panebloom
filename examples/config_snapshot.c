/* Example of parse -> validate -> copy -> free JSON tree.
   This intentionally validates ONLY {"width_dip":...,"height_dip":...}.
   DeepSeek must implement the actual schemas and nested production config. */
#include "cJSON.h"
#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
typedef struct SizeConfig { float width_dip,height_dip; } SizeConfig;
int config_size_example(const char *text,size_t bytes,SizeConfig *out,char *error,size_t cap) {
    if (!text || !out || !error || !cap) return 0;
    if (!bytes || bytes>65536 || memchr(text,0,bytes)) {
        snprintf(error,cap,"/: invalid size or embedded NUL"); return 0;
    }
    const char *end=NULL;
    cJSON *root=cJSON_ParseWithLengthOpts(text,bytes,&end,0);
    if (!cJSON_IsObject(root)) {
        cJSON_Delete(root); snprintf(error,cap,"/: expected object"); return 0;
    }
    while(end<text+bytes && (*end==' '||*end=='\t'||*end=='\r'||*end=='\n')) ++end;
    int valid=end==text+bytes;
    for (const cJSON *a=root->child;a;a=a->next) {
        if (strcmp(a->string,"width_dip") && strcmp(a->string,"height_dip")) valid=0;
        for (const cJSON *b=a->next;b;b=b->next)
            if (!strcmp(a->string,b->string)) valid=0;
    }
    const cJSON *w=cJSON_GetObjectItemCaseSensitive(root,"width_dip");
    const cJSON *h=cJSON_GetObjectItemCaseSensitive(root,"height_dip");
    if (!cJSON_IsNumber(w)||!cJSON_IsNumber(h)||!isfinite(w->valuedouble)||
        !isfinite(h->valuedouble)||w->valuedouble<64||w->valuedouble>2048||
        h->valuedouble<64||h->valuedouble>2048) valid=0;
    if (valid) {
        SizeConfig candidate={(float)w->valuedouble,(float)h->valuedouble};
        *out=candidate;
        error[0]=0;
    } else snprintf(error,cap,"/: expected unique width_dip/height_dip in [64,2048]");
    cJSON_Delete(root);
    return valid;
}
