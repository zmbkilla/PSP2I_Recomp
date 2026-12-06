/* plugins_wasm.c -- WebAssembly plugins: one .wasm file for every platform.
 *
 * A .wasm plugin is run by WAMR (WebAssembly Micro Runtime, Apache-2.0 WITH
 * LLVM-exception, third_party/wamr) in its interpreter -- no code generation,
 * so it runs where JIT is not allowed. The plugin's side of the bridge is in
 * psp2i_plugin.h (its __wasm__ section): the module builds a psp2i_api from
 * the functions below (imports of module "psp2i") and is entered through its
 * exports psp2i_wasm_init / psp2i_wasm_hook / psp2i_wasm_event.
 *
 * Every registration the module makes goes to the game's own psp2i_api with
 * a native trampoline in front (tramp_hook, tramp_event), so the chains,
 * the menu switch and the ad hoc rule of plugins.c apply unchanged.
 *
 * Re-entry across PSP threads. Each PSP thread runs on its own host fiber.
 * A hook that calls the original (or call_guest) may wait inside the game,
 * the game switches threads, and another thread may enter the same module
 * before the first one returns. Two things in a module are stacks that must
 * stay last-in-first-out: WAMR's frame stack (one per exec env) and the C
 * shadow stack in the module's memory (the __stack_pointer global). So a
 * module has execution contexts (wctx_t): an exec env plus its own region
 * of shadow stack. A thread entering takes a free context (or the one it is
 * already inside, when the entry is nested); one that leaves for the game
 * notes its shadow-stack pointer and puts it back when it returns. A thread
 * waiting inside a module keeps its context; only then is a second one made
 * (from the module's heap). */

#include "plugins_wasm.h"

#include "wasm_export.h"
#include "wasm_exec_env.h"                  /* WASMExecEnv: its shadow-stack bounds */
#include "wasm_runtime.h"                   /* WASMModuleInstance: the __stack_pointer global */

#include <psprecomp/hle.h>                  /* psp_sched_current_thread */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#  include <windows.h>
#else
#  include <sys/stat.h>
#endif

#define WASM_FRAME_STACK  (64 * 1024)       /* WAMR's frame / operand stack per context */
#define MIN_REGION        (16 * 1024)       /* a second context's shadow stack: the module's size, within these */
#define MAX_REGION        (256 * 1024)

typedef struct {
    wasm_exec_env_t env;
    uint32_t top, size;                     /* its shadow-stack region, [top - size, top) */
    uint32_t owner;                         /* the PSP thread inside it (depth > 0) */
    int      depth;                         /* entries of that thread, nested */
    uint32_t cur;                           /* the shadow-stack pointer when it last left for the game */
} wctx_t;

typedef struct { psp2i_call *call; int called, used; } wcall_t;

struct wplug;
typedef struct { struct wplug *w; uint32_t fn, user; } wrec_t;   /* one registration */

typedef struct wplug {
    const psp2i_api *api;
    uint8_t *file;
    wasm_module_t mod;
    wasm_module_inst_t inst;
    wasm_function_inst_t f_init, f_hook, f_event, f_event3;
    wctx_t **ctx;
    int nctx;
    wcall_t *calls;
    int ncalls;
    wrec_t **recs;
    int nrecs;
    uint32_t region;
    int dead;                               /* trapped: its hooks pass through, its events are skipped */
    char name[64], version[32];
    char map[2][1100];
    char *maps[2];
    int nmaps;
    int has_ms;
} wplug_t;

static wplug_t *W(wasm_exec_env_t e) { return (wplug_t *)wasm_runtime_get_custom_data(wasm_runtime_get_module_inst(e)); }

/* The module's __stack_pointer (NULL: it has none, so no shadow stack to keep). */
static uint32_t *sp_slot(wplug_t *w) {
    WASMModuleInstance *m = (WASMModuleInstance *)w->inst;
    const uint32 i = m->module->aux_stack_top_global_index;
    if (i == (uint32)-1) return NULL;
    return (uint32_t *)(m->global_data + m->e->globals[i].data_offset);
}

