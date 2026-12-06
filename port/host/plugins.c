/* plugins.c -- loads the plugins in <game_dir>/plugins and runs what they
 * register (the interface: psp2i_plugin.h). A plugin is a WebAssembly module
 * (.wasm, every platform; run by plugins_wasm.c) or a native library (.dll on
 * Windows, .so elsewhere).
 *
 * Firmware overrides and function hooks are chained: each overridden NID or
 * hooked address gets one slot, a fixed C function that the toolkit calls in
 * place of what was there. The slot runs the plugins' handlers newest first;
 * a handler's call->original(call) steps to the next one, and after the last
 * to what the slot replaced (the port's hook or the toolkit's handler), then
 * the game's own code. The position in the chain travels in the psp2i_call
 * itself, so a handler that waits (the game switches threads) or recurses
 * keeps its place.
 *
 * Registrations made during a plugin's init are held until init returns 0,
 * so a plugin that refuses to load leaves nothing behind. */

#include "plugins.h"
#include "modelx.h"
#include "psp2i_plugin.h"
#ifdef PSP2I_WASM_PLUGINS
#  include "plugins_wasm.h"
#endif

#include <psprecomp/cpu.h>
#include <psprecomp/dispatch.h>
#include <psprecomp/hle.h>
#include <psprecomp/mem.h>

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#  define WIN32_LEAN_AND_MEAN
#  include <windows.h>
#else
#  include <dirent.h>
#  include <dlfcn.h>
#endif

/* Any number of plugins, each with any number of registrations. Game
 * function hooks have no limit (one handler, hk_any, finds its chain by the
 * hooked address); firmware overrides have fixed slots, one C function each
 * (below): 64 overridden NIDs in all, however many plugins share them. */
#define MAX_SLOTS     64              /* overridden NIDs */

/* A growing array: *p with *cap entries of `size`, room for one more. */
static int grow(void **p, int *cap, int n, size_t size) {
    if (n < *cap) return 1;
    const int c = *cap ? *cap * 2 : 8;
    void *q = realloc(*p, (size_t)c * size);
    if (!q) return 0;
    *p = q; *cap = c;
    return 1;
}

typedef struct { psp2i_hook_fn fn; void *user; int plugin; } link_t;
typedef struct {
    uint32_t    target;
    psp_hle_fn  prev_fw;              /* firmware slot: the handler it replaced */
    psp_hook_fn prev_hook;            /* hook slot: the port's hook it replaced */
    link_t     *link;
    int         nlink, clink;
} slot_t;
typedef struct { psp2i_event_fn fn; void *user; int plugin; } event_t;

#define PLUGIN_LINES   4              /* overlay_text lines per plugin */
#define PLUGIN_PACKS   8              /* content packs per plugin */
#define PLUGIN_OPTIONS 8              /* host_option values per plugin */
typedef struct { char text[96]; uint32_t rgb; } line_t;
typedef struct { char name[32]; int value; } option_t;
typedef struct {
    int   state;                      /* 0 none, 1 waiting to be shown, 2 shown, 3 answered */
    char  title[64], opt[2][32], desc[2][64];
    psp2i_int_fn fn;
    void *user;
    int   answer;
} ask_t;

typedef struct {
    char  file[260];
    char  name[64];
    char  version[32];
    void *lib;
    void *wasm;                         /* a .wasm plugin (plugins_wasm.c) */
    uint8_t sha256[32];                 /* of the file: who it is, for other players */
    int   user_on;                      /* switched on in the menu (PLUGINS) */
    int   host_ok;                      /* allowed in the ad hoc session (plugins_restrict) */
    volatile int on;                    /* runs: user_on && host_ok */
    int   was_on;                       /* `on` as on_enable last heard it */
    char *ini;                          /* plugins/<stem>.ini, "key=value" lines (NULL: none) */
    ask_t ask;
    line_t line[PLUGIN_LINES];
    char  pack[PLUGIN_PACKS][256];
    int   npack;
    uint32_t switches;                  /* psp_switch ids this plugin turned on */
    option_t opt[PLUGIN_OPTIONS];
    int   nopt;
    uint32_t pressed;                   /* buttons pressed since its last buttons() */
    psp2i_int_fn enable_fn[4];
    void *enable_user[4];
    int   nenable;
} plugin_t;

enum { P_FIRMWARE, P_HOOK, P_FRAME, P_EXIT };
typedef struct { int kind; uint32_t target; void *fn; void *user; } pending_t;

static plugin_t *g_plug;
static int       g_nplug, g_cplug;
static slot_t    g_fw[MAX_SLOTS];
static int       g_nfw;
static slot_t  **g_hk;                /* hooked game functions, any number */
static int       g_nhk, g_chk;
static event_t  *g_frame, *g_exit;
static int       g_nframe, g_cframe, g_nexit, g_cexit;
static pending_t *g_pend;
static int       g_npend, g_cpend;
static int       g_in_init;           /* registrations allowed */
static int       g_cur = -1;          /* the plugin being called (for log) */
static char      g_game_dir[600], g_plugin_dir[640], g_build[96], g_save_dir[700];
static char      g_off[1024];         /* files switched off in the menu, "a.dll|b.dll" */
static psp2i_api g_api;

/* ---- the API's functions ---- */

