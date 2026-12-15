

#include "plugins.h"
#include "modelx.h"
#include "extram.h"
#include "psp2i_plugin.h"
#include "framerate.h"
#include "menu.h"
#include "audio_sdl.h"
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
#  include <winsock2.h>
#  include <ws2tcpip.h>
#  include <windows.h>
#  include "adhoc_link.h"
#else
#  include <dirent.h>
#  include <dlfcn.h>
#  include <pthread.h>
#  include <sys/stat.h>
#  include <sys/socket.h>
#  include <netdb.h>
#  include <fcntl.h>
#  include <unistd.h>
#  include <errno.h>
#  include <time.h>
#endif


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
    psp_hle_fn  prev_fw;
    psp_hook_fn prev_hook;
    link_t     *link;
    int         nlink, clink;
} slot_t;
typedef struct { psp2i_event_fn fn; void *user; int plugin; } event_t;

#define PLUGIN_LINES   4
#define PLUGIN_PACKS   8
#define PLUGIN_OPTIONS 8
typedef struct { char text[96]; uint32_t rgb; } line_t;
typedef struct { char name[32]; int value; } option_t;
typedef struct {
    int   state;
    char  title[64], opt[2][32], desc[2][64];
    psp2i_int_fn fn;
    void *user;
    int   answer;
} ask_t;

typedef struct { long long t, n; } fstamp_t;

typedef struct {
    char  file[260];
    fstamp_t stamp;
    int   gone;
    char  name[64];
    char  version[32];
    char  author[64];
    char  desc[256];
    char  req[256];
    void *lib;
    void *wasm;
    uint8_t sha256[32];
    int   user_on;
    int   host_ok;
    volatile int on;
    int   was_on;
    char *ini;
    ask_t ask;
    line_t line[PLUGIN_LINES];
    char  pack[PLUGIN_PACKS][256];
    int   npack;
    uint32_t switches;
    option_t opt[PLUGIN_OPTIONS];
    int   nopt;
    uint32_t pressed;
    psp2i_int_fn enable_fn[4];
    void *enable_user[4];
    int   nenable;
} plugin_t;

enum { P_FIRMWARE, P_HOOK, P_FRAME, P_EXIT };
typedef struct { int kind; uint32_t target; void *fn; void *user; } pending_t;

static plugin_t *g_plug;
static int       g_nplug, g_cplug;
static slot_t  **g_fw;
static int       g_nfw, g_cfw;
static slot_t  **g_hk;
static int       g_nhk, g_chk;
static event_t  *g_frame, *g_exit;
static int       g_nframe, g_cframe, g_nexit, g_cexit;
static pending_t *g_pend;
static int       g_npend, g_cpend;
static int       g_in_init;
static int       g_cur = -1;
static void requires_check(void);
static char      g_game_dir[600], g_plugin_dir[640], g_build[96], g_save_dir[700];
static char      g_off[1024];
static char      g_data_dir[700], g_tmp_dir[700];
static psp2i_api g_api;
typedef struct { int plugin; uint32_t addr, len; psp2i_write_fn fn; void *user; } watch_t;
static watch_t *g_watch;
static int g_nwatch, g_cwatch;
enum { E_UNLOAD, E_INPUT, E_DRAW, E_MENU, E_MESSAGE, E_PEER, E_AUDIO };
typedef struct { int kind, plugin; void *fn; void *user; } ev_t;
static ev_t *g_ev;
static int g_nev, g_cev;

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

#define MAX_JOBS 16
typedef struct {
    int      used, state, plugin;
    volatile int cancel, progress;
    uint8_t *in, *out;
    uint32_t nin, nout, capout;
    int    (*run)(void *ctx, const void *in, uint32_t n);
    void    *ctx;
} job_t;
static job_t g_jobs[MAX_JOBS];
static psp2i_api g_job_api;
#ifdef _WIN32
static SRWLOCK g_job_lk = SRWLOCK_INIT;
#  define JOB_LOCK()   AcquireSRWLockExclusive(&g_job_lk)
#  define JOB_UNLOCK() ReleaseSRWLockExclusive(&g_job_lk)
#  define JOB_TLS      __declspec(thread)
#else
static pthread_mutex_t g_job_lk = PTHREAD_MUTEX_INITIALIZER;
#  define JOB_LOCK()   pthread_mutex_lock(&g_job_lk)
#  define JOB_UNLOCK() pthread_mutex_unlock(&g_job_lk)
#  define JOB_TLS      __thread
#endif
static JOB_TLS job_t *t_job;

