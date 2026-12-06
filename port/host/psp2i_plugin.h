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
/* ask: the answer (1 / 2 the option, 0 backed out). on_enable: 1 on, 0 off. */
typedef void (*psp2i_int_fn)(int value, void *user);
/* trace_writes: one guest store (width 1, 2 or 4 bytes). */
typedef void (*psp2i_write_fn)(uint32_t addr, uint32_t width, uint32_t value, void *user);

/* Buttons (api->buttons): the menu's view of the pad / keyboard. */
#define PSP2I_BTN_UP      (1u << 0)
#define PSP2I_BTN_DOWN    (1u << 1)
#define PSP2I_BTN_LEFT    (1u << 2)
#define PSP2I_BTN_RIGHT   (1u << 3)
#define PSP2I_BTN_CONFIRM (1u << 4)       /* Circle / Enter */
#define PSP2I_BTN_BACK    (1u << 5)       /* Cross / Escape */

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

    /* ---- added later still (check PSP2I_API_HAS before use) ---- */

    /* Vblanks since the game started (60 a second). */
    uint64_t (*vblank_count)(void);
    /* Game memory of the plugin's own (the firmware's allocator): the
     * address, 0 = none. Lives until guest_free or the game closes. */
    uint32_t (*guest_alloc)(uint32_t size);
    void     (*guest_free)(uint32_t addr);

    /* A two-option question in the game window (the port's own prompt).
     * fn(answer, user) is called on the game thread once answered: 1 or 2
     * the option, 0 backed out. desc1 / desc2 are the options' second lines
     * (NULL: none). The strings are copied. 0 = shown when the screen is
     * free, -1 = this plugin's earlier question is still open. */
    int      (*ask)(const char *title, const char *opt1, const char *desc1, const char *opt2, const char *desc2,
                    psp2i_int_fn fn, void *user);
    /* A line of text over the game, centred near the bottom, while no menu
     * or prompt is open. Each plugin has 4 lines (line 0..3, bottom first);
     * NULL or "" clears one. rgb: 0xRRGGBB. Copied. */
    void     (*overlay_text)(int line, const char *text, uint32_t rgb);
    /* PSP2I_BTN_* held now; *pressed (may be NULL): pressed since this
     * plugin's previous buttons() call. Game input is unaffected. */
    uint32_t (*buttons)(uint32_t *pressed);

    /* This plugin's settings: plugins/<file name without extension>.ini,
     * lines "key=value" ('#' or ';' starts a comment). Copies the value to
     * out (cap bytes, cut short if longer) and returns its length; -1 = not
     * set. Read once at start; the file is the user's to edit. */
    int      (*setting)(const char *key, char *out, uint32_t cap);

    /* The port's run-time instruction alternatives (allegrexrecomp
     * --switches, port/switches.txt), by id: set_switch 0 / -1 unknown id. */
    int      (*set_switch)(int id, int on);
    int      (*get_switch)(int id);

    /* Port behaviours a plugin may change, by name; returns 0, or -1 for a
     * name this game does not know. Held while the plugin is on. Names:
     *   "adhoc.auto_host"  1: hosting an ad hoc room skips the port's join
     *                      prompt (the usual port, no question). */
    int      (*host_option)(const char *name, int value);

    /* Content packs: while on, models (and maps, with their collision) in
     * <game_dir>/<dir>/<group>/<name>.glb replace the game's as they load,
     * even with LOAD MODELS off; off drops the textures they brought. Any
     * number of plugins may each have packs (8 on at once). 0 done, -1 bad
     * folder / too many. content_owns: 1 when obj (a game model object) came
     * from a pack. */
    int      (*content_pack)(const char *dir, int on);
    int      (*content_owns)(uint32_t obj);

    /* fn(on, user) when the plugin is switched on or off (PLUGINS menu, or
     * an ad hoc host without it): undo what should not outlive "off" there
     * (packs, switches, overlay lines are already dropped by the game).
     * Only from psp2i_plugin_init. */
    int      (*on_enable)(psp2i_int_fn fn, void *user);

    /* Debugging: fn sees every guest store from now on (slow); NULL stops.
     * One plugin at a time: -1 when another has it. */
    int      (*trace_writes)(psp2i_write_fn fn, void *user);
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
PSP2I_IMPORT_("vblank_count") uint64_t psp2i__vblank_count(void);
PSP2I_IMPORT_("guest_alloc") uint32_t psp2i__guest_alloc(uint32_t size);
PSP2I_IMPORT_("guest_free")  void     psp2i__guest_free(uint32_t addr);
PSP2I_IMPORT_("ask")         int32_t  psp2i__ask(const char *t, const char *o1, const char *d1, const char *o2, const char *d2,
                                                 uint32_t fn, uint32_t user);