static void api_log(const char *fmt, ...) {
    char line[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    const size_t n = strlen(line);
    fprintf(stderr, "plugin %s: %s%s", g_cur >= 0 ? g_plug[g_cur].name : "?", line,
            n && line[n - 1] == '\n' ? "" : "\n");
}

static uint8_t  api_read8(uint32_t a)  { return psp_read8(a); }
static uint16_t api_read16(uint32_t a) { return psp_read16(a); }
static uint32_t api_read32(uint32_t a) { return psp_read32(a); }
static void     api_write8(uint32_t a, uint8_t v)   { psp_write8(a, v); }
static void     api_write16(uint32_t a, uint16_t v) { psp_write16(a, v); }
static void     api_write32(uint32_t a, uint32_t v) { psp_write32(a, v); }
static void    *api_mem_ptr(uint32_t a, uint32_t n) { return psp_mem_ptr(a, n); }
static uint32_t api_reg(int r)  { return r >= 0 && r < 32 ? psp_cpu.r[r] : 0; }
static void     api_set_reg(int r, uint32_t v) { if (r > 0 && r < 32) psp_cpu.r[r] = v; }
static uint32_t api_arg(int n)  { return n >= 0 && n < 8 ? psp_arg(n) : 0; }
static void     api_ret(uint32_t v) { psp_ret(v); }
static uint32_t api_call_guest(uint32_t f, uint32_t a0, uint32_t a1, uint32_t a2) { return psp_call_guest(f, a0, a1, a2); }
static int api_read_bytes(uint32_t a, void *dst, uint32_t n) {
    void *p = n ? psp_mem_ptr(a, n) : NULL;
    if (n && !p) return -1;
    if (n) memcpy(dst, p, n);
    return 0;
}
static int api_write_bytes(uint32_t a, const void *src, uint32_t n) {
    void *p = n ? psp_mem_ptr(a, n) : NULL;
    if (n && !p) return -1;
    if (n) memcpy(p, src, n);
    return 0;
}

/* Every game function has a hook point (allegrexrecomp emit --hook-all)
 * but tail-call cycle members. */
static int api_is_hookable(uint32_t addr) { return psp_hook_hookable(addr); }

static int pend(int kind, uint32_t target, void *fn, void *user) {
    if (!g_in_init || !fn || !grow((void **)&g_pend, &g_cpend, g_npend, sizeof *g_pend)) return -1;
    g_pend[g_npend].kind = kind; g_pend[g_npend].target = target;
    g_pend[g_npend].fn = fn; g_pend[g_npend].user = user;
    g_npend++;
    return 0;
}
static int api_override_firmware(uint32_t nid, psp2i_hook_fn fn, void *user) { return pend(P_FIRMWARE, nid, (void *)fn, user); }
static int api_hook_function(uint32_t addr, psp2i_hook_fn fn, void *user) {
    if (!api_is_hookable(addr)) {
        api_log("0x%08X has no hook point (not a function start, or in a tail-call cycle); not hooked", addr);
        return -1;
    }
    return pend(P_HOOK, addr, (void *)fn, user);
}
static int api_on_frame(psp2i_event_fn fn, void *user) { return pend(P_FRAME, 0, (void *)fn, user); }

/* ---- general services (the later part of psp2i_api) ---- */

static plugin_t *cur_plugin(void) { return g_cur >= 0 && g_cur < g_nplug + (g_in_init ? 1 : 0) ? &g_plug[g_cur] : NULL; }

static uint64_t api_vblank_count(void) { return psp_sched_vblank_count(); }
static uint32_t api_guest_alloc(uint32_t n) { return n ? psp_sysmem_alloc(n, 1) : 0; }
static void     api_guest_free(uint32_t a) { if (a) psp_sysmem_release(a); }

static int api_ask(const char *t, const char *o1, const char *d1, const char *o2, const char *d2, psp2i_int_fn fn, void *user) {
    plugin_t *p = cur_plugin();
    if (!p || !fn) return -1;
    if (p->ask.state == 1 || p->ask.state == 2) return -1;
    ask_t *a = &p->ask;
    snprintf(a->title, sizeof a->title, "%s", t ? t : "");
    snprintf(a->opt[0], sizeof a->opt[0], "%s", o1 ? o1 : "");
    snprintf(a->opt[1], sizeof a->opt[1], "%s", o2 ? o2 : "");
    snprintf(a->desc[0], sizeof a->desc[0], "%s", d1 ? d1 : "");
    snprintf(a->desc[1], sizeof a->desc[1], "%s", d2 ? d2 : "");
    a->fn = fn; a->user = user; a->answer = 0;
    a->state = 1;
    return 0;
}

static void api_overlay_text(int line, const char *text, uint32_t rgb) {
    plugin_t *p = cur_plugin();
    if (!p || line < 0 || line >= PLUGIN_LINES) return;
    snprintf(p->line[line].text, sizeof p->line[line].text, "%s", text ? text : "");
    p->line[line].rgb = rgb & 0xFFFFFFu;
}

static volatile uint32_t g_btn_held;
static uint32_t api_buttons(uint32_t *pressed) {
    plugin_t *p = cur_plugin();
    if (pressed) { *pressed = p ? p->pressed : 0; if (p) p->pressed = 0; }
    return g_btn_held;
}

static int api_setting(const char *key, char *out, uint32_t cap) {
    plugin_t *p = cur_plugin();
    if (!p || !p->ini || !key || !key[0]) return -1;
    const size_t kn = strlen(key);
    for (const char *l = p->ini; *l; ) {
        const char *e = strchr(l, '\n');
        const size_t n = e ? (size_t)(e - l) : strlen(l);
        while (*l == ' ' || *l == '\t') l++;
        if (!strncmp(l, key, kn)) {
            const char *v = l + kn;
            while (*v == ' ' || *v == '\t') v++;
            if (*v == '=') {
                v++;
                while (*v == ' ' || *v == '\t') v++;
                const char *end = e ? e : l + strlen(l);
                while (end > v && (end[-1] == '\r' || end[-1] == ' ' || end[-1] == '\t')) end--;
                const uint32_t len = (uint32_t)(end - v);
                if (cap) {
                    const uint32_t k = len < cap - 1 ? len : cap - 1;
                    memcpy(out, v, k);
                    out[k] = 0;
                }
                return (int)len;
            }
        }
        if (!e) break;
        (void)n;
        l = e + 1;
    }
    return -1;
}

static void ini_load(plugin_t *p) {
    char path[1000], stem[260];
    snprintf(stem, sizeof stem, "%s", p->file);
    char *dot = strrchr(stem, '.');
    if (dot) *dot = 0;
    snprintf(path, sizeof path, "%s/%s.ini", g_plugin_dir, stem);
    FILE *f = fopen(path, "rb");
    if (!f) return;
    fseek(f, 0, SEEK_END);
    const long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n > 0 && n < (1 << 20) && (p->ini = (char *)malloc((size_t)n + 1)) != NULL) {
        const size_t got = fread(p->ini, 1, (size_t)n, f);
        p->ini[got] = 0;
        for (char *c = p->ini; *c; c++) if (*c == '#' || *c == ';') {   /* comments: to the line's end */
            while (*c && *c != '\n') *c++ = ' ';
            if (!*c) break;
        }
        fprintf(stderr, "plugins: %s: settings from %s\n", p->file, path);
    }
    fclose(f);
}

