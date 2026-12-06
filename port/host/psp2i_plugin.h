/* psp2i_plugin.h -- the plugin interface of the PSP2i port.
 *
 * MIT License, Copyright (c) 2026 zmbkilla. This header is the whole contract
 * between the port and a plugin; a plugin needs nothing else from the port.
 *
 * A plugin is a file in the "plugins" folder next to the game. At start the
 * game loads each one and calls its psp2i_plugin_init. Two kinds:
 *
 *   - WebAssembly (.wasm): one file for every platform (Windows, macOS,
 *     Android). Built from the same C with clang for wasm32-wasi, e.g. with
 *     wasi-sdk:
 *         clang --target=wasm32-wasi -O2 -mexec-model=reactor -o my.wasm my.c
 *     The game runs it in a sandbox: game memory and calls through this
 *     API, files through WASI under two folders -- "/game" (the game's
 *     folder; api->game_dir) and "/ms" (the memory stick; api->save_dir).
 *     Differences: api->mem_ptr always returns NULL (use read_bytes /
 *     write_bytes); host pointers do not exist.
 *   - A native library (Windows .dll, elsewhere .so): one build per platform,
 *     full access to the machine.
 *
 * Everything here runs on the game's own thread: firmware overrides and
 * function hooks while the game makes that call, frame callbacks once per
 * vblank. Nothing may be called from a plugin's own threads.
 *
 * Version rule: PSP2I_PLUGIN_API_VERSION goes up only when something here
 * changes in a way an existing plugin would notice; new members are only
 * ever added at the end of psp2i_api, so a plugin built for an older version
 * keeps working (check api->size before using a newer member). */
#ifndef PSP2I_PLUGIN_H
#define PSP2I_PLUGIN_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PSP2I_PLUGIN_API_VERSION 1

#if defined(__wasm__)
#  define PSP2I_PLUGIN_EXPORT          /* the bridge below calls psp2i_plugin_init */
#elif defined(_WIN32)
#  define PSP2I_PLUGIN_EXPORT __declspec(dllexport)
#else
#  define PSP2I_PLUGIN_EXPORT __attribute__((visibility("default")))
#endif

/* One intercepted call, handed to an override or hook. `target` is the NID
 * (firmware override) or the game address (function hook). Calling
 * call->original(call) runs what was there before: the next plugin in the
 * chain, then the port's own handling, then the game's / firmware's. Not
 * calling it replaces that call entirely. Arguments and the return value are
 * in the registers (api->arg / api->ret / api->reg / api->set_reg). */
typedef struct psp2i_call psp2i_call;
struct psp2i_call {
    uint32_t target;
    void   (*original)(psp2i_call *call);
    void    *priv[3];                 /* the port's; leave alone */
};

typedef void (*psp2i_hook_fn)(psp2i_call *call, void *user);
typedef void (*psp2i_event_fn)(void *user);

