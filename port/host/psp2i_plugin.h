#ifndef PSP2I_PLUGIN_H
#define PSP2I_PLUGIN_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PSP2I_PLUGIN_API_VERSION 1

#if defined(__wasm__)
#  define PSP2I_PLUGIN_EXPORT
#elif defined(_WIN32)
#  define PSP2I_PLUGIN_EXPORT __declspec(dllexport)
#else
#  define PSP2I_PLUGIN_EXPORT __attribute__((visibility("default")))
#endif

typedef struct psp2i_call psp2i_call;
struct psp2i_call {
    uint32_t target;
    void   (*original)(psp2i_call *call);
    void    *priv[3];
};

typedef void (*psp2i_hook_fn)(psp2i_call *call, void *user);
typedef void (*psp2i_event_fn)(void *user);
typedef void (*psp2i_int_fn)(int value, void *user);
typedef void (*psp2i_write_fn)(uint32_t addr, uint32_t width, uint32_t value, void *user);

#define PSP2I_BTN_UP      (1u << 0)
#define PSP2I_BTN_DOWN    (1u << 1)
#define PSP2I_BTN_LEFT    (1u << 2)
#define PSP2I_BTN_RIGHT   (1u << 3)
#define PSP2I_BTN_CONFIRM (1u << 4)
#define PSP2I_BTN_BACK    (1u << 5)

typedef struct psp2i_api {
    uint32_t    version;
    uint32_t    size;
    const char *build_name;
    const char *game_dir;
    const char *plugin_dir;

    void     (*log)(const char *fmt, ...);

    uint8_t  (*read8)(uint32_t addr);
    uint16_t (*read16)(uint32_t addr);
    uint32_t (*read32)(uint32_t addr);
    void     (*write8)(uint32_t addr, uint8_t v);
    void     (*write16)(uint32_t addr, uint16_t v);
    void     (*write32)(uint32_t addr, uint32_t v);
    void    *(*mem_ptr)(uint32_t addr, uint32_t len);

    uint32_t (*reg)(int r);
    void     (*set_reg)(int r, uint32_t v);
    uint32_t (*arg)(int n);
    void     (*ret)(uint32_t v);

    int      (*override_firmware)(uint32_t nid, psp2i_hook_fn fn, void *user);

    int      (*hook_function)(uint32_t addr, psp2i_hook_fn fn, void *user);
    int      (*is_hookable)(uint32_t addr);

    uint32_t (*call_guest)(uint32_t func, uint32_t a0, uint32_t a1, uint32_t a2);

    int      (*on_frame)(psp2i_event_fn fn, void *user);
    int      (*on_exit)(psp2i_event_fn fn, void *user);

    const char *save_dir;

    int      (*read_bytes)(uint32_t addr, void *dst, uint32_t len);
    int      (*write_bytes)(uint32_t addr, const void *src, uint32_t len);

    uint64_t (*vblank_count)(void);

    uint32_t (*guest_alloc)(uint32_t size);
    void     (*guest_free)(uint32_t addr);

    int      (*ask)(const char *title, const char *opt1, const char *desc1, const char *opt2, const char *desc2,
                    psp2i_int_fn fn, void *user);

    void     (*overlay_text)(int line, const char *text, uint32_t rgb);

    uint32_t (*buttons)(uint32_t *pressed);

    int      (*setting)(const char *key, char *out, uint32_t cap);

    int      (*set_switch)(int id, int on);
    int      (*get_switch)(int id);

    int      (*host_option)(const char *name, int value);

    int      (*content_pack)(const char *dir, int on);
    int      (*content_owns)(uint32_t obj);

    int      (*on_enable)(psp2i_int_fn fn, void *user);

    int      (*trace_writes)(psp2i_write_fn fn, void *user);
} psp2i_api;

#define PSP2I_API_HAS(api, m) ((api)->size >= offsetof(psp2i_api, m) + sizeof((api)->m))

typedef struct psp2i_plugin_info {
    const char *name;
    const char *version;
} psp2i_plugin_info;

typedef int (*psp2i_plugin_init_fn)(const psp2i_api *api, psp2i_plugin_info *info);
#define PSP2I_PLUGIN_INIT_NAME "psp2i_plugin_init"

#if defined(__wasm__)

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

PSP2I_EXPORT_("psp2i_wasm_hook") void psp2i__wasm_hook(uint32_t fn, uint32_t user, uint32_t target, uint32_t handle) {
    psp2i_call c;
    c.target = target;
    c.original = psp2i__w_original;
    c.priv[0] = (void *)(uintptr_t)handle;
    c.priv[1] = c.priv[2] = NULL;
    ((psp2i_hook_fn)(uintptr_t)fn)(&c, (void *)(uintptr_t)user);
}

PSP2I_EXPORT_("psp2i_wasm_event") void psp2i__wasm_event(uint32_t fn, uint32_t user) {
    ((psp2i_event_fn)(uintptr_t)fn)((void *)(uintptr_t)user);
}
PSP2I_EXPORT_("psp2i_wasm_event3") void psp2i__wasm_event3(uint32_t fn, uint32_t user, uint32_t kind,
                                                           uint32_t a, uint32_t b, uint32_t c) {
    if (kind == 1) ((psp2i_write_fn)(uintptr_t)fn)(a, b, c, (void *)(uintptr_t)user);
    else ((psp2i_int_fn)(uintptr_t)fn)((int)a, (void *)(uintptr_t)user);
}
#endif

#ifdef __cplusplus
}
#endif
#endif