static int api_set_switch(int id, int on) {
    plugin_t *p = cur_plugin();
    if (!p || id < 0 || id >= 32) return -1;
    psp_switch[id] = (uint8_t)(on != 0);
    if (on) p->switches |= 1u << id; else p->switches &= ~(1u << id);
    return 0;
}
static int api_get_switch(int id) { return id >= 0 && id < 32 ? psp_switch[id] : 0; }

static const char *const HOST_OPTIONS[] = { "adhoc.auto_host", NULL };
static int api_host_option(const char *name, int value) {
    plugin_t *p = cur_plugin();
    if (!p || !name) return -1;
    int known = 0;
    for (int i = 0; HOST_OPTIONS[i]; i++) known |= !strcmp(HOST_OPTIONS[i], name);
    if (!known) return -1;
    for (int i = 0; i < p->nopt; i++) if (!strcmp(p->opt[i].name, name)) { p->opt[i].value = value; return 0; }
    if (p->nopt >= PLUGIN_OPTIONS) return -1;
    snprintf(p->opt[p->nopt].name, sizeof p->opt[0].name, "%s", name);
    p->opt[p->nopt++].value = value;
    return 0;
}

static int api_content_pack(const char *dir, int on) {
    plugin_t *p = cur_plugin();
    if (!p || !dir) return -1;
    int k = 0;
    while (k < p->npack && strcmp(p->pack[k], dir)) k++;
    if (on && k == p->npack && p->npack >= PLUGIN_PACKS) return -1;
    if (modelx_pack(dir, on) != 0) return -1;
    if (on && k == p->npack) snprintf(p->pack[p->npack++], sizeof p->pack[0], "%s", dir);
    if (!on && k < p->npack) { memmove(p->pack[k], p->pack[k + 1], (size_t)(p->npack - k - 1) * sizeof p->pack[0]); p->npack--; }
    return 0;
}
static int api_content_owns(uint32_t obj) { return modelx_pack_owns(obj); }

static int api_on_enable(psp2i_int_fn fn, void *user) {
    plugin_t *p = cur_plugin();
    if (!g_in_init || !p || !fn || p->nenable >= 4) return -1;
    p->enable_fn[p->nenable] = fn;
    p->enable_user[p->nenable++] = user;
    return 0;
}

static psp2i_write_fn g_tw_fn;
static void *g_tw_user;
static int g_tw_plugin = -1;
static void tw_hook(uint32_t addr, uint32_t width, uint32_t value) {
    if (!g_tw_fn || g_tw_plugin < 0 || !g_plug[g_tw_plugin].on) return;
    const int was = g_cur;
    g_cur = g_tw_plugin;
    g_tw_fn(addr, width, value, g_tw_user);
    g_cur = was;
}
static int api_trace_writes(psp2i_write_fn fn, void *user) {
    if (g_cur < 0) return -1;
    if (g_tw_plugin >= 0 && g_tw_plugin != g_cur) return -1;
    g_tw_fn = fn; g_tw_user = user;
    g_tw_plugin = fn ? g_cur : -1;
    psp_mem_trace_writes(fn ? tw_hook : NULL);
    return 0;
}

/* A plugin went off: what it changed in the port is undone (its hooks and
 * frame callbacks already pass it by), then it is told; on again: told. */