typedef struct psp2i_api {
    uint32_t    version;              /* PSP2I_PLUGIN_API_VERSION of the game */
    uint32_t    size;                 /* sizeof(psp2i_api) of the game */
    const char *build_name;           /* the game's build, e.g. "2026-11-27a" */
    const char *game_dir;             /* the folder psp2i.exe is in */
    const char *plugin_dir;           /* the "plugins" folder (keep your files here) */

    /* Log a line to the console log, prefixed with the plugin's name. */
    void     (*log)(const char *fmt, ...);

    /* Guest memory (PSP addresses). mem_ptr: a host pointer to len bytes at
     * addr, or NULL when that range is not mapped. */
    uint8_t  (*read8)(uint32_t addr);
    uint16_t (*read16)(uint32_t addr);
    uint32_t (*read32)(uint32_t addr);
    void     (*write8)(uint32_t addr, uint8_t v);
    void     (*write16)(uint32_t addr, uint16_t v);
    void     (*write32)(uint32_t addr, uint32_t v);
    void    *(*mem_ptr)(uint32_t addr, uint32_t len);

    /* The CPU registers of the call being handled (0..31, MIPS numbering:
     * 2 = $v0, 4..7 = $a0..$a3, 29 = $sp, 31 = $ra). arg(n): the n-th
     * argument (0..7, $a0..$a3 then $t0..$t3); ret(v): the answer in $v0. */
    uint32_t (*reg)(int r);
    void     (*set_reg)(int r, uint32_t v);
    uint32_t (*arg)(int n);
    void     (*ret)(uint32_t v);

    /* Take over a firmware function by NID (e.g. the sceNp* and sceNet*
     * libraries). Any NID can be overridden; one the toolkit does not know
     * gets registered. 0 = done, -1 = no room. Only from psp2i_plugin_init. */
    int      (*override_firmware)(uint32_t nid, psp2i_hook_fn fn, void *user);

    /* Hook a game function by its start address. Every function has a hook
     * point but the few that pass control to each other in a loop of tail
     * calls (is_hookable says which). Any number of hooks. 0 = done, -1 = not
     * hookable or out of memory. Only from psp2i_plugin_init. */
    int      (*hook_function)(uint32_t addr, psp2i_hook_fn fn, void *user);
    int      (*is_hookable)(uint32_t addr);

    /* Run a game function (a0..a2 as arguments); its $v0 comes back. */
    uint32_t (*call_guest)(uint32_t func, uint32_t a0, uint32_t a1, uint32_t a2);

    /* Called once per vblank (60 times a second) and once when the game
     * closes. Only from psp2i_plugin_init. */
    int      (*on_frame)(psp2i_event_fn fn, void *user);
    int      (*on_exit)(psp2i_event_fn fn, void *user);

    /* ---- added in version 1 later: check api->size covers them ---- */

    /* The memory stick (ms0:) folder; saves are in <save_dir>/PSP/SAVEDATA. */
    const char *save_dir;
    /* Copy len bytes of game memory out / in. 0, or -1 when the range is
     * not mapped (nothing copied). */
    int      (*read_bytes)(uint32_t addr, void *dst, uint32_t len);
    int      (*write_bytes)(uint32_t addr, const void *src, uint32_t len);
} psp2i_api;

/* api has member m (a plugin built against a newer header, run by an older game). */
#define PSP2I_API_HAS(api, m) ((api)->size >= offsetof(psp2i_api, m) + sizeof((api)->m))

/* What the plugin tells the game about itself (filled in by init). */
typedef struct psp2i_plugin_info {
    const char *name;                 /* short, shown in the log */
    const char *version;
} psp2i_plugin_info;

/* The one function a plugin exports. Return 0 to stay loaded; anything else
 * unloads the plugin and drops everything it registered. Check
 * api->version / api->size first and refuse what you cannot use. */
typedef int (*psp2i_plugin_init_fn)(const psp2i_api *api, psp2i_plugin_info *info);
#define PSP2I_PLUGIN_INIT_NAME "psp2i_plugin_init"

#if defined(__wasm__)
/* ---- WebAssembly: the bridge between this API and the game ----
 *
 * The game cannot hand a WebAssembly module a table of host functions, so
 * the API is built here, inside the plugin, from functions the game provides
 * (imports from module "psp2i"), and the game enters the plugin through the
 * exports below. A plugin's own code sees the same psp2i_api as a native one.
 * Everything here is weak, so every source file of a plugin may include this
 * header. Nothing in this section is for plugins to call directly. */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

int psp2i_plugin_init(const psp2i_api *api, psp2i_plugin_info *info);

#define PSP2I_IMPORT_(n) __attribute__((import_module("psp2i"), import_name(n)))
#define PSP2I_WEAK_ __attribute__((weak))
#define PSP2I_EXPORT_(n) __attribute__((weak, export_name(n)))

