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

struct psp2i_api;
typedef void (*psp2i_job_fn)(const struct psp2i_api *api, const void *in, uint32_t n);

typedef struct psp2i_pad { uint32_t buttons; uint8_t lx, ly, rx, ry; } psp2i_pad;
typedef void (*psp2i_pad_fn)(psp2i_pad *pad, void *user);
typedef void (*psp2i_msg_fn)(const char *from, const char *topic, const void *data, uint32_t n, void *user);

#define PSP2I_FIRMWARE 0
#define PSP2I_HOOK     1
#define PSP2I_FRAME    2
#define PSP2I_EXIT     3
#define PSP2I_UNLOAD   4
#define PSP2I_INPUT    5
#define PSP2I_DRAW     6
#define PSP2I_MENU     7
#define PSP2I_MESSAGE  8
#define PSP2I_PEER     9
#define PSP2I_AUDIO    10

#define PSP2I_REG_HI 32
#define PSP2I_REG_LO 33
#define PSP2I_REG_PC 34

#define PSP2I_PAD_SELECT   0x0001u
#define PSP2I_PAD_START    0x0008u
#define PSP2I_PAD_UP       0x0010u
#define PSP2I_PAD_RIGHT    0x0020u
#define PSP2I_PAD_DOWN     0x0040u
#define PSP2I_PAD_LEFT     0x0080u
#define PSP2I_PAD_L        0x0100u
#define PSP2I_PAD_R        0x0200u
#define PSP2I_PAD_TRIANGLE 0x1000u
#define PSP2I_PAD_CIRCLE   0x2000u
#define PSP2I_PAD_CROSS    0x4000u
#define PSP2I_PAD_SQUARE   0x8000u

#define PSP2I_CONTROLLER_NONE        0
#define PSP2I_CONTROLLER_KEYBOARD    1
#define PSP2I_CONTROLLER_XBOX        2
#define PSP2I_CONTROLLER_PLAYSTATION 3
#define PSP2I_CONTROLLER_NINTENDO    4
#define PSP2I_CONTROLLER_GENERIC     5
#define PSP2I_CONTROLLER_TOUCH       6

#define PSP2I_MENU_TOGGLE 0
#define PSP2I_MENU_NUMBER 1
#define PSP2I_MENU_CHOICE 2
#define PSP2I_MENU_BUTTON 3

#define PSP2I_NET_TCP 0
#define PSP2I_NET_UDP 1
#define PSP2I_NET_ANY 0x100

#define PSP2I_LOG_INFO  0
#define PSP2I_LOG_WARN  1
#define PSP2I_LOG_ERROR 2

#define PSP2I_FIELD_NAME        0
#define PSP2I_FIELD_VERSION     1
#define PSP2I_FIELD_AUTHOR      2
#define PSP2I_FIELD_DESCRIPTION 3
#define PSP2I_FIELD_REQUIRES    4
#define PSP2I_FIELD_FILE        5