static void enable_changed(int i) {
    plugin_t *p = &g_plug[i];
    const int on = p->on != 0;
    if (on == p->was_on) return;
    p->was_on = on;
    const int was = g_cur;
    g_cur = i;
    if (!on) {
        for (int k = 0; k < p->npack; k++) modelx_pack(p->pack[k], 0);
        p->npack = 0;
        for (int id = 0; id < 32; id++) if (p->switches & (1u << id)) psp_switch[id] = 0;
        p->switches = 0;
        for (int k = 0; k < PLUGIN_LINES; k++) p->line[k].text[0] = 0;
        p->nopt = 0;
        if (p->ask.state == 1) p->ask.state = 0;          /* not shown yet: dropped */
        if (g_tw_plugin == i) { g_tw_fn = NULL; g_tw_plugin = -1; psp_mem_trace_writes(NULL); }
    }
    for (int k = 0; k < p->nenable; k++) p->enable_fn[k](on, p->enable_user[k]);
    g_cur = was;
}
static int api_on_exit(psp2i_event_fn fn, void *user)  { return pend(P_EXIT, 0, (void *)fn, user); }

/* ---- the chains ---- */

static void run_link(slot_t *s, int depth, uint32_t target, void (*next)(psp2i_call *), void (*orig)(void)) {
    psp2i_call c;
    c.target = target;
    c.original = next;
    c.priv[0] = s;
    c.priv[1] = (void *)(intptr_t)depth;
    c.priv[2] = (void *)orig;
    const int was = g_cur;
    g_cur = s->link[depth].plugin;
    s->link[depth].fn(&c, s->link[depth].user);
    g_cur = was;
}

/* The next plugin down the chain that is on, below `depth`; -1 none. */
static int next_on(const slot_t *s, int depth) {
    for (int d = depth - 1; d >= 0; d--) if (g_plug[s->link[d].plugin].on) return d;
    return -1;
}

static void fw_base(slot_t *s) {
    if (s->prev_fw) s->prev_fw();
    else psp_ret(0);                  /* a NID nothing handled before */
}

static void hk_base(slot_t *s, void (*orig)(void)) {
    if (s->prev_hook) s->prev_hook(orig);
    else orig();
}

static void fw_next(psp2i_call *c) {
    slot_t *s = (slot_t *)c->priv[0];
    const int d = next_on(s, (int)(intptr_t)c->priv[1]);
    if (d >= 0) run_link(s, d, c->target, fw_next, NULL);
    else fw_base(s);
}

static void hk_next(psp2i_call *c) {
    slot_t *s = (slot_t *)c->priv[0];
    void (*orig)(void) = (void (*)(void))c->priv[2];
    const int d = next_on(s, (int)(intptr_t)c->priv[1]);
    if (d >= 0) run_link(s, d, c->target, hk_next, orig);
    else hk_base(s, orig);
}

static void fw_run(int k) {
    slot_t *s = &g_fw[k];
    const int d = next_on(s, s->nlink);
    if (d >= 0) run_link(s, d, s->target, fw_next, NULL);
    else fw_base(s);
}

/* Hooked game functions by address: open addressing, rebuilt as it grows. */
static int *g_hk_map;                 /* index + 1 into g_hk; 0 = empty */
static uint32_t g_hk_mask;

static uint32_t hk_hash(uint32_t a) { return ((a >> 2) * 2654435761u) & g_hk_mask; }

static slot_t *hk_slot(uint32_t addr) {
    if (!g_hk_map) return NULL;
    for (uint32_t i = hk_hash(addr);; i = (i + 1) & g_hk_mask) {
        const int k = g_hk_map[i];
        if (!k) return NULL;
        if (g_hk[k - 1]->target == addr) return g_hk[k - 1];
    }
}

static int hk_map_rebuild(void) {
    uint32_t size = 64;
    while (size < (uint32_t)g_nhk * 2 + 2) size *= 2;
    int *m = (int *)calloc(size, sizeof *m);
    if (!m) return 0;
    free(g_hk_map);
    g_hk_map = m;
    g_hk_mask = size - 1;
    for (int k = 0; k < g_nhk; k++) {
        uint32_t i = hk_hash(g_hk[k]->target);
        while (m[i]) i = (i + 1) & g_hk_mask;
        m[i] = k + 1;
    }
    return 1;
}

/* The one handler of every hooked game function: psp_hook_addr names it. */
static void hk_any(void (*orig)(void)) {
    slot_t *s = hk_slot(psp_hook_addr);
    if (!s) { orig(); return; }
    const int d = next_on(s, s->nlink);
    if (d >= 0) run_link(s, d, s->target, hk_next, orig);
    else hk_base(s, orig);
}

/* One fixed function per slot (the toolkit's handlers take no context). */
#define FW(n) static void fw_##n(void) { fw_run(n); }
#define EACH(X) \
    X(0)  X(1)  X(2)  X(3)  X(4)  X(5)  X(6)  X(7)  X(8)  X(9)  X(10) X(11) X(12) X(13) X(14) X(15) \
    X(16) X(17) X(18) X(19) X(20) X(21) X(22) X(23) X(24) X(25) X(26) X(27) X(28) X(29) X(30) X(31) \
    X(32) X(33) X(34) X(35) X(36) X(37) X(38) X(39) X(40) X(41) X(42) X(43) X(44) X(45) X(46) X(47) \
    X(48) X(49) X(50) X(51) X(52) X(53) X(54) X(55) X(56) X(57) X(58) X(59) X(60) X(61) X(62) X(63)
EACH(FW)
#define FW_PTR(n) fw_##n,
static const psp_hle_fn  FW_SLOT[MAX_SLOTS] = { EACH(FW_PTR) };