/* A context's shadow-stack region, which WAMR checks every move of the
 * pointer against (as its own thread support sets it). */
static void set_region(wasm_exec_env_t env, uint32_t top, uint32_t size) {
    WASMExecEnv *x = (WASMExecEnv *)env;
    x->aux_stack_bottom = (uintptr_t)top;
    x->aux_stack_boundary = (uintptr_t)top - size;
}

/* WAMR checks the host stack it runs on against a bound; each fiber has its
 * own stack, so the bound is the current one's. */
static void set_native_bound(wasm_exec_env_t env) {
#ifdef _WIN32
    typedef VOID (WINAPI *limits_fn)(PULONG_PTR, PULONG_PTR);
    static limits_fn limits;
    static int looked;
    if (!looked) {
        looked = 1;
        limits = (limits_fn)(void *)GetProcAddress(GetModuleHandleA("kernel32.dll"), "GetCurrentThreadStackLimits");
    }
    if (limits) {
        ULONG_PTR lo = 0, hi = 0;
        limits(&lo, &hi);                   /* the running fiber's stack (Windows switches them with the fiber) */
        wasm_runtime_set_native_stack_boundary(env, (uint8_t *)(lo + 64 * 1024));
        return;
    }
#endif
    wasm_runtime_set_native_stack_boundary(env, (uint8_t *)1);   /* no reliable bound for this stack: unchecked */
}

/* ---- execution contexts ---- */

static wctx_t *ctx_new(wplug_t *w) {
    wctx_t **grown = (wctx_t **)realloc(w->ctx, (size_t)(w->nctx + 1) * sizeof *w->ctx);
    if (!grown) return NULL;
    w->ctx = grown;
    wctx_t *c = (wctx_t *)calloc(1, sizeof *c);
    if (!c) return NULL;
    c->env = wasm_runtime_create_exec_env(w->inst, WASM_FRAME_STACK);
    if (!c->env) { free(c); return NULL; }
    uint32_t *sp = sp_slot(w);
    if (w->nctx == 0) {                     /* the first: the module's own shadow stack (WAMR set its bounds) */
        if (sp) {
            const WASMModule *m = ((WASMModuleInstance *)w->inst)->module;
            c->top = (uint32_t)m->aux_stack_bottom;
            c->size = m->aux_stack_size;
        }
    } else if (sp) {                        /* another: a region from the module's heap */
        void *native = NULL;
        const uint64_t app = wasm_runtime_module_malloc(w->inst, w->region, &native);
        const uint32_t top = (uint32_t)(app + w->region) & ~15u;
        const int ok = app && top > (uint32_t)app + 1024;
        if (ok) set_region(c->env, top, top - (uint32_t)app);
        if (!ok) {
            if (app) wasm_runtime_module_free(w->inst, app);
            wasm_runtime_destroy_exec_env(c->env);
            free(c);
            w->api->log("no room for another thread inside the plugin (%u bytes)", w->region);
            return NULL;
        }
        c->top = top;
        c->size = top - (uint32_t)app;
    }
    w->ctx[w->nctx++] = c;
    return c;
}

/* The context the running PSP thread is inside, or NULL. */
static wctx_t *ctx_mine(wplug_t *w, uint32_t uid) {
    for (int i = 0; i < w->nctx; i++) if (w->ctx[i]->depth > 0 && w->ctx[i]->owner == uid) return w->ctx[i];
    return NULL;
}

static int any_inside(const wplug_t *w) {
    for (int i = 0; i < w->nctx; i++) if (w->ctx[i]->depth > 0) return 1;
    return 0;
}