typedef struct psp2i_perf {
    uint32_t frame_us;
    uint32_t frame_max_us;
    uint32_t fps_x100;
    uint32_t present_us;
    uint32_t draws;
    uint32_t uploads;
    uint32_t io_bytes_lo;
    uint32_t io_bytes_hi;
} psp2i_perf;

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

    uint32_t (*extra_alloc)(uint32_t size);
    void     (*extra_free)(uint32_t addr);
    uint32_t (*call_guest_ex)(uint32_t func, const uint32_t *args, int nargs, const float *fargs, int nfargs);
    float    (*fpr)(int r);
    void     (*set_fpr)(int r, float v);
    uint32_t (*texture_find)(const char *name);
    int      (*texture_replace)(const char *name, const void *rgba, uint32_t w, uint32_t h);
    int      (*wait_us)(uint32_t us);
    int      (*job_start)(psp2i_job_fn fn, const void *in, uint32_t n);
    int      (*job_state)(int job);
    int32_t  (*job_result)(int job, void *out, uint32_t cap);
    int      (*job_output)(const void *data, uint32_t n);
    int      (*unregister)(int kind, uint32_t target, void *fn);
    uint32_t (*call_firmware)(uint32_t nid, const uint32_t *args, int nargs);
    float    (*readf)(uint32_t addr);
    void     (*writef)(uint32_t addr, float v);
    uint64_t (*read64)(uint32_t addr);
    void     (*write64)(uint32_t addr, uint64_t v);
    int      (*mem_valid)(uint32_t addr, uint32_t len);
    uint32_t (*mem_find)(uint32_t start, uint32_t end, const void *pattern, const void *mask, uint32_t len, uint32_t step);
    int      (*watch)(uint32_t addr, uint32_t len, psp2i_write_fn fn, void *user);
    int      (*unwatch)(int id);
    int      (*on_unload)(psp2i_event_fn fn, void *user);
    int      (*on_input)(psp2i_pad_fn fn, void *user);
    int      (*on_draw)(psp2i_event_fn fn, void *user);
    int      (*on_menu)(psp2i_int_fn fn, void *user);
    int      (*on_message)(psp2i_msg_fn fn, void *user);
    int      (*pad)(psp2i_pad *out);
    int      (*controller)(char *name, uint32_t cap);
    int      (*key)(int scancode);
    uint32_t (*mouse)(int *x, int *y);
    int      (*screen_size)(int *w, int *h);
    int      (*image_new)(const void *rgba, uint32_t w, uint32_t h);
    void     (*image_free)(int id);
    void     (*draw_image)(int id, int x, int y, int w, int h, uint32_t alpha);
    void     (*draw_rect)(int x, int y, int w, int h, uint32_t argb);
    void     (*draw_text)(int x, int y, const char *text, uint32_t argb, int scale);
    int      (*texture_read)(const char *name, void *rgba, uint32_t cap, uint32_t *w, uint32_t *h);
    void     (*toast)(const char *text, uint32_t ms);
    int      (*choose)(const char *title, const char *const *options, int n, psp2i_int_fn fn, void *user);
    int      (*menu_add)(int kind, const char *label, const char *const *choices, int n, int value, psp2i_int_fn fn, void *user);
    int      (*menu_set)(int id, int value);
    int      (*sound_play)(const int16_t *pcm, uint32_t frames, uint32_t rate, int channels, uint32_t volume, int loop);
    void     (*sound_stop)(int id);
    void     (*sound_volume)(int id, uint32_t volume);
    const char *data_dir;
    const char *tmp_dir;
    int      (*file_redirect)(const char *guest_path, const char *host_path);
    int      (*file_add)(const char *guest_path, const void *data, uint32_t n);
    int      (*setting_set)(const char *key, const char *value);
    int      (*job_cancel)(int job);
    int      (*job_cancelled)(void);
    int      (*job_progress)(int job, int percent);
    uint64_t (*now_us)(void);
    uint32_t (*frame_us)(void);
    int      (*target_fps)(void);
    int      (*send)(const char *plugin, const char *topic, const void *data, uint32_t n);
    int      (*plugin_info)(int i, char *name, uint32_t cap, int *on);
    int      (*net_open)(int kind, const char *host, int port);
    int      (*net_listen)(int kind, int port);
    int      (*net_accept)(int h);
    int      (*net_send)(int h, const void *data, uint32_t n);
    int      (*net_recv)(int h, void *buf, uint32_t cap);
    void     (*net_close)(int h);
    int      (*peer_send)(int to, const void *data, uint32_t n);
    int      (*on_peer)(psp2i_msg_fn fn, void *user);
    int      (*players)(int *ids, int max, int *self);
    int      (*stash_put)(const void *data, uint32_t n);
    int32_t  (*stash_get)(void *out, uint32_t cap);
    void     (*log_level)(int level, const char *fmt, ...);
    int      (*plugin_field)(int i, int field, char *buf, uint32_t cap);
    uint32_t (*extra_alloc_cpu)(uint32_t size);
    int      (*net_send_to)(int h, const char *host, int port, const void *data, uint32_t n);
    int      (*net_recv_from)(int h, void *buf, uint32_t cap, char *host, uint32_t host_cap, int *port);
    int      (*net_peer)(int h, char *host, uint32_t cap, int *port);
    int      (*perf_stats)(psp2i_perf *out, uint32_t size);
    int      (*on_audio)(psp2i_event_fn fn, void *user);
    int      (*audio_take)(int ch, int16_t *buf, uint32_t frames);
} psp2i_api;

#define PSP2I_API_HAS(api, m) ((api)->size >= offsetof(psp2i_api, m) + sizeof((api)->m))

typedef struct psp2i_plugin_info {
    const char *name;
    const char *version;
    const char *author;
    const char *description;
    const char *requires;
} psp2i_plugin_info;

typedef int (*psp2i_plugin_init_fn)(const psp2i_api *api, psp2i_plugin_info *info);
#define PSP2I_PLUGIN_INIT_NAME "psp2i_plugin_init"

#if defined(__wasm__)

#include <stdarg.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

int psp2i_plugin_init(const psp2i_api *api, psp2i_plugin_info *info);

#define PSP2I_IMPORT_(n) __attribute__((import_module("psp2i"), import_name(n)))
#define PSP2I_WEAK_ __attribute__((weak))
#define PSP2I_EXPORT_(n) __attribute__((weak, export_name(n)))