static void fw_install(int k) {
    slot_t *s = &g_fw[k];
    s->prev_fw = psp_hle_replace(s->target, FW_SLOT[k]);
    if (!s->prev_fw) psp_hle_register_unnamed(s->target, "plugin", FW_SLOT[k]);
}

static int push_link(slot_t *s, psp2i_hook_fn fn, void *user, int plugin) {
    if (!grow((void **)&s->link, &s->clink, s->nlink, sizeof *s->link)) return -1;
    s->link[s->nlink].fn = fn;
    s->link[s->nlink].user = user;
    s->link[s->nlink].plugin = plugin;
    s->nlink++;
    return 0;
}

static int add_fw_link(uint32_t nid, psp2i_hook_fn fn, void *user, int plugin) {
    int k = 0;
    while (k < g_nfw && g_fw[k].target != nid) k++;
    if (k == g_nfw) {
        if (g_nfw >= MAX_SLOTS) return -1;
        memset(&g_fw[k], 0, sizeof g_fw[k]);
        g_fw[k].target = nid;
        g_nfw++;
        fw_install(k);
    }
    return push_link(&g_fw[k], fn, user, plugin);
}

static int add_hook_link(uint32_t addr, psp2i_hook_fn fn, void *user, int plugin) {
    slot_t *s = hk_slot(addr);
    if (!s) {
        if (!grow((void **)&g_hk, &g_chk, g_nhk, sizeof *g_hk)) return -1;
        s = (slot_t *)calloc(1, sizeof *s);
        if (!s) return -1;
        s->target = addr;
        g_hk[g_nhk++] = s;
        if (!hk_map_rebuild()) { free(s); g_nhk--; return -1; }
        s->prev_hook = psp_hook_find(addr);       /* the port's own hook, if any */
        psp_hook_set(addr, hk_any);
    }
    return push_link(s, fn, user, plugin);
}

static void commit(int plugin) {
    int nf = 0, nh = 0;
    for (int i = 0; i < g_npend; i++) {
        const pending_t *p = &g_pend[i];
        switch (p->kind) {
        case P_FIRMWARE:
            if (add_fw_link(p->target, (psp2i_hook_fn)p->fn, p->user, plugin) == 0) nf++;
            else api_log("firmware 0x%08X: no room, not overridden", p->target);
            break;
        case P_HOOK:
            if (add_hook_link(p->target, (psp2i_hook_fn)p->fn, p->user, plugin) == 0) nh++;
            else api_log("0x%08X: no room, not hooked", p->target);
            break;
        case P_FRAME:
            if (grow((void **)&g_frame, &g_cframe, g_nframe, sizeof *g_frame)) { g_frame[g_nframe].fn = (psp2i_event_fn)p->fn; g_frame[g_nframe].user = p->user; g_frame[g_nframe].plugin = plugin; g_nframe++; }
            break;
        case P_EXIT:
            if (grow((void **)&g_exit, &g_cexit, g_nexit, sizeof *g_exit)) { g_exit[g_nexit].fn = (psp2i_event_fn)p->fn; g_exit[g_nexit].user = p->user; g_exit[g_nexit].plugin = plugin; g_nexit++; }
            break;
        }
    }
    fprintf(stderr, "plugins: %s %s loaded (%s): %d firmware overrides, %d function hooks\n",
            g_plug[plugin].name, g_plug[plugin].version, g_plug[plugin].file, nf, nh);
}

/* ---- SHA-256 (FIPS 180-4): a plugin file's identity ---- */

typedef struct { uint32_t h[8]; uint8_t buf[64]; uint64_t len; uint32_t n; } sha256_t;

static const uint32_t SHA_K[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
};
#define ROR(x, n) (((x) >> (n)) | ((x) << (32 - (n))))