/* Run an export of the module on the running thread's context. 1 = ran. */
static int enter(wplug_t *w, wasm_function_inst_t f, uint32_t argc, uint32_t *argv) {
    if (!f) return 0;
    const uint32_t uid = psp_sched_current_thread();
    uint32_t *sp = sp_slot(w);
    const uint32_t prev = sp ? *sp : 0;
    wctx_t *c = ctx_mine(w, uid);
    uint32_t start;
    if (c) start = c->cur;                  /* nested: below its frames still live */
    else {
        for (int i = 0; i < w->nctx && !c; i++) if (w->ctx[i]->depth == 0) c = w->ctx[i];
        if (!c) c = ctx_new(w);
        if (!c) return 0;
        c->owner = uid;
        start = c->top;
    }
    c->depth++;
    set_native_bound(c->env);
    if (sp && start) *sp = start;
    const int ok = wasm_runtime_call_wasm(c->env, f, argc, argv);
    c->depth--;
    if (sp) *sp = prev;
    if (!ok) {
        if (!w->dead) {
            const char *e = wasm_runtime_get_exception(w->inst);
            w->api->log("stopped by an error: %s (its hooks now pass through)", e ? e : "?");
        }
        w->dead = 1;
    }
    if (w->dead && !any_inside(w)) wasm_runtime_clear_exception(w->inst);
    return ok;
}

/* Around a call into the game that may switch PSP threads: the module's
 * shadow-stack pointer is this thread's again when it comes back. */
typedef struct { wctx_t *c; uint32_t s, old; } away_t;

static void leave(wplug_t *w, away_t *a) {
    uint32_t *sp = sp_slot(w);
    a->c = ctx_mine(w, psp_sched_current_thread());
    a->s = sp ? *sp : 0;
    a->old = a->c ? a->c->cur : 0;
    if (a->c) a->c->cur = a->s;
}

static void back(wplug_t *w, const away_t *a) {
    uint32_t *sp = sp_slot(w);
    if (sp) *sp = a->s;
    if (a->c) a->c->cur = a->old;
}

/* ---- calls in progress (call->original from inside the module) ---- */

static uint32_t call_new(wplug_t *w, psp2i_call *call) {
    int k = 0;
    while (k < w->ncalls && w->calls[k].used) k++;
    if (k == w->ncalls) {
        wcall_t *g = (wcall_t *)realloc(w->calls, (size_t)(w->ncalls + 8) * sizeof *g);
        if (!g) return 0;
        memset(g + w->ncalls, 0, 8 * sizeof *g);
        w->calls = g;
        w->ncalls += 8;
    }
    w->calls[k].call = call;
    w->calls[k].called = 0;
    w->calls[k].used = 1;
    return (uint32_t)k + 1;
}

static wcall_t *call_get(wplug_t *w, uint32_t h) {
    return h >= 1 && (int)h <= w->ncalls && w->calls[h - 1].used ? &w->calls[h - 1] : NULL;
}

/* ---- the trampolines registered with the game ---- */

static void tramp_hook(psp2i_call *call, void *user) {
    wrec_t *r = (wrec_t *)user;
    wplug_t *w = r->w;
    const uint32_t h = w->dead ? 0 : call_new(w, call);
    if (!h) { call->original(call); return; }
    uint32_t argv[4] = { r->fn, r->user, call->target, h };
    const int ok = enter(w, w->f_hook, 4, argv);
    const int called = w->calls[h - 1].called;
    w->calls[h - 1].used = 0;
    if (!ok && !called) call->original(call);   /* it stopped before passing the call on */
}

static void tramp_event(void *user) {
    wrec_t *r = (wrec_t *)user;
    if (r->w->dead) return;
    uint32_t argv[2] = { r->fn, r->user };
    enter(r->w, r->w->f_event, 2, argv);
}

/* Callbacks with values: psp2i_wasm_event3(fn, user, kind, a, b, c). */
static void tramp_int(int value, void *user) {
    wrec_t *r = (wrec_t *)user;
    if (r->w->dead) return;
    uint32_t argv[6] = { r->fn, r->user, 0, (uint32_t)value, 0, 0 };
    enter(r->w, r->w->f_event3, 6, argv);
}
static void tramp_write(uint32_t addr, uint32_t width, uint32_t value, void *user) {
    wrec_t *r = (wrec_t *)user;
    if (r->w->dead) return;
    uint32_t argv[6] = { r->fn, r->user, 1, addr, width, value };
    enter(r->w, r->w->f_event3, 6, argv);
}