PSP2I_IMPORT_("api_version") uint32_t psp2i__api_version(void);
PSP2I_IMPORT_("get_string")  uint32_t psp2i__get_string(uint32_t which, char *buf, uint32_t cap);
PSP2I_IMPORT_("set_info")    void     psp2i__set_info(const char *name, const char *version);
PSP2I_IMPORT_("set_meta")    void     psp2i__set_meta(const char *author, const char *description, const char *requires);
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
PSP2I_IMPORT_("extra_alloc") uint32_t psp2i__extra_alloc(uint32_t size);
PSP2I_IMPORT_("extra_free")  void     psp2i__extra_free(uint32_t addr);
PSP2I_IMPORT_("call_guest_ex") uint32_t psp2i__call_guest_ex(uint32_t func, const void *args, uint32_t nbytes, const void *fargs, uint32_t fbytes);
PSP2I_IMPORT_("fpr")         float    psp2i__fpr(int32_t r);
PSP2I_IMPORT_("set_fpr")     void     psp2i__set_fpr(int32_t r, float v);
PSP2I_IMPORT_("texture_find") uint32_t psp2i__texture_find(const char *name);
PSP2I_IMPORT_("texture_replace") int32_t psp2i__texture_replace(const char *name, const void *rgba, uint32_t nbytes, uint32_t w, uint32_t h);
PSP2I_IMPORT_("wait_us")     int32_t  psp2i__wait_us(uint32_t us);
PSP2I_IMPORT_("job_start")   int32_t  psp2i__job_start(uint32_t fn, const void *in, uint32_t n);
PSP2I_IMPORT_("job_state")   int32_t  psp2i__job_state(int32_t job);
PSP2I_IMPORT_("job_result")  int32_t  psp2i__job_result(int32_t job, void *out, uint32_t cap);
PSP2I_IMPORT_("job_output")  int32_t  psp2i__job_output(const void *data, uint32_t n);
PSP2I_IMPORT_("unregister")  int32_t  psp2i__unregister(int32_t kind, uint32_t target, uint32_t fn);
PSP2I_IMPORT_("call_firmware") uint32_t psp2i__call_firmware(uint32_t nid, const void *args, uint32_t nbytes);
PSP2I_IMPORT_("readf")       float    psp2i__readf(uint32_t addr);
PSP2I_IMPORT_("writef")      void     psp2i__writef(uint32_t addr, float v);
PSP2I_IMPORT_("read64")      uint64_t psp2i__read64(uint32_t addr);
PSP2I_IMPORT_("write64")     void     psp2i__write64(uint32_t addr, uint64_t v);
PSP2I_IMPORT_("mem_valid")   int32_t  psp2i__mem_valid(uint32_t addr, uint32_t len);
PSP2I_IMPORT_("mem_find")    uint32_t psp2i__mem_find(uint32_t start, uint32_t end, const void *pat, uint32_t len, const void *mask, uint32_t mlen, uint32_t step);
PSP2I_IMPORT_("watch")       int32_t  psp2i__watch(uint32_t addr, uint32_t len, uint32_t fn, uint32_t user);
PSP2I_IMPORT_("unwatch")     int32_t  psp2i__unwatch(int32_t id);
PSP2I_IMPORT_("on_event")    int32_t  psp2i__on_event(int32_t kind, uint32_t fn, uint32_t user);
PSP2I_IMPORT_("pad")         int32_t  psp2i__pad(void *out, uint32_t n);
PSP2I_IMPORT_("controller")  int32_t  psp2i__controller(char *name, uint32_t cap);
PSP2I_IMPORT_("key")         int32_t  psp2i__key(int32_t scancode);
PSP2I_IMPORT_("mouse")       uint32_t psp2i__mouse(void *xy, uint32_t n);
PSP2I_IMPORT_("screen_size") int32_t  psp2i__screen_size(void *wh, uint32_t n);
PSP2I_IMPORT_("image_new")   int32_t  psp2i__image_new(const void *rgba, uint32_t nbytes, uint32_t w, uint32_t h);
PSP2I_IMPORT_("image_free")  void     psp2i__image_free(int32_t id);
PSP2I_IMPORT_("draw_image")  void     psp2i__draw_image(int32_t id, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t alpha);
PSP2I_IMPORT_("draw_rect")   void     psp2i__draw_rect(int32_t x, int32_t y, int32_t w, int32_t h, uint32_t argb);
PSP2I_IMPORT_("draw_text")   void     psp2i__draw_text(int32_t x, int32_t y, const char *text, uint32_t argb, int32_t scale);
PSP2I_IMPORT_("texture_read") int32_t psp2i__texture_read(const char *name, void *rgba, uint32_t cap, void *wh, uint32_t whn);
PSP2I_IMPORT_("toast")       void     psp2i__toast(const char *text, uint32_t ms);
PSP2I_IMPORT_("choose")      int32_t  psp2i__choose(const char *title, const void *packed, uint32_t nbytes, int32_t n, uint32_t fn, uint32_t user);
PSP2I_IMPORT_("menu_add")    int32_t  psp2i__menu_add(int32_t kind, const char *label, const void *packed, uint32_t nbytes, int32_t n, int32_t value, uint32_t fn, uint32_t user);
PSP2I_IMPORT_("menu_set")    int32_t  psp2i__menu_set(int32_t id, int32_t value);
PSP2I_IMPORT_("sound_play")  int32_t  psp2i__sound_play(const void *pcm, uint32_t nbytes, uint32_t frames, uint32_t rate, int32_t channels, uint32_t volume, int32_t loop);
PSP2I_IMPORT_("sound_stop")  void     psp2i__sound_stop(int32_t id);
PSP2I_IMPORT_("sound_volume") void    psp2i__sound_volume(int32_t id, uint32_t volume);
PSP2I_IMPORT_("file_redirect") int32_t psp2i__file_redirect(const char *guest, const char *host);
PSP2I_IMPORT_("file_add")    int32_t  psp2i__file_add(const char *guest, const void *data, uint32_t n);
PSP2I_IMPORT_("setting_set") int32_t  psp2i__setting_set(const char *key, const char *value, int32_t has);
PSP2I_IMPORT_("job_cancel")  int32_t  psp2i__job_cancel(int32_t job);
PSP2I_IMPORT_("job_cancelled") int32_t psp2i__job_cancelled(void);
PSP2I_IMPORT_("job_progress") int32_t psp2i__job_progress(int32_t job, int32_t percent);
PSP2I_IMPORT_("now_us")      uint64_t psp2i__now_us(void);
PSP2I_IMPORT_("frame_us")    uint32_t psp2i__frame_us(void);
PSP2I_IMPORT_("target_fps")  int32_t  psp2i__target_fps(void);
PSP2I_IMPORT_("send")        int32_t  psp2i__send(const char *plugin, const char *topic, const void *data, uint32_t n);
PSP2I_IMPORT_("plugin_info") int32_t  psp2i__plugin_info(int32_t i, char *name, uint32_t cap, void *on, uint32_t onn);
PSP2I_IMPORT_("plugin_field") int32_t psp2i__plugin_field(int32_t i, int32_t field, char *buf, uint32_t cap);
PSP2I_IMPORT_("extra_alloc_cpu") uint32_t psp2i__extra_alloc_cpu(uint32_t size);
PSP2I_IMPORT_("net_send_to") int32_t psp2i__net_send_to(int32_t h, const char *host, int32_t port, const void *data, uint32_t n);
PSP2I_IMPORT_("net_recv_from") int32_t psp2i__net_recv_from(int32_t h, void *buf, uint32_t cap, char *host, uint32_t hcap, void *port, uint32_t pn);
PSP2I_IMPORT_("net_peer") int32_t psp2i__net_peer(int32_t h, char *host, uint32_t cap, void *port, uint32_t pn);
PSP2I_IMPORT_("perf_stats") int32_t psp2i__perf_stats(void *out, uint32_t n);
PSP2I_IMPORT_("audio_take") int32_t psp2i__audio_take(int32_t ch, void *buf, uint32_t n);
PSP2I_IMPORT_("net_open")    int32_t  psp2i__net_open(int32_t kind, const char *host, int32_t port);
PSP2I_IMPORT_("net_listen")  int32_t  psp2i__net_listen(int32_t kind, int32_t port);
PSP2I_IMPORT_("net_accept")  int32_t  psp2i__net_accept(int32_t h);
PSP2I_IMPORT_("net_send")    int32_t  psp2i__net_send(int32_t h, const void *data, uint32_t n);
PSP2I_IMPORT_("net_recv")    int32_t  psp2i__net_recv(int32_t h, void *buf, uint32_t cap);
PSP2I_IMPORT_("net_close")   void     psp2i__net_close(int32_t h);
PSP2I_IMPORT_("peer_send")   int32_t  psp2i__peer_send(int32_t to, const void *data, uint32_t n);
PSP2I_IMPORT_("players")     int32_t  psp2i__players(void *ids, uint32_t nbytes, void *self, uint32_t sn);
PSP2I_IMPORT_("stash_put")   int32_t  psp2i__stash_put(const void *data, uint32_t n);
PSP2I_IMPORT_("stash_get")   int32_t  psp2i__stash_get(void *out, uint32_t cap);
PSP2I_IMPORT_("log_level")   void     psp2i__log_level(int32_t level, const char *text, uint32_t len);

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
PSP2I_WEAK_ uint32_t psp2i__w_extra_alloc(uint32_t n) { return psp2i__extra_alloc(n); }
PSP2I_WEAK_ void psp2i__w_extra_free(uint32_t a) { psp2i__extra_free(a); }
PSP2I_WEAK_ uint32_t psp2i__w_call_guest_ex(uint32_t func, const uint32_t *args, int nargs, const float *fargs, int nfargs) {
    return psp2i__call_guest_ex(func, args, nargs > 0 ? (uint32_t)nargs * 4u : 0u, fargs, nfargs > 0 ? (uint32_t)nfargs * 4u : 0u);
}
PSP2I_WEAK_ float psp2i__w_fpr(int r) { return psp2i__fpr(r); }
PSP2I_WEAK_ void psp2i__w_set_fpr(int r, float v) { psp2i__set_fpr(r, v); }
PSP2I_WEAK_ uint32_t psp2i__w_texture_find(const char *name) { return psp2i__texture_find(name ? name : ""); }
PSP2I_WEAK_ int psp2i__w_texture_replace(const char *name, const void *rgba, uint32_t w, uint32_t h) {
    return psp2i__texture_replace(name ? name : "", rgba, rgba ? w * h * 4u : 0u, w, h);
}
PSP2I_WEAK_ int psp2i__w_wait_us(uint32_t us) { return psp2i__wait_us(us); }
PSP2I_WEAK_ int psp2i__w_job_start(psp2i_job_fn fn, const void *in, uint32_t n) { return psp2i__job_start((uint32_t)(uintptr_t)fn, in, in ? n : 0u); }
PSP2I_WEAK_ int psp2i__w_job_state(int job) { return psp2i__job_state(job); }
PSP2I_WEAK_ int32_t psp2i__w_job_result(int job, void *out, uint32_t cap) { return psp2i__job_result(job, out, out ? cap : 0u); }
PSP2I_WEAK_ int psp2i__w_job_output(const void *data, uint32_t n) { return psp2i__job_output(data, data ? n : 0u); }