static void sha_block(sha256_t *s, const uint8_t *p) {
    uint32_t w[64];
    for (int i = 0; i < 16; i++)
        w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 | (uint32_t)p[4 * i + 2] << 8 | p[4 * i + 3];
    for (int i = 16; i < 64; i++) {
        const uint32_t s0 = ROR(w[i - 15], 7) ^ ROR(w[i - 15], 18) ^ (w[i - 15] >> 3);
        const uint32_t s1 = ROR(w[i - 2], 17) ^ ROR(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = s->h[0], b = s->h[1], c = s->h[2], d = s->h[3], e = s->h[4], f = s->h[5], g = s->h[6], h = s->h[7];
    for (int i = 0; i < 64; i++) {
        const uint32_t t1 = h + (ROR(e, 6) ^ ROR(e, 11) ^ ROR(e, 25)) + ((e & f) ^ (~e & g)) + SHA_K[i] + w[i];
        const uint32_t t2 = (ROR(a, 2) ^ ROR(a, 13) ^ ROR(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
        h = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
    }
    s->h[0] += a; s->h[1] += b; s->h[2] += c; s->h[3] += d;
    s->h[4] += e; s->h[5] += f; s->h[6] += g; s->h[7] += h;
}

static void sha_init(sha256_t *s) {
    static const uint32_t H0[8] = { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 };
    memcpy(s->h, H0, sizeof H0);
    s->len = 0;
    s->n = 0;
}

static void sha_add(sha256_t *s, const uint8_t *p, size_t n) {
    s->len += n;
    while (n) {
        const size_t k = 64 - s->n < n ? 64 - s->n : n;
        memcpy(s->buf + s->n, p, k);
        s->n += (uint32_t)k; p += k; n -= k;
        if (s->n == 64) { sha_block(s, s->buf); s->n = 0; }
    }
}

static void sha_done(sha256_t *s, uint8_t out[32]) {
    const uint64_t bits = s->len * 8;
    const uint8_t one = 0x80, zero = 0;
    sha_add(s, &one, 1);
    while (s->n != 56) sha_add(s, &zero, 1);
    uint8_t l[8];
    for (int i = 0; i < 8; i++) l[i] = (uint8_t)(bits >> (56 - 8 * i));
    sha_add(s, l, 8);
    for (int i = 0; i < 8; i++) {
        out[4 * i] = (uint8_t)(s->h[i] >> 24); out[4 * i + 1] = (uint8_t)(s->h[i] >> 16);
        out[4 * i + 2] = (uint8_t)(s->h[i] >> 8); out[4 * i + 3] = (uint8_t)s->h[i];
    }
}

static int file_sha256(const char *path, uint8_t out[32]) {
    FILE *f = fopen(path, "rb");
    if (!f) { memset(out, 0, 32); return -1; }
    sha256_t s;
    sha_init(&s);
    static uint8_t b[16384];
    size_t n;
    while ((n = fread(b, 1, sizeof b, f)) > 0) sha_add(&s, b, n);
    fclose(f);
    sha_done(&s, out);
    return 0;
}

/* ---- loading ---- */

static void *lib_open(const char *path) {
#ifdef _WIN32
    return (void *)LoadLibraryExA(path, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
#else
    return dlopen(path, RTLD_NOW | RTLD_LOCAL);
#endif
}
static void *lib_sym(void *lib, const char *name) {
#ifdef _WIN32
    return (void *)GetProcAddress((HMODULE)lib, name);
#else
    return dlsym(lib, name);
#endif
}
static void lib_close(void *lib) {
#ifdef _WIN32
    FreeLibrary((HMODULE)lib);
#else
    dlclose(lib);
#endif
}

static int cmp_name(const void *a, const void *b) { return strcmp((const char *)a, (const char *)b); }

/* `file` is one of the names in g_off. */
static int switched_off(const char *file) {
    const size_t n = strlen(file);
    for (const char *s = g_off; *s; ) {
        const char *e = strchr(s, '|');
        const size_t l = e ? (size_t)(e - s) : strlen(s);
        if (l == n && !strncmp(s, file, n)) return 1;
        if (!e) break;
        s = e + 1;
    }
    return 0;
}

static int has_ext(const char *file, const char *ext) {
    const size_t l = strlen(file), e = strlen(ext);
    return l > e && !strcmp(file + l - e, ext);
}

#ifdef PSP2I_WASM_PLUGINS
static void load_wasm(const char *file, const char *path) {
    const int k = g_nplug;
    plugin_t *p = &g_plug[k];
    memset(p, 0, sizeof *p);
    snprintf(p->file, sizeof p->file, "%s", file);
    snprintf(p->name, sizeof p->name, "%s", file);
    p->user_on = !switched_off(file);
    p->host_ok = 1;
    p->on = p->user_on;
    p->was_on = p->on;
    file_sha256(path, p->sha256);
    ini_load(p);
    psp2i_plugin_info info = { NULL, NULL };
    void *w = NULL;
    g_npend = 0; g_in_init = 1; g_cur = k;
    const int rc = plugins_wasm_init(path, &g_api, &info, &w);
    g_in_init = 0; g_cur = -1;
    if (info.name && info.name[0]) snprintf(p->name, sizeof p->name, "%s", info.name);
    snprintf(p->version, sizeof p->version, "%s", info.version ? info.version : "");
    if (rc != 0) {
        if (rc > 0) fprintf(stderr, "plugins: %s refused to load (init returned %d); unloaded\n", file, rc);
        else fprintf(stderr, "plugins: %s could not be loaded\n", file);
        g_npend = 0;
        plugins_wasm_free(w);
        return;
    }
    p->wasm = w;
    g_nplug++;
    g_cur = k; commit(k); g_cur = -1;
    g_npend = 0;
    if (!p->user_on) fprintf(stderr, "plugins: %s is switched off (menu PLUGINS)\n", p->name);
}
#endif

static void load_one(const char *file) {
    if (!grow((void **)&g_plug, &g_cplug, g_nplug, sizeof *g_plug)) { fprintf(stderr, "plugins: %s skipped (no memory)\n", file); return; }
    char path[1000];
    snprintf(path, sizeof path, "%s/%s", g_plugin_dir, file);
    if (has_ext(file, ".wasm")) {
#ifdef PSP2I_WASM_PLUGINS
        load_wasm(file, path);
#else
        fprintf(stderr, "plugins: %s skipped (this build runs no WebAssembly plugins)\n", file);
#endif
        return;
    }
    void *lib = lib_open(path);
    if (!lib) { fprintf(stderr, "plugins: %s could not be loaded\n", file); return; }
    psp2i_plugin_init_fn init = (psp2i_plugin_init_fn)lib_sym(lib, PSP2I_PLUGIN_INIT_NAME);
    if (!init) {
        fprintf(stderr, "plugins: %s has no %s; skipped\n", file, PSP2I_PLUGIN_INIT_NAME);
        lib_close(lib);
        return;
    }
    const int k = g_nplug;
    plugin_t *p = &g_plug[k];
    memset(p, 0, sizeof *p);
    snprintf(p->file, sizeof p->file, "%s", file);
    snprintf(p->name, sizeof p->name, "%s", file);
    p->lib = lib;
    p->user_on = !switched_off(file);
    p->host_ok = 1;
    p->on = p->user_on;
    p->was_on = p->on;
    file_sha256(path, p->sha256);
    ini_load(p);
    psp2i_plugin_info info = { NULL, NULL };
    g_npend = 0; g_in_init = 1; g_cur = k;
    const int rc = init(&g_api, &info);
    g_in_init = 0; g_cur = -1;
    if (info.name && info.name[0]) snprintf(p->name, sizeof p->name, "%s", info.name);
    snprintf(p->version, sizeof p->version, "%s", info.version ? info.version : "");
    if (rc != 0) {
        fprintf(stderr, "plugins: %s refused to load (init returned %d); unloaded\n", file, rc);
        g_npend = 0;
        lib_close(lib);
        return;
    }
    g_nplug++;
    g_cur = k; commit(k); g_cur = -1;
    g_npend = 0;
    if (!p->user_on) fprintf(stderr, "plugins: %s is switched off (menu PLUGINS)\n", p->name);
}

void plugins_load(const char *game_dir, const char *build_name) {
    snprintf(g_game_dir, sizeof g_game_dir, "%s", game_dir);
    snprintf(g_plugin_dir, sizeof g_plugin_dir, "%s/plugins", game_dir);
    snprintf(g_build, sizeof g_build, "%s", build_name);
    psp_io_host_path("ms0:/", g_save_dir, sizeof g_save_dir);
    for (size_t l = strlen(g_save_dir); l > 3 && (g_save_dir[l - 1] == '/' || g_save_dir[l - 1] == '\\'); l--)
        g_save_dir[l - 1] = 0;
    memset(&g_api, 0, sizeof g_api);
    g_api.version = PSP2I_PLUGIN_API_VERSION;
    g_api.size = (uint32_t)sizeof g_api;
    g_api.build_name = g_build;
    g_api.game_dir = g_game_dir;
    g_api.plugin_dir = g_plugin_dir;
    g_api.log = api_log;
    g_api.read8 = api_read8; g_api.read16 = api_read16; g_api.read32 = api_read32;
    g_api.write8 = api_write8; g_api.write16 = api_write16; g_api.write32 = api_write32;
    g_api.mem_ptr = api_mem_ptr;
    g_api.reg = api_reg; g_api.set_reg = api_set_reg; g_api.arg = api_arg; g_api.ret = api_ret;
    g_api.override_firmware = api_override_firmware;
    g_api.hook_function = api_hook_function;
    g_api.is_hookable = api_is_hookable;
    g_api.call_guest = api_call_guest;
    g_api.on_frame = api_on_frame;
    g_api.on_exit = api_on_exit;
    g_api.save_dir = g_save_dir;
    g_api.read_bytes = api_read_bytes;
    g_api.write_bytes = api_write_bytes;
    g_api.vblank_count = api_vblank_count;
    g_api.guest_alloc = api_guest_alloc;
    g_api.guest_free = api_guest_free;
    g_api.ask = api_ask;
    g_api.overlay_text = api_overlay_text;
    g_api.buttons = api_buttons;
    g_api.setting = api_setting;
    g_api.set_switch = api_set_switch;
    g_api.get_switch = api_get_switch;
    g_api.host_option = api_host_option;
    g_api.content_pack = api_content_pack;
    g_api.content_owns = api_content_owns;
    g_api.on_enable = api_on_enable;
    g_api.trace_writes = api_trace_writes;

    typedef struct { char s[260]; } name_t;
    name_t *names = NULL;
    int n = 0, cap = 0;
#ifdef _WIN32
    char pat[700];
    snprintf(pat, sizeof pat, "%s\\*", g_plugin_dir);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return;            /* no plugins folder */
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && (has_ext(fd.cFileName, ".dll") || has_ext(fd.cFileName, ".wasm"))
            && grow((void **)&names, &cap, n, sizeof *names))
            snprintf(names[n++].s, sizeof names[0].s, "%s", fd.cFileName);
    } while (FindNextFileA(h, &fd));
    FindClose(h);
#else
    DIR *d = opendir(g_plugin_dir);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d))) {
        if ((has_ext(e->d_name, ".so") || has_ext(e->d_name, ".wasm")) && grow((void **)&names, &cap, n, sizeof *names))
            snprintf(names[n++].s, sizeof names[0].s, "%s", e->d_name);
    }
    closedir(d);
#endif
    if (!n) { free(names); return; }
    qsort(names, (size_t)n, sizeof names[0], cmp_name);   /* the same order every start */
    fprintf(stderr, "plugins: %d in %s (interface version %d)\n", n, g_plugin_dir, PSP2I_PLUGIN_API_VERSION);
    for (int i = 0; i < n; i++) load_one(names[i].s);
    free(names);
}

