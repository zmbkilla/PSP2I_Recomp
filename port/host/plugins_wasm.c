

#include "plugins_wasm.h"
#include "plugins.h"

#include "wasm_export.h"
#include "wasm_exec_env.h"
#include "wasm_runtime.h"

#include <psprecomp/hle.h>

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#  include <windows.h>
#else
#  include <sys/stat.h>
#  include <unistd.h>
#endif

#define WASM_FRAME_STACK  (64 * 1024)
#define MIN_REGION        (16 * 1024)
#define MAX_REGION        (256 * 1024)
#define WASM_MAX_PAGES    8192u
#define WASM_CALL_STEPS   1000000000

typedef struct {
    wasm_exec_env_t env;
    uint32_t top, size;
    uint32_t owner;
    int      depth;
    uint32_t cur;
} wctx_t;

struct wplug;
typedef struct { struct wplug *w; uint32_t fn, user, id, ncalled; int has_call; psp2i_call call; } wrec_t;

typedef struct wplug {
    const psp2i_api *api;
    uint8_t *file;
    wasm_module_t mod;
    wasm_module_inst_t inst;
    wasm_function_inst_t f_init, f_hook, f_event, f_event3, f_msg;
    wctx_t **ctx;
    int nctx;
    wrec_t **recs;
    int nrecs;
    uint32_t region;
    int dead;
    char name[64], version[32];
    char author[64], description[256], requires[256];
    char map[4][1100];
    char *maps[4];
    char dir_data[1000], dir_tmp[1000];
    int nmaps;
    int has_ms;
    int job;
    uint32_t last_pressed;
    volatile long jobs;
} wplug_t;

#ifdef _WIN32
static void jobs_add(wplug_t *w, long d) { InterlockedExchangeAdd(&w->jobs, d); }
static long jobs_now(wplug_t *w) { return InterlockedCompareExchange(&w->jobs, 0, 0); }
#else
static void jobs_add(wplug_t *w, long d) { __atomic_add_fetch(&w->jobs, d, __ATOMIC_ACQ_REL); }
static long jobs_now(wplug_t *w) { return __atomic_load_n(&w->jobs, __ATOMIC_ACQUIRE); }
#endif

static wplug_t *W(wasm_exec_env_t e) { return (wplug_t *)wasm_runtime_get_custom_data(wasm_runtime_get_module_inst(e)); }

static wasm_module_inst_t inst_new(wasm_module_t mod, char *err, uint32_t cap) {
    InstantiationArgs a;
    memset(&a, 0, sizeof a);
    a.default_stack_size = WASM_FRAME_STACK;
    a.host_managed_heap_size = 4 * MAX_REGION;
    a.max_memory_pages = WASM_MAX_PAGES;
    return wasm_runtime_instantiate_ex(mod, &a, err, cap);
}

static uint32_t *sp_slot(wplug_t *w) {
    WASMModuleInstance *m = (WASMModuleInstance *)w->inst;
    const uint32 i = m->module->aux_stack_top_global_index;
    if (i == (uint32)-1) return NULL;
    return (uint32_t *)(m->global_data + m->e->globals[i].data_offset);
}

static void set_region(wasm_exec_env_t env, uint32_t top, uint32_t size) {
    WASMExecEnv *x = (WASMExecEnv *)env;
    x->aux_stack_bottom = (uintptr_t)top;
    x->aux_stack_boundary = (uintptr_t)top - size;
}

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
        limits(&lo, &hi);
        wasm_runtime_set_native_stack_boundary(env, (uint8_t *)(lo + 64 * 1024));
        return;
    }
#endif
    wasm_runtime_set_native_stack_boundary(env, (uint8_t *)1);
}

static wctx_t *ctx_new(wplug_t *w) {
    wctx_t **grown = (wctx_t **)realloc(w->ctx, (size_t)(w->nctx + 1) * sizeof *w->ctx);
    if (!grown) return NULL;
    w->ctx = grown;
    wctx_t *c = (wctx_t *)calloc(1, sizeof *c);
    if (!c) return NULL;
    c->env = wasm_runtime_create_exec_env(w->inst, WASM_FRAME_STACK);
    if (!c->env) { free(c); return NULL; }
    wasm_runtime_set_instruction_count_limit(c->env, WASM_CALL_STEPS);
    uint32_t *sp = sp_slot(w);
    if (w->nctx == 0) {
        if (sp) {
            const WASMModule *m = ((WASMModuleInstance *)w->inst)->module;
            c->top = (uint32_t)m->aux_stack_bottom;
            c->size = m->aux_stack_size;
        }
    } else if (sp) {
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

static wctx_t *ctx_mine(wplug_t *w, uint32_t uid) {
    for (int i = 0; i < w->nctx; i++) if (w->ctx[i]->depth > 0 && w->ctx[i]->owner == uid) return w->ctx[i];
    return NULL;
}

static int any_inside(const wplug_t *w) {
    for (int i = 0; i < w->nctx; i++) if (w->ctx[i]->depth > 0) return 1;
    return 0;
}

static int enter(wplug_t *w, wasm_function_inst_t f, uint32_t argc, uint32_t *argv) {
    if (!f) return 0;
    const uint32_t uid = psp_sched_current_thread();
    uint32_t *sp = sp_slot(w);
    const uint32_t prev = sp ? *sp : 0;
    wctx_t *c = ctx_mine(w, uid);
    uint32_t start;
    if (c) start = c->cur;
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
            if (e && strstr(e, "instruction limit exceeded"))
                w->api->log("stopped: one call ran too long without returning (heavy work belongs in a job); its hooks now pass through");
            else w->api->log("stopped by an error: %s (its hooks now pass through)", e ? e : "?");
        }
        w->dead = 1;
    }
    if (w->dead && !any_inside(w)) wasm_runtime_clear_exception(w->inst);
    return ok;
}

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