PSP2I_WEAK_ int psp2i__w_unregister(int kind, uint32_t target, void *fn) { return psp2i__unregister(kind, target, (uint32_t)(uintptr_t)fn); }
PSP2I_WEAK_ uint32_t psp2i__w_call_firmware(uint32_t nid, const uint32_t *args, int nargs) {
    return psp2i__call_firmware(nid, args, args && nargs > 0 ? (uint32_t)nargs * 4u : 0u);
}
PSP2I_WEAK_ float psp2i__w_readf(uint32_t a) { return psp2i__readf(a); }
PSP2I_WEAK_ void psp2i__w_writef(uint32_t a, float v) { psp2i__writef(a, v); }
PSP2I_WEAK_ uint64_t psp2i__w_read64(uint32_t a) { return psp2i__read64(a); }
PSP2I_WEAK_ void psp2i__w_write64(uint32_t a, uint64_t v) { psp2i__write64(a, v); }
PSP2I_WEAK_ int psp2i__w_mem_valid(uint32_t a, uint32_t n) { return psp2i__mem_valid(a, n); }
PSP2I_WEAK_ uint32_t psp2i__w_mem_find(uint32_t start, uint32_t end, const void *pat, const void *mask, uint32_t len, uint32_t step) {
    return pat ? psp2i__mem_find(start, end, pat, len, mask, mask ? len : 0u, step) : 0u;
}
PSP2I_WEAK_ int psp2i__w_watch(uint32_t addr, uint32_t len, psp2i_write_fn fn, void *user) { return psp2i__watch(addr, len, (uint32_t)(uintptr_t)fn, (uint32_t)(uintptr_t)user); }
PSP2I_WEAK_ int psp2i__w_unwatch(int id) { return psp2i__unwatch(id); }
PSP2I_WEAK_ int psp2i__w_on_unload(psp2i_event_fn fn, void *user) { return psp2i__on_event(PSP2I_UNLOAD, (uint32_t)(uintptr_t)fn, (uint32_t)(uintptr_t)user); }
PSP2I_WEAK_ int psp2i__w_on_input(psp2i_pad_fn fn, void *user) { return psp2i__on_event(PSP2I_INPUT, (uint32_t)(uintptr_t)fn, (uint32_t)(uintptr_t)user); }
PSP2I_WEAK_ int psp2i__w_on_draw(psp2i_event_fn fn, void *user) { return psp2i__on_event(PSP2I_DRAW, (uint32_t)(uintptr_t)fn, (uint32_t)(uintptr_t)user); }
PSP2I_WEAK_ int psp2i__w_on_menu(psp2i_int_fn fn, void *user) { return psp2i__on_event(PSP2I_MENU, (uint32_t)(uintptr_t)fn, (uint32_t)(uintptr_t)user); }
PSP2I_WEAK_ int psp2i__w_on_message(psp2i_msg_fn fn, void *user) { return psp2i__on_event(PSP2I_MESSAGE, (uint32_t)(uintptr_t)fn, (uint32_t)(uintptr_t)user); }
PSP2I_WEAK_ int psp2i__w_on_peer(psp2i_msg_fn fn, void *user) { return psp2i__on_event(PSP2I_PEER, (uint32_t)(uintptr_t)fn, (uint32_t)(uintptr_t)user); }
PSP2I_WEAK_ int psp2i__w_pad(psp2i_pad *out) {
    psp2i_pad p;
    memset(&p, 0, sizeof p);
    const int r = psp2i__pad(&p, sizeof p);
    if (out) *out = p;
    return r;
}
PSP2I_WEAK_ int psp2i__w_controller(char *name, uint32_t cap) { return psp2i__controller(name, name ? cap : 0u); }
PSP2I_WEAK_ int psp2i__w_key(int sc) { return psp2i__key(sc); }
PSP2I_WEAK_ uint32_t psp2i__w_mouse(int *x, int *y) {
    int v[2] = { 0, 0 };
    const uint32_t b = psp2i__mouse(v, sizeof v);
    if (x) *x = v[0];
    if (y) *y = v[1];
    return b;
}
PSP2I_WEAK_ int psp2i__w_screen_size(int *w, int *h) {
    int v[2] = { 0, 0 };
    const int r = psp2i__screen_size(v, sizeof v);
    if (w) *w = v[0];
    if (h) *h = v[1];
    return r;
}
PSP2I_WEAK_ int psp2i__w_image_new(const void *rgba, uint32_t w, uint32_t h) { return rgba ? psp2i__image_new(rgba, w * h * 4u, w, h) : -1; }
PSP2I_WEAK_ void psp2i__w_image_free(int id) { psp2i__image_free(id); }
PSP2I_WEAK_ void psp2i__w_draw_image(int id, int x, int y, int w, int h, uint32_t alpha) { psp2i__draw_image(id, x, y, w, h, alpha); }
PSP2I_WEAK_ void psp2i__w_draw_rect(int x, int y, int w, int h, uint32_t argb) { psp2i__draw_rect(x, y, w, h, argb); }
PSP2I_WEAK_ void psp2i__w_draw_text(int x, int y, const char *t, uint32_t argb, int scale) { psp2i__draw_text(x, y, t ? t : "", argb, scale); }
PSP2I_WEAK_ int psp2i__w_texture_read(const char *name, void *rgba, uint32_t cap, uint32_t *w, uint32_t *h) {
    uint32_t v[2] = { 0, 0 };
    const int r = psp2i__texture_read(name ? name : "", rgba, rgba ? cap : 0u, v, sizeof v);
    if (w) *w = v[0];
    if (h) *h = v[1];
    return r;
}
PSP2I_WEAK_ void psp2i__w_toast(const char *t, uint32_t ms) { psp2i__toast(t ? t : "", ms); }
PSP2I_WEAK_ char *psp2i__w_pack(const char *const *s, int n, uint32_t *len) {
    uint32_t k = 0;
    for (int i = 0; i < n; i++) k += (uint32_t)strlen(s[i] ? s[i] : "") + 1u;
    char *b = (char *)malloc(k ? k : 1u);
    if (!b) return NULL;
    uint32_t o = 0;
    for (int i = 0; i < n; i++) {
        const char *t = s[i] ? s[i] : "";
        const uint32_t m = (uint32_t)strlen(t) + 1u;
        memcpy(b + o, t, m);
        o += m;
    }
    *len = k;
    return b;
}
PSP2I_WEAK_ int psp2i__w_choose(const char *title, const char *const *options, int n, psp2i_int_fn fn, void *user) {
    if (!options || n < 1 || n > 16) return -1;
    uint32_t len = 0;
    char *b = psp2i__w_pack(options, n, &len);
    if (!b) return -1;
    const int r = psp2i__choose(title ? title : "", b, len, n, (uint32_t)(uintptr_t)fn, (uint32_t)(uintptr_t)user);
    free(b);
    return r;
}
PSP2I_WEAK_ int psp2i__w_menu_add(int kind, const char *label, const char *const *choices, int n, int value, psp2i_int_fn fn, void *user) {
    uint32_t len = 0;
    char *b = NULL;
    if (choices) {
        if (n < 1 || n > 16 || !(b = psp2i__w_pack(choices, n, &len))) return -1;
    }
    const int r = psp2i__menu_add(kind, label ? label : "", b, len, n, value, (uint32_t)(uintptr_t)fn, (uint32_t)(uintptr_t)user);
    free(b);
    return r;
}
PSP2I_WEAK_ int psp2i__w_menu_set(int id, int value) { return psp2i__menu_set(id, value); }
PSP2I_WEAK_ int psp2i__w_sound_play(const int16_t *pcm, uint32_t frames, uint32_t rate, int channels, uint32_t volume, int loop) {
    if (!pcm || channels < 1 || channels > 2) return -1;
    return psp2i__sound_play(pcm, frames * (uint32_t)channels * 2u, frames, rate, channels, volume, loop);
}
PSP2I_WEAK_ void psp2i__w_sound_stop(int id) { psp2i__sound_stop(id); }
PSP2I_WEAK_ void psp2i__w_sound_volume(int id, uint32_t v) { psp2i__sound_volume(id, v); }
PSP2I_WEAK_ int psp2i__w_file_redirect(const char *guest, const char *host) { return psp2i__file_redirect(guest ? guest : "", host ? host : ""); }
PSP2I_WEAK_ int psp2i__w_file_add(const char *guest, const void *data, uint32_t n) { return psp2i__file_add(guest ? guest : "", data, data ? n : 0u); }
PSP2I_WEAK_ int psp2i__w_setting_set(const char *key, const char *value) { return psp2i__setting_set(key ? key : "", value ? value : "", value != NULL); }
PSP2I_WEAK_ int psp2i__w_job_cancel(int job) { return psp2i__job_cancel(job); }
PSP2I_WEAK_ int psp2i__w_job_cancelled(void) { return psp2i__job_cancelled(); }
PSP2I_WEAK_ int psp2i__w_job_progress(int job, int pct) { return psp2i__job_progress(job, pct); }
PSP2I_WEAK_ uint64_t psp2i__w_now_us(void) { return psp2i__now_us(); }
PSP2I_WEAK_ uint32_t psp2i__w_frame_us(void) { return psp2i__frame_us(); }
PSP2I_WEAK_ int psp2i__w_target_fps(void) { return psp2i__target_fps(); }
PSP2I_WEAK_ int psp2i__w_send(const char *plugin, const char *topic, const void *data, uint32_t n) {
    return psp2i__send(plugin ? plugin : "", topic ? topic : "", data, data ? n : 0u);
}
PSP2I_WEAK_ int psp2i__w_plugin_info(int i, char *name, uint32_t cap, int *on) {
    int o = 0;
    const int r = psp2i__plugin_info(i, name, name ? cap : 0u, &o, sizeof o);
    if (on) *on = o;
    return r;
}
PSP2I_WEAK_ int psp2i__w_plugin_field(int i, int field, char *buf, uint32_t cap) { return psp2i__plugin_field(i, field, buf, buf ? cap : 0u); }
PSP2I_WEAK_ uint32_t psp2i__w_extra_alloc_cpu(uint32_t n) { return psp2i__extra_alloc_cpu(n); }
PSP2I_WEAK_ int psp2i__w_net_send_to(int h, const char *host, int port, const void *data, uint32_t n) { return psp2i__net_send_to(h, host ? host : "", port, data, n); }
PSP2I_WEAK_ int psp2i__w_net_recv_from(int h, void *buf, uint32_t cap, char *host, uint32_t hcap, int *port) {
    int p = 0;
    const int r = psp2i__net_recv_from(h, buf, cap, host, host ? hcap : 0u, &p, sizeof p);
    if (port) *port = p;
    return r;
}
PSP2I_WEAK_ int psp2i__w_net_peer(int h, char *host, uint32_t cap, int *port) {
    int p = 0;
    const int r = psp2i__net_peer(h, host, host ? cap : 0u, &p, sizeof p);
    if (port) *port = p;
    return r;
}
PSP2I_WEAK_ int psp2i__w_perf_stats(psp2i_perf *out, uint32_t size) { return psp2i__perf_stats(out, out ? size : 0u); }
PSP2I_WEAK_ int psp2i__w_on_audio(psp2i_event_fn fn, void *user) { return psp2i__on_event(PSP2I_AUDIO, (uint32_t)(uintptr_t)fn, (uint32_t)(uintptr_t)user); }
PSP2I_WEAK_ int psp2i__w_audio_take(int ch, int16_t *buf, uint32_t frames) { return psp2i__audio_take(ch, buf, buf ? frames * 4u : 0u); }
PSP2I_WEAK_ int psp2i__w_net_open(int kind, const char *host, int port) { return psp2i__net_open(kind, host ? host : "", port); }
PSP2I_WEAK_ int psp2i__w_net_listen(int kind, int port) { return psp2i__net_listen(kind, port); }
PSP2I_WEAK_ int psp2i__w_net_accept(int h) { return psp2i__net_accept(h); }
PSP2I_WEAK_ int psp2i__w_net_send(int h, const void *d, uint32_t n) { return psp2i__net_send(h, d, d ? n : 0u); }
PSP2I_WEAK_ int psp2i__w_net_recv(int h, void *b, uint32_t cap) { return psp2i__net_recv(h, b, b ? cap : 0u); }
PSP2I_WEAK_ void psp2i__w_net_close(int h) { psp2i__net_close(h); }
PSP2I_WEAK_ int psp2i__w_peer_send(int to, const void *d, uint32_t n) { return psp2i__peer_send(to, d, d ? n : 0u); }
PSP2I_WEAK_ int psp2i__w_players(int *ids, int max, int *self) {
    int me = 0;
    const int r = psp2i__players(ids, ids && max > 0 ? (uint32_t)max * 4u : 0u, &me, sizeof me);
    if (self) *self = me;
    return r;
}
PSP2I_WEAK_ int psp2i__w_stash_put(const void *d, uint32_t n) { return psp2i__stash_put(d, d ? n : 0u); }
PSP2I_WEAK_ int32_t psp2i__w_stash_get(void *out, uint32_t cap) { return psp2i__stash_get(out, out ? cap : 0u); }
PSP2I_WEAK_ void psp2i__w_log_level(int level, const char *fmt, ...) {
    char line[1024];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    if (n < 0) n = 0;
    if (n >= (int)sizeof line) n = (int)sizeof line - 1;
    psp2i__log_level(level, line, (uint32_t)n);
}