void plugins_after_boot(void) {
    for (int k = 0; k < g_nfw; k++) fw_install(k);
}

void plugins_vblank(void) {
    for (int i = 0; i < g_nplug; i++) {                     /* answers to plugins' questions */
        ask_t *a = &g_plug[i].ask;
        if (a->state != 3) continue;
        a->state = 0;
        if (!g_plug[i].on) continue;
        g_cur = i;
        a->fn(a->answer, a->user);
    }
    for (int i = 0; i < g_nframe; i++) {
        if (!g_plug[g_frame[i].plugin].on) continue;
        g_cur = g_frame[i].plugin;
        g_frame[i].fn(g_frame[i].user);
    }
    g_cur = -1;
}

void plugins_shutdown(void) {
    for (int i = 0; i < g_nexit; i++) {
        g_cur = g_exit[i].plugin;
        g_exit[i].fn(g_exit[i].user);
    }
    g_cur = -1;
}

int plugins_list(plugin_id *out, int max) {
    int n = 0;
    if (!out) { for (int i = 0; i < g_nplug; i++) n += g_plug[i].user_on != 0; return n; }
    for (int i = 0; i < g_nplug && n < max; i++) {
        if (!g_plug[i].user_on) continue;
        memset(&out[n], 0, sizeof out[n]);
        snprintf(out[n].name, sizeof out[n].name, "%s", g_plug[i].name);
        snprintf(out[n].version, sizeof out[n].version, "%s", g_plug[i].version);
        memcpy(out[n].sha256, g_plug[i].sha256, 32);
        n++;
    }
    return n;
}