static void job_log(const char *fmt, ...) {
    char line[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    const size_t n = strlen(line);
    const int k = t_job ? t_job->plugin : -1;
    fprintf(stderr, "plugin %s (background): %s%s", k >= 0 && k < g_nplug ? g_plug[k].name : "?", line,
            n && line[n - 1] == '\n' ? "" : "\n");
}

static int api_job_output(const void *data, uint32_t n) {
    job_t *j = t_job;
    if (!j) return -1;
    if (!n) return 0;
    if (j->nout + n > j->capout) {
        uint32_t cap = j->capout ? j->capout : 65536u;
        while (cap < j->nout + n) cap *= 2u;
        uint8_t *g = (uint8_t *)realloc(j->out, cap);
        if (!g) return -1;
        j->out = g;
        j->capout = cap;
    }
    memcpy(j->out + j->nout, data, n);
    j->nout += n;
    return 0;
}

static void job_body(job_t *j) {
    t_job = j;
    const int rc = j->run(j->ctx, j->in, j->nin);
    t_job = NULL;
    JOB_LOCK();
    j->state = rc == 0 ? 1 : -1;
    JOB_UNLOCK();
}
#ifdef _WIN32
static DWORD WINAPI job_main(LPVOID p) { job_body((job_t *)p); return 0; }
#else
static void *job_main(void *p) { job_body((job_t *)p); return NULL; }
#endif

int plugins_job_new(int (*run)(void *ctx, const void *in, uint32_t n), void *ctx, const void *in, uint32_t n) {
    JOB_LOCK();
    int k = 0;
    while (k < MAX_JOBS && g_jobs[k].used) k++;
    if (k == MAX_JOBS) { JOB_UNLOCK(); return -1; }
    job_t *j = &g_jobs[k];
    memset(j, 0, sizeof *j);
    j->used = 1;
    JOB_UNLOCK();
    j->plugin = g_cur;
    j->run = run;
    j->ctx = ctx;
    j->nin = n;
    j->in = (uint8_t *)malloc(n ? n : 1);
    if (!j->in) { j->used = 0; return -1; }
    if (n) memcpy(j->in, in, n);
#ifdef _WIN32
    HANDLE t = CreateThread(NULL, 8u << 20, job_main, j, STACK_SIZE_PARAM_IS_A_RESERVATION, NULL);
    const int made = t != NULL;
    if (t) CloseHandle(t);
#else
    pthread_t t;
    pthread_attr_t at;
    pthread_attr_init(&at);
    pthread_attr_setstacksize(&at, 8u << 20);
    pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
    const int made = pthread_create(&t, &at, job_main, j) == 0;
    pthread_attr_destroy(&at);
#endif
    if (!made) { free(j->in); j->in = NULL; j->used = 0; return -1; }
    return k + 1;
}

static void jr_write8(uint32_t addr, uint8_t v) { (void)addr; (void)v; }
static void jr_write16(uint32_t addr, uint16_t v) { (void)addr; (void)v; }
static void jr_write32(uint32_t addr, uint32_t v) { (void)addr; (void)v; }
static uint32_t jr_reg(int r) { (void)r; return 0; }
static void jr_set_reg(int r, uint32_t v) { (void)r; (void)v; }
static uint32_t jr_arg(int n) { (void)n; return 0; }
static void jr_ret(uint32_t v) { (void)v; }
static int jr_override_firmware(uint32_t nid, psp2i_hook_fn fn, void *user) { (void)nid; (void)fn; (void)user; return -1; }
static int jr_hook_function(uint32_t addr, psp2i_hook_fn fn, void *user) { (void)addr; (void)fn; (void)user; return -1; }
static int jr_is_hookable(uint32_t addr) { (void)addr; return -1; }
static uint32_t jr_call_guest(uint32_t func, uint32_t a0, uint32_t a1, uint32_t a2) { (void)func; (void)a0; (void)a1; (void)a2; return 0; }
static int jr_on_frame(psp2i_event_fn fn, void *user) { (void)fn; (void)user; return -1; }
static int jr_on_exit(psp2i_event_fn fn, void *user) { (void)fn; (void)user; return -1; }
static int jr_write_bytes(uint32_t addr, const void *src, uint32_t len) { (void)addr; (void)src; (void)len; return -1; }
static uint32_t jr_guest_alloc(uint32_t size) { (void)size; return 0; }
static void jr_guest_free(uint32_t addr) { (void)addr; }
static void jr_overlay_text(int line, const char *text, uint32_t rgb) { (void)line; (void)text; (void)rgb; }
static uint32_t jr_buttons(uint32_t *pressed) { (void)pressed; return 0; }
static int jr_setting(const char *key, char *out, uint32_t cap) { (void)key; (void)out; (void)cap; return -1; }
static int jr_set_switch(int id, int on) { (void)id; (void)on; return -1; }
static int jr_get_switch(int id) { (void)id; return -1; }
static int jr_host_option(const char *name, int value) { (void)name; (void)value; return -1; }
static int jr_content_pack(const char *dir, int on) { (void)dir; (void)on; return -1; }
static int jr_content_owns(uint32_t obj) { (void)obj; return -1; }
static int jr_on_enable(psp2i_int_fn fn, void *user) { (void)fn; (void)user; return -1; }
static int jr_trace_writes(psp2i_write_fn fn, void *user) { (void)fn; (void)user; return -1; }
static uint32_t jr_extra_alloc(uint32_t size) { (void)size; return 0; }
static void jr_extra_free(uint32_t addr) { (void)addr; }
static uint32_t jr_call_guest_ex(uint32_t func, const uint32_t *args, int nargs, const float *fargs, int nfargs) { (void)func; (void)args; (void)nargs; (void)fargs; (void)nfargs; return 0; }
static float jr_fpr(int r) { (void)r; return 0.0f; }
static void jr_set_fpr(int r, float v) { (void)r; (void)v; }
static uint32_t jr_texture_find(const char *name) { (void)name; return 0; }
static int jr_texture_replace(const char *name, const void *rgba, uint32_t w, uint32_t h) { (void)name; (void)rgba; (void)w; (void)h; return -1; }
static int jr_job_start(psp2i_job_fn fn, const void *in, uint32_t n) { (void)fn; (void)in; (void)n; return -1; }
static int jr_unregister(int kind, uint32_t target, void *fn) { (void)kind; (void)target; (void)fn; return -1; }
static uint32_t jr_call_firmware(uint32_t nid, const uint32_t *args, int nargs) { (void)nid; (void)args; (void)nargs; return 0; }
static void jr_writef(uint32_t addr, float v) { (void)addr; (void)v; }
static void jr_write64(uint32_t addr, uint64_t v) { (void)addr; (void)v; }
static int jr_watch(uint32_t addr, uint32_t len, psp2i_write_fn fn, void *user) { (void)addr; (void)len; (void)fn; (void)user; return -1; }
static int jr_unwatch(int id) { (void)id; return -1; }
static int jr_on_unload(psp2i_event_fn fn, void *user) { (void)fn; (void)user; return -1; }
static int jr_on_input(psp2i_pad_fn fn, void *user) { (void)fn; (void)user; return -1; }
static int jr_on_draw(psp2i_event_fn fn, void *user) { (void)fn; (void)user; return -1; }
static int jr_on_menu(psp2i_int_fn fn, void *user) { (void)fn; (void)user; return -1; }
static int jr_on_message(psp2i_msg_fn fn, void *user) { (void)fn; (void)user; return -1; }
static int jr_pad(psp2i_pad *out) { (void)out; return -1; }
static int jr_controller(char *name, uint32_t cap) { (void)name; (void)cap; return -1; }
static int jr_key(int scancode) { (void)scancode; return -1; }
static uint32_t jr_mouse(int *x, int *y) { (void)x; (void)y; return 0; }
static int jr_screen_size(int *w, int *h) { (void)w; (void)h; return -1; }
static int jr_image_new(const void *rgba, uint32_t w, uint32_t h) { (void)rgba; (void)w; (void)h; return -1; }
static void jr_image_free(int id) { (void)id; }
static void jr_draw_image(int id, int x, int y, int w, int h, uint32_t alpha) { (void)id; (void)x; (void)y; (void)w; (void)h; (void)alpha; }
static void jr_draw_rect(int x, int y, int w, int h, uint32_t argb) { (void)x; (void)y; (void)w; (void)h; (void)argb; }
static void jr_draw_text(int x, int y, const char *text, uint32_t argb, int scale) { (void)x; (void)y; (void)text; (void)argb; (void)scale; }
static int jr_texture_read(const char *name, void *rgba, uint32_t cap, uint32_t *w, uint32_t *h) { (void)name; (void)rgba; (void)cap; (void)w; (void)h; return -1; }
static void jr_toast(const char *text, uint32_t ms) { (void)text; (void)ms; }
static int jr_choose(const char *title, const char *const *options, int n, psp2i_int_fn fn, void *user) { (void)title; (void)options; (void)n; (void)fn; (void)user; return -1; }
static int jr_menu_add(int kind, const char *label, const char *const *choices, int n, int value, psp2i_int_fn fn, void *user) { (void)kind; (void)label; (void)choices; (void)n; (void)value; (void)fn; (void)user; return -1; }
static int jr_menu_set(int id, int value) { (void)id; (void)value; return -1; }
static int jr_sound_play(const int16_t *pcm, uint32_t frames, uint32_t rate, int channels, uint32_t volume, int loop) { (void)pcm; (void)frames; (void)rate; (void)channels; (void)volume; (void)loop; return -1; }
static void jr_sound_stop(int id) { (void)id; }
static void jr_sound_volume(int id, uint32_t volume) { (void)id; (void)volume; }
static int jr_file_redirect(const char *guest_path, const char *host_path) { (void)guest_path; (void)host_path; return -1; }
static int jr_file_add(const char *guest_path, const void *data, uint32_t n) { (void)guest_path; (void)data; (void)n; return -1; }
static int jr_setting_set(const char *key, const char *value) { (void)key; (void)value; return -1; }
static int jr_send(const char *plugin, const char *topic, const void *data, uint32_t n) { (void)plugin; (void)topic; (void)data; (void)n; return -1; }
static int jr_plugin_info(int i, char *name, uint32_t cap, int *on) { (void)i; (void)name; (void)cap; (void)on; return -1; }
static int jr_net_open(int kind, const char *host, int port) { (void)kind; (void)host; (void)port; return -1; }
static int jr_net_listen(int kind, int port) { (void)kind; (void)port; return -1; }
static int jr_net_accept(int h) { (void)h; return -1; }
static int jr_net_send(int h, const void *data, uint32_t n) { (void)h; (void)data; (void)n; return -1; }
static int jr_net_recv(int h, void *buf, uint32_t cap) { (void)h; (void)buf; (void)cap; return -1; }
static void jr_net_close(int h) { (void)h; }
static int jr_net_send_to(int h, const char *host, int port, const void *data, uint32_t n) { (void)h; (void)host; (void)port; (void)data; (void)n; return -1; }
static int jr_net_recv_from(int h, void *buf, uint32_t cap, char *host, uint32_t hcap, int *port) { (void)h; (void)buf; (void)cap; (void)host; (void)hcap; (void)port; return -1; }
static int jr_net_peer(int h, char *host, uint32_t cap, int *port) { (void)h; (void)host; (void)cap; (void)port; return -1; }
static int jr_peer_send(int to, const void *data, uint32_t n) { (void)to; (void)data; (void)n; return -1; }
static int jr_on_peer(psp2i_msg_fn fn, void *user) { (void)fn; (void)user; return -1; }
static int jr_players(int *ids, int max, int *self) { (void)ids; (void)max; (void)self; return -1; }
static int jr_stash_put(const void *data, uint32_t n) { (void)data; (void)n; return -1; }
static int32_t jr_stash_get(void *out, uint32_t cap) { (void)out; (void)cap; return -1; }
static int jr_plugin_field(int i, int field, char *buf, uint32_t cap) { (void)i; (void)field; (void)buf; (void)cap; return -1; }
static uint32_t jr_extra_alloc_cpu(uint32_t size) { (void)size; return 0; }
static int jr_perf_stats(psp2i_perf *out, uint32_t size) { (void)out; (void)size; return -1; }
static int jr_on_audio(psp2i_event_fn fn, void *user) { (void)fn; (void)user; return -1; }
static int jr_audio_take(int ch, int16_t *buf, uint32_t frames) { (void)ch; (void)buf; (void)frames; return -1; }

static int job_wait_us(uint32_t us) {
#ifdef _WIN32
    Sleep(us / 1000u ? us / 1000u : 1u);
#else
    usleep(us ? us : 1000u);
#endif
    return 0;
}

static void job_log_level(int level, const char *fmt, ...) {
    char line[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    job_log("%s%s", level >= 2 ? "ERROR: " : level == 1 ? "warning: " : "", line);
}

static void job_api_build(psp2i_api *a) {
    a->write8 = jr_write8;
    a->write16 = jr_write16;
    a->write32 = jr_write32;
    a->reg = jr_reg;
    a->set_reg = jr_set_reg;
    a->arg = jr_arg;
    a->ret = jr_ret;
    a->override_firmware = jr_override_firmware;
    a->hook_function = jr_hook_function;
    a->is_hookable = jr_is_hookable;
    a->call_guest = jr_call_guest;
    a->on_frame = jr_on_frame;
    a->on_exit = jr_on_exit;
    a->write_bytes = jr_write_bytes;
    a->guest_alloc = jr_guest_alloc;
    a->guest_free = jr_guest_free;
    a->overlay_text = jr_overlay_text;
    a->buttons = jr_buttons;
    a->setting = jr_setting;
    a->set_switch = jr_set_switch;
    a->get_switch = jr_get_switch;
    a->host_option = jr_host_option;
    a->content_pack = jr_content_pack;
    a->content_owns = jr_content_owns;
    a->on_enable = jr_on_enable;
    a->trace_writes = jr_trace_writes;
    a->extra_alloc = jr_extra_alloc;
    a->extra_free = jr_extra_free;
    a->call_guest_ex = jr_call_guest_ex;
    a->fpr = jr_fpr;
    a->set_fpr = jr_set_fpr;
    a->texture_find = jr_texture_find;
    a->texture_replace = jr_texture_replace;
    a->job_start = jr_job_start;
    a->unregister = jr_unregister;
    a->call_firmware = jr_call_firmware;
    a->writef = jr_writef;
    a->write64 = jr_write64;
    a->watch = jr_watch;
    a->unwatch = jr_unwatch;
    a->on_unload = jr_on_unload;
    a->on_input = jr_on_input;
    a->on_draw = jr_on_draw;
    a->on_menu = jr_on_menu;
    a->on_message = jr_on_message;
    a->pad = jr_pad;
    a->controller = jr_controller;
    a->key = jr_key;
    a->mouse = jr_mouse;
    a->screen_size = jr_screen_size;
    a->image_new = jr_image_new;
    a->image_free = jr_image_free;
    a->draw_image = jr_draw_image;
    a->draw_rect = jr_draw_rect;
    a->draw_text = jr_draw_text;
    a->texture_read = jr_texture_read;
    a->toast = jr_toast;
    a->choose = jr_choose;
    a->menu_add = jr_menu_add;
    a->menu_set = jr_menu_set;
    a->sound_play = jr_sound_play;
    a->sound_stop = jr_sound_stop;
    a->sound_volume = jr_sound_volume;
    a->file_redirect = jr_file_redirect;
    a->file_add = jr_file_add;
    a->setting_set = jr_setting_set;
    a->send = jr_send;
    a->plugin_info = jr_plugin_info;
    a->net_open = jr_net_open;
    a->net_listen = jr_net_listen;
    a->net_accept = jr_net_accept;
    a->net_send = jr_net_send;
    a->net_recv = jr_net_recv;
    a->net_close = jr_net_close;
    a->peer_send = jr_peer_send;
    a->on_peer = jr_on_peer;
    a->players = jr_players;
    a->stash_put = jr_stash_put;
    a->stash_get = jr_stash_get;
    a->plugin_field = jr_plugin_field;
    a->extra_alloc_cpu = jr_extra_alloc_cpu;
    a->net_send_to = jr_net_send_to; a->net_recv_from = jr_net_recv_from; a->net_peer = jr_net_peer;
    a->perf_stats = jr_perf_stats; a->on_audio = jr_on_audio; a->audio_take = jr_audio_take;
    a->log = job_log;
    a->log_level = job_log_level;
    a->wait_us = job_wait_us;
}

const psp2i_api *plugins_job_api(void) { return &g_job_api; }

static job_t *job_get(int id) {
    return id >= 1 && id <= MAX_JOBS && g_jobs[id - 1].used ? &g_jobs[id - 1] : NULL;
}

static int api_job_state(int id) {
    JOB_LOCK();
    job_t *j = job_get(id);
    const int st = j ? j->state : -1;
    JOB_UNLOCK();
    return st;
}

static int32_t api_job_result(int id, void *out, uint32_t cap) {
    JOB_LOCK();
    job_t *j = job_get(id);
    if (!j || j->state == 0) { JOB_UNLOCK(); return -1; }
    const int32_t n = (int32_t)j->nout;
    if (out && cap >= j->nout) {
        if (j->nout) memcpy(out, j->out, j->nout);
        free(j->out); free(j->in);
        memset(j, 0, sizeof *j);
    }
    JOB_UNLOCK();
    return n;
}

static int native_job(void *ctx, const void *in, uint32_t n) {
    psp2i_job_fn fn;
    memcpy(&fn, &ctx, sizeof fn);
    fn(&g_job_api, in, n);
    return 0;
}

static int api_job_start(psp2i_job_fn fn, const void *in, uint32_t n) {
    if (!fn) return -1;
    void *ctx;
    memcpy(&ctx, &fn, sizeof ctx);
    return plugins_job_new(native_job, ctx, in, n);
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

static int api_is_hookable(uint32_t addr) { return psp_hook_hookable(addr); }

static int apply_one(int kind, uint32_t target, void *fn, void *user, int plugin);
static int pend(int kind, uint32_t target, void *fn, void *user) {
    if (!fn) return -1;
    if (!g_in_init) return g_cur >= 0 && g_cur < g_nplug ? apply_one(kind, target, fn, user, g_cur) : -1;
    if (!grow((void **)&g_pend, &g_cpend, g_npend, sizeof *g_pend)) return -1;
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
        for (char *c = p->ini; *c; c++) if (*c == '#' || *c == ';') {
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

static uint32_t api_extra_alloc(uint32_t n) { return extram_alloc(n); }
static void api_extra_free(uint32_t a) { extram_free(a); }
static uint32_t api_extra_alloc_cpu(uint32_t n) { return extram_alloc_cpu(n); }
static uint32_t api_call_guest_ex(uint32_t func, const uint32_t *args, int nargs, const float *fargs, int nfargs) {
    if (!func) return 0;
    const psp_cpu_state saved = psp_cpu;
    uint32_t a[8] = { 0 };
    for (int i = 0; i < nargs && i < 8; i++) a[i] = args[i];
    psp_cpu.r[7] = a[3];
    for (int i = 4; i < 8; i++) psp_cpu.r[4 + i] = a[i];
    for (int i = 0; i < nfargs && i < 8; i++) psp_cpu.f[12 + i] = fargs[i];
    const uint32_t r = psp_call_guest(func, a[0], a[1], a[2]);
    psp_cpu = saved;
    return r;
}
static float api_fpr(int r) { return r >= 0 && r < 32 ? psp_cpu.f[r] : 0.0f; }
static void api_set_fpr(int r, float v) { if (r >= 0 && r < 32) psp_cpu.f[r] = v; }
static uint32_t api_texture_find(const char *name) { return modelx_texture_find(name); }
static int api_texture_read(const char *name, void *rgba, uint32_t cap, uint32_t *w, uint32_t *h) { return modelx_texture_read(name, rgba, cap, w, h); }
static int api_texture_replace(const char *name, const void *rgba, uint32_t w, uint32_t h) { return modelx_texture_set(name, rgba, w, h); }
static int api_wait_us(uint32_t us) {
    const int was = g_cur;
    const int r = psp_thread_delay(us);
    g_cur = was;
    return r;
}

static int api_on_enable(psp2i_int_fn fn, void *user) {
    plugin_t *p = cur_plugin();
    if (!g_in_init || !p || !fn || p->nenable >= 4) return -1;
    p->enable_fn[p->nenable] = fn;
    p->enable_user[p->nenable++] = user;
    return 0;
}

static void tw_update(void);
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
    tw_update();
    return 0;
}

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
        if (p->ask.state == 1) p->ask.state = 0;
        if (g_tw_plugin == i) { g_tw_fn = NULL; g_tw_plugin = -1; tw_update(); }
    }
    for (int k = 0; k < p->nenable; k++) p->enable_fn[k](on, p->enable_user[k]);
    g_cur = was;
}
static int api_on_exit(psp2i_event_fn fn, void *user)  { return pend(P_EXIT, 0, (void *)fn, user); }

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

static int next_on(const slot_t *s, int depth) {
    for (int d = depth - 1; d >= 0; d--) if (s->link[d].fn && g_plug[s->link[d].plugin].on) return d;
    return -1;
}

static void fw_base(slot_t *s) {
    if (s->prev_fw) s->prev_fw();
    else psp_ret(0);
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

static slot_t *fw_slot(uint32_t nid) {
    for (int k = 0; k < g_nfw; k++) if (g_fw[k]->target == nid) return g_fw[k];
    return NULL;
}

static void fw_any(void) {
    slot_t *s = fw_slot(psp_hle_nid);
    if (!s) { psp_ret(0); return; }
    const int d = next_on(s, s->nlink);
    if (d >= 0) run_link(s, d, s->target, fw_next, NULL);
    else fw_base(s);
}

static int *g_hk_map;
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

static void hk_any(void (*orig)(void)) {
    slot_t *s = hk_slot(psp_hook_addr);
    if (!s) { orig(); return; }
    const int d = next_on(s, s->nlink);
    if (d >= 0) run_link(s, d, s->target, hk_next, orig);
    else hk_base(s, orig);
}

static void fw_install(int k) {
    slot_t *s = g_fw[k];
    const psp_hle_fn prev = psp_hle_replace(s->target, fw_any);
    if (prev == fw_any) return;
    s->prev_fw = prev;
    if (!prev) psp_hle_register_unnamed(s->target, "plugin", fw_any);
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
    slot_t *s = fw_slot(nid);
    if (!s) {
        if (!grow((void **)&g_fw, &g_cfw, g_nfw, sizeof *g_fw)) return -1;
        s = (slot_t *)calloc(1, sizeof *s);
        if (!s) return -1;
        s->target = nid;
        g_fw[g_nfw++] = s;
        fw_install(g_nfw - 1);
    }
    return push_link(s, fn, user, plugin);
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
        s->prev_hook = psp_hook_find(addr);
        psp_hook_set(addr, hk_any);
    }
    return push_link(s, fn, user, plugin);
}

static int add_event(event_t **list, int *n, int *cap, void *fn, void *user, int plugin) {
    for (int i = 0; i < *n; i++)
        if (!(*list)[i].fn) { (*list)[i].fn = (psp2i_event_fn)fn; (*list)[i].user = user; (*list)[i].plugin = plugin; return 0; }
    if (!grow((void **)list, cap, *n, sizeof **list)) return -1;
    (*list)[*n].fn = (psp2i_event_fn)fn; (*list)[*n].user = user; (*list)[*n].plugin = plugin;
    (*n)++;
    return 0;
}

static int apply_one(int kind, uint32_t target, void *fn, void *user, int plugin) {
    switch (kind) {
    case P_FIRMWARE:
        if (add_fw_link(target, (psp2i_hook_fn)fn, user, plugin) == 0) return 0;
        api_log("firmware 0x%08X: no memory, not overridden", target);
        return -1;
    case P_HOOK:
        if (add_hook_link(target, (psp2i_hook_fn)fn, user, plugin) == 0) return 0;
        api_log("0x%08X: no memory, not hooked", target);
        return -1;
    case P_FRAME: return add_event(&g_frame, &g_nframe, &g_cframe, fn, user, plugin);
    case P_EXIT:  return add_event(&g_exit, &g_nexit, &g_cexit, fn, user, plugin);
    }
    return -1;
}

int plugins_unregister_user(int kind, uint32_t target, void *fn, void *user, int by_user) {
    const int k = g_cur;
    if (k < 0 || k >= g_nplug) return -1;
    int n = 0;
#define UMATCH(F, U) ((F) && (!fn || (void *)(F) == fn) && (!by_user || (U) == user))
    if (kind == P_FIRMWARE || kind == P_HOOK) {
        slot_t *s = kind == P_FIRMWARE ? fw_slot(target) : hk_slot(target);
        if (s) for (int d = 0; d < s->nlink; d++)
            if (s->link[d].plugin == k && UMATCH(s->link[d].fn, s->link[d].user)) { s->link[d].fn = NULL; n++; }
    } else if (kind == P_FRAME || kind == P_EXIT) {
        event_t *l = kind == P_FRAME ? g_frame : g_exit;
        const int c = kind == P_FRAME ? g_nframe : g_nexit;
        for (int i = 0; i < c; i++)
            if (l[i].plugin == k && UMATCH(l[i].fn, l[i].user)) { l[i].fn = NULL; n++; }
    } else if (kind >= PSP2I_UNLOAD && kind <= PSP2I_PEER) {
        for (int i = 0; i < g_nev; i++)
            if (g_ev[i].kind == kind - PSP2I_UNLOAD && g_ev[i].plugin == k && UMATCH(g_ev[i].fn, g_ev[i].user)) { g_ev[i].fn = NULL; n++; }
        return n;
    } else return -1;
    if (g_in_init)
        for (int i = 0; i < g_npend; i++)
            if (g_pend[i].kind == kind && (kind >= P_FRAME || g_pend[i].target == target) && UMATCH(g_pend[i].fn, g_pend[i].user)) {
                g_pend[i] = g_pend[--g_npend];
                i--;
                n++;
            }
#undef UMATCH
    return n;
}

static int api_unregister(int kind, uint32_t target, void *fn) { return plugins_unregister_user(kind, target, fn, NULL, 0); }

static void commit(int plugin) {
    int nf = 0, nh = 0;
    for (int i = 0; i < g_npend; i++) {
        const pending_t *p = &g_pend[i];
        const int ok = apply_one(p->kind, p->target, p->fn, p->user, plugin) == 0;
        nf += ok && p->kind == P_FIRMWARE;
        nh += ok && p->kind == P_HOOK;
    }
    fprintf(stderr, "plugins: %s %s loaded (%s): %d firmware overrides, %d function hooks\n",
            g_plug[plugin].name, g_plug[plugin].version, g_plug[plugin].file, nf, nh);
}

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

static int file_stamp(const char *path, fstamp_t *st) {
#ifdef _WIN32
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (!GetFileAttributesExA(path, GetFileExInfoStandard, &a)) return -1;
    st->t = (long long)((unsigned long long)a.ftLastWriteTime.dwHighDateTime << 32 | a.ftLastWriteTime.dwLowDateTime);
    st->n = (long long)((unsigned long long)a.nFileSizeHigh << 32 | a.nFileSizeLow);
#else
    struct stat b;
    if (stat(path, &b) != 0) return -1;
    st->t = (long long)b.st_mtime;
    st->n = (long long)b.st_size;
#endif
    return 0;
}

#ifdef PSP2I_WASM_PLUGINS
static int load_wasm(const char *file, const char *path, int k) {
    plugin_t *p = &g_plug[k];
    memset(p, 0, sizeof *p);
    snprintf(p->file, sizeof p->file, "%s", file);
    snprintf(p->name, sizeof p->name, "%s", file);
    file_stamp(path, &p->stamp);
    p->user_on = !switched_off(file);
    p->host_ok = 1;
    p->on = p->user_on;
    p->was_on = p->on;
    file_sha256(path, p->sha256);
    ini_load(p);
    psp2i_plugin_info info = { NULL, NULL, NULL, NULL, NULL };
    void *w = NULL;
    g_npend = 0; g_in_init = 1; g_cur = k;
    const int rc = plugins_wasm_init(path, &g_api, &info, &w);
    g_in_init = 0; g_cur = -1;
    if (info.name && info.name[0]) snprintf(p->name, sizeof p->name, "%s", info.name);
    snprintf(p->version, sizeof p->version, "%s", info.version ? info.version : "");
    snprintf(p->author, sizeof p->author, "%s", info.author ? info.author : "");
    snprintf(p->desc, sizeof p->desc, "%s", info.description ? info.description : "");
    snprintf(p->req, sizeof p->req, "%s", info.requires ? info.requires : "");
    if (rc != 0) {
        if (rc > 0) fprintf(stderr, "plugins: %s refused to load (init returned %d); unloaded\n", file, rc);
        else fprintf(stderr, "plugins: %s could not be loaded\n", file);
        g_npend = 0;
        plugins_wasm_free(w);
        if (k < g_nplug) { p->gone = 1; p->on = 0; p->was_on = 0; p->host_ok = 0; }
        return -1;
    }
    p->wasm = w;
    if (k == g_nplug) g_nplug++;
    g_cur = k; commit(k); g_cur = -1;
    g_npend = 0;
    if (!p->user_on) fprintf(stderr, "plugins: %s is switched off (menu PLUGINS)\n", p->name);
    return 0;
}

static void net_drop_plugin(int k);
static void draw_drop_plugin(int k);
static void file_drop_plugin(int k);
static void sound_drop_plugin(int k);
static void rows_drop_plugin(int k);
static void wasm_unload(int k) {
    net_drop_plugin(k);
    draw_drop_plugin(k);
    file_drop_plugin(k);
    sound_drop_plugin(k);
    rows_drop_plugin(k);
    plugin_t *p = &g_plug[k];
    for (int i = 0; i < g_nev; i++)
        if (g_ev[i].kind == E_UNLOAD && g_ev[i].fn && g_ev[i].plugin == k) { const int was = g_cur; g_cur = k; ((psp2i_event_fn)g_ev[i].fn)(g_ev[i].user); g_cur = was; }
    for (int i = 0; i < g_nev; i++) if (g_ev[i].plugin == k) g_ev[i].fn = NULL;
    for (int i = 0; i < g_nwatch; i++) if (g_watch[i].plugin == k) g_watch[i].fn = NULL;
    tw_update();
    p->on = 0;
    enable_changed(k);
    for (int i = 0; i < g_nfw; i++)
        for (int d = 0; d < g_fw[i]->nlink; d++) if (g_fw[i]->link[d].plugin == k) g_fw[i]->link[d].fn = NULL;
    for (int i = 0; i < g_nhk; i++)
        for (int d = 0; d < g_hk[i]->nlink; d++) if (g_hk[i]->link[d].plugin == k) g_hk[i]->link[d].fn = NULL;
    for (int i = 0; i < g_nframe; i++) if (g_frame[i].plugin == k) g_frame[i].fn = NULL;
    for (int i = 0; i < g_nexit; i++) if (g_exit[i].plugin == k) g_exit[i].fn = NULL;
    p->ask.state = 0;
    p->nenable = 0;
    plugins_wasm_free(p->wasm);
    p->wasm = NULL;
    p->gone = 1;
    p->host_ok = 0;
    p->was_on = 0;
    fprintf(stderr, "plugins: %s %s unloaded (%s)\n", p->name, p->version, p->file);
}

typedef struct { char file[260]; fstamp_t st; int seen; } hot_t;
static hot_t *g_hot;
static int    g_nhot, g_chot;

static hot_t *hot_find(const char *file) {
    for (int i = 0; i < g_nhot; i++) if (!strcmp(g_hot[i].file, file)) return &g_hot[i];
    if (!grow((void **)&g_hot, &g_chot, g_nhot, sizeof *g_hot)) return NULL;
    hot_t *h = &g_hot[g_nhot++];
    memset(h, 0, sizeof *h);
    snprintf(h->file, sizeof h->file, "%s", file);
    return h;
}

static int hot_list(char (**out)[260]) {
    char (*names)[260] = NULL;
    int n = 0, cap = 0;
#ifdef _WIN32
    char pat[700];
    snprintf(pat, sizeof pat, "%s\\*.wasm", g_plugin_dir);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pat, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && has_ext(fd.cFileName, ".wasm")
                && grow((void **)&names, &cap, n, sizeof *names))
                snprintf(names[n++], sizeof names[0], "%s", fd.cFileName);
        } while (FindNextFileA(h, &fd));
        FindClose(h);
    }