PSP2I_WEAK_ const char *psp2i__w_string(uint32_t which) {
    static char s[6][512];
    psp2i__get_string(which, s[which], sizeof s[which]);
    return s[which];
}

PSP2I_WEAK_ void psp2i__w_fill(psp2i_api *a) {
    psp2i_api api;
    memset(&api, 0, sizeof api);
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
    api.extra_alloc = psp2i__w_extra_alloc; api.extra_free = psp2i__w_extra_free;
    api.call_guest_ex = psp2i__w_call_guest_ex;
    api.fpr = psp2i__w_fpr; api.set_fpr = psp2i__w_set_fpr;
    api.texture_find = psp2i__w_texture_find; api.texture_replace = psp2i__w_texture_replace;
    api.wait_us = psp2i__w_wait_us;
    api.job_start = psp2i__w_job_start; api.job_state = psp2i__w_job_state;
    api.job_result = psp2i__w_job_result; api.job_output = psp2i__w_job_output;
    api.unregister = psp2i__w_unregister; api.call_firmware = psp2i__w_call_firmware;
    api.readf = psp2i__w_readf; api.writef = psp2i__w_writef; api.read64 = psp2i__w_read64; api.write64 = psp2i__w_write64;
    api.mem_valid = psp2i__w_mem_valid; api.mem_find = psp2i__w_mem_find;
    api.watch = psp2i__w_watch; api.unwatch = psp2i__w_unwatch;
    api.on_unload = psp2i__w_on_unload; api.on_input = psp2i__w_on_input; api.on_draw = psp2i__w_on_draw;
    api.on_menu = psp2i__w_on_menu; api.on_message = psp2i__w_on_message;
    api.pad = psp2i__w_pad; api.controller = psp2i__w_controller; api.key = psp2i__w_key;
    api.mouse = psp2i__w_mouse; api.screen_size = psp2i__w_screen_size;
    api.image_new = psp2i__w_image_new; api.image_free = psp2i__w_image_free;
    api.draw_image = psp2i__w_draw_image; api.draw_rect = psp2i__w_draw_rect; api.draw_text = psp2i__w_draw_text;
    api.texture_read = psp2i__w_texture_read; api.toast = psp2i__w_toast; api.choose = psp2i__w_choose;
    api.menu_add = psp2i__w_menu_add; api.menu_set = psp2i__w_menu_set;
    api.sound_play = psp2i__w_sound_play; api.sound_stop = psp2i__w_sound_stop; api.sound_volume = psp2i__w_sound_volume;
    api.data_dir = psp2i__w_string(4); api.tmp_dir = psp2i__w_string(5);
    api.file_redirect = psp2i__w_file_redirect; api.file_add = psp2i__w_file_add;
    api.setting_set = psp2i__w_setting_set;
    api.job_cancel = psp2i__w_job_cancel; api.job_cancelled = psp2i__w_job_cancelled; api.job_progress = psp2i__w_job_progress;
    api.now_us = psp2i__w_now_us; api.frame_us = psp2i__w_frame_us; api.target_fps = psp2i__w_target_fps;
    api.send = psp2i__w_send; api.plugin_info = psp2i__w_plugin_info;
    api.net_open = psp2i__w_net_open; api.net_listen = psp2i__w_net_listen; api.net_accept = psp2i__w_net_accept;
    api.net_send = psp2i__w_net_send; api.net_recv = psp2i__w_net_recv; api.net_close = psp2i__w_net_close;
    api.peer_send = psp2i__w_peer_send; api.on_peer = psp2i__w_on_peer; api.players = psp2i__w_players;
    api.stash_put = psp2i__w_stash_put; api.stash_get = psp2i__w_stash_get;
    api.log_level = psp2i__w_log_level; api.plugin_field = psp2i__w_plugin_field;
    api.extra_alloc_cpu = psp2i__w_extra_alloc_cpu;
    api.net_send_to = psp2i__w_net_send_to; api.net_recv_from = psp2i__w_net_recv_from; api.net_peer = psp2i__w_net_peer;
    api.perf_stats = psp2i__w_perf_stats; api.on_audio = psp2i__w_on_audio; api.audio_take = psp2i__w_audio_take;
    *a = api;
}