PSP2I_IMPORT_("overlay_text") void    psp2i__overlay_text(int32_t line, const char *text, uint32_t rgb);
PSP2I_IMPORT_("buttons")     uint32_t psp2i__buttons(int32_t pressed);
PSP2I_IMPORT_("setting")     int32_t  psp2i__setting(const char *key, char *out, uint32_t cap);
PSP2I_IMPORT_("set_switch")  int32_t  psp2i__set_switch(int32_t id, int32_t on);
PSP2I_IMPORT_("get_switch")  int32_t  psp2i__get_switch(int32_t id);
PSP2I_IMPORT_("host_option") int32_t  psp2i__host_option(const char *name, int32_t value);
PSP2I_IMPORT_("content_pack") int32_t psp2i__content_pack(const char *dir, int32_t on);
PSP2I_IMPORT_("content_owns") int32_t psp2i__content_owns(uint32_t obj);
PSP2I_IMPORT_("on_enable")   int32_t  psp2i__on_enable(uint32_t fn, uint32_t user);
PSP2I_IMPORT_("trace_writes") int32_t psp2i__trace_writes(uint32_t fn, uint32_t user);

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
PSP2I_WEAK_ uint64_t psp2i__w_vblank_count(void) { return psp2i__vblank_count(); }
PSP2I_WEAK_ uint32_t psp2i__w_guest_alloc(uint32_t n) { return psp2i__guest_alloc(n); }
PSP2I_WEAK_ void psp2i__w_guest_free(uint32_t a) { psp2i__guest_free(a); }
PSP2I_WEAK_ int psp2i__w_ask(const char *t, const char *o1, const char *d1, const char *o2, const char *d2, psp2i_int_fn fn, void *user) {
    return psp2i__ask(t, o1, d1 ? d1 : "", o2, d2 ? d2 : "", (uint32_t)(uintptr_t)fn, (uint32_t)(uintptr_t)user);
}
PSP2I_WEAK_ void psp2i__w_overlay_text(int line, const char *text, uint32_t rgb) { psp2i__overlay_text(line, text ? text : "", rgb); }
PSP2I_WEAK_ uint32_t psp2i__w_buttons(uint32_t *pressed) {
    if (pressed) *pressed = psp2i__buttons(1);
    return psp2i__buttons(0);
}
PSP2I_WEAK_ int psp2i__w_setting(const char *key, char *out, uint32_t cap) { return psp2i__setting(key, out, cap); }
PSP2I_WEAK_ int psp2i__w_set_switch(int id, int on) { return psp2i__set_switch(id, on); }
PSP2I_WEAK_ int psp2i__w_get_switch(int id) { return psp2i__get_switch(id); }
PSP2I_WEAK_ int psp2i__w_host_option(const char *name, int value) { return psp2i__host_option(name, value); }
PSP2I_WEAK_ int psp2i__w_content_pack(const char *dir, int on) { return psp2i__content_pack(dir, on); }
PSP2I_WEAK_ int psp2i__w_content_owns(uint32_t obj) { return psp2i__content_owns(obj); }
PSP2I_WEAK_ int psp2i__w_on_enable(psp2i_int_fn fn, void *user) { return psp2i__on_enable((uint32_t)(uintptr_t)fn, (uint32_t)(uintptr_t)user); }
PSP2I_WEAK_ int psp2i__w_trace_writes(psp2i_write_fn fn, void *user) { return psp2i__trace_writes((uint32_t)(uintptr_t)fn, (uint32_t)(uintptr_t)user); }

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
    api.vblank_count = psp2i__w_vblank_count;
    api.guest_alloc = psp2i__w_guest_alloc; api.guest_free = psp2i__w_guest_free;
    api.ask = psp2i__w_ask; api.overlay_text = psp2i__w_overlay_text; api.buttons = psp2i__w_buttons;
    api.setting = psp2i__w_setting;
    api.set_switch = psp2i__w_set_switch; api.get_switch = psp2i__w_get_switch;
    api.host_option = psp2i__w_host_option;
    api.content_pack = psp2i__w_content_pack; api.content_owns = psp2i__w_content_owns;
    api.on_enable = psp2i__w_on_enable;
    api.trace_writes = psp2i__w_trace_writes;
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
/* The game runs a callback with values (ask's answer, on_enable, trace_writes). */
PSP2I_EXPORT_("psp2i_wasm_event3") void psp2i__wasm_event3(uint32_t fn, uint32_t user, uint32_t kind,
                                                           uint32_t a, uint32_t b, uint32_t c) {
    if (kind == 1) ((psp2i_write_fn)(uintptr_t)fn)(a, b, c, (void *)(uintptr_t)user);
    else ((psp2i_int_fn)(uintptr_t)fn)((int)a, (void *)(uintptr_t)user);
}
#endif /* __wasm__ */

#ifdef __cplusplus
}
#endif
#endif