#else
    DIR *d = opendir(g_plugin_dir);
    if (d) {
        struct dirent *e;
        while ((e = readdir(d)))
            if (has_ext(e->d_name, ".wasm") && grow((void **)&names, &cap, n, sizeof *names))
                snprintf(names[n++], sizeof names[0], "%s", e->d_name);
        closedir(d);
    }
#endif
    *out = names;
    return n;
}

static void hot_scan(void) {
    static unsigned tick;
    if (!g_plugin_dir[0] || ++tick % 60u) return;
    char (*names)[260] = NULL;
    const int n = hot_list(&names);
    for (int i = 0; i < n; i++) {
        char path[1000];
        snprintf(path, sizeof path, "%s/%s", g_plugin_dir, names[i]);
        fstamp_t st;
        if (file_stamp(path, &st) != 0) continue;
        int k = -1;
        for (int j = 0; j < g_nplug && k < 0; j++) if (!strcmp(g_plug[j].file, names[i])) k = j;
        const int live = k >= 0 && !g_plug[k].gone;
        if (live && g_plug[k].stamp.t == st.t && g_plug[k].stamp.n == st.n) continue;
        hot_t *h = hot_find(names[i]);
        if (!h) continue;
        if (h->st.t != st.t || h->st.n != st.n) { h->st = st; h->seen = 1; continue; }
        if (h->seen < 0 || ++h->seen < 2) continue;
        if (live) {
            if (plugins_wasm_busy(g_plug[k].wasm)) { h->seen = 1; continue; }
            fprintf(stderr, "plugins: %s changed: reloading\n", names[i]);
            wasm_unload(k);
        } else fprintf(stderr, "plugins: %s %s: loading\n", names[i], k >= 0 ? "is back" : "is new");
        if (k < 0) {
            if (!grow((void **)&g_plug, &g_cplug, g_nplug, sizeof *g_plug)) continue;
            k = g_nplug;
        }
        h->seen = load_wasm(names[i], path, k) == 0 ? 0 : -1;
        if (!h->seen) requires_check();
        if (h->seen < 0) g_plug[k].stamp = st;
    }
    for (int j = 0; j < g_nplug; j++) {
        if (!g_plug[j].wasm || g_plug[j].gone) continue;
        int found = 0;
        for (int i = 0; i < n && !found; i++) found = !strcmp(names[i], g_plug[j].file);
        if (found || plugins_wasm_busy(g_plug[j].wasm)) continue;
        fprintf(stderr, "plugins: %s was removed: unloading\n", g_plug[j].file);
        wasm_unload(j);
    }
    free(names);
}
#endif

