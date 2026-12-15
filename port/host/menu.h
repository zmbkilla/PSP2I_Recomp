
#ifndef PSP2I_MENU_H
#define PSP2I_MENU_H

#include <stdint.h>

enum {
    MI_TOGGLE  = 1 << 0,
    MI_UP      = 1 << 1,
    MI_DOWN    = 1 << 2,
    MI_LEFT    = 1 << 3,
    MI_RIGHT   = 1 << 4,
    MI_CONFIRM = 1 << 5,
    MI_BACK    = 1 << 6,
    MI_ALT     = 1 << 7,
};

#define MENU_PLUGIN_ROWS 12
enum { MENU_GRAPHICS,
       MENU_MASTER_VOL, MENU_MUSIC_VOL, MENU_SFX_VOL, MENU_ATTENUATION, MENU_FONT, MENU_CONTROLS, MENU_TESTS, MENU_EXTRACT_MODELS, MENU_LOAD_MODELS, MENU_MODS, MENU_PLUGINS, MENU_PLUGIN_SETTINGS, MENU_RESTART, MENU_QUIT, MENU_CLOSE,
       MENU_RS_ON, MENU_RS_SPEED, MENU_RS_SPEED_Y, MENU_DEADZONE, MENU_MOUSE_CAM, MENU_KEYS, MENU_SWAP_OC, MENU_TOUCH_COLOR, MENU_TOUCH_ALPHA, MENU_CONTROLS_BACK,
       MENU_TEST_TICKS, MENU_TEST_LOGIC, MENU_TESTS_BACK,
       MENU_FRAME_RATE, MENU_FPS_FIXES, MENU_FPS_COUNTER, MENU_RESOLUTION, MENU_RENDER_SCALE, MENU_UI_SCALE, MENU_RENDERER, MENU_DRAW_DIST, MENU_VERTEX_WORK, MENU_INTERP,
       MENU_GRAPHICS_BACK,
       MENU_PSN_MISSIONS, MENU_MODS_BACK,
       MENU_PLUGIN_FIRST, MENU_PLUGINS_BACK = MENU_PLUGIN_FIRST + MENU_PLUGIN_ROWS,
       MENU_KEY_FIRST, MENU_KEYS_RESET = MENU_KEY_FIRST + 16, MENU_KEYS_BACK,
       MENU_ITEMS };
enum { MENU_PAGE_MAIN, MENU_PAGE_CONTROLS, MENU_PAGE_TESTS, MENU_PAGE_GRAPHICS, MENU_PAGE_KEYS, MENU_PAGE_MODS, MENU_PAGE_PLUGINS };

enum { KB_UP, KB_DOWN, KB_LEFT, KB_RIGHT, KB_TRIANGLE, KB_CIRCLE, KB_CROSS, KB_SQUARE, KB_L, KB_R,
       KB_START, KB_SELECT, KB_STICK_UP, KB_STICK_DOWN, KB_STICK_LEFT, KB_STICK_RIGHT, KB_N };
int menu_page_of(int item);

enum { TOUCH_DEFAULT, TOUCH_WHITE, TOUCH_BLACK, TOUCH_YELLOW, TOUCH_CYAN, TOUCH_PINK, TOUCH_COLORS };
#define TOUCH_ALPHA_MIN     2
#define TOUCH_ALPHA_DEFAULT 3
const char *menu_touch_color_name(int c);
int  menu_touch_color_parse(const char *s);

enum { VOL_MASTER, VOL_MUSIC, VOL_SFX, VOL_N };
#define VOL_STEPS 10
enum { ATT_OFF, ATT_ON, ATT_MODES };
#define ATT_DEFAULT ATT_ON

enum { RES_960x544, RES_1280x720, RES_1920x1080, RES_2560x1440, RES_3840x2160, RES_FULLSCREEN, RES_MODES };
#define RES_DEFAULT RES_1920x1080
const char *menu_res_name(int mode);
int  menu_res_size(int mode, int *w, int *h);
int  menu_res_parse(const char *s);

enum { REN_D3D11, REN_GL, REN_SOFTWARE, REN_MENU_CHOICES = 2 };

enum { RS_NATIVE, RS_720P, RS_1080P, RS_CHOICES };
int         menu_render_scale_rows(int rs);
const char *menu_render_scale_name(int rs);
const char *menu_ren_key(int r);
int  menu_ren_parse(const char *s);

#define MENU_RS_STEPS 5
#define UI_SCALE_MIN 50
#define UI_SCALE_MAX 150
#define UI_SCALE_STEP 10
#define MENU_DZ_STEPS 7