PSP2I_IMPORT_("api_version") uint32_t psp2i__api_version(void);
PSP2I_IMPORT_("get_string")  uint32_t psp2i__get_string(uint32_t which, char *buf, uint32_t cap);
PSP2I_IMPORT_("set_info")    void     psp2i__set_info(const char *name, const char *version);
PSP2I_IMPORT_("log")         void     psp2i__log(const char *text, uint32_t len);
PSP2I_IMPORT_("read8")       uint32_t psp2i__read8(uint32_t addr);
PSP2I_IMPORT_("read16")      uint32_t psp2i__read16(uint32_t addr);
PSP2I_IMPORT_("read32")      uint32_t psp2i__read32(uint32_t addr);
PSP2I_IMPORT_("write8")      void     psp2i__write8(uint32_t addr, uint32_t v);
PSP2I_IMPORT_("write16")     void     psp2i__write16(uint32_t addr, uint32_t v);
PSP2I_IMPORT_("write32")     void     psp2i__write32(uint32_t addr, uint32_t v);
PSP2I_IMPORT_("read_bytes")  int32_t  psp2i__read_bytes(uint32_t addr, void *dst, uint32_t len);
PSP2I_IMPORT_("write_bytes") int32_t  psp2i__write_bytes(uint32_t addr, const void *src, uint32_t len);
PSP2I_IMPORT_("reg")         uint32_t psp2i__reg(int32_t r);
PSP2I_IMPORT_("set_reg")     void     psp2i__set_reg(int32_t r, uint32_t v);
PSP2I_IMPORT_("arg")         uint32_t psp2i__arg(int32_t n);
PSP2I_IMPORT_("ret")         void     psp2i__ret(uint32_t v);
PSP2I_IMPORT_("override_firmware") int32_t psp2i__override_firmware(uint32_t nid, uint32_t fn, uint32_t user);
PSP2I_IMPORT_("hook_function")     int32_t psp2i__hook_function(uint32_t addr, uint32_t fn, uint32_t user);
PSP2I_IMPORT_("is_hookable")       int32_t psp2i__is_hookable(uint32_t addr);
PSP2I_IMPORT_("call_guest")  uint32_t psp2i__call_guest(uint32_t func, uint32_t a0, uint32_t a1, uint32_t a2);
PSP2I_IMPORT_("on_frame")    int32_t  psp2i__on_frame(uint32_t fn, uint32_t user);
PSP2I_IMPORT_("on_exit")     int32_t  psp2i__on_exit(uint32_t fn, uint32_t user);
PSP2I_IMPORT_("call_original") void   psp2i__call_original(uint32_t handle);

PSP2I_WEAK_ void psp2i__w_log(const char *fmt, ...) {
    char line[1024];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    if (n < 0) n = 0;
    if (n >= (int)sizeof line) n = (int)sizeof line - 1;
    psp2i__log(line, (uint32_t)n);
}
PSP2I_WEAK_ uint8_t  psp2i__w_read8(uint32_t a)  { return (uint8_t)psp2i__read8(a); }
PSP2I_WEAK_ uint16_t psp2i__w_read16(uint32_t a) { return (uint16_t)psp2i__read16(a); }
PSP2I_WEAK_ uint32_t psp2i__w_read32(uint32_t a) { return psp2i__read32(a); }
PSP2I_WEAK_ void psp2i__w_write8(uint32_t a, uint8_t v)   { psp2i__write8(a, v); }
PSP2I_WEAK_ void psp2i__w_write16(uint32_t a, uint16_t v) { psp2i__write16(a, v); }
PSP2I_WEAK_ void psp2i__w_write32(uint32_t a, uint32_t v) { psp2i__write32(a, v); }
PSP2I_WEAK_ void *psp2i__w_mem_ptr(uint32_t a, uint32_t n) { (void)a; (void)n; return NULL; }
PSP2I_WEAK_ int psp2i__w_read_bytes(uint32_t a, void *d, uint32_t n) { return psp2i__read_bytes(a, d, n); }
PSP2I_WEAK_ int psp2i__w_write_bytes(uint32_t a, const void *s, uint32_t n) { return psp2i__write_bytes(a, s, n); }
PSP2I_WEAK_ uint32_t psp2i__w_reg(int r) { return psp2i__reg(r); }
PSP2I_WEAK_ void psp2i__w_set_reg(int r, uint32_t v) { psp2i__set_reg(r, v); }
PSP2I_WEAK_ uint32_t psp2i__w_arg(int n) { return psp2i__arg(n); }
PSP2I_WEAK_ void psp2i__w_ret(uint32_t v) { psp2i__ret(v); }
PSP2I_WEAK_ int psp2i__w_override_firmware(uint32_t nid, psp2i_hook_fn fn, void *user) {
    return psp2i__override_firmware(nid, (uint32_t)(uintptr_t)fn, (uint32_t)(uintptr_t)user);
}
PSP2I_WEAK_ int psp2i__w_hook_function(uint32_t addr, psp2i_hook_fn fn, void *user) {
    return psp2i__hook_function(addr, (uint32_t)(uintptr_t)fn, (uint32_t)(uintptr_t)user);
}
PSP2I_WEAK_ int psp2i__w_is_hookable(uint32_t addr) { return psp2i__is_hookable(addr); }
PSP2I_WEAK_ uint32_t psp2i__w_call_guest(uint32_t f, uint32_t a0, uint32_t a1, uint32_t a2) { return psp2i__call_guest(f, a0, a1, a2); }
PSP2I_WEAK_ int psp2i__w_on_frame(psp2i_event_fn fn, void *user) { return psp2i__on_frame((uint32_t)(uintptr_t)fn, (uint32_t)(uintptr_t)user); }
PSP2I_WEAK_ int psp2i__w_on_exit(psp2i_event_fn fn, void *user)  { return psp2i__on_exit((uint32_t)(uintptr_t)fn, (uint32_t)(uintptr_t)user); }
PSP2I_WEAK_ void psp2i__w_original(psp2i_call *call) { psp2i__call_original((uint32_t)(uintptr_t)call->priv[0]); }