static wrec_t *rec_new(wplug_t *w, uint32_t fn, uint32_t user) {
    wrec_t **g = (wrec_t **)realloc(w->recs, (size_t)(w->nrecs + 1) * sizeof *g);
    if (!g) return NULL;
    w->recs = g;
    wrec_t *r = (wrec_t *)malloc(sizeof *r);
    if (!r) return NULL;
    r->w = w; r->fn = fn; r->user = user;
    w->recs[w->nrecs++] = r;
    return r;
}

/* ---- the imports (module "psp2i") ---- */

static uint32_t n_api_version(wasm_exec_env_t e) { return W(e)->api->version; }

static uint32_t n_get_string(wasm_exec_env_t e, uint32_t which, char *buf, uint32_t cap) {
    wplug_t *w = W(e);
    const char *s = which == 0 ? w->api->build_name
                  : which == 1 ? "/game"
                  : which == 2 ? "/game/plugins"
                  : which == 3 ? (w->has_ms ? "/ms" : "") : "";
    const uint32_t n = (uint32_t)strlen(s);
    if (cap) {
        const uint32_t k = n < cap - 1 ? n : cap - 1;
        memcpy(buf, s, k);
        buf[k] = 0;
    }
    return n;
}

static void n_set_info(wasm_exec_env_t e, const char *name, const char *version) {
    wplug_t *w = W(e);
    snprintf(w->name, sizeof w->name, "%s", name);
    snprintf(w->version, sizeof w->version, "%s", version);
}

static void n_log(wasm_exec_env_t e, const char *text, uint32_t len) { W(e)->api->log("%.*s", (int)len, text); }

static uint32_t n_read8(wasm_exec_env_t e, uint32_t a)  { return W(e)->api->read8(a); }
static uint32_t n_read16(wasm_exec_env_t e, uint32_t a) { return W(e)->api->read16(a); }
static uint32_t n_read32(wasm_exec_env_t e, uint32_t a) { return W(e)->api->read32(a); }
static void n_write8(wasm_exec_env_t e, uint32_t a, uint32_t v)  { W(e)->api->write8(a, (uint8_t)v); }
static void n_write16(wasm_exec_env_t e, uint32_t a, uint32_t v) { W(e)->api->write16(a, (uint16_t)v); }
static void n_write32(wasm_exec_env_t e, uint32_t a, uint32_t v) { W(e)->api->write32(a, v); }

static int32_t n_read_bytes(wasm_exec_env_t e, uint32_t addr, void *dst, uint32_t len) {
    if (!len) return 0;
    void *p = W(e)->api->mem_ptr(addr, len);
    if (!p) return -1;
    memcpy(dst, p, len);
    return 0;
}

static int32_t n_write_bytes(wasm_exec_env_t e, uint32_t addr, void *src, uint32_t len) {
    if (!len) return 0;
    void *p = W(e)->api->mem_ptr(addr, len);
    if (!p) return -1;
    memcpy(p, src, len);
    return 0;
}

static uint32_t n_reg(wasm_exec_env_t e, int32_t r) { return W(e)->api->reg(r); }
static void n_set_reg(wasm_exec_env_t e, int32_t r, uint32_t v) { W(e)->api->set_reg(r, v); }
static uint32_t n_arg(wasm_exec_env_t e, int32_t n) { return W(e)->api->arg(n); }
static void n_ret(wasm_exec_env_t e, uint32_t v) { W(e)->api->ret(v); }

static int32_t n_override_firmware(wasm_exec_env_t e, uint32_t nid, uint32_t fn, uint32_t user) {
    wplug_t *w = W(e);
    wrec_t *r = w->dead ? NULL : rec_new(w, fn, user);
    return r ? w->api->override_firmware(nid, tramp_hook, r) : -1;
}

