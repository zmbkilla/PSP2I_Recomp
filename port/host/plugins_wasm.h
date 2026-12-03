#ifndef PSP2I_PLUGINS_WASM_H
#define PSP2I_PLUGINS_WASM_H
/* plugins_wasm.c -- WebAssembly plugins (.wasm), run by WAMR's interpreter.
 * A loaded module is a client of the same psp2i_api as a native plugin: its
 * registrations go through api, with small native functions in front that
 * enter the module. */

#include "psp2i_plugin.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Load the module at path and run its psp2i_plugin_init with api (the
 * module's registrations go to api, so call it where a native plugin's init
 * would be called). Returns init's answer (0 = stays loaded), or -1 when the
 * file cannot be loaded; *handle is set when the module was instantiated
 * (free it with plugins_wasm_free when the answer is not 0). info->name /
 * version point into the handle. */
int  plugins_wasm_init(const char *path, const psp2i_api *api, psp2i_plugin_info *info, void **handle);
void plugins_wasm_free(void *handle);

#ifdef __cplusplus
}
#endif
#endif