static wrec_t *call_get(wplug_t *w, uint32_t h) {
    return h >= 1 && (int)h <= w->nrecs && w->recs[h - 1]->has_call ? w->recs[h - 1] : NULL;
}

static void tramp_hook(psp2i_call *call, void *user) {
    wrec_t *r = (wrec_t *)user;
    wplug_t *w = r->w;
    if (w->dead) { call->original(call); return; }
    r->call = *call;
    r->has_call = 1;
    const uint32_t before = r->ncalled;
    uint32_t argv[4] = { r->fn, r->user, call->target, r->id };
    const int ok = enter(w, w->f_hook, 4, argv);
    if (!ok && r->ncalled == before) call->original(call);
}

static void tramp_event(void *user) {
    wrec_t *r = (wrec_t *)user;
    if (r->w->dead) return;
    uint32_t argv[2] = { r->fn, r->user };
    enter(r->w, r->w->f_event, 2, argv);
}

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

static uint32_t wasm_copy_in(wplug_t *w, const void *src, uint32_t n, void **native) {
    void *p = NULL;
    const uint64_t app = wasm_runtime_module_malloc(w->inst, n ? n : 1, &p);
    if (!app) return 0;
    if (n && src) memcpy(p, src, n);
    if (native) *native = p;
    return (uint32_t)app;
}

static void tramp_pad(psp2i_pad *pad, void *user) {
    wrec_t *r = (wrec_t *)user;
    wplug_t *w = r->w;
    if (w->dead || !w->f_event3) return;
    void *p = NULL;
    const uint32_t app = wasm_copy_in(w, pad, sizeof *pad, &p);
    if (!app) return;
    uint32_t argv[6] = { r->fn, r->user, 2, app, 0, 0 };
    if (enter(w, w->f_event3, 6, argv)) {
        void *q = wasm_runtime_addr_app_to_native(w->inst, app);
        if (q) memcpy(pad, q, sizeof *pad);
    }
    wasm_runtime_module_free(w->inst, app);
}

static void tramp_msg(const char *from, const char *topic, const void *data, uint32_t n, void *user) {
    wrec_t *r = (wrec_t *)user;
    wplug_t *w = r->w;
    if (w->dead || !w->f_msg) return;
    const size_t fl = strlen(from ? from : "") + 1, tl = strlen(topic ? topic : "") + 1;
    if (n > 16u * 1024 * 1024) return;
    void *p = NULL;
    const uint32_t app = wasm_copy_in(w, NULL, (uint32_t)(fl + tl + n), &p);
    if (!app) { w->api->log("a message of %u bytes did not fit in the plugin's memory", n); return; }
    memcpy(p, from ? from : "", fl);
    memcpy((char *)p + fl, topic ? topic : "", tl);
    if (n) memcpy((char *)p + fl + tl, data, n);
    uint32_t argv[6] = { r->fn, r->user, app, app + (uint32_t)fl, app + (uint32_t)(fl + tl), n };
    enter(w, w->f_msg, 6, argv);
    wasm_runtime_module_free(w->inst, app);
}

static wrec_t *rec_new(wplug_t *w, uint32_t fn, uint32_t user) {
    wrec_t **g = (wrec_t **)realloc(w->recs, (size_t)(w->nrecs + 1) * sizeof *g);
    if (!g) return NULL;
    w->recs = g;
    wrec_t *r = (wrec_t *)malloc(sizeof *r);
    if (!r) return NULL;
    memset(r, 0, sizeof *r);
    r->w = w; r->fn = fn; r->user = user;
    r->id = (uint32_t)w->nrecs + 1;
    w->recs[w->nrecs++] = r;
    return r;
}

static uint32_t n_api_version(wasm_exec_env_t e) { return W(e)->api->version; }