static int32_t n_hook_function(wasm_exec_env_t e, uint32_t addr, uint32_t fn, uint32_t user) {
    wplug_t *w = W(e);
    wrec_t *r = w->dead ? NULL : rec_new(w, fn, user);
    return r ? w->api->hook_function(addr, tramp_hook, r) : -1;
}

static int32_t n_is_hookable(wasm_exec_env_t e, uint32_t addr) { return W(e)->api->is_hookable(addr); }

static int32_t n_on_frame(wasm_exec_env_t e, uint32_t fn, uint32_t user) {
    wplug_t *w = W(e);
    wrec_t *r = w->dead ? NULL : rec_new(w, fn, user);
    return r ? w->api->on_frame(tramp_event, r) : -1;
}

static int32_t n_on_exit(wasm_exec_env_t e, uint32_t fn, uint32_t user) {
    wplug_t *w = W(e);
    wrec_t *r = w->dead ? NULL : rec_new(w, fn, user);
    return r ? w->api->on_exit(tramp_event, r) : -1;
}

static uint32_t n_call_guest(wasm_exec_env_t e, uint32_t f, uint32_t a0, uint32_t a1, uint32_t a2) {
    wplug_t *w = W(e);
    away_t a;
    leave(w, &a);
    const uint32_t v = w->api->call_guest(f, a0, a1, a2);
    back(w, &a);
    return v;
}

static void n_call_original(wasm_exec_env_t e, uint32_t handle) {
    wplug_t *w = W(e);
    wcall_t *k = call_get(w, handle);
    if (!k) { w->api->log("call->original of a call that has ended; ignored"); return; }
    psp2i_call *call = k->call;
    k->called = 1;                          /* (k may move while the game runs: not used after) */
    away_t a;
    leave(w, &a);
    call->original(call);
    back(w, &a);
}

static int has(const wplug_t *w, size_t off) { return w->api->size >= off + sizeof(void *); }
#define HAS(w, m) has(w, offsetof(psp2i_api, m))

static uint64_t n_vblank_count(wasm_exec_env_t e) { wplug_t *w = W(e); return HAS(w, vblank_count) ? w->api->vblank_count() : 0; }
static uint32_t n_guest_alloc(wasm_exec_env_t e, uint32_t n) { wplug_t *w = W(e); return HAS(w, guest_alloc) ? w->api->guest_alloc(n) : 0; }
static void n_guest_free(wasm_exec_env_t e, uint32_t a) { wplug_t *w = W(e); if (HAS(w, guest_free)) w->api->guest_free(a); }
static int32_t n_ask(wasm_exec_env_t e, const char *t, const char *o1, const char *d1, const char *o2, const char *d2,
                     uint32_t fn, uint32_t user) {
    wplug_t *w = W(e);
    wrec_t *r = w->dead || !HAS(w, ask) ? NULL : rec_new(w, fn, user);
    return r ? w->api->ask(t, o1, d1, o2, d2, tramp_int, r) : -1;
}
static void n_overlay_text(wasm_exec_env_t e, int32_t line, const char *text, uint32_t rgb) {
    wplug_t *w = W(e);
    if (HAS(w, overlay_text)) w->api->overlay_text(line, text, rgb);
}
/* (pressed 1: the pressed bits; asked right after the held ones, so both come from one read) */
static uint32_t n_buttons(wasm_exec_env_t e, int32_t pressed) {
    wplug_t *w = W(e);
    static uint32_t last_pressed;
    if (!HAS(w, buttons)) return 0;
    if (pressed) return last_pressed;
    return w->api->buttons(&last_pressed);
}
static int32_t n_setting(wasm_exec_env_t e, const char *key, char *out, uint32_t cap) {
    wplug_t *w = W(e);
    return HAS(w, setting) ? w->api->setting(key, out, cap) : -1;
}
static int32_t n_set_switch(wasm_exec_env_t e, int32_t id, int32_t on) { wplug_t *w = W(e); return HAS(w, set_switch) ? w->api->set_switch(id, on) : -1; }
static int32_t n_get_switch(wasm_exec_env_t e, int32_t id) { wplug_t *w = W(e); return HAS(w, get_switch) ? w->api->get_switch(id) : 0; }
static int32_t n_host_option(wasm_exec_env_t e, const char *name, int32_t v) { wplug_t *w = W(e); return HAS(w, host_option) ? w->api->host_option(name, v) : -1; }
static int32_t n_content_pack(wasm_exec_env_t e, const char *dir, int32_t on) { wplug_t *w = W(e); return HAS(w, content_pack) ? w->api->content_pack(dir, on) : -1; }
static int32_t n_content_owns(wasm_exec_env_t e, uint32_t obj) { wplug_t *w = W(e); return HAS(w, content_owns) ? w->api->content_owns(obj) : 0; }
static int32_t n_on_enable(wasm_exec_env_t e, uint32_t fn, uint32_t user) {
    wplug_t *w = W(e);
    wrec_t *r = w->dead || !HAS(w, on_enable) ? NULL : rec_new(w, fn, user);
    return r ? w->api->on_enable(tramp_int, r) : -1;
}
static int32_t n_trace_writes(wasm_exec_env_t e, uint32_t fn, uint32_t user) {
    wplug_t *w = W(e);
    if (!HAS(w, trace_writes)) return -1;
    if (!fn) return w->api->trace_writes(NULL, NULL);
    wrec_t *r = w->dead ? NULL : rec_new(w, fn, user);
    return r ? w->api->trace_writes(tramp_write, r) : -1;
}