PSP2I_EXPORT_("psp2i_wasm_init") int32_t psp2i__wasm_init(void) {
    static psp2i_api api;
    static psp2i_plugin_info info;
    psp2i__w_fill(&api);
    const int rc = psp2i_plugin_init(&api, &info);
    psp2i__set_info(info.name ? info.name : "", info.version ? info.version : "");
    psp2i__set_meta(info.author ? info.author : "", info.description ? info.description : "", info.requires ? info.requires : "");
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

PSP2I_EXPORT_("psp2i_wasm_job") void psp2i__wasm_job(uint32_t fn, const void *in, uint32_t n) {
    static psp2i_api api;
    psp2i__w_fill(&api);
    ((psp2i_job_fn)(uintptr_t)fn)(&api, in, n);
}

PSP2I_EXPORT_("psp2i_wasm_event") void psp2i__wasm_event(uint32_t fn, uint32_t user) {
    ((psp2i_event_fn)(uintptr_t)fn)((void *)(uintptr_t)user);
}
PSP2I_EXPORT_("psp2i_wasm_event3") void psp2i__wasm_event3(uint32_t fn, uint32_t user, uint32_t kind,
                                                           uint32_t a, uint32_t b, uint32_t c) {
    if (kind == 1) ((psp2i_write_fn)(uintptr_t)fn)(a, b, c, (void *)(uintptr_t)user);
    else if (kind == 2) ((psp2i_pad_fn)(uintptr_t)fn)((psp2i_pad *)(uintptr_t)a, (void *)(uintptr_t)user);
    else ((psp2i_int_fn)(uintptr_t)fn)((int)a, (void *)(uintptr_t)user);
}
PSP2I_EXPORT_("psp2i_wasm_msg") void psp2i__wasm_msg(uint32_t fn, uint32_t user, uint32_t from, uint32_t topic,
                                                     uint32_t data, uint32_t n) {
    ((psp2i_msg_fn)(uintptr_t)fn)((const char *)(uintptr_t)from, (const char *)(uintptr_t)topic,
                                  (const void *)(uintptr_t)data, n, (void *)(uintptr_t)user);
}
#endif

#ifdef __cplusplus
}
#endif
#endif