static uint32_t n_get_string(wasm_exec_env_t e, uint32_t which, char *buf, uint32_t cap) {
    wplug_t *w = W(e);
    const char *s = which == 0 ? w->api->build_name
                  : which == 1 ? "/game"
                  : which == 2 ? "/game/plugins"
                  : which == 3 ? (w->has_ms ? "/ms" : "")
                  : which == 4 ? (w->dir_data[0] ? "/data" : "")
                  : which == 5 ? (w->dir_tmp[0] ? "/tmp" : "") : "";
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

static void n_set_meta(wasm_exec_env_t e, const char *author, const char *description, const char *requires) {
    wplug_t *w = W(e);
    snprintf(w->author, sizeof w->author, "%s", author);
    snprintf(w->description, sizeof w->description, "%s", description);
    snprintf(w->requires, sizeof w->requires, "%s", requires);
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
    if (W(e)->job) return -1;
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
    wrec_t *k = call_get(w, handle);
    if (!k) { w->api->log("call->original with an unknown call; ignored"); return; }
    psp2i_call call = k->call;
    k->ncalled++;
    away_t a;
    leave(w, &a);
    call.original(&call);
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
static uint32_t n_buttons(wasm_exec_env_t e, int32_t pressed) {
    wplug_t *w = W(e);
    if (!HAS(w, buttons)) return 0;
    if (pressed) return w->last_pressed;
    return w->api->buttons(&w->last_pressed);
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
static uint32_t n_extra_alloc(wasm_exec_env_t e, uint32_t n) { wplug_t *w = W(e); return HAS(w, extra_alloc) ? w->api->extra_alloc(n) : 0; }
static void n_extra_free(wasm_exec_env_t e, uint32_t a) { wplug_t *w = W(e); if (HAS(w, extra_free)) w->api->extra_free(a); }
static uint32_t n_call_guest_ex(wasm_exec_env_t e, uint32_t func, void *args, uint32_t nbytes, void *fargs, uint32_t fbytes) {
    wplug_t *w = W(e);
    if (!HAS(w, call_guest_ex)) return 0;
    uint32_t a[8] = { 0 };
    float f[8] = { 0 };
    const int na = (int)(nbytes / 4u > 8u ? 8u : nbytes / 4u), nf = (int)(fbytes / 4u > 8u ? 8u : fbytes / 4u);
    if (na) memcpy(a, args, (size_t)na * 4u);
    if (nf) memcpy(f, fargs, (size_t)nf * 4u);
    away_t aw;
    leave(w, &aw);
    const uint32_t v = w->api->call_guest_ex(func, a, na, f, nf);
    back(w, &aw);
    return v;
}
static float n_fpr(wasm_exec_env_t e, int32_t r) { wplug_t *w = W(e); return HAS(w, fpr) ? w->api->fpr(r) : 0.0f; }
static void n_set_fpr(wasm_exec_env_t e, int32_t r, float v) { wplug_t *w = W(e); if (HAS(w, set_fpr)) w->api->set_fpr(r, v); }
static uint32_t n_texture_find(wasm_exec_env_t e, const char *name) { wplug_t *w = W(e); return HAS(w, texture_find) ? w->api->texture_find(name) : 0; }
static int32_t n_texture_replace(wasm_exec_env_t e, const char *name, void *rgba, uint32_t nbytes, uint32_t wd, uint32_t ht) {
    wplug_t *w = W(e);
    if (!HAS(w, texture_replace)) return -1;
    if (!nbytes) return w->api->texture_replace(name, NULL, 0, 0);
    if ((uint64_t)wd * ht * 4u > nbytes) return -1;
    return w->api->texture_replace(name, rgba, wd, ht);
}
static int32_t n_wait_us(wasm_exec_env_t e, uint32_t us) {
    wplug_t *w = W(e);
    if (!HAS(w, wait_us)) return -1;
    away_t a;
    leave(w, &a);
    const int r = w->api->wait_us(us);
    back(w, &a);
    return r;
}

typedef struct { wplug_t *w; uint32_t fn; } jhead_t;

static void job_run(const psp2i_api *api, const void *in, uint32_t n) {
    jhead_t h;
    memcpy(&h, in, sizeof h);
    const uint8_t *data = (const uint8_t *)in + sizeof h;
    n -= (uint32_t)sizeof h;
    wplug_t *w = h.w;
    wasm_runtime_init_thread_env();
    wplug_t jw;
    memset(&jw, 0, sizeof jw);
    jw.api = api;
    jw.mod = w->mod;
    jw.has_ms = w->has_ms;
    memcpy(jw.dir_data, w->dir_data, sizeof jw.dir_data);
    memcpy(jw.dir_tmp, w->dir_tmp, sizeof jw.dir_tmp);
    jw.dead = 1;
    jw.job = 1;
    char err[256] = "";
    jw.inst = inst_new(w->mod, err, sizeof err);
    if (!jw.inst) api->log("background work could not start: %s", err);
    else {
        wasm_runtime_set_custom_data(jw.inst, &jw);
        wasm_function_inst_t f = wasm_runtime_lookup_function(jw.inst, "psp2i_wasm_job");
        wasm_exec_env_t env = f ? wasm_runtime_create_exec_env(jw.inst, WASM_FRAME_STACK) : NULL;
        if (!f) api->log("has no psp2i_wasm_job (built with an older psp2i_plugin.h?)");
        else if (!env) api->log("background work could not start: no room");
        else {
            set_native_bound(env);
            void *native = NULL;
            const uint64_t app = n ? wasm_runtime_module_malloc(jw.inst, n, &native) : 0;
            if (n && !app) api->log("background work could not start: no room for its %u input bytes", n);
            else {
                if (n) memcpy(native, data, n);
                uint32_t argv[3] = { h.fn, (uint32_t)app, n };
                if (!wasm_runtime_call_wasm(env, f, 3, argv)) {
                    const char *x = wasm_runtime_get_exception(jw.inst);
                    api->log("background work stopped by an error: %s", x ? x : "?");
                }
                if (app) wasm_runtime_module_free(jw.inst, app);
            }
        }
        if (env) wasm_runtime_destroy_exec_env(env);
        wasm_runtime_deinstantiate(jw.inst);
    }
    wasm_runtime_destroy_thread_env();
    jobs_add(w, -1);
}

static int32_t n_job_start(wasm_exec_env_t e, uint32_t fn, void *in, uint32_t n) {
    wplug_t *w = W(e);
    if (w->dead || !HAS(w, job_start) || !w->api->job_start) return -1;
    uint8_t *buf = (uint8_t *)malloc(sizeof(jhead_t) + n);
    if (!buf) return -1;
    const jhead_t h = { w, fn };
    memcpy(buf, &h, sizeof h);
    if (n) memcpy(buf + sizeof h, in, n);
    jobs_add(w, 1);
    const int id = w->api->job_start(job_run, buf, (uint32_t)(sizeof h + n));
    free(buf);
    if (id < 0) jobs_add(w, -1);
    return id;
}
static int32_t n_job_state(wasm_exec_env_t e, int32_t job) {
    wplug_t *w = W(e);
    return HAS(w, job_state) && w->api->job_state ? w->api->job_state(job) : -1;
}
static int32_t n_job_result(wasm_exec_env_t e, int32_t job, void *out, uint32_t cap) {
    wplug_t *w = W(e);
    return HAS(w, job_result) && w->api->job_result ? w->api->job_result(job, cap ? out : NULL, cap) : -1;
}
static int32_t n_job_output(wasm_exec_env_t e, void *data, uint32_t n) {
    wplug_t *w = W(e);
    return HAS(w, job_output) && w->api->job_output ? w->api->job_output(data, n) : -1;
}

static int32_t n_unregister(wasm_exec_env_t e, int32_t kind, uint32_t target, uint32_t fn) {
    wplug_t *w = W(e);
    if (w->dead || !HAS(w, unregister)) return -1;
    if (!fn) return w->api->unregister(kind, target, NULL);
    int n = 0;
    for (int i = 0; i < w->nrecs; i++) {
        if (w->recs[i]->fn != fn) continue;
        const int k = plugins_unregister_user(kind, target, NULL, w->recs[i], 1);
        if (k > 0) n += k;
    }
    return n;
}
static uint32_t n_call_firmware(wasm_exec_env_t e, uint32_t nid, void *args, uint32_t nbytes) {
    wplug_t *w = W(e);
    if (!HAS(w, call_firmware)) return 0;
    uint32_t a[8] = { 0 };
    const int na = (int)(nbytes / 4u > 8u ? 8u : nbytes / 4u);
    if (na) memcpy(a, args, (size_t)na * 4u);
    away_t aw;
    leave(w, &aw);
    const uint32_t v = w->api->call_firmware(nid, a, na);
    back(w, &aw);
    return v;
}
static float n_readf(wasm_exec_env_t e, uint32_t a) { wplug_t *w = W(e); return HAS(w, readf) ? w->api->readf(a) : 0.0f; }
static void n_writef(wasm_exec_env_t e, uint32_t a, float v) { wplug_t *w = W(e); if (HAS(w, writef)) w->api->writef(a, v); }
static uint64_t n_read64(wasm_exec_env_t e, uint32_t a) { wplug_t *w = W(e); return HAS(w, read64) ? w->api->read64(a) : 0; }
static void n_write64(wasm_exec_env_t e, uint32_t a, uint64_t v) { wplug_t *w = W(e); if (HAS(w, write64)) w->api->write64(a, v); }
static int32_t n_mem_valid(wasm_exec_env_t e, uint32_t a, uint32_t n) { wplug_t *w = W(e); return HAS(w, mem_valid) ? w->api->mem_valid(a, n) : 0; }
static uint32_t n_mem_find(wasm_exec_env_t e, uint32_t start, uint32_t end, void *pat, uint32_t len, void *mask, uint32_t mlen, uint32_t step) {
    wplug_t *w = W(e);
    if (!HAS(w, mem_find) || !len || (mlen && mlen < len)) return 0;
    return w->api->mem_find(start, end, pat, mlen ? mask : NULL, len, step);
}
static int32_t n_watch(wasm_exec_env_t e, uint32_t addr, uint32_t len, uint32_t fn, uint32_t user) {
    wplug_t *w = W(e);
    wrec_t *r = w->dead || !fn || !HAS(w, watch) ? NULL : rec_new(w, fn, user);
    return r ? w->api->watch(addr, len, tramp_write, r) : -1;
}
static int32_t n_unwatch(wasm_exec_env_t e, int32_t id) { wplug_t *w = W(e); return HAS(w, unwatch) ? w->api->unwatch(id) : -1; }
static int32_t n_on_event(wasm_exec_env_t e, int32_t kind, uint32_t fn, uint32_t user) {
    wplug_t *w = W(e);
    if (w->dead || !fn || !HAS(w, on_peer)) return -1;
    if ((kind == PSP2I_MESSAGE || kind == PSP2I_PEER) && !w->f_msg) { w->api->log("built with an older psp2i_plugin.h: messages need a rebuild"); return -1; }
    if (kind < PSP2I_UNLOAD || kind > PSP2I_AUDIO) return -1;
    if (kind == PSP2I_AUDIO && !HAS(w, on_audio)) return -1;
    wrec_t *r = rec_new(w, fn, user);
    if (!r) return -1;
    switch (kind) {
    case PSP2I_UNLOAD:  return w->api->on_unload(tramp_event, r);
    case PSP2I_INPUT:   return w->api->on_input(tramp_pad, r);
    case PSP2I_DRAW:    return w->api->on_draw(tramp_event, r);
    case PSP2I_MENU:    return w->api->on_menu(tramp_int, r);
    case PSP2I_MESSAGE: return w->api->on_message(tramp_msg, r);
    case PSP2I_AUDIO:   return w->api->on_audio(tramp_event, r);
    default:            return w->api->on_peer(tramp_msg, r);
    }
}
static int32_t n_pad(wasm_exec_env_t e, void *out, uint32_t n) {
    wplug_t *w = W(e);
    if (!HAS(w, pad) || n < sizeof(psp2i_pad)) return -1;
    psp2i_pad p;
    const int r = w->api->pad(&p);
    memcpy(out, &p, sizeof p);
    return r;
}
static int32_t n_controller(wasm_exec_env_t e, char *name, uint32_t cap) { wplug_t *w = W(e); return HAS(w, controller) ? w->api->controller(cap ? name : NULL, cap) : 0; }
static int32_t n_key(wasm_exec_env_t e, int32_t sc) { wplug_t *w = W(e); return HAS(w, key) ? w->api->key(sc) : 0; }
static uint32_t n_mouse(wasm_exec_env_t e, void *xy, uint32_t n) {
    wplug_t *w = W(e);
    if (!HAS(w, mouse)) return 0;
    int v[2] = { 0, 0 };
    const uint32_t b = w->api->mouse(&v[0], &v[1]);
    if (n >= sizeof v) memcpy(xy, v, sizeof v);
    return b;
}
static int32_t n_screen_size(wasm_exec_env_t e, void *wh, uint32_t n) {
    wplug_t *w = W(e);
    if (!HAS(w, screen_size)) return -1;
    int v[2] = { 0, 0 };
    const int r = w->api->screen_size(&v[0], &v[1]);
    if (n >= sizeof v) memcpy(wh, v, sizeof v);
    return r;
}
static int32_t n_image_new(wasm_exec_env_t e, void *rgba, uint32_t nbytes, uint32_t wd, uint32_t ht) {
    wplug_t *w = W(e);
    if (!HAS(w, image_new) || !wd || !ht || (uint64_t)wd * ht * 4u > nbytes) return -1;
    return w->api->image_new(rgba, wd, ht);
}
static void n_image_free(wasm_exec_env_t e, int32_t id) { wplug_t *w = W(e); if (HAS(w, image_free)) w->api->image_free(id); }
static void n_draw_image(wasm_exec_env_t e, int32_t id, int32_t x, int32_t y, int32_t wd, int32_t ht, uint32_t a) { wplug_t *w = W(e); if (HAS(w, draw_image)) w->api->draw_image(id, x, y, wd, ht, a); }
static void n_draw_rect(wasm_exec_env_t e, int32_t x, int32_t y, int32_t wd, int32_t ht, uint32_t argb) { wplug_t *w = W(e); if (HAS(w, draw_rect)) w->api->draw_rect(x, y, wd, ht, argb); }
static void n_draw_text(wasm_exec_env_t e, int32_t x, int32_t y, const char *t, uint32_t argb, int32_t scale) { wplug_t *w = W(e); if (HAS(w, draw_text)) w->api->draw_text(x, y, t, argb, scale); }
static int32_t n_texture_read(wasm_exec_env_t e, const char *name, void *rgba, uint32_t cap, void *wh, uint32_t whn) {
    wplug_t *w = W(e);
    if (!HAS(w, texture_read)) return -1;
    uint32_t v[2] = { 0, 0 };
    const int r = w->api->texture_read(name, cap ? rgba : NULL, cap, &v[0], &v[1]);
    if (whn >= sizeof v) memcpy(wh, v, sizeof v);
    return r;
}
static void n_toast(wasm_exec_env_t e, const char *t, uint32_t ms) { wplug_t *w = W(e); if (HAS(w, toast)) w->api->toast(t, ms); }
static int unpack(const char *p, uint32_t nbytes, int n, const char **out) {
    if (n < 1 || n > 16) return -1;
    uint32_t o = 0;
    for (int i = 0; i < n; i++) {
        const char *z = o < nbytes ? (const char *)memchr(p + o, 0, nbytes - o) : NULL;
        if (!z) return -1;
        out[i] = p + o;
        o = (uint32_t)(z - p) + 1;
    }
    return 0;
}
static int32_t n_choose(wasm_exec_env_t e, const char *title, void *packed, uint32_t nbytes, int32_t n, uint32_t fn, uint32_t user) {
    wplug_t *w = W(e);
    const char *opt[16];
    if (w->dead || !fn || !HAS(w, choose) || unpack((const char *)packed, nbytes, n, opt)) return -1;
    wrec_t *r = rec_new(w, fn, user);
    return r ? w->api->choose(title, opt, n, tramp_int, r) : -1;
}
static int32_t n_menu_add(wasm_exec_env_t e, int32_t kind, const char *label, void *packed, uint32_t nbytes, int32_t n, int32_t value, uint32_t fn, uint32_t user) {
    wplug_t *w = W(e);
    if (w->dead || !HAS(w, menu_add)) return -1;
    const char *opt[16];
    const int packed_in = nbytes > 0;
    if (packed_in && unpack((const char *)packed, nbytes, n, opt)) return -1;
    wrec_t *r = fn ? rec_new(w, fn, user) : NULL;
    if (fn && !r) return -1;
    return w->api->menu_add(kind, label, packed_in ? opt : NULL, n, value, r ? tramp_int : NULL, r);
}
static int32_t n_menu_set(wasm_exec_env_t e, int32_t id, int32_t v) { wplug_t *w = W(e); return HAS(w, menu_set) ? w->api->menu_set(id, v) : -1; }
static int32_t n_sound_play(wasm_exec_env_t e, void *pcm, uint32_t nbytes, uint32_t frames, uint32_t rate, int32_t ch, uint32_t vol, int32_t loop) {
    wplug_t *w = W(e);
    if (!HAS(w, sound_play) || ch < 1 || ch > 2 || (uint64_t)frames * (uint32_t)ch * 2u > nbytes) return -1;
    return w->api->sound_play((const int16_t *)pcm, frames, rate, ch, vol, loop);
}
static void n_sound_stop(wasm_exec_env_t e, int32_t id) { wplug_t *w = W(e); if (HAS(w, sound_stop)) w->api->sound_stop(id); }
static void n_sound_volume(wasm_exec_env_t e, int32_t id, uint32_t v) { wplug_t *w = W(e); if (HAS(w, sound_volume)) w->api->sound_volume(id, v); }
static int wasm_path(const wplug_t *w, const char *p, char *out, size_t cap) {
    if (!p || p[0] != '/') return -1;
    for (const char *s = p; *s; ) {
        while (*s == '/') s++;
        const char *t = s;
        while (*t && *t != '/') t++;
        if (t - s == 2 && s[0] == '.' && s[1] == '.') return -1;
        s = t;
    }
    const char *pre[4] = { "/game", "/ms", "/data", "/tmp" };
    const char *dir[4] = { w->api->game_dir, w->has_ms ? w->api->save_dir : NULL, w->dir_data, w->dir_tmp };
    for (int i = 0; i < 4; i++) {
        const size_t n = strlen(pre[i]);
        if (!dir[i] || !dir[i][0] || strncmp(p, pre[i], n) || (p[n] && p[n] != '/')) continue;
        const int k = snprintf(out, cap, "%s%s", dir[i], p + n);
        return k > 0 && (size_t)k < cap ? 0 : -1;
    }
    return -1;
}
static int32_t n_file_redirect(wasm_exec_env_t e, const char *guest, const char *host) {
    wplug_t *w = W(e);
    if (!HAS(w, file_redirect)) return -1;
    if (!host[0]) return w->api->file_redirect(guest, NULL);
    char real[1200];
    if (wasm_path(w, host, real, sizeof real)) { w->api->log("file_redirect: %s is not under /game, /ms, /data or /tmp", host); return -1; }
    return w->api->file_redirect(guest, real);
}
static int32_t n_file_add(wasm_exec_env_t e, const char *guest, void *d, uint32_t n) { wplug_t *w = W(e); return HAS(w, file_add) ? w->api->file_add(guest, n ? d : NULL, n) : -1; }
static int32_t n_setting_set(wasm_exec_env_t e, const char *key, const char *value, int32_t keep) { wplug_t *w = W(e); return HAS(w, setting_set) ? w->api->setting_set(key, keep ? value : NULL) : -1; }
static int32_t n_job_cancel(wasm_exec_env_t e, int32_t job) { wplug_t *w = W(e); return HAS(w, job_cancel) ? w->api->job_cancel(job) : -1; }
static int32_t n_job_cancelled(wasm_exec_env_t e) { wplug_t *w = W(e); return HAS(w, job_cancelled) ? w->api->job_cancelled() : 0; }
static int32_t n_job_progress(wasm_exec_env_t e, int32_t job, int32_t pct) { wplug_t *w = W(e); return HAS(w, job_progress) ? w->api->job_progress(job, pct) : -1; }
static uint64_t n_now_us(wasm_exec_env_t e) { wplug_t *w = W(e); return HAS(w, now_us) ? w->api->now_us() : 0; }
static uint32_t n_frame_us(wasm_exec_env_t e) { wplug_t *w = W(e); return HAS(w, frame_us) ? w->api->frame_us() : 0; }
static int32_t n_target_fps(wasm_exec_env_t e) { wplug_t *w = W(e); return HAS(w, target_fps) ? w->api->target_fps() : 0; }
static int32_t n_send(wasm_exec_env_t e, const char *plugin, const char *topic, void *d, uint32_t n) { wplug_t *w = W(e); return HAS(w, send) ? w->api->send(plugin, topic, n ? d : NULL, n) : -1; }
static int32_t n_plugin_info(wasm_exec_env_t e, int32_t i, char *name, uint32_t cap, void *on, uint32_t onn) {
    wplug_t *w = W(e);
    if (!HAS(w, plugin_info)) return -1;
    int o = 0;
    const int r = w->api->plugin_info(i, cap ? name : NULL, cap, &o);
    if (onn >= sizeof o) memcpy(on, &o, sizeof o);
    return r;
}
static int32_t n_plugin_field(wasm_exec_env_t e, int32_t i, int32_t f, char *buf, uint32_t cap) { wplug_t *w = W(e); return HAS(w, plugin_field) ? w->api->plugin_field(i, f, cap ? buf : NULL, cap) : -1; }
static uint32_t n_extra_alloc_cpu(wasm_exec_env_t e, uint32_t n) { wplug_t *w = W(e); return HAS(w, extra_alloc_cpu) ? w->api->extra_alloc_cpu(n) : 0; }
static int32_t n_net_open(wasm_exec_env_t e, int32_t kind, const char *host, int32_t port) { wplug_t *w = W(e); return HAS(w, net_open) ? w->api->net_open(kind, host, port) : -1; }
static int32_t n_net_listen(wasm_exec_env_t e, int32_t kind, int32_t port) { wplug_t *w = W(e); return HAS(w, net_listen) ? w->api->net_listen(kind, port) : -1; }
static int32_t n_net_send_to(wasm_exec_env_t e, int32_t h, const char *host, int32_t port, const void *data, uint32_t n) { wplug_t *w = W(e); return HAS(w, net_send_to) ? w->api->net_send_to(h, host, port, data, n) : -1; }
static int32_t n_net_recv_from(wasm_exec_env_t e, int32_t h, void *buf, uint32_t cap, char *host, uint32_t hcap, void *port, uint32_t pn) {
    wplug_t *w = W(e);
    if (!HAS(w, net_recv_from)) return -1;
    int p = 0;
    const int r = w->api->net_recv_from(h, buf, cap, hcap ? host : NULL, hcap, &p);
    if (pn >= sizeof p) memcpy(port, &p, sizeof p);
    return r;
}
static int32_t n_perf_stats(wasm_exec_env_t e, void *out, uint32_t n) {
    wplug_t *w = W(e);
    return HAS(w, perf_stats) && out ? w->api->perf_stats((psp2i_perf *)out, n) : -1;
}
static int32_t n_audio_take(wasm_exec_env_t e, int32_t ch, void *buf, uint32_t n) {
    wplug_t *w = W(e);
    return HAS(w, audio_take) ? w->api->audio_take(ch, n >= 4 ? (int16_t *)buf : NULL, n / 4) : -1;
}
static int32_t n_net_peer(wasm_exec_env_t e, int32_t h, char *host, uint32_t cap, void *port, uint32_t pn) {
    wplug_t *w = W(e);
    if (!HAS(w, net_peer)) return -1;
    int p = 0;
    const int r = w->api->net_peer(h, cap ? host : NULL, cap, &p);
    if (pn >= sizeof p) memcpy(port, &p, sizeof p);
    return r;
}
static int32_t n_net_accept(wasm_exec_env_t e, int32_t h) { wplug_t *w = W(e); return HAS(w, net_accept) ? w->api->net_accept(h) : -1; }
static int32_t n_net_send(wasm_exec_env_t e, int32_t h, void *d, uint32_t n) { wplug_t *w = W(e); return HAS(w, net_send) ? w->api->net_send(h, d, n) : -1; }
static int32_t n_net_recv(wasm_exec_env_t e, int32_t h, void *d, uint32_t cap) { wplug_t *w = W(e); return HAS(w, net_recv) ? w->api->net_recv(h, d, cap) : -1; }
static void n_net_close(wasm_exec_env_t e, int32_t h) { wplug_t *w = W(e); if (HAS(w, net_close)) w->api->net_close(h); }
static int32_t n_peer_send(wasm_exec_env_t e, int32_t to, void *d, uint32_t n) { wplug_t *w = W(e); return HAS(w, peer_send) ? w->api->peer_send(to, n ? d : NULL, n) : -1; }
static int32_t n_players(wasm_exec_env_t e, void *ids, uint32_t nbytes, void *self, uint32_t sn) {
    wplug_t *w = W(e);
    if (!HAS(w, players)) return 0;
    int buf[64], me = 0;
    const int max = (int)(nbytes / 4u > 64u ? 64u : nbytes / 4u);
    const int r = w->api->players(max ? buf : NULL, max, &me);
    if (max) memcpy(ids, buf, (size_t)(r < max ? (r > 0 ? r : 0) : max) * 4u);
    if (sn >= sizeof me) memcpy(self, &me, sizeof me);
    return r;
}
static int32_t n_stash_put(wasm_exec_env_t e, void *d, uint32_t n) { wplug_t *w = W(e); return HAS(w, stash_put) ? w->api->stash_put(n ? d : NULL, n) : -1; }
static int32_t n_stash_get(wasm_exec_env_t e, void *d, uint32_t cap) { wplug_t *w = W(e); return HAS(w, stash_get) ? w->api->stash_get(cap ? d : NULL, cap) : -1; }
static void n_log_level(wasm_exec_env_t e, int32_t level, const char *text, uint32_t len) {
    wplug_t *w = W(e);
    if (HAS(w, log_level)) w->api->log_level(level, "%.*s", (int)len, text);
    else w->api->log("%.*s", (int)len, text);
}

#define SYM(name, sig) { #name, (void *)n_##name, sig, NULL }
static NativeSymbol g_syms[] = {
    SYM(api_version, "()i"),
    SYM(get_string, "(i*~)i"),
    SYM(set_info, "($$)"),
    SYM(set_meta, "($$$)"),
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
    SYM(extra_alloc, "(i)i"), SYM(extra_free, "(i)"), SYM(call_guest_ex, "(i*~*~)i"),
    SYM(fpr, "(i)f"), SYM(set_fpr, "(if)"), SYM(texture_find, "($)i"), SYM(texture_replace, "($*~ii)i"), SYM(wait_us, "(i)i"), SYM(job_start, "(i*~)i"), SYM(job_state, "(i)i"), SYM(job_result, "(i*~)i"), SYM(job_output, "(*~)i"),
    SYM(unregister, "(iii)i"), SYM(call_firmware, "(i*~)i"),
    SYM(readf, "(i)f"), SYM(writef, "(if)"), SYM(read64, "(i)I"), SYM(write64, "(iI)"),
    SYM(mem_valid, "(ii)i"), SYM(mem_find, "(ii*~*~i)i"),
    SYM(watch, "(iiii)i"), SYM(unwatch, "(i)i"), SYM(on_event, "(iii)i"),
    SYM(pad, "(*~)i"), SYM(controller, "(*~)i"), SYM(key, "(i)i"), SYM(mouse, "(*~)i"), SYM(screen_size, "(*~)i"),
    SYM(image_new, "(*~ii)i"), SYM(image_free, "(i)"), SYM(draw_image, "(iiiiii)"), SYM(draw_rect, "(iiiii)"),
    SYM(draw_text, "(ii$ii)"), SYM(texture_read, "($*~*~)i"), SYM(toast, "($i)"),
    SYM(choose, "($*~iii)i"), SYM(menu_add, "(i$*~iiii)i"), SYM(menu_set, "(ii)i"),
    SYM(sound_play, "(*~iiiii)i"), SYM(sound_stop, "(i)"), SYM(sound_volume, "(ii)"),
    SYM(file_redirect, "($$)i"), SYM(file_add, "($*~)i"), SYM(setting_set, "($$i)i"),
    SYM(job_cancel, "(i)i"), SYM(job_cancelled, "()i"), SYM(job_progress, "(ii)i"),
    SYM(now_us, "()I"), SYM(frame_us, "()i"), SYM(target_fps, "()i"),
    SYM(send, "($$*~)i"), SYM(plugin_info, "(i*~*~)i"), SYM(plugin_field, "(ii*~)i"), SYM(extra_alloc_cpu, "(i)i"),
    SYM(net_open, "(i$i)i"), SYM(net_listen, "(ii)i"), SYM(net_accept, "(i)i"),
    SYM(net_send, "(i*~)i"), SYM(net_recv, "(i*~)i"), SYM(net_close, "(i)"), SYM(net_send_to, "(i$i*~)i"), SYM(net_recv_from, "(i*~*~*~)i"), SYM(net_peer, "(i*~*~)i"), SYM(perf_stats, "(*~)i"), SYM(audio_take, "(i*~)i"),
    SYM(peer_send, "(i*~)i"), SYM(players, "(*~*~)i"),
    SYM(stash_put, "(*~)i"), SYM(stash_get, "(*~)i"), SYM(log_level, "(i*~)"),
};

static int runtime_up(const psp2i_api *api) {
    static int state;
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

static int make_dirs(const char *path) {
    char p[1100];
    snprintf(p, sizeof p, "%s", path);
    for (char *s = p + 1; ; s++) {
        const char c = *s;
        if (c != '/' && c != '\\' && c) continue;
        *s = 0;
        if (!is_dir(p)) {
#ifdef _WIN32
            CreateDirectoryA(p, NULL);
#else
            mkdir(p, 0777);
#endif
        }
        if (!c) break;
        *s = c;
    }
    return is_dir(path);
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

int plugins_wasm_busy(void *handle) {
    const wplug_t *w = (const wplug_t *)handle;
    return w && (any_inside(w) || jobs_now((wplug_t *)w) > 0);
}

void plugins_wasm_free(void *handle) {
    wplug_t *w = (wplug_t *)handle;
    if (!w) return;
    while (jobs_now(w) > 0) {
#ifdef _WIN32
        Sleep(1);
#else
        usleep(1000);
#endif
    }
    for (int i = 0; i < w->nctx; i++) { wasm_runtime_destroy_exec_env(w->ctx[i]->env); free(w->ctx[i]); }
    free(w->ctx);
    if (w->inst) wasm_runtime_deinstantiate(w->inst);
    if (w->mod) wasm_runtime_unload(w->mod);
    for (int i = 0; i < w->nrecs; i++) free(w->recs[i]);
    free(w->recs);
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

    snprintf(w->map[0], sizeof w->map[0], "/game::%s", api->game_dir);
    w->maps[w->nmaps++] = w->map[0];
    if (api->save_dir && api->save_dir[0] && (is_dir(api->save_dir) || make_dirs(api->save_dir))) {
        snprintf(w->map[1], sizeof w->map[1], "/ms::%s", api->save_dir);
        w->maps[w->nmaps++] = w->map[1];
        w->has_ms = 1;
    }
    {
        const char *b = path;
        for (const char *q = path; *q; q++) if (*q == '/' || *q == '\\') b = q + 1;
        char stem[260];
        snprintf(stem, sizeof stem, "%s", b);
        char *dot = strrchr(stem, '.');
        if (dot) *dot = 0;
        if (HAS(w, data_dir) && api->data_dir && api->data_dir[0]) { snprintf(w->dir_data, sizeof w->dir_data, "%s/%s", api->data_dir, stem); make_dirs(w->dir_data); }
        if (HAS(w, tmp_dir) && api->tmp_dir && api->tmp_dir[0]) { snprintf(w->dir_tmp, sizeof w->dir_tmp, "%s/%s", api->tmp_dir, stem); make_dirs(w->dir_tmp); }
    }
    if (is_dir(w->dir_data)) {
        snprintf(w->map[w->nmaps], sizeof w->map[0], "/data::%s", w->dir_data);
        w->maps[w->nmaps] = w->map[w->nmaps]; w->nmaps++;
    } else w->dir_data[0] = 0;
    if (is_dir(w->dir_tmp)) {
        snprintf(w->map[w->nmaps], sizeof w->map[0], "/tmp::%s", w->dir_tmp);
        w->maps[w->nmaps] = w->map[w->nmaps]; w->nmaps++;
    } else w->dir_tmp[0] = 0;
    wasm_runtime_set_wasi_args(w->mod, NULL, 0, (const char **)w->maps, (uint32_t)w->nmaps, NULL, 0, NULL, 0);

    w->inst = inst_new(w->mod, err, sizeof err);
    if (!w->inst) { api->log("could not be started: %s", err); plugins_wasm_free(w); return -1; }
    wasm_runtime_set_custom_data(w->inst, w);
    w->f_init = wasm_runtime_lookup_function(w->inst, "psp2i_wasm_init");
    w->f_hook = wasm_runtime_lookup_function(w->inst, "psp2i_wasm_hook");
    w->f_event = wasm_runtime_lookup_function(w->inst, "psp2i_wasm_event");
    w->f_event3 = wasm_runtime_lookup_function(w->inst, "psp2i_wasm_event3");
    w->f_msg = wasm_runtime_lookup_function(w->inst, "psp2i_wasm_msg");
    if (!w->f_init || !w->f_hook || !w->f_event) {
        api->log("has no psp2i_wasm_init / _hook / _event (not built with psp2i_plugin.h?)");
        plugins_wasm_free(w);
        return -1;
    }
    {
        WASMModuleInstance *m = (WASMModuleInstance *)w->inst;
        const uint32_t s = m->module->aux_stack_size;
        w->region = s < MIN_REGION ? MIN_REGION : s > MAX_REGION ? MAX_REGION : s;
    }
    *handle = w;
    uint32_t argv[1] = { 0 };
    if (!enter(w, w->f_init, 0, argv)) return 1;
    info->name = w->name[0] ? w->name : NULL;
    info->version = w->version;
    info->author = w->author;
    info->description = w->description;
    info->requires = w->requires;
    return (int)(int32_t)argv[0];
}