#define SYM(name, sig) { #name, (void *)n_##name, sig, NULL }
static NativeSymbol g_syms[] = {
    SYM(api_version, "()i"),
    SYM(get_string, "(i*~)i"),
    SYM(set_info, "($$)"),
    SYM(log, "(*~)"),
    SYM(read8, "(i)i"), SYM(read16, "(i)i"), SYM(read32, "(i)i"),
    SYM(write8, "(ii)"), SYM(write16, "(ii)"), SYM(write32, "(ii)"),
    SYM(read_bytes, "(i*~)i"), SYM(write_bytes, "(i*~)i"),
    SYM(reg, "(i)i"), SYM(set_reg, "(ii)"), SYM(arg, "(i)i"), SYM(ret, "(i)"),
    SYM(override_firmware, "(iii)i"), SYM(hook_function, "(iii)i"), SYM(is_hookable, "(i)i"),
    SYM(call_guest, "(iiii)i"),
    SYM(on_frame, "(ii)i"), SYM(on_exit, "(ii)i"),
    SYM(call_original, "(i)"),
    SYM(vblank_count, "()I"), SYM(guest_alloc, "(i)i"), SYM(guest_free, "(i)"),
    SYM(ask, "($$$$$ii)i"), SYM(overlay_text, "(i$i)"), SYM(buttons, "(i)i"),
    SYM(setting, "($*~)i"), SYM(set_switch, "(ii)i"), SYM(get_switch, "(i)i"),
    SYM(host_option, "($i)i"), SYM(content_pack, "($i)i"), SYM(content_owns, "(i)i"),
    SYM(on_enable, "(ii)i"), SYM(trace_writes, "(ii)i"),
};

/* ---- loading ---- */

static int runtime_up(const psp2i_api *api) {
    static int state;                       /* 0 not yet, 1 up, -1 failed */
    if (state) return state > 0;
    RuntimeInitArgs a;
    memset(&a, 0, sizeof a);
    a.mem_alloc_type = Alloc_With_System_Allocator;
    a.native_module_name = "psp2i";
    a.native_symbols = g_syms;
    a.n_native_symbols = (uint32_t)(sizeof g_syms / sizeof g_syms[0]);
    state = wasm_runtime_full_init(&a) ? 1 : -1;
    if (state < 0) api->log("the WebAssembly runtime could not start; .wasm plugins are not loaded");
    return state > 0;
}

static int is_dir(const char *p) {
#ifdef _WIN32
    const DWORD a = GetFileAttributesA(p);
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
#else
    struct stat st;
    return stat(p, &st) == 0 && S_ISDIR(st.st_mode);
#endif
}