static void load_one(const char *file) {
    if (!grow((void **)&g_plug, &g_cplug, g_nplug, sizeof *g_plug)) { fprintf(stderr, "plugins: %s skipped (no memory)\n", file); return; }
    char path[1000];
    snprintf(path, sizeof path, "%s/%s", g_plugin_dir, file);
    if (has_ext(file, ".wasm")) {
#ifdef PSP2I_WASM_PLUGINS
        load_wasm(file, path, g_nplug);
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
    psp2i_plugin_info info = { NULL, NULL, NULL, NULL, NULL };
    g_npend = 0; g_in_init = 1; g_cur = k;
    const int rc = init(&g_api, &info);
    g_in_init = 0; g_cur = -1;
    if (info.name && info.name[0]) snprintf(p->name, sizeof p->name, "%s", info.name);
    snprintf(p->version, sizeof p->version, "%s", info.version ? info.version : "");
    snprintf(p->author, sizeof p->author, "%s", info.author ? info.author : "");
    snprintf(p->desc, sizeof p->desc, "%s", info.description ? info.description : "");
    snprintf(p->req, sizeof p->req, "%s", info.requires ? info.requires : "");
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


static int api_job_cancel(int id) {
    JOB_LOCK();
    job_t *j = job_get(id);
    if (j) j->cancel = 1;
    JOB_UNLOCK();
    return j ? 0 : -1;
}
static int api_job_cancelled(void) { return t_job ? t_job->cancel != 0 : 0; }
static int api_job_progress(int id, int pct) {
    if (t_job && id == 0) { t_job->progress = pct < 0 ? 0 : pct > 100 ? 100 : pct; return 0; }
    JOB_LOCK();
    job_t *j = job_get(id);
    const int v = j ? j->progress : -1;
    JOB_UNLOCK();
    return v;
}

static uint32_t api_call_firmware(uint32_t nid, const uint32_t *args, int nargs) {
    const psp_cpu_state saved = psp_cpu;
    for (int i = 0; i < nargs && i < 8; i++) psp_cpu.r[4 + i] = args[i];
    psp_hle_call(nid);
    const uint32_t v = psp_cpu.r[2];
    psp_cpu = saved;
    return v;
}
static float api_readf(uint32_t a) { uint32_t v = psp_read32(a); float f; memcpy(&f, &v, 4); return f; }
static void api_writef(uint32_t a, float f) { uint32_t v; memcpy(&v, &f, 4); psp_write32(a, v); }
static uint64_t api_read64(uint32_t a) { return (uint64_t)psp_read32(a) | (uint64_t)psp_read32(a + 4) << 32; }
static void api_write64(uint32_t a, uint64_t v) { psp_write32(a, (uint32_t)v); psp_write32(a + 4, (uint32_t)(v >> 32)); }
static int api_mem_valid(uint32_t a, uint32_t n) { return psp_mem_ptr(a, n ? n : 1) != NULL; }
static uint32_t api_mem_find(uint32_t start, uint32_t end, const void *pat, const void *mask, uint32_t len, uint32_t step) {
    if (!pat || !len || end <= start || end - start < len) return 0;
    if (!step) step = 1;
    const uint8_t *pp = (const uint8_t *)pat, *mm = (const uint8_t *)mask;
    for (uint32_t a = start; a + len <= end && a >= start; ) {
        uint32_t chunk = 0x10000u;
        if (end - a < chunk) chunk = end - a;
        const uint8_t *m = (const uint8_t *)psp_mem_ptr(a, chunk);
        if (!m) { a += step > 0x1000u ? step : 0x1000u; continue; }
        for (uint32_t o = 0; o + len <= chunk; o += step) {
            uint32_t i = 0;
            if (mm) { while (i < len && ((m[o + i] ^ pp[i]) & mm[i]) == 0) i++; }
            else { while (i < len && m[o + i] == pp[i]) i++; }
            if (i == len) return a + o;
        }
        const uint32_t adv = chunk > len ? (chunk - len + 1) : 1;
        a += adv - (adv % step) ? adv - (adv % step) : step;
    }
    return 0;
}

static void tw_any(uint32_t addr, uint32_t width, uint32_t value);
static void tw_update(void) {
    int any = g_tw_fn != NULL;
    for (int i = 0; i < g_nwatch && !any; i++) any = g_watch[i].fn != NULL;
    psp_mem_trace_writes(any ? tw_any : NULL);
}
static void tw_any(uint32_t addr, uint32_t width, uint32_t value) {
    tw_hook(addr, width, value);
    for (int i = 0; i < g_nwatch; i++) {
        watch_t *w = &g_watch[i];
        if (!w->fn || !g_plug[w->plugin].on || addr + width <= w->addr || addr >= w->addr + w->len) continue;
        const int was = g_cur;
        g_cur = w->plugin;
        w->fn(addr, width, value, w->user);
        g_cur = was;
    }
}
static int api_watch(uint32_t addr, uint32_t len, psp2i_write_fn fn, void *user) {
    if (g_cur < 0 || !fn || !len) return -1;
    int k = 0;
    while (k < g_nwatch && g_watch[k].fn) k++;
    if (k == g_nwatch) { if (!grow((void **)&g_watch, &g_cwatch, g_nwatch, sizeof *g_watch)) return -1; g_nwatch++; }
    g_watch[k].plugin = g_cur; g_watch[k].addr = addr; g_watch[k].len = len; g_watch[k].fn = fn; g_watch[k].user = user;
    tw_update();
    return k + 1;
}
static int api_unwatch(int id) {
    if (id < 1 || id > g_nwatch || g_watch[id - 1].plugin != g_cur) return -1;
    g_watch[id - 1].fn = NULL;
    tw_update();
    return 0;
}

static int ev_add(int kind, void *fn, void *user) {
    if (g_cur < 0 || !fn) return -1;
    int k = 0;
    while (k < g_nev && g_ev[k].fn) k++;
    if (k == g_nev) { if (!grow((void **)&g_ev, &g_cev, g_nev, sizeof *g_ev)) return -1; g_nev++; }
    g_ev[k].kind = kind; g_ev[k].plugin = g_cur; g_ev[k].fn = fn; g_ev[k].user = user;
    return 0;
}
static int api_on_unload(psp2i_event_fn fn, void *user) { return ev_add(E_UNLOAD, (void *)fn, user); }
static int api_on_input(psp2i_pad_fn fn, void *user) { return ev_add(E_INPUT, (void *)fn, user); }
static int api_on_draw(psp2i_event_fn fn, void *user) { return ev_add(E_DRAW, (void *)fn, user); }
static int api_on_menu(psp2i_int_fn fn, void *user) { return ev_add(E_MENU, (void *)fn, user); }
static int api_on_message(psp2i_msg_fn fn, void *user) { return ev_add(E_MESSAGE, (void *)fn, user); }
static int api_on_peer(psp2i_msg_fn fn, void *user) { return ev_add(E_PEER, (void *)fn, user); }
static int api_on_audio(psp2i_event_fn fn, void *user) { return ev_add(E_AUDIO, (void *)fn, user); }

#define EV_EACH(K, CALL) \
    for (int i_ = 0; i_ < g_nev; i_++) { \
        ev_t *e_ = &g_ev[i_]; \
        if (e_->kind != (K) || !e_->fn || !g_plug[e_->plugin].on) continue; \
        const int was_ = g_cur; g_cur = e_->plugin; CALL; g_cur = was_; \
    }

static psp2i_pad g_pad;
void plugins_pad(uint32_t *buttons, uint8_t *lx, uint8_t *ly, uint8_t *rx, uint8_t *ry) {
    psp2i_pad p = { *buttons, *lx, *ly, rx ? *rx : 128, ry ? *ry : 128 };
    EV_EACH(E_INPUT, ((psp2i_pad_fn)e_->fn)(&p, e_->user));
    *buttons = p.buttons; *lx = p.lx; *ly = p.ly;
    if (rx) *rx = p.rx;
    if (ry) *ry = p.ry;
    g_pad = p;
}
static int api_pad(psp2i_pad *out) { if (!out) return -1; *out = g_pad; return 0; }
void plugins_menu_open(int open) { EV_EACH(E_MENU, ((psp2i_int_fn)e_->fn)(open, e_->user)); }
void plugins_draw_events(void) { EV_EACH(E_DRAW, ((psp2i_event_fn)e_->fn)(e_->user)); }

#define AUD_CH 8
#define AUD_RING 16384u
static int16_t  g_aud[AUD_CH][AUD_RING * 2];
static uint32_t g_aud_w[AUD_CH], g_aud_r[AUD_CH];
static volatile int g_aud_new;
#ifdef _WIN32
static SRWLOCK g_aud_lk = SRWLOCK_INIT;
#  define AUD_LOCK()   AcquireSRWLockExclusive(&g_aud_lk)
#  define AUD_UNLOCK() ReleaseSRWLockExclusive(&g_aud_lk)
#else
static pthread_mutex_t g_aud_lk = PTHREAD_MUTEX_INITIALIZER;
#  define AUD_LOCK()   pthread_mutex_lock(&g_aud_lk)
#  define AUD_UNLOCK() pthread_mutex_unlock(&g_aud_lk)
#endif

void plugins_audio_feed(int ch, const int16_t *pcm, uint32_t frames) {
    if (ch < 0 || ch >= AUD_CH || !pcm || !frames) return;
    AUD_LOCK();
    for (uint32_t i = 0; i < frames; i++) {
        const uint32_t at = g_aud_w[ch] % AUD_RING;
        g_aud[ch][at * 2] = pcm[i * 2];
        g_aud[ch][at * 2 + 1] = pcm[i * 2 + 1];
        g_aud_w[ch]++;
    }
    if (g_aud_w[ch] - g_aud_r[ch] > AUD_RING) g_aud_r[ch] = g_aud_w[ch] - AUD_RING;
    g_aud_new = 1;
    AUD_UNLOCK();
}

static int api_audio_take(int ch, int16_t *buf, uint32_t frames) {
    if (ch < 0 || ch >= AUD_CH) return -1;
    AUD_LOCK();
    uint32_t n = g_aud_w[ch] - g_aud_r[ch];
    if (!buf) { AUD_UNLOCK(); return (int)n; }
    if (n > frames) n = frames;
    for (uint32_t i = 0; i < n; i++) {
        const uint32_t at = (g_aud_r[ch] + i) % AUD_RING;
        buf[i * 2] = g_aud[ch][at * 2];
        buf[i * 2 + 1] = g_aud[ch][at * 2 + 1];
    }
    g_aud_r[ch] += n;
    AUD_UNLOCK();
    return (int)n;
}

static void audio_events(void) {
    if (!g_aud_new) return;
    g_aud_new = 0;
    EV_EACH(E_AUDIO, ((psp2i_event_fn)e_->fn)(e_->user));
}

static psp2i_perf g_perf;
static uint32_t g_perf_max, g_perf_frames;
static uint64_t g_perf_since, g_perf_draws, g_perf_uploads;

void plugins_perf_note(uint32_t present_us, uint64_t draws, uint64_t uploads, uint64_t io_bytes) {
    g_perf.present_us = present_us;
    g_perf.draws = (uint32_t)(draws - g_perf_draws);
    g_perf.uploads = (uint32_t)(uploads - g_perf_uploads);
    g_perf_draws = draws;
    g_perf_uploads = uploads;
    g_perf.io_bytes_lo = (uint32_t)io_bytes;
    g_perf.io_bytes_hi = (uint32_t)(io_bytes >> 32);
}

static void perf_frame(uint64_t now, uint32_t frame_us) {
    g_perf.frame_us = frame_us;
    if (frame_us > g_perf_max) g_perf_max = frame_us;
    g_perf_frames++;
    if (!g_perf_since) g_perf_since = now;
    if (now - g_perf_since >= 1000000u) {
        g_perf.fps_x100 = (uint32_t)((uint64_t)g_perf_frames * 100000000u / (now - g_perf_since));
        g_perf.frame_max_us = g_perf_max;
        g_perf_max = 0;
        g_perf_frames = 0;
        g_perf_since = now;
    }
}

static int api_perf_stats(psp2i_perf *out, uint32_t size) {
    if (!out) return -1;
    memcpy(out, &g_perf, size < sizeof g_perf ? size : sizeof g_perf);
    return (int)sizeof g_perf;
}

static int api_send(const char *plugin, const char *topic, const void *data, uint32_t n) {
    const char *from = g_cur >= 0 && g_cur < g_nplug ? g_plug[g_cur].name : "";
    int got = 0;
    for (int i = 0; i < g_nev; i++) {
        ev_t *e = &g_ev[i];
        if (e->kind != E_MESSAGE || !e->fn || !g_plug[e->plugin].on || e->plugin == g_cur) continue;
        if (plugin && plugin[0] && strcmp(g_plug[e->plugin].name, plugin) && strcmp(g_plug[e->plugin].file, plugin)) continue;
        const int was = g_cur;
        g_cur = e->plugin;
        ((psp2i_msg_fn)e->fn)(from, topic ? topic : "", data, data ? n : 0, e->user);
        g_cur = was;
        got++;
    }
    return got;
}
void plugins_peer_message(int from_id, const char *plugin, const void *data, uint32_t n) {
    char from[16];
    snprintf(from, sizeof from, "%d", from_id);
    for (int i = 0; i < g_nev; i++) {
        ev_t *e = &g_ev[i];
        if (e->kind != E_PEER || !e->fn || !g_plug[e->plugin].on || strncmp(g_plug[e->plugin].name, plugin, 31)) continue;
        const int was = g_cur;
        g_cur = e->plugin;
        ((psp2i_msg_fn)e->fn)(from, plugin, data, n, e->user);
        g_cur = was;
    }
}
static int api_peer_send(int to, const void *data, uint32_t n) {
#ifdef _WIN32
    if (g_cur < 0 || g_cur >= g_nplug) return -1;
    return adhoc_link_plugin_send(to, g_plug[g_cur].name, data, n);
#else
    (void)to; (void)data; (void)n;
    return -1;
#endif
}
static int api_players(int *ids, int max, int *self) {
#ifdef _WIN32
    return adhoc_link_players(ids, max, self);
#else
    (void)ids; (void)max;
    if (self) *self = 0;
    return 0;
#endif
}
static void peer_drain(void) {
#ifdef _WIN32
    int from; char name[32]; void *m; uint32_t n;
    for (int k = 0; k < 256 && adhoc_link_plugin_recv(&from, name, &m, &n); k++) {
        plugins_peer_message(from, name, adhoc_link_plugin_bytes(m), n);
        adhoc_link_plugin_done(m);
    }
#endif
}
static int api_plugin_info(int i, char *name, uint32_t cap, int *on) {
    if (i < 0 || i >= g_nplug) return -1;
    if (name && cap) snprintf(name, cap, "%s", g_plug[i].name);
    if (on) *on = g_plug[i].on && !g_plug[i].gone;
    return g_plug[i].gone ? 0 : 1;
}

static int api_plugin_field(int i, int field, char *buf, uint32_t cap) {
    if (i < 0 || i >= g_nplug) return -1;
    const plugin_t *p = &g_plug[i];
    const char *v = field == PSP2I_FIELD_NAME ? p->name : field == PSP2I_FIELD_VERSION ? p->version
                  : field == PSP2I_FIELD_AUTHOR ? p->author : field == PSP2I_FIELD_DESCRIPTION ? p->desc
                  : field == PSP2I_FIELD_REQUIRES ? p->req : field == PSP2I_FIELD_FILE ? p->file : NULL;
    if (!v) return -1;
    if (buf && cap) snprintf(buf, cap, "%s", v);
    return (int)strlen(v);
}

static void requires_check(void) {
    for (int i = 0; i < g_nplug; i++) {
        if (g_plug[i].gone || !g_plug[i].req[0]) continue;
        const char *s = g_plug[i].req;
        while (*s) {
            while (*s == ',' || *s == ' ') s++;
            const char *e = s;
            while (*e && *e != ',') e++;
            size_t n = (size_t)(e - s);
            while (n && s[n - 1] == ' ') n--;
            if (n) {
                int found = 0;
                for (int j = 0; j < g_nplug && !found; j++)
                    found = !g_plug[j].gone && strlen(g_plug[j].name) == n && !strncmp(g_plug[j].name, s, n);
                if (!found) fprintf(stderr, "plugins: %s needs %.*s, which is not loaded\n", g_plug[i].name, (int)n, s);
            }
            s = e;
        }
    }
}

static int api_setting_set(const char *key, const char *value) {
    plugin_t *p = cur_plugin();
    if (!p || !key || !key[0] || strchr(key, '=') || strchr(key, '\n') || (value && strchr(value, '\n'))) return -1;
    const size_t kn = strlen(key), old = p->ini ? strlen(p->ini) : 0;
    char *out = (char *)malloc(old + kn + (value ? strlen(value) : 0) + 8);
    if (!out) return -1;
    size_t o = 0;
    int done = 0;
    for (const char *l = p->ini ? p->ini : ""; *l; ) {
        const char *e = strchr(l, '\n');
        const size_t n = e ? (size_t)(e - l + 1) : strlen(l);
        const char *t = l;
        while (*t == ' ' || *t == '\t') t++;
        const char *v = t + kn;
        while (*v == ' ' || *v == '\t') v++;
        if (!strncmp(t, key, kn) && *v == '=') {
            if (!done && value) o += (size_t)sprintf(out + o, "%s=%s\n", key, value);
            done = 1;
        } else { memcpy(out + o, l, n); o += n; if (!e) out[o++] = '\n'; }
        l += n;
    }
    if (!done && value) o += (size_t)sprintf(out + o, "%s=%s\n", key, value);
    out[o] = 0;
    free(p->ini);
    p->ini = out;
    char path[1000], stem[260];
    snprintf(stem, sizeof stem, "%s", p->file);
    char *dot = strrchr(stem, '.');
    if (dot) *dot = 0;
    snprintf(path, sizeof path, "%s/%s.ini", g_plugin_dir, stem);
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    fwrite(out, 1, o, f);
    return fclose(f) == 0 ? 0 : -1;
}

typedef struct { char file[260]; uint8_t *data; uint32_t n; } stash_t;
static stash_t *g_stash;
static int g_nstash, g_cstash;
static stash_t *stash_of(const char *file, int make) {
    for (int i = 0; i < g_nstash; i++) if (!strcmp(g_stash[i].file, file)) return &g_stash[i];
    if (!make || !grow((void **)&g_stash, &g_cstash, g_nstash, sizeof *g_stash)) return NULL;
    stash_t *t = &g_stash[g_nstash++];
    memset(t, 0, sizeof *t);
    snprintf(t->file, sizeof t->file, "%s", file);
    return t;
}
static int api_stash_put(const void *data, uint32_t n) {
    plugin_t *p = cur_plugin();
    stash_t *t = p ? stash_of(p->file, 1) : NULL;
    if (!t) return -1;
    uint8_t *b = n ? (uint8_t *)malloc(n) : NULL;
    if (n && !b) return -1;
    if (n) memcpy(b, data, n);
    free(t->data);
    t->data = b; t->n = n;
    return 0;
}
static int32_t api_stash_get(void *out, uint32_t cap) {
    plugin_t *p = cur_plugin();
    stash_t *t = p ? stash_of(p->file, 0) : NULL;
    if (!t || !t->data) return -1;
    if (out && cap >= t->n) memcpy(out, t->data, t->n);
    return (int32_t)t->n;
}

static uint64_t api_now_us(void) {
#ifdef _WIN32
    static LARGE_INTEGER f;
    LARGE_INTEGER c;
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return (uint64_t)((double)c.QuadPart * 1e6 / (double)f.QuadPart);
#else
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000u + (uint64_t)t.tv_nsec / 1000u;
#endif
}
static uint32_t g_frame_us;
static uint32_t api_frame_us(void) { return g_frame_us; }
static int api_target_fps(void) { return framerate_target(); }

static void api_log_level(int level, const char *fmt, ...) {
    char line[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    api_log("%s%s", level >= 2 ? "ERROR: " : level == 1 ? "warning: " : "", line);
}


#ifdef _WIN32
typedef SOCKET sock_t;
#  define BAD_SOCK INVALID_SOCKET
#  define sock_close closesocket
static int sock_again(void) { const int e = WSAGetLastError(); return e == WSAEWOULDBLOCK || e == WSAEINPROGRESS || e == WSAEALREADY; }
static void sock_nb(sock_t s) { u_long on = 1; ioctlsocket(s, FIONBIO, &on); }
#else
typedef int sock_t;
#  define BAD_SOCK (-1)
#  define sock_close close
static int sock_again(void) { return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINPROGRESS; }
static void sock_nb(sock_t s) { fcntl(s, F_SETFL, fcntl(s, F_GETFL, 0) | O_NONBLOCK); }
#endif
typedef struct { int plugin, kind, listen; sock_t s; } net_t;
static net_t *g_net;
static int g_nnet, g_cnet;
static int net_new(int kind, int listen, sock_t s) {
    int k = 0;
    while (k < g_nnet && g_net[k].s != BAD_SOCK) k++;
    if (k == g_nnet) { if (!grow((void **)&g_net, &g_cnet, g_nnet, sizeof *g_net)) { sock_close(s); return -1; } g_nnet++; }
    g_net[k].plugin = g_cur; g_net[k].kind = kind; g_net[k].listen = listen; g_net[k].s = s;
    return k + 1;
}
static net_t *net_get(int h) { return h >= 1 && h <= g_nnet && g_net[h - 1].s != BAD_SOCK && g_net[h - 1].plugin == g_cur ? &g_net[h - 1] : NULL; }
static void net_up(void) {
#ifdef _WIN32
    static int up;
    if (!up) {
        WSADATA w;
        up = WSAStartup(MAKEWORD(2, 2), &w) == 0;
        if (!up) return;
        sock_t s = socket(AF_INET, SOCK_STREAM, 0);
        if (s != BAD_SOCK) {
            struct sockaddr_in a;
            memset(&a, 0, sizeof a);
            a.sin_family = AF_INET;
            a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            bind(s, (struct sockaddr *)&a, sizeof a);
            sock_close(s);
        }
    }
#endif
}
static int api_net_open(int kind, const char *host, int port) {
    if (g_cur < 0 || !host || port <= 0 || port > 65535 || (kind != PSP2I_NET_TCP && kind != PSP2I_NET_UDP)) return -1;
    net_up();
    char ps[8];
    snprintf(ps, sizeof ps, "%d", port);
    struct addrinfo hint, *res = NULL;
    memset(&hint, 0, sizeof hint);
    hint.ai_family = AF_UNSPEC;
    hint.ai_socktype = kind == PSP2I_NET_TCP ? SOCK_STREAM : SOCK_DGRAM;
    if (getaddrinfo(host, ps, &hint, &res) != 0 || !res) return -1;
    sock_t s = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (s == BAD_SOCK) { freeaddrinfo(res); return -1; }
    sock_nb(s);
    const int r = connect(s, res->ai_addr, (int)res->ai_addrlen);
    freeaddrinfo(res);
    if (r != 0 && !sock_again()) { sock_close(s); return -1; }
    return net_new(kind, 0, s);
}
typedef struct { int (*fn)(void *); void *arg; int rc; } off_job;
#ifdef _WIN32
static DWORD WINAPI off_main(LPVOID p) { off_job *j = (off_job *)p; j->rc = j->fn(j->arg); return 0; }
static int off_thread(int (*fn)(void *), void *arg) {
    off_job j = { fn, arg, -1 };
    HANDLE t = CreateThread(NULL, 0, off_main, &j, 0, NULL);
    if (!t) return fn(arg);
    WaitForSingleObject(t, INFINITE);
    CloseHandle(t);
    return j.rc;
}
#else
static int off_thread(int (*fn)(void *), void *arg) { return fn(arg); }
#endif
typedef struct { sock_t s; struct sockaddr_in a; int tcp; } listen_job;
static int listen_run(void *p) {
    listen_job *j = (listen_job *)p;
    return bind(j->s, (struct sockaddr *)&j->a, sizeof j->a) != 0 || (j->tcp && listen(j->s, 8) != 0) ? -1 : 0;
}
static int api_net_listen(int kind, int port) {
    const int any = (kind & PSP2I_NET_ANY) != 0;
    kind &= ~PSP2I_NET_ANY;
    if (g_cur < 0 || port <= 0 || port > 65535 || (kind != PSP2I_NET_TCP && kind != PSP2I_NET_UDP)) return -1;
    net_up();
    sock_t s = socket(AF_INET, kind == PSP2I_NET_TCP ? SOCK_STREAM : SOCK_DGRAM, 0);
    if (s == BAD_SOCK) return -1;
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons((unsigned short)port);
    a.sin_addr.s_addr = htonl(any ? INADDR_ANY : INADDR_LOOPBACK);
    listen_job j = { s, a, kind == PSP2I_NET_TCP };
    if (off_thread(listen_run, &j) != 0) { sock_close(s); return -1; }
    sock_nb(s);
    return net_new(kind, kind == PSP2I_NET_TCP, s);
}
static int api_net_accept(int h) {
    net_t *n = net_get(h);
    if (!n || !n->listen) return -1;
    sock_t c = accept(n->s, NULL, NULL);
    if (c == BAD_SOCK) return 0;
    sock_nb(c);
    return net_new(PSP2I_NET_TCP, 0, c);
}
static int api_net_send(int h, const void *data, uint32_t len) {
    net_t *n = net_get(h);
    if (!n || n->listen || (!data && len)) return -1;
    const int r = (int)send(n->s, (const char *)data, (int)len, 0);
    if (r >= 0) return r;
    return sock_again() ? 0 : -1;
}
static int api_net_recv(int h, void *buf, uint32_t cap) {
    net_t *n = net_get(h);
    if (!n || n->listen || !buf || !cap) return -1;
    const int r = (int)recv(n->s, (char *)buf, (int)cap, 0);
    if (r > 0) return r;
    if (r == 0) return n->kind == PSP2I_NET_TCP ? -1 : 0;
    return sock_again() ? 0 : -1;
}
static void addr_text(const struct sockaddr *sa, int len, char *host, uint32_t cap, int *port) {
    char h[64] = "", s[16] = "";
    if (getnameinfo(sa, len, h, sizeof h, s, sizeof s, NI_NUMERICHOST | NI_NUMERICSERV) != 0) { h[0] = 0; s[0] = 0; }
    if (host && cap) snprintf(host, cap, "%s", h);
    if (port) *port = atoi(s);
}
static int api_net_send_to(int h, const char *host, int port, const void *data, uint32_t len) {
    net_t *n = net_get(h);
    if (!n || n->kind != PSP2I_NET_UDP || !host || port <= 0 || port > 65535 || (!data && len)) return -1;
    char ps[8];
    snprintf(ps, sizeof ps, "%d", port);
    struct addrinfo hint, *res = NULL;
    memset(&hint, 0, sizeof hint);
    hint.ai_family = AF_INET;
    hint.ai_socktype = SOCK_DGRAM;
    if (getaddrinfo(host, ps, &hint, &res) != 0 || !res) return -1;
    const int r = (int)sendto(n->s, (const char *)data, (int)len, 0, res->ai_addr, (int)res->ai_addrlen);
    freeaddrinfo(res);
    if (r >= 0) return r;
    return sock_again() ? 0 : -1;
}
static int api_net_recv_from(int h, void *buf, uint32_t cap, char *host, uint32_t host_cap, int *port) {
    net_t *n = net_get(h);
    if (!n || n->listen == 1 || !buf || !cap) return -1;
    struct sockaddr_storage sa;
    socklen_t sl = (socklen_t)sizeof sa;
    const int r = (int)recvfrom(n->s, (char *)buf, (int)cap, 0, (struct sockaddr *)&sa, &sl);
    if (r > 0) { addr_text((const struct sockaddr *)&sa, (int)sl, host, host_cap, port); return r; }
    if (r == 0) return n->kind == PSP2I_NET_TCP ? -1 : 0;
    return sock_again() ? 0 : -1;
}
static int api_net_peer(int h, char *host, uint32_t cap, int *port) {
    net_t *n = net_get(h);
    if (!n || n->listen) return -1;
    struct sockaddr_storage sa;
    socklen_t sl = (socklen_t)sizeof sa;
    if (getpeername(n->s, (struct sockaddr *)&sa, &sl) != 0) return -1;
    addr_text((const struct sockaddr *)&sa, (int)sl, host, cap, port);
    return 0;
}
static void api_net_close(int h) {
    net_t *n = net_get(h);
    if (!n) return;
    sock_close(n->s);
    n->s = BAD_SOCK;
}
static void net_drop_plugin(int k) {
    for (int i = 0; i < g_nnet; i++) if (g_net[i].plugin == k && g_net[i].s != BAD_SOCK) { sock_close(g_net[i].s); g_net[i].s = BAD_SOCK; }
}


typedef struct { int plugin; uint32_t *px; int w, h; } image_t;
static image_t *g_img;
static int g_nimg, g_cimg;
enum { D_IMAGE, D_RECT, D_TEXT };
typedef struct { int kind, plugin, id, x, y, w, h, scale; uint32_t argb; char text[128]; } draw_t;
static draw_t *g_draw;
static int g_ndraw, g_cdraw;
typedef struct { int plugin; char text[128]; uint64_t until; } toast_t;
static toast_t g_toast[8];
typedef struct { int plugin, state, sel, n, answer; char title[64], opt[16][48]; psp2i_int_fn fn; void *user; } choice_t;
static choice_t g_choice;

static int api_screen_size(int *w, int *h) { if (w) *w = 480; if (h) *h = 272; return 0; }
static int api_image_new(const void *rgba, uint32_t w, uint32_t h) {
    if (g_cur < 0 || !rgba || !w || !h || w > 4096 || h > 4096) return -1;
    uint32_t *px = (uint32_t *)malloc((size_t)w * h * 4);
    if (!px) return -1;
    const uint8_t *b = (const uint8_t *)rgba;
    for (size_t i = 0; i < (size_t)w * h; i++)
        px[i] = (uint32_t)b[4 * i + 3] << 24 | (uint32_t)b[4 * i] << 16 | (uint32_t)b[4 * i + 1] << 8 | b[4 * i + 2];
    int k = 0;
    while (k < g_nimg && g_img[k].px) k++;
    if (k == g_nimg) { if (!grow((void **)&g_img, &g_cimg, g_nimg, sizeof *g_img)) { free(px); return -1; } g_nimg++; }
    g_img[k].plugin = g_cur; g_img[k].px = px; g_img[k].w = (int)w; g_img[k].h = (int)h;
    return k + 1;
}
static void api_image_free(int id) {
    if (id < 1 || id > g_nimg || g_img[id - 1].plugin != g_cur) return;
    free(g_img[id - 1].px);
    g_img[id - 1].px = NULL;
}
static draw_t *draw_new(int kind) {
    if (g_cur < 0 || !grow((void **)&g_draw, &g_cdraw, g_ndraw, sizeof *g_draw)) return NULL;
    draw_t *d = &g_draw[g_ndraw++];
    memset(d, 0, sizeof *d);
    d->kind = kind; d->plugin = g_cur;
    return d;
}
static void api_draw_image(int id, int x, int y, int w, int h, uint32_t alpha) {
    draw_t *d = draw_new(D_IMAGE);
    if (d) { d->id = id; d->x = x; d->y = y; d->w = w; d->h = h; d->argb = alpha > 255 ? 255 : alpha; }
}
static void api_draw_rect(int x, int y, int w, int h, uint32_t argb) {
    draw_t *d = draw_new(D_RECT);
    if (d) { d->x = x; d->y = y; d->w = w; d->h = h; d->argb = argb; }
}
static void api_draw_text(int x, int y, const char *text, uint32_t argb, int scale) {
    draw_t *d = draw_new(D_TEXT);
    if (d) { d->x = x; d->y = y; d->argb = argb; d->scale = scale < 1 ? 1 : scale > 8 ? 8 : scale; snprintf(d->text, sizeof d->text, "%s", text ? text : ""); }
}
static void api_toast(const char *text, uint32_t ms) {
    if (g_cur < 0 || !text) return;
    int k = 0;
    for (int i = 1; i < 8; i++) if (g_toast[i].until < g_toast[k].until) k = i;
    g_toast[k].plugin = g_cur;
    snprintf(g_toast[k].text, sizeof g_toast[k].text, "%s", text);
    g_toast[k].until = api_now_us() + (uint64_t)(ms ? ms : 3000) * 1000u;
}
static int api_choose(const char *title, const char *const *options, int n, psp2i_int_fn fn, void *user) {
    if (g_cur < 0 || !fn || !options || n < 1 || n > 16 || g_choice.state) return -1;
    memset(&g_choice, 0, sizeof g_choice);
    g_choice.plugin = g_cur; g_choice.n = n; g_choice.fn = fn; g_choice.user = user;
    snprintf(g_choice.title, sizeof g_choice.title, "%s", title ? title : "");
    for (int i = 0; i < n; i++) snprintf(g_choice.opt[i], sizeof g_choice.opt[0], "%s", options[i] ? options[i] : "");
    g_choice.state = 1;
    return 0;
}
int plugins_choice_open(void);
static void choice_input(uint32_t down) {
    if (g_choice.state != 1) return;
    if (down & PSP2I_BTN_UP) g_choice.sel = (g_choice.sel + g_choice.n - 1) % g_choice.n;
    if (down & PSP2I_BTN_DOWN) g_choice.sel = (g_choice.sel + 1) % g_choice.n;
    if (down & PSP2I_BTN_CONFIRM) { g_choice.answer = g_choice.sel + 1; g_choice.state = 2; }
    if (down & PSP2I_BTN_BACK) { g_choice.answer = 0; g_choice.state = 2; }
}
static void choice_deliver(void) {
    if (g_choice.state != 2) return;
    g_choice.state = 0;
    if (g_choice.plugin < 0 || g_choice.plugin >= g_nplug || !g_plug[g_choice.plugin].on) return;
    const int was = g_cur;
    g_cur = g_choice.plugin;
    g_choice.fn(g_choice.answer, g_choice.user);
    g_cur = was;
}

static void blend_px(uint32_t *p, uint32_t src, int layer) {
    const uint32_t a = src >> 24;
    if (!a) return;
    if (a == 255 || (layer && !(*p >> 24))) { *p = src; return; }
    const uint32_t d = *p, ia = 255 - a;
    const uint32_t r = (((src >> 16) & 255) * a + ((d >> 16) & 255) * ia) / 255;
    const uint32_t g = (((src >> 8) & 255) * a + ((d >> 8) & 255) * ia) / 255;
    const uint32_t b = ((src & 255) * a + (d & 255) * ia) / 255;
    const uint32_t da = d >> 24, oa = a + da * ia / 255;
    *p = (layer ? oa : 255u) << 24 | r << 16 | g << 8 | b;
}
static void fill(menu_image *im, int x, int y, int w, int h, uint32_t argb) {
    for (int j = y < 0 ? 0 : y; j < y + h && j < im->h; j++)
        for (int i = x < 0 ? 0 : x; i < x + w && i < im->w; i++) blend_px(&im->px[j * im->w + i], argb, im->layer);
}
static void text_scaled(menu_image *im, int x, int y, const char *t, uint32_t argb, int scale) {
    const int tw = menu_text_width(t) + 1, th = 8;
    uint32_t tmp[128 * 6 * 8];
    if (tw <= 0 || tw > 128 * 6) return;
    memset(tmp, 0, (size_t)tw * th * 4);
    menu_image ti = { tmp, tw, th, 1 };
    menu_text(&ti, 0, 0, t, 0xFFFFFFu);
    for (int j = 0; j < th * scale; j++)
        for (int i = 0; i < tw * scale; i++) {
            const int X = x + i, Y = y + j;
            if (X < 0 || Y < 0 || X >= im->w || Y >= im->h || !(tmp[(j / scale) * tw + i / scale] >> 24)) continue;
            blend_px(&im->px[Y * im->w + X], argb, im->layer);
        }
}
static void panel_draw_hook(menu_image *im);
void plugins_compose(menu_image *im) {
    for (int i = 0; i < g_ndraw; i++) {
        const draw_t *d = &g_draw[i];
        if (d->plugin >= g_nplug || !g_plug[d->plugin].on) continue;
        if (d->kind == D_RECT) fill(im, d->x, d->y, d->w, d->h, d->argb);
        else if (d->kind == D_TEXT) text_scaled(im, d->x, d->y, d->text, d->argb, d->scale);
        else if (d->id >= 1 && d->id <= g_nimg && g_img[d->id - 1].px) {
            const image_t *g = &g_img[d->id - 1];
            const int w = d->w > 0 ? d->w : g->w, h = d->h > 0 ? d->h : g->h;
            for (int j = 0; j < h; j++) {
                const int Y = d->y + j;
                if (Y < 0 || Y >= im->h) continue;
                for (int k = 0; k < w; k++) {
                    const int X = d->x + k;
                    if (X < 0 || X >= im->w) continue;
                    uint32_t c = g->px[(j * g->h / h) * g->w + k * g->w / w];
                    c = ((c >> 24) * d->argb / 255u) << 24 | (c & 0xFFFFFFu);
                    blend_px(&im->px[Y * im->w + X], c, im->layer);
                }
            }
        }
    }
    panel_draw_hook(im);
    const uint64_t now = api_now_us();
    int ty = 8;
    for (int i = 0; i < 8; i++) {
        if (g_toast[i].until <= now || g_toast[i].plugin >= g_nplug || !g_plug[g_toast[i].plugin].on) continue;
        const int w = menu_text_width(g_toast[i].text) + 8;
        fill(im, (im->w - w) / 2, ty - 3, w, 13, 0xC0000000u);
        menu_text(im, (im->w - w) / 2 + 4, ty, g_toast[i].text, 0xFFFFFFu);
        ty += 16;
    }
    if (g_choice.state == 1) {
        int w = menu_text_width(g_choice.title);
        for (int i = 0; i < g_choice.n; i++) { const int ow = menu_text_width(g_choice.opt[i]) + 12; if (ow > w) w = ow; }
        w += 16;
        const int h = 24 + 12 * g_choice.n, x = (im->w - w) / 2, y = (im->h - h) / 2;
        fill(im, x, y, w, h, 0xE0101828u);
        menu_text(im, x + 8, y + 6, g_choice.title, 0xFFD040u);
        for (int i = 0; i < g_choice.n; i++)
            menu_text(im, x + 8, y + 20 + 12 * i, i == g_choice.sel ? ">" : " ", 0xFFFFFFu),
            menu_text(im, x + 20, y + 20 + 12 * i, g_choice.opt[i], i == g_choice.sel ? 0xFFFFFFu : 0xA0A0A0u);
    }
}
static void draw_drop_plugin(int k) {
    for (int i = 0; i < g_nimg; i++) if (g_img[i].plugin == k && g_img[i].px) { free(g_img[i].px); g_img[i].px = NULL; }
    for (int i = 0; i < 8; i++) if (g_toast[i].plugin == k) g_toast[i].until = 0;
    if (g_choice.state && g_choice.plugin == k) g_choice.state = 0;
    int o = 0;
    for (int i = 0; i < g_ndraw; i++) if (g_draw[i].plugin != k) g_draw[o++] = g_draw[i];
    g_ndraw = o;
}


#ifdef _WIN32
#include "input_sdl.h"
static HWND our_window(void) {
    HWND w = GetForegroundWindow();
    DWORD pid = 0;
    if (!w) return NULL;
    GetWindowThreadProcessId(w, &pid);
    return pid == GetCurrentProcessId() ? w : NULL;
}
static int hid_vk(int c) {
    if (c >= 4 && c <= 29) return 'A' + (c - 4);
    if (c >= 30 && c <= 38) return '1' + (c - 30);
    if (c == 39) return '0';
    if (c >= 58 && c <= 69) return VK_F1 + (c - 58);
    switch (c) {
    case 40: return VK_RETURN; case 41: return VK_ESCAPE; case 42: return VK_BACK; case 43: return VK_TAB; case 44: return VK_SPACE;
    case 45: return VK_OEM_MINUS; case 46: return VK_OEM_PLUS; case 47: return VK_OEM_4; case 48: return VK_OEM_6; case 49: return VK_OEM_5;
    case 51: return VK_OEM_1; case 52: return VK_OEM_7; case 53: return VK_OEM_3; case 54: return VK_OEM_COMMA; case 55: return VK_OEM_PERIOD; case 56: return VK_OEM_2;
    case 73: return VK_INSERT; case 74: return VK_HOME; case 75: return VK_PRIOR; case 76: return VK_DELETE; case 77: return VK_END; case 78: return VK_NEXT;
    case 79: return VK_RIGHT; case 80: return VK_LEFT; case 81: return VK_DOWN; case 82: return VK_UP;
    case 224: return VK_LCONTROL; case 225: return VK_LSHIFT; case 226: return VK_LMENU; case 228: return VK_RCONTROL; case 229: return VK_RSHIFT; case 230: return VK_RMENU;
    }
    return 0;
}
static int api_controller(char *name, uint32_t cap) {
    const int t = input_sdl_controller(name, cap);
    if (t) return t;
    if (name && cap) snprintf(name, cap, "keyboard");
    return PSP2I_CONTROLLER_KEYBOARD;
}
static int api_key(int code) {
    const int vk = hid_vk(code);
    return vk && our_window() && (GetAsyncKeyState(vk) & 0x8000) ? 1 : 0;
}
static uint32_t api_mouse(int *x, int *y) {
    HWND w = our_window();
    POINT pt;
    RECT rc;
    if (!w || !GetCursorPos(&pt) || !ScreenToClient(w, &pt) || !GetClientRect(w, &rc) || rc.right <= 0 || rc.bottom <= 0) {
        if (x) *x = -1;
        if (y) *y = -1;
        return 0;
    }
    if (x) *x = (int)((long long)pt.x * 480 / rc.right);
    if (y) *y = (int)((long long)pt.y * 272 / rc.bottom);
    return (GetAsyncKeyState(VK_LBUTTON) & 0x8000 ? 1u : 0u) | (GetAsyncKeyState(VK_RBUTTON) & 0x8000 ? 2u : 0u) | (GetAsyncKeyState(VK_MBUTTON) & 0x8000 ? 4u : 0u);
}
#else
static int api_controller(char *name, uint32_t cap) { if (name && cap) snprintf(name, cap, "touch"); return PSP2I_CONTROLLER_TOUCH; }
static int api_key(int code) { (void)code; return 0; }
static uint32_t api_mouse(int *x, int *y) { if (x) *x = -1; if (y) *y = -1; return 0; }
#endif


typedef struct { int plugin; char guest[260], host[1000]; } redir_t;
static redir_t *g_redir;
static int g_nredir, g_credir;
static const char *guest_key(const char *g) {
    const char *c = strchr(g, ':');
    if (c && c - g < 12) g = c + 1;
    while (*g == '/' || *g == '\\') g++;
    return g;
}
static int same_guest(const char *a, const char *b) {
    a = guest_key(a); b = guest_key(b);
    for (; *a && *b; a++, b++) {
        int x = (unsigned char)*a, y = (unsigned char)*b;
        if (x == '\\') x = '/';
        if (y == '\\') y = '/';
        if (x >= 'A' && x <= 'Z') x += 32;
        if (y >= 'A' && y <= 'Z') y += 32;
        if (x != y) return 0;
    }
    return !*a && !*b;
}
static int io_redirect(const char *guest, char *host, size_t cap) {
    for (int i = g_nredir - 1; i >= 0; i--) {
        const redir_t *r = &g_redir[i];
        if (!r->host[0] || r->plugin >= g_nplug || !g_plug[r->plugin].on || !same_guest(r->guest, guest)) continue;
        snprintf(host, cap, "%s", r->host);
        return 1;
    }
    return 0;
}
static int api_file_redirect(const char *guest, const char *host) {
    if (g_cur < 0 || !guest || !guest[0]) return -1;
    for (int i = 0; i < g_nredir; i++)
        if (g_redir[i].plugin == g_cur && g_redir[i].host[0] && same_guest(g_redir[i].guest, guest)) g_redir[i].host[0] = 0;
    if (!host || !host[0]) return 0;
    int k = 0;
    while (k < g_nredir && g_redir[k].host[0]) k++;
    if (k == g_nredir) { if (!grow((void **)&g_redir, &g_credir, g_nredir, sizeof *g_redir)) return -1; g_nredir++; }
    g_redir[k].plugin = g_cur;
    snprintf(g_redir[k].guest, sizeof g_redir[k].guest, "%s", guest);
    snprintf(g_redir[k].host, sizeof g_redir[k].host, "%s", host);
    psp_io_set_redirect(io_redirect);
    return 0;
}
static void make_dir(const char *p) {
#ifdef _WIN32
    CreateDirectoryA(p, NULL);
#else
    mkdir(p, 0777);
#endif
}
static void plugin_stem(int k, char *out, size_t cap) {
    snprintf(out, cap, "%s", g_plug[k].file);
    char *dot = strrchr(out, '.');
    if (dot) *dot = 0;
}
void plugins_dirs(int k, char *data, size_t dcap, char *tmp, size_t tcap) {
    char stem[260];
    plugin_stem(k, stem, sizeof stem);
    if (data) { snprintf(data, dcap, "%s/%s", g_data_dir, stem); make_dir(g_data_dir); make_dir(data); }
    if (tmp) { snprintf(tmp, tcap, "%s/%s", g_tmp_dir, stem); make_dir(g_tmp_dir); make_dir(tmp); }
}
static int api_file_add(const char *guest, const void *data, uint32_t n) {
    if (g_cur < 0 || !guest || !guest[0] || (n && !data)) return -1;
    char dir[1000], path[1200];
    plugins_dirs(g_cur, NULL, 0, dir, sizeof dir);
    uint32_t h = 2166136261u;
    for (const char *c = guest_key(guest); *c; c++) h = (h ^ (uint8_t)(*c >= 'A' && *c <= 'Z' ? *c + 32 : *c)) * 16777619u;
    snprintf(path, sizeof path, "%s/added_%08x.bin", dir, h);
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    const int ok = !n || fwrite(data, 1, n, f) == n;
    if (fclose(f) != 0 || !ok) return -1;
    return api_file_redirect(guest, path);
}
static void file_drop_plugin(int k) {
    for (int i = 0; i < g_nredir; i++) if (g_redir[i].plugin == k) g_redir[i].host[0] = 0;
}


typedef struct { int plugin, channels, loop; int16_t *pcm; uint32_t frames, rate, volume; double pos; } sound_t;
static sound_t *g_snd;
static int g_nsnd, g_csnd;
static int api_sound_play(const int16_t *pcm, uint32_t frames, uint32_t rate, int channels, uint32_t volume, int loop) {
    if (g_cur < 0 || !pcm || !frames || rate < 1000 || rate > 192000 || (channels != 1 && channels != 2) || frames > (1u << 26)) return -1;
    int16_t *c = (int16_t *)malloc((size_t)frames * (size_t)channels * 2);
    if (!c) return -1;
    memcpy(c, pcm, (size_t)frames * (size_t)channels * 2);
    int k = 0;
    while (k < g_nsnd && g_snd[k].pcm) k++;
    if (k == g_nsnd) { if (!grow((void **)&g_snd, &g_csnd, g_nsnd, sizeof *g_snd)) { free(c); return -1; } g_nsnd++; }
    sound_t *t = &g_snd[k];
    t->plugin = g_cur; t->channels = channels; t->loop = loop != 0; t->pcm = c;
    t->frames = frames; t->rate = rate; t->volume = volume > 512 ? 512 : volume; t->pos = 0;
    return k + 1;
}
static void api_sound_stop(int id) {
    if (id < 1 || id > g_nsnd || g_snd[id - 1].plugin != g_cur || !g_snd[id - 1].pcm) return;
    free(g_snd[id - 1].pcm);
    g_snd[id - 1].pcm = NULL;
}
static void api_sound_volume(int id, uint32_t volume) {
    if (id < 1 || id > g_nsnd || g_snd[id - 1].plugin != g_cur || !g_snd[id - 1].pcm) return;
    g_snd[id - 1].volume = volume > 512 ? 512 : volume;
}
static void sound_mix(void) {
    int any = 0;
    for (int i = 0; i < g_nsnd && !any; i++) any = g_snd[i].pcm != NULL;
    if (!any) return;
    int want = 3528 - audio_plugin_queued();
    if (want <= 0) return;
    if (want > 4096) want = 4096;
    static int32_t acc[4096 * 2];
    static int16_t out[4096 * 2];
    memset(acc, 0, (size_t)want * 8);
    for (int i = 0; i < g_nsnd; i++) {
        sound_t *t = &g_snd[i];
        if (!t->pcm) continue;
        if (t->plugin >= g_nplug || !g_plug[t->plugin].on) continue;
        const double step = (double)t->rate / 44100.0;
        for (int f = 0; f < want; f++) {
            uint32_t at = (uint32_t)t->pos;
            if (at >= t->frames) {
                if (!t->loop) { free(t->pcm); t->pcm = NULL; break; }
                t->pos -= (double)t->frames;
                at = (uint32_t)t->pos;
                if (at >= t->frames) at = 0;
            }
            const int32_t l = t->pcm[(size_t)at * (size_t)t->channels];
            const int32_t r = t->channels == 2 ? t->pcm[(size_t)at * 2 + 1] : l;
            acc[f * 2] += l * (int32_t)t->volume / 256;
            acc[f * 2 + 1] += r * (int32_t)t->volume / 256;
            t->pos += step;
        }
    }
    for (int i = 0; i < want * 2; i++) out[i] = (int16_t)(acc[i] > 32767 ? 32767 : acc[i] < -32768 ? -32768 : acc[i]);
    audio_plugin_put(out, (uint32_t)want);
}
static void sound_drop_plugin(int k) {
    for (int i = 0; i < g_nsnd; i++) if (g_snd[i].plugin == k && g_snd[i].pcm) { free(g_snd[i].pcm); g_snd[i].pcm = NULL; }
}


typedef struct { int plugin, kind, n, value, fire; char label[40], choice[16][24]; psp2i_int_fn fn; void *user; } row_t;
static row_t *g_row;
static int g_nrow, g_crow;
static int g_panel = -1, g_panel_sel;
static int api_menu_add(int kind, const char *label, const char *const *choices, int n, int value, psp2i_int_fn fn, void *user) {
    if (g_cur < 0 || kind < PSP2I_MENU_TOGGLE || kind > PSP2I_MENU_BUTTON || !label) return -1;
    if (kind == PSP2I_MENU_CHOICE && (!choices || n < 1 || n > 16)) return -1;
    if (kind == PSP2I_MENU_NUMBER && n < 1) return -1;
    if (!grow((void **)&g_row, &g_crow, g_nrow, sizeof *g_row)) return -1;
    row_t *r = &g_row[g_nrow];
    memset(r, 0, sizeof *r);
    r->plugin = g_cur; r->kind = kind; r->fn = fn; r->user = user;
    r->n = kind == PSP2I_MENU_TOGGLE ? 1 : kind == PSP2I_MENU_BUTTON ? 0 : kind == PSP2I_MENU_CHOICE ? n - 1 : n;
    r->value = value < 0 ? 0 : value > r->n ? r->n : value;
    snprintf(r->label, sizeof r->label, "%s", label);
    if (kind == PSP2I_MENU_CHOICE) for (int i = 0; i < n; i++) snprintf(r->choice[i], sizeof r->choice[0], "%s", choices[i] ? choices[i] : "");
    return ++g_nrow;
}
static int api_menu_set(int id, int value) {
    if (id < 1 || id > g_nrow || g_row[id - 1].plugin != g_cur) return -1;
    row_t *r = &g_row[id - 1];
    r->value = value < 0 ? 0 : value > r->n ? r->n : value;
    return 0;
}
int plugins_has_settings(int k) {
    for (int i = 0; i < g_nrow; i++) if (g_row[i].plugin == k && g_row[i].label[0]) return 1;
    return 0;
}
void plugins_settings_open(int k) { if (plugins_has_settings(k)) { g_panel = k; g_panel_sel = 0; } }
static int panel_rows(int *idx, int max) {
    int n = 0;
    for (int i = 0; i < g_nrow && n < max; i++) if (g_row[i].plugin == g_panel && g_row[i].label[0]) idx[n++] = i;
    return n;
}
static void panel_input(uint32_t down) {
    int idx[64];
    const int n = panel_rows(idx, 64);
    if (!n || (down & PSP2I_BTN_BACK) || g_panel >= g_nplug || !g_plug[g_panel].on) { g_panel = -1; return; }
    if (down & PSP2I_BTN_UP) g_panel_sel = (g_panel_sel + n - 1) % n;
    if (down & PSP2I_BTN_DOWN) g_panel_sel = (g_panel_sel + 1) % n;
    if (g_panel_sel >= n) g_panel_sel = 0;
    row_t *r = &g_row[idx[g_panel_sel]];
    const int d = (down & PSP2I_BTN_LEFT) ? -1 : (down & (PSP2I_BTN_RIGHT | PSP2I_BTN_CONFIRM)) ? 1 : 0;
    if (!d) return;
    if (r->kind == PSP2I_MENU_BUTTON) { if (down & PSP2I_BTN_CONFIRM) r->fire = 1; return; }
    int v = r->value + d;
    if (r->kind == PSP2I_MENU_NUMBER) v = v < 0 ? 0 : v > r->n ? r->n : v;
    else v = (v + r->n + 1) % (r->n + 1);
    if (v != r->value) { r->value = v; r->fire = 1; }
}
static void panel_deliver(void) {
    for (int i = 0; i < g_nrow; i++) {
        row_t *r = &g_row[i];
        if (!r->fire) continue;
        r->fire = 0;
        if (!r->fn || r->plugin >= g_nplug || !g_plug[r->plugin].on) continue;
        const int was = g_cur;
        g_cur = r->plugin;
        r->fn(r->value, r->user);
        g_cur = was;
    }
}
static void panel_draw(menu_image *im) {
    if (g_panel < 0) return;
    int idx[64];
    const int n = panel_rows(idx, 64);
    if (!n) return;
    const int w = 300, h = 26 + 12 * n, x = (im->w - w) / 2, y = (im->h - h) / 2;
    fill(im, x, y, w, h, 0xE0101828u);
    char t[96];
    snprintf(t, sizeof t, "PLUGIN SETTINGS: %.40s", g_plug[g_panel].name);
    menu_text(im, x + 8, y + 6, t, 0xFFD040u);
    for (int i = 0; i < n; i++) {
        const row_t *r = &g_row[idx[i]];
        char v[48];
        if (r->kind == PSP2I_MENU_TOGGLE) snprintf(v, sizeof v, "< %s >", r->value ? "ON" : "OFF");
        else if (r->kind == PSP2I_MENU_NUMBER) snprintf(v, sizeof v, "< %d >", r->value);
        else if (r->kind == PSP2I_MENU_CHOICE) snprintf(v, sizeof v, "< %s >", r->choice[r->value]);
        else snprintf(v, sizeof v, "[OK]");
        const uint32_t c = i == g_panel_sel ? 0xFFFFFFu : 0xA0A0A0u;
        menu_text(im, x + 8, y + 22 + 12 * i, i == g_panel_sel ? ">" : " ", c);
        menu_text(im, x + 20, y + 22 + 12 * i, r->label, c);
        menu_text(im, x + w - 8 - menu_text_width(v), y + 22 + 12 * i, v, c);
    }
}
static void rows_drop_plugin(int k) {
    for (int i = 0; i < g_nrow; i++) if (g_row[i].plugin == k) { g_row[i].label[0] = 0; g_row[i].fn = NULL; g_row[i].fire = 0; }
    if (g_panel == k) g_panel = -1;
}

int plugins_choice_open(void) { return g_choice.state == 1 || g_panel >= 0; }
static void panel_draw_hook(menu_image *im) { panel_draw(im); }
void plugins_load(const char *game_dir, const char *build_name) {
    net_up();
    snprintf(g_game_dir, sizeof g_game_dir, "%s", game_dir);
    snprintf(g_plugin_dir, sizeof g_plugin_dir, "%s/plugins", game_dir);
    snprintf(g_build, sizeof g_build, "%s", build_name);
    snprintf(g_data_dir, sizeof g_data_dir, "%s/data", g_plugin_dir);
    snprintf(g_tmp_dir, sizeof g_tmp_dir, "%s/tmp", g_plugin_dir);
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
    g_api.extra_alloc = api_extra_alloc;
    g_api.extra_free = api_extra_free;
    g_api.call_guest_ex = api_call_guest_ex;
    g_api.fpr = api_fpr;
    g_api.set_fpr = api_set_fpr;
    g_api.texture_find = api_texture_find;
    g_api.texture_replace = api_texture_replace;
    g_api.texture_read = api_texture_read;
    g_api.wait_us = api_wait_us;
    g_api.job_start = api_job_start;
    g_api.job_state = api_job_state;
    g_api.job_result = api_job_result;
    g_api.job_output = api_job_output;
    g_api.unregister = api_unregister;
    g_api.call_firmware = api_call_firmware;
    g_api.readf = api_readf; g_api.writef = api_writef; g_api.read64 = api_read64; g_api.write64 = api_write64;
    g_api.mem_valid = api_mem_valid; g_api.mem_find = api_mem_find;
    g_api.watch = api_watch; g_api.unwatch = api_unwatch;
    g_api.on_unload = api_on_unload; g_api.on_input = api_on_input; g_api.on_draw = api_on_draw;
    g_api.on_menu = api_on_menu; g_api.on_message = api_on_message; g_api.on_peer = api_on_peer;
    g_api.peer_send = api_peer_send; g_api.players = api_players;
    g_api.pad = api_pad;
    g_api.setting_set = api_setting_set;
    g_api.job_cancel = api_job_cancel; g_api.job_cancelled = api_job_cancelled; g_api.job_progress = api_job_progress;
    g_api.now_us = api_now_us; g_api.frame_us = api_frame_us; g_api.target_fps = api_target_fps;
    g_api.send = api_send; g_api.plugin_info = api_plugin_info;
    g_api.stash_put = api_stash_put; g_api.stash_get = api_stash_get;
    g_api.log_level = api_log_level;
    g_api.plugin_field = api_plugin_field;
    g_api.extra_alloc_cpu = api_extra_alloc_cpu;
    g_api.net_send_to = api_net_send_to; g_api.net_recv_from = api_net_recv_from; g_api.net_peer = api_net_peer;
    g_api.perf_stats = api_perf_stats; g_api.on_audio = api_on_audio; g_api.audio_take = api_audio_take;
    g_api.screen_size = api_screen_size; g_api.image_new = api_image_new; g_api.image_free = api_image_free;
    g_api.draw_image = api_draw_image; g_api.draw_rect = api_draw_rect; g_api.draw_text = api_draw_text;
    g_api.toast = api_toast; g_api.choose = api_choose;
    g_api.controller = api_controller; g_api.key = api_key; g_api.mouse = api_mouse;
    g_api.data_dir = g_data_dir; g_api.tmp_dir = g_tmp_dir;
    g_api.file_redirect = api_file_redirect; g_api.file_add = api_file_add;
    g_api.menu_add = api_menu_add; g_api.menu_set = api_menu_set;
    g_api.sound_play = api_sound_play; g_api.sound_stop = api_sound_stop; g_api.sound_volume = api_sound_volume;
    g_api.net_open = api_net_open; g_api.net_listen = api_net_listen; g_api.net_accept = api_net_accept;
    g_api.net_send = api_net_send; g_api.net_recv = api_net_recv; g_api.net_close = api_net_close;
    g_job_api = g_api;
    job_api_build(&g_job_api);

    typedef struct { char s[260]; } name_t;
    name_t *names = NULL;
    int n = 0, cap = 0;
#ifdef _WIN32
    char pat[700];
    snprintf(pat, sizeof pat, "%s\\*", g_plugin_dir);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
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
    qsort(names, (size_t)n, sizeof names[0], cmp_name);
    fprintf(stderr, "plugins: %d in %s (interface version %d)\n", n, g_plugin_dir, PSP2I_PLUGIN_API_VERSION);
    for (int i = 0; i < n; i++) load_one(names[i].s);
    free(names);
    requires_check();
}

void plugins_after_boot(void) {
    for (int k = 0; k < g_nfw; k++) fw_install(k);
}

void plugins_vblank(void) {
    {
        static uint64_t last;
        const uint64_t now = api_now_us();
        if (last) { g_frame_us = (uint32_t)(now - last); perf_frame(now, g_frame_us); }
        last = now;
    }
    g_ndraw = 0;
    choice_deliver();
    panel_deliver();
    sound_mix();
    peer_drain();
#ifdef PSP2I_WASM_PLUGINS
    hot_scan();
#endif
    for (int i = 0; i < g_nplug; i++) {
        ask_t *a = &g_plug[i].ask;
        if (a->state != 3) continue;
        a->state = 0;
        if (!g_plug[i].on) continue;
        g_cur = i;
        a->fn(a->answer, a->user);
    }
    for (int i = 0; i < g_nframe; i++) {
        if (!g_frame[i].fn || !g_plug[g_frame[i].plugin].on) continue;
        g_cur = g_frame[i].plugin;
        g_frame[i].fn(g_frame[i].user);
    }
    g_cur = -1;
    plugins_draw_events();
    g_cur = -1;
    audio_events();
    g_cur = -1;
}

void plugins_shutdown(void) {
    for (int i = 0; i < g_nexit; i++) {
        if (!g_exit[i].fn) continue;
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

void plugins_input(uint32_t held) {
    static uint32_t prev;
    const uint32_t now_down = held & ~prev;
    prev = held;
    g_btn_held = held;
    if (g_choice.state == 1) { choice_input(now_down); return; }
    if (g_panel >= 0) { panel_input(now_down); return; }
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
    g_plug[who].ask.state = 3;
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
