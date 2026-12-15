#ifndef PSP2I_PLUGINS_WASM_H
#define PSP2I_PLUGINS_WASM_H

#include "psp2i_plugin.h"

#ifdef __cplusplus
extern "C" {
#endif

int  plugins_wasm_init(const char *path, const psp2i_api *api, psp2i_plugin_info *info, void **handle);
void plugins_wasm_free(void *handle);
int  plugins_wasm_busy(void *handle);

#ifdef __cplusplus
}
#endif
#endif