int plugins_restrict(const plugin_id *allowed, int n) {
    int on = 0;
    for (int i = 0; i < g_nplug; i++) {
        int keep = n < 0;
        for (int k = 0; k < n && !keep; k++) keep = !memcmp(allowed[k].sha256, g_plug[i].sha256, 32);
        if (keep != g_plug[i].host_ok && g_plug[i].user_on)
            fprintf(stderr, "plugins: %s %s %s\n", g_plug[i].name, g_plug[i].version,
                    keep ? "on again" : "off (the host does not have this file)");
        g_plug[i].host_ok = keep;
        g_plug[i].on = g_plug[i].user_on && keep;
        enable_changed(i);
        on += g_plug[i].on;
    }
    return on;
}

void plugins_set_off(const char *files) { snprintf(g_off, sizeof g_off, "%s", files ? files : ""); }

void plugins_off_list(char *out, size_t n) {
    size_t len = 0;
    if (n) out[0] = 0;
    for (int i = 0; i < g_nplug; i++) {
        if (g_plug[i].user_on) continue;
        const int w = snprintf(out + len, n - len, "%s%s", len ? "|" : "", g_plug[i].file);
        if (w < 0 || (size_t)w >= n - len) break;
        len += (size_t)w;
    }
    snprintf(g_off, sizeof g_off, "%s", out);
}

int plugins_count(void) { return g_nplug; }
const char *plugins_label(int i) { return i >= 0 && i < g_nplug ? g_plug[i].name : ""; }
int plugins_enabled(int i) { return i >= 0 && i < g_nplug && g_plug[i].user_on; }

void plugins_enable(int i, int on) {
    if (i < 0 || i >= g_nplug) return;
    g_plug[i].user_on = on != 0;
    g_plug[i].on = g_plug[i].user_on && g_plug[i].host_ok;
    enable_changed(i);
    fprintf(stderr, "plugins: %s %s switched %s (menu PLUGINS)%s\n", g_plug[i].name, g_plug[i].version, on ? "on" : "off",
            on && !g_plug[i].host_ok ? "; stays off in this ad hoc session (the host does not have it)" : "");
}

/* ---- the port's side of the general services ---- */

void plugins_input(uint32_t held) {
    static uint32_t prev;
    const uint32_t now_down = held & ~prev;
    prev = held;
    g_btn_held = held;
    if (now_down) for (int i = 0; i < g_nplug; i++) g_plug[i].pressed |= now_down;
}

int plugins_ask_next(int *who, const char **title, const char **o1, const char **d1, const char **o2, const char **d2) {
    for (int i = 0; i < g_nplug; i++) {
        ask_t *a = &g_plug[i].ask;
        if (a->state != 1 || !g_plug[i].on) continue;
        a->state = 2;
        *who = i;
        *title = a->title; *o1 = a->opt[0]; *d1 = a->desc[0][0] ? a->desc[0] : NULL;
        *o2 = a->opt[1]; *d2 = a->desc[1][0] ? a->desc[1] : NULL;
        return 1;
    }
    return 0;
}

void plugins_ask_answer(int who, int answer) {
    if (who < 0 || who >= g_nplug || g_plug[who].ask.state != 2) return;
    g_plug[who].ask.answer = answer == 1 || answer == 2 ? answer : 0;
    g_plug[who].ask.state = 3;                 /* given to the plugin on the game thread (plugins_vblank) */
}

int plugins_overlay_line(int k, const char **text, uint32_t *rgb) {
    int n = 0;
    for (int i = 0; i < g_nplug; i++) {
        if (!g_plug[i].on) continue;
        for (int l = 0; l < PLUGIN_LINES; l++) {
            if (!g_plug[i].line[l].text[0]) continue;
            if (n++ == k) { *text = g_plug[i].line[l].text; *rgb = g_plug[i].line[l].rgb; return 1; }
        }
    }
    return 0;
}

int plugins_option(const char *name) {
    int v = 0;
    for (int i = 0; i < g_nplug; i++) {
        if (!g_plug[i].on) continue;
        for (int k = 0; k < g_plug[i].nopt; k++)
            if (!strcmp(g_plug[i].opt[k].name, name) && g_plug[i].opt[k].value > v) v = g_plug[i].opt[k].value;
    }
    return v;
}