static uint8_t *read_file(const char *path, uint32_t *len) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    const long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *b = n > 0 && n < (64L << 20) ? (uint8_t *)malloc((size_t)n) : NULL;
    if (b && fread(b, 1, (size_t)n, f) != (size_t)n) { free(b); b = NULL; }
    fclose(f);
    *len = b ? (uint32_t)n : 0;
    return b;
}

void plugins_wasm_free(void *handle) {
    wplug_t *w = (wplug_t *)handle;
    if (!w) return;
    for (int i = 0; i < w->nctx; i++) { wasm_runtime_destroy_exec_env(w->ctx[i]->env); free(w->ctx[i]); }
    free(w->ctx);
    if (w->inst) wasm_runtime_deinstantiate(w->inst);
    if (w->mod) wasm_runtime_unload(w->mod);
    for (int i = 0; i < w->nrecs; i++) free(w->recs[i]);
    free(w->recs);
    free(w->calls);
    free(w->file);
    free(w);
}

int plugins_wasm_init(const char *path, const psp2i_api *api, psp2i_plugin_info *info, void **handle) {
    *handle = NULL;
    if (!runtime_up(api)) return -1;
    wplug_t *w = (wplug_t *)calloc(1, sizeof *w);
    if (!w) return -1;
    w->api = api;
    uint32_t len = 0;
    w->file = read_file(path, &len);
    if (!w->file) { api->log("could not be read"); plugins_wasm_free(w); return -1; }
    char err[256] = "";
    w->mod = wasm_runtime_load(w->file, len, err, sizeof err);
    if (!w->mod) { api->log("not a usable WebAssembly module: %s", err); plugins_wasm_free(w); return -1; }

    /* WASI files: the game's folder as /game, the memory stick as /ms. */
    snprintf(w->map[0], sizeof w->map[0], "/game::%s", api->game_dir);
    w->maps[w->nmaps++] = w->map[0];
    if (api->save_dir && api->save_dir[0] && is_dir(api->save_dir)) {
        snprintf(w->map[1], sizeof w->map[1], "/ms::%s", api->save_dir);
        w->maps[w->nmaps++] = w->map[1];
        w->has_ms = 1;
    }
    wasm_runtime_set_wasi_args(w->mod, NULL, 0, (const char **)w->maps, (uint32_t)w->nmaps, NULL, 0, NULL, 0);

    w->inst = wasm_runtime_instantiate(w->mod, WASM_FRAME_STACK, 4 * MAX_REGION, err, sizeof err);
    if (!w->inst) { api->log("could not be started: %s", err); plugins_wasm_free(w); return -1; }
    wasm_runtime_set_custom_data(w->inst, w);
    w->f_init = wasm_runtime_lookup_function(w->inst, "psp2i_wasm_init");
    w->f_hook = wasm_runtime_lookup_function(w->inst, "psp2i_wasm_hook");
    w->f_event = wasm_runtime_lookup_function(w->inst, "psp2i_wasm_event");
    w->f_event3 = wasm_runtime_lookup_function(w->inst, "psp2i_wasm_event3");   /* NULL in older plugins */
    if (!w->f_init || !w->f_hook || !w->f_event) {
        api->log("has no psp2i_wasm_init / _hook / _event (not built with psp2i_plugin.h?)");
        plugins_wasm_free(w);
        return -1;
    }
    {   /* a second thread's shadow stack: as big as the module's own */
        WASMModuleInstance *m = (WASMModuleInstance *)w->inst;
        const uint32_t s = m->module->aux_stack_size;
        w->region = s < MIN_REGION ? MIN_REGION : s > MAX_REGION ? MAX_REGION : s;
    }
    *handle = w;
    uint32_t argv[1] = { 0 };
    if (!enter(w, w->f_init, 0, argv)) return 1;
    info->name = w->name[0] ? w->name : NULL;
    info->version = w->version;
    return (int)(int32_t)argv[0];
}