/* The game's strings, fetched once: build, game folder, plugins folder, memory stick. */
PSP2I_WEAK_ const char *psp2i__w_string(uint32_t which) {
    static char s[4][512];
    psp2i__get_string(which, s[which], sizeof s[which]);
    return s[which];
}

PSP2I_EXPORT_("psp2i_wasm_init") int32_t psp2i__wasm_init(void) {
    static psp2i_api api;
    static psp2i_plugin_info info;
    api.version = psp2i__api_version();
    api.size = (uint32_t)sizeof api;
    api.build_name = psp2i__w_string(0);
    api.game_dir = psp2i__w_string(1);
    api.plugin_dir = psp2i__w_string(2);
    api.save_dir = psp2i__w_string(3);
    api.log = psp2i__w_log;
    api.read8 = psp2i__w_read8; api.read16 = psp2i__w_read16; api.read32 = psp2i__w_read32;
    api.write8 = psp2i__w_write8; api.write16 = psp2i__w_write16; api.write32 = psp2i__w_write32;
    api.mem_ptr = psp2i__w_mem_ptr;
    api.read_bytes = psp2i__w_read_bytes; api.write_bytes = psp2i__w_write_bytes;
    api.reg = psp2i__w_reg; api.set_reg = psp2i__w_set_reg; api.arg = psp2i__w_arg; api.ret = psp2i__w_ret;
    api.override_firmware = psp2i__w_override_firmware;
    api.hook_function = psp2i__w_hook_function;
    api.is_hookable = psp2i__w_is_hookable;
    api.call_guest = psp2i__w_call_guest;
    api.on_frame = psp2i__w_on_frame;
    api.on_exit = psp2i__w_on_exit;
    const int rc = psp2i_plugin_init(&api, &info);
    psp2i__set_info(info.name ? info.name : "", info.version ? info.version : "");
    return rc;
}

/* The game runs a registered override / hook (fn, user as registered). */
PSP2I_EXPORT_("psp2i_wasm_hook") void psp2i__wasm_hook(uint32_t fn, uint32_t user, uint32_t target, uint32_t handle) {
    psp2i_call c;
    c.target = target;
    c.original = psp2i__w_original;
    c.priv[0] = (void *)(uintptr_t)handle;
    c.priv[1] = c.priv[2] = NULL;
    ((psp2i_hook_fn)(uintptr_t)fn)(&c, (void *)(uintptr_t)user);
}

/* The game runs a frame / exit callback. */
PSP2I_EXPORT_("psp2i_wasm_event") void psp2i__wasm_event(uint32_t fn, uint32_t user) {
    ((psp2i_event_fn)(uintptr_t)fn)((void *)(uintptr_t)user);
}
#endif /* __wasm__ */

#ifdef __cplusplus
}
#endif
#endif