enum {
    MFX_OPENED      = 1 << 0,
    MFX_FPS_FIXES   = 1 << 5,
    MFX_CLOSED      = 1 << 1,
    MFX_FPS_CHANGED = 1 << 2,
    MFX_SHOW_FPS    = 1 << 3,
    MFX_RS_SPEED    = 1 << 4,
    MFX_RES_CHANGED = 1 << 6,
    MFX_RESTART     = 1 << 7,
    MFX_UI_SCALE    = 1 << 8,
    MFX_RENDERER    = 1 << 9,
    MFX_AUDIO       = 1 << 10,
    MFX_FONT        = 1 << 12,
    MFX_SWAP_OC     = 1 << 13,
    MFX_TOUCH       = 1 << 14,
    MFX_RS_ON       = 1 << 15,
    MFX_TESTS       = 1 << 16,
    MFX_DRAW_DIST   = 1 << 17,
    MFX_RENDER_SCALE = 1 << 18,
    MFX_VERTEX      = 1 << 19,
    MFX_QUIT        = 1 << 20,
    MFX_LOAD_MODELS = 1 << 22,
    MFX_EXTRACT     = 1 << 21,
    MFX_DEADZONE    = 1 << 23,
    MFX_MOUSE_CAM   = 1 << 24,
    MFX_KEY_WAIT    = 1 << 25,

    MFX_PSN_MISSIONS = 1 << 27,
    MFX_KEYS_RESET  = 1 << 26,
    MFX_PLUGINS     = 1 << 29,
    MFX_PLUGIN_PAGE = 1 << 11,
    MFX_INTERP      = 1 << 30,
};

#define FPS_60_EXPERIMENTAL  61
#define FPS_120_EXPERIMENTAL 121

typedef struct {
    int      open;
    int      sel;
    int      page;
    int      fps;
    int      fps_fixes;
    int      interp;
    int      show_fps;
    int      rs_step;
    int      rs_step_y;
    int      rs_on;
    int      deadzone;
    int      mouse_cam;
    int      psn_missions;
    int      plugin_n;
    int      plugin_first;
    const char *(*plugin_label)(int i);
    int      (*plugin_enabled)(int i);
    int      plugin_changed;
    int      (*plugin_has_settings)(int i);
    int      plugin_settings;
    int      plugin_mode;
    int      key_wait;
    char     key_name[KB_N][16];
    int      draw_dist;
    int      gpu_vertex;
    int      test_ticks;
    int      test_logic;
    int      res;
    int      renderer;
    int      renderer_now;
    int      render_scale;
    int      render_scale_now;
    int      ui_scale;
    int      vol[VOL_N];
    int      att;
    int      font;
    int      font_n;
    char     font_name[40];
    int      load_models;
    char     model_note[32];
    int      swap_oc;
    int      touch_color;
    int      touch_alpha;
    uint8_t  hidden[MENU_ITEMS];

    uint32_t prev;
    int      hold;
    uint32_t game_mask;
} menu_state;

void menu_init(menu_state *m, int fps, int show_fps);

void menu_hide(menu_state *m, int item);
void menu_hide_none(menu_state *m);
int  menu_is_hidden(const menu_state *m, int item);

float menu_rs_speed(const menu_state *m);
float menu_rs_speed_y(const menu_state *m);
int   menu_deadzone_pct(const menu_state *m);
void  menu_set_deadzone_pct(menu_state *m, int pct);
void  menu_set_rs_speed(menu_state *m, float speed);
void  menu_set_rs_speed_y(menu_state *m, float speed);

void  menu_key_done(menu_state *m);

uint32_t menu_inputs_from_psp(uint32_t psp, uint8_t ax, uint8_t ay);

int menu_update(menu_state *m, uint32_t held, uint32_t latched);

uint32_t menu_filter_game(menu_state *m, uint32_t psp_buttons);

#define FPS_METER_SAMPLES    256
#define FPS_METER_WINDOW_US  1000000u
#define FPS_METER_REFRESH_US  500000u

typedef struct {
    uint64_t t[FPS_METER_SAMPLES], f[FPS_METER_SAMPLES];
    int      head, n;
    uint64_t refreshed;
    double   value;
} fps_meter;

void   fps_meter_init(fps_meter *fm);
void   fps_meter_sample(fps_meter *fm, uint64_t now_us, uint64_t flips);
double fps_meter_value(const fps_meter *fm);

typedef struct { uint32_t *px; int w, h, layer; } menu_image;

void menu_draw(const menu_state *m, menu_image *img, int game_fps, const char *hotkey);

void menu_box(const menu_state *m, int w, int h, int *x, int *y, int *bw, int *bh);

int menu_touch(menu_state *m, int w, int h, int x, int y);
void fps_draw(const fps_meter *fm, menu_image *img);

void fps_draw_both(const fps_meter *fm, const fps_meter *shown, menu_image *img);

void menu_text(menu_image *img, int x, int y, const char *s, uint32_t rgb);
int  menu_text_width(const char *s);

#endif
