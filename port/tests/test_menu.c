

#include "menu.h"
#include "framerate.h"
#include <psprecomp/hle.h>
#include "camera.h"

#include <psprecomp/cpu.h>
#include <psprecomp/dispatch.h>
#include <psprecomp/mem.h>

#include <stdio.h>
#include <string.h>

static int g_fail, g_run;
#define CHECK(c) do { g_run++; if (!(c)) { g_fail++; fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static const char *t_plugin_label(int i) { return i == 0 ? "first" : "another"; }
static int t_plugin_enabled(int i) { return i == 0; }

static void test_open_close(void) {
    menu_state m;
    menu_init(&m, 30, 1);
    CHECK(!m.open && m.fps == 30 && m.show_fps == 1);

    CHECK(menu_update(&m, MI_DOWN, 0) == 0);
    CHECK(menu_update(&m, 0, 0) == 0);
    CHECK(menu_update(&m, MI_TOGGLE, 0) == MFX_OPENED);
    CHECK(m.open && m.sel == MENU_GRAPHICS);
    CHECK(menu_update(&m, MI_TOGGLE, 0) == 0);
    CHECK(m.open);
    CHECK(menu_update(&m, 0, 0) == 0);
    CHECK(menu_update(&m, MI_TOGGLE, 0) == MFX_CLOSED);
    CHECK(!m.open);

    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, 0, MI_TOGGLE) == MFX_OPENED);
    CHECK(menu_update(&m, MI_BACK, 0) == MFX_CLOSED);
    menu_update(&m, 0, 0);

    menu_update(&m, MI_TOGGLE, 0); menu_update(&m, 0, 0);
    menu_update(&m, MI_UP, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_CLOSE);
    CHECK(menu_update(&m, MI_RIGHT, 0) == 0 && m.open);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_CONFIRM, 0) == MFX_CLOSED && !m.open);

    menu_update(&m, 0, 0);
    menu_update(&m, MI_TOGGLE, 0); menu_update(&m, 0, 0);
    menu_update(&m, MI_UP, 0); menu_update(&m, 0, 0);
    menu_update(&m, MI_UP, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_QUIT);
    CHECK(menu_update(&m, MI_LEFT, 0) == 0 && m.open);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_CONFIRM, 0) == (MFX_CLOSED | MFX_QUIT) && !m.open);

    menu_update(&m, 0, 0);
    menu_update(&m, MI_TOGGLE, 0); menu_update(&m, 0, 0);
    for (int i = 0; i < 3; i++) { menu_update(&m, MI_UP, 0); menu_update(&m, 0, 0); }
    CHECK(m.sel == MENU_RESTART);
    CHECK(menu_update(&m, MI_CONFIRM, 0) == (MFX_CLOSED | MFX_QUIT | MFX_RESTART) && !m.open);
}

static void test_values(void) {
    menu_state m;
    menu_init(&m, 30, 1);
    menu_update(&m, MI_TOGGLE, 0); menu_update(&m, 0, 0);

    CHECK(m.sel == MENU_GRAPHICS && m.page == MENU_PAGE_MAIN);
    CHECK(menu_update(&m, MI_CONFIRM, 0) == 0 && m.page == MENU_PAGE_GRAPHICS && m.sel == MENU_FRAME_RATE);
    menu_update(&m, 0, 0);

    CHECK(menu_update(&m, MI_RIGHT, 0) == MFX_FPS_CHANGED && m.fps == 60);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_CONFIRM, 0) == MFX_FPS_CHANGED && m.fps == 120);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_RIGHT, 0) == MFX_FPS_CHANGED && m.fps == 30);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_LEFT, 0) == MFX_FPS_CHANGED && m.fps == 120);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_LEFT, 0) == MFX_FPS_CHANGED && m.fps == 60);
    menu_update(&m, 0, 0);

    CHECK(menu_update(&m, MI_DOWN, 0) == 0 && m.sel == MENU_FPS_FIXES && m.fps_fixes);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_RIGHT, 0) == MFX_FPS_FIXES && !m.fps_fixes);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_CONFIRM, 0) == MFX_FPS_FIXES && m.fps_fixes);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_DOWN, 0) == 0 && m.sel == MENU_FPS_COUNTER);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_RIGHT, 0) == MFX_SHOW_FPS && m.show_fps == 0);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_RIGHT, 0) == MFX_SHOW_FPS && m.show_fps == 1);
    menu_update(&m, 0, 0);

    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_RESOLUTION);
    CHECK(m.res == RES_DEFAULT && m.res == RES_1920x1080);
    CHECK(menu_update(&m, MI_RIGHT, 0) == MFX_RES_CHANGED && m.res == RES_2560x1440);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_LEFT, 0) == MFX_RES_CHANGED && m.res == RES_1920x1080);
    menu_update(&m, 0, 0);
    m.res = RES_FULLSCREEN;
    CHECK(menu_update(&m, MI_RIGHT, 0) == MFX_RES_CHANGED && m.res == RES_960x544);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_LEFT, 0) == MFX_RES_CHANGED && m.res == RES_FULLSCREEN);
    menu_update(&m, 0, 0);
    m.res = RES_DEFAULT;
    {
        int w = 0, h = 0;
        CHECK(menu_res_size(RES_1920x1080, &w, &h) == 1 && w == 1920 && h == 1080);
        CHECK(menu_res_size(RES_FULLSCREEN, &w, &h) == 0 && w == 0 && h == 0);
        CHECK(menu_res_parse("1920x1080") == RES_1920x1080);
        CHECK(menu_res_parse("FULLSCREEN") == RES_FULLSCREEN);
        CHECK(menu_res_parse("fullscreen\r\n") == RES_FULLSCREEN);
        CHECK(menu_res_parse("1920x1081") == -1);
        CHECK(strcmp(menu_res_name(RES_3840x2160), "3840X2160") == 0);
    }
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_RENDER_SCALE && m.render_scale == RS_NATIVE);
    CHECK(menu_update(&m, MI_RIGHT, 0) == MFX_RENDER_SCALE && m.render_scale == RS_720P);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_RIGHT, 0) == MFX_RENDER_SCALE && m.render_scale == RS_1080P);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_CONFIRM, 0) == MFX_RENDER_SCALE && m.render_scale == RS_NATIVE);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_LEFT, 0) == MFX_RENDER_SCALE && m.render_scale == RS_1080P);
    menu_update(&m, 0, 0);
    CHECK(menu_render_scale_rows(RS_NATIVE) == 272 && menu_render_scale_rows(RS_720P) == 720 &&
          menu_render_scale_rows(RS_1080P) == 1080 && !strcmp(menu_render_scale_name(RS_720P), "720P"));
    m.render_scale = RS_NATIVE;
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_UI_SCALE && m.ui_scale == 100);
    CHECK(menu_update(&m, MI_RIGHT, 0) == MFX_UI_SCALE && m.ui_scale == 110);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_LEFT, 0) == MFX_UI_SCALE && m.ui_scale == 100);
    menu_update(&m, 0, 0);
    for (int i = 0; i < 8; i++) { menu_update(&m, MI_LEFT, 0); menu_update(&m, 0, 0); }
    CHECK(m.ui_scale == UI_SCALE_MIN && menu_update(&m, MI_LEFT, 0) == 0);
    menu_update(&m, 0, 0);
    m.ui_scale = UI_SCALE_MAX;
    CHECK(menu_update(&m, MI_CONFIRM, 0) == MFX_UI_SCALE && m.ui_scale == UI_SCALE_MIN);
    menu_update(&m, 0, 0);
    m.ui_scale = 100;
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_RENDERER && m.renderer == REN_D3D11);
    CHECK(menu_update(&m, MI_RIGHT, 0) == MFX_RENDERER && m.renderer == REN_GL);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_CONFIRM, 0) == MFX_RENDERER && m.renderer == REN_D3D11);
    menu_update(&m, 0, 0);
    CHECK(menu_ren_parse("opengl") == REN_GL && menu_ren_parse("gl\r\n") == REN_GL && menu_ren_parse("OPENGL") == REN_GL);
    CHECK(menu_ren_parse("d3d11") == REN_D3D11 && menu_ren_parse("software") == REN_SOFTWARE && menu_ren_parse("vulkan") == -1);
    CHECK(strcmp(menu_ren_key(REN_GL), "opengl") == 0 && strcmp(menu_ren_key(REN_D3D11), "d3d11") == 0);
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_DRAW_DIST && !m.draw_dist);
    CHECK(menu_update(&m, MI_RIGHT, 0) == MFX_DRAW_DIST && m.draw_dist);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_CONFIRM, 0) == MFX_DRAW_DIST && !m.draw_dist);
    menu_update(&m, 0, 0);
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_VERTEX_WORK && m.gpu_vertex);
    CHECK(menu_update(&m, MI_RIGHT, 0) == MFX_VERTEX && !m.gpu_vertex);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_CONFIRM, 0) == MFX_VERTEX && m.gpu_vertex);
    menu_update(&m, 0, 0);
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_INTERP && !m.interp);
    CHECK(menu_update(&m, MI_RIGHT, 0) == MFX_INTERP && m.interp);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_CONFIRM, 0) == MFX_INTERP && !m.interp);
    menu_update(&m, 0, 0);
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_GRAPHICS_BACK);
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_FRAME_RATE);
    CHECK(menu_update(&m, MI_BACK, 0) == 0 && m.open && m.page == MENU_PAGE_MAIN && m.sel == MENU_GRAPHICS);
    menu_update(&m, 0, 0);

    for (int k = 0; k < VOL_N; k++) {
        menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
        CHECK(m.sel == MENU_MASTER_VOL + k && m.vol[k] == VOL_STEPS);
        CHECK(menu_update(&m, MI_RIGHT, 0) == 0 && m.vol[k] == VOL_STEPS);
        menu_update(&m, 0, 0);
        CHECK(menu_update(&m, MI_LEFT, 0) == MFX_AUDIO && m.vol[k] == VOL_STEPS - 1);
        menu_update(&m, 0, 0);
        CHECK(menu_update(&m, MI_CONFIRM, 0) == MFX_AUDIO && m.vol[k] == VOL_STEPS);
        menu_update(&m, 0, 0);
        CHECK(menu_update(&m, MI_CONFIRM, 0) == MFX_AUDIO && m.vol[k] == 0);
        menu_update(&m, 0, 0);
        CHECK(menu_update(&m, MI_LEFT, 0) == 0 && m.vol[k] == 0);
        menu_update(&m, 0, 0);
        m.vol[k] = VOL_STEPS;
    }
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_ATTENUATION && m.att == ATT_DEFAULT && m.att == ATT_ON);
    CHECK(menu_update(&m, MI_RIGHT, 0) == MFX_AUDIO && m.att == ATT_OFF);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_RIGHT, 0) == MFX_AUDIO && m.att == ATT_ON);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_LEFT, 0) == MFX_AUDIO && m.att == ATT_OFF);
    menu_update(&m, 0, 0);
    m.att = ATT_DEFAULT;
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_FONT && m.font == 0);
    CHECK(menu_update(&m, MI_RIGHT, 0) == 0 && m.font == 0);
    menu_update(&m, 0, 0);
    m.font_n = 3;
    CHECK(menu_update(&m, MI_RIGHT, 0) == MFX_FONT && m.font == 1);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_CONFIRM, 0) == MFX_FONT && m.font == 2);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_RIGHT, 0) == MFX_FONT && m.font == 0);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_LEFT, 0) == MFX_FONT && m.font == 2);
    menu_update(&m, 0, 0);
    m.font = 0; m.font_n = 0;
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_CONTROLS && m.page == MENU_PAGE_MAIN);
    CHECK(menu_update(&m, MI_CONFIRM, 0) == 0 && m.page == MENU_PAGE_CONTROLS && m.sel == MENU_RS_ON && m.open);
    menu_update(&m, 0, 0);
    CHECK(m.rs_on && menu_update(&m, MI_RIGHT, 0) == MFX_RS_ON && !m.rs_on);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_CONFIRM, 0) == MFX_RS_ON && m.rs_on);
    menu_update(&m, 0, 0);
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_RS_SPEED);
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_RS_SPEED_Y && menu_rs_speed_y(&m) == 1.0f);
    CHECK(menu_update(&m, MI_RIGHT, 0) == MFX_RS_SPEED && menu_rs_speed_y(&m) == 1.25f && menu_rs_speed(&m) == 1.0f);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_LEFT, 0) == MFX_RS_SPEED && menu_rs_speed_y(&m) == 1.0f);
    menu_update(&m, 0, 0);
    menu_set_rs_speed_y(&m, 1.75f); CHECK(menu_rs_speed_y(&m) == 1.75f && menu_rs_speed(&m) == 1.0f);
    menu_set_rs_speed_y(&m, 1.0f);
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_DEADZONE && m.deadzone == 0 && menu_deadzone_pct(&m) == 0);
    CHECK(menu_update(&m, MI_LEFT, 0) == 0 && m.deadzone == 0);
    menu_update(&m, 0, 0);
    for (int i = 1; i < MENU_DZ_STEPS; i++) {
        CHECK(menu_update(&m, MI_RIGHT, 0) == MFX_DEADZONE && menu_deadzone_pct(&m) == 5 * i);
        menu_update(&m, 0, 0);
    }
    CHECK(menu_update(&m, MI_RIGHT, 0) == 0 && menu_deadzone_pct(&m) == 30);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_CONFIRM, 0) == MFX_DEADZONE && m.deadzone == 0);
    menu_update(&m, 0, 0);
    menu_set_deadzone_pct(&m, 14); CHECK(menu_deadzone_pct(&m) == 15);
    menu_set_deadzone_pct(&m, 99); CHECK(menu_deadzone_pct(&m) == 30);
    menu_set_deadzone_pct(&m, -3); CHECK(menu_deadzone_pct(&m) == 0);
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_MOUSE_CAM && !m.mouse_cam);
    CHECK(menu_update(&m, MI_RIGHT, 0) == MFX_MOUSE_CAM && m.mouse_cam);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_CONFIRM, 0) == MFX_MOUSE_CAM && !m.mouse_cam);
    menu_update(&m, 0, 0);
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_KEYS);
    CHECK(menu_update(&m, MI_CONFIRM, 0) == 0 && m.page == MENU_PAGE_KEYS && m.sel == MENU_KEY_FIRST + KB_UP);
    menu_update(&m, 0, 0);
    {
        int x, y, bw, bh;
        menu_box(&m, 480, 272, &x, &y, &bw, &bh);
        CHECK(bh == 261 + 11 * (18 - 16) - 24 && bh <= 272);
    }
    CHECK(menu_update(&m, MI_RIGHT, 0) == 0 && !m.key_wait);
    menu_update(&m, 0, 0);
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_KEY_FIRST + KB_DOWN);
    CHECK(menu_update(&m, MI_CONFIRM, 0) == MFX_KEY_WAIT && m.key_wait == MENU_KEY_FIRST + KB_DOWN);
    menu_update(&m, 0, 0);
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_KEY_FIRST + KB_DOWN && m.key_wait && m.open);
    CHECK(menu_update(&m, MI_BACK, 0) == 0 && !m.key_wait && m.open && m.page == MENU_PAGE_KEYS);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_CONFIRM, 0) == MFX_KEY_WAIT);
    menu_update(&m, 0, 0);
    menu_key_done(&m);
    CHECK(!m.key_wait);
    menu_update(&m, MI_UP, 0); menu_update(&m, 0, 0);
    menu_update(&m, MI_UP, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_KEYS_BACK);
    menu_update(&m, MI_UP, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_KEYS_RESET && menu_update(&m, MI_RIGHT, 0) == 0);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_CONFIRM, 0) == MFX_KEYS_RESET);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_BACK, 0) == 0 && m.open && m.page == MENU_PAGE_CONTROLS && m.sel == MENU_KEYS);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_RIGHT, 0) == 0 && m.page == MENU_PAGE_KEYS);
    menu_update(&m, 0, 0);
    menu_update(&m, MI_UP, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_KEYS_BACK && menu_update(&m, MI_CONFIRM, 0) == 0 && m.page == MENU_PAGE_CONTROLS && m.sel == MENU_KEYS);
    menu_update(&m, 0, 0);
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_SWAP_OC && !m.swap_oc);
    CHECK(menu_update(&m, MI_RIGHT, 0) == MFX_SWAP_OC && m.swap_oc);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_LEFT, 0) == MFX_SWAP_OC && !m.swap_oc);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_CONFIRM, 0) == MFX_SWAP_OC && m.swap_oc);
    menu_update(&m, 0, 0);
    m.swap_oc = 0;
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_CONTROLS_BACK);
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_RS_ON);
    CHECK(menu_update(&m, MI_BACK, 0) == 0 && m.open && m.page == MENU_PAGE_MAIN && m.sel == MENU_CONTROLS);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_RIGHT, 0) == 0 && m.page == MENU_PAGE_CONTROLS);
    menu_update(&m, 0, 0);
    menu_update(&m, MI_UP, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_CONTROLS_BACK);
    CHECK(menu_update(&m, MI_CONFIRM, 0) == 0 && m.page == MENU_PAGE_MAIN && m.sel == MENU_CONTROLS);
    menu_update(&m, 0, 0);
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_TESTS);
    CHECK(menu_update(&m, MI_CONFIRM, 0) == 0 && m.page == MENU_PAGE_TESTS && m.sel == MENU_TEST_TICKS);
    menu_update(&m, 0, 0);
    CHECK(!m.test_ticks && !m.test_logic);
    CHECK(menu_update(&m, MI_RIGHT, 0) == MFX_TESTS && m.test_ticks);
    menu_update(&m, 0, 0);
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_TEST_LOGIC && menu_update(&m, MI_CONFIRM, 0) == MFX_TESTS && m.test_logic);
    menu_update(&m, 0, 0);
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_TESTS_BACK);
    CHECK(menu_update(&m, MI_BACK, 0) == 0 && m.page == MENU_PAGE_MAIN && m.sel == MENU_TESTS);
    menu_update(&m, 0, 0);
    m.test_ticks = m.test_logic = 0;
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_EXTRACT_MODELS);
    CHECK(menu_update(&m, MI_CONFIRM, 0) == MFX_EXTRACT && m.open);
    menu_update(&m, 0, 0);
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_LOAD_MODELS && !m.load_models);
    CHECK(menu_update(&m, MI_RIGHT, 0) == MFX_LOAD_MODELS && m.load_models);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_CONFIRM, 0) == MFX_LOAD_MODELS && !m.load_models);
    menu_update(&m, 0, 0);
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_MODS && m.page == MENU_PAGE_MAIN);
    CHECK(menu_update(&m, MI_CONFIRM, 0) == 0 && m.page == MENU_PAGE_MODS && m.sel == MENU_PSN_MISSIONS);
    menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_PSN_MISSIONS && !m.psn_missions);
    CHECK(menu_update(&m, MI_RIGHT, 0) == MFX_PSN_MISSIONS && m.psn_missions);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_CONFIRM, 0) == MFX_PSN_MISSIONS && !m.psn_missions);
    menu_update(&m, 0, 0);
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_MODS_BACK);
    CHECK(menu_update(&m, MI_CONFIRM, 0) == 0 && m.page == MENU_PAGE_MAIN && m.sel == MENU_MODS);
    menu_update(&m, 0, 0);
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_PLUGINS && m.page == MENU_PAGE_MAIN);
    CHECK(menu_update(&m, MI_CONFIRM, 0) == 0 && m.page == MENU_PAGE_PLUGINS && m.sel == MENU_PLUGIN_FIRST);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_RIGHT, 0) == 0);
    menu_update(&m, 0, 0);
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_PLUGINS_BACK);
    CHECK(menu_update(&m, MI_CONFIRM, 0) == 0 && m.page == MENU_PAGE_MAIN && m.sel == MENU_PLUGINS);
    menu_update(&m, 0, 0);
    m.plugin_n = 2; m.plugin_label = t_plugin_label; m.plugin_enabled = t_plugin_enabled;
    CHECK(menu_update(&m, MI_CONFIRM, 0) == 0 && m.page == MENU_PAGE_PLUGINS && m.sel == MENU_PLUGIN_FIRST);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_RIGHT, 0) == MFX_PLUGINS && m.plugin_changed == 0);
    menu_update(&m, 0, 0);
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_PLUGIN_FIRST + 1);
    CHECK(menu_update(&m, MI_CONFIRM, 0) == MFX_PLUGINS && m.plugin_changed == 1);
    menu_update(&m, 0, 0);
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_PLUGINS_BACK);
    m.plugin_n = MENU_PLUGIN_ROWS + 5;
    menu_update(&m, MI_UP, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_PLUGIN_FIRST + MENU_PLUGIN_ROWS - 1 && m.plugin_first == 0);
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_PLUGIN_FIRST + MENU_PLUGIN_ROWS - 1 && m.plugin_first == 1);
    CHECK(menu_update(&m, MI_CONFIRM, 0) == MFX_PLUGINS && m.plugin_changed == MENU_PLUGIN_ROWS);
    menu_update(&m, 0, 0);
    for (int i = 0; i < 10; i++) { menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0); }
    CHECK(m.plugin_first == 5 && m.sel == MENU_PLUGINS_BACK);
    menu_update(&m, MI_UP, 0); menu_update(&m, 0, 0);
    for (int i = 0; i < MENU_PLUGIN_ROWS - 1; i++) { menu_update(&m, MI_UP, 0); menu_update(&m, 0, 0); }
    CHECK(m.sel == MENU_PLUGIN_FIRST && m.plugin_first == 5);
    menu_update(&m, MI_UP, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_PLUGIN_FIRST && m.plugin_first == 4);
    m.plugin_n = 2; m.plugin_first = 0;
    for (int i = 0; i < 2; i++) { menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0); }
    CHECK(m.sel == MENU_PLUGINS_BACK);
    CHECK(menu_update(&m, MI_CONFIRM, 0) == 0 && m.page == MENU_PAGE_MAIN && m.sel == MENU_PLUGINS);
    menu_update(&m, 0, 0);
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_RESTART);
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_QUIT);
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_CLOSE);
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_GRAPHICS);

    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    menu_update(&m, MI_TOGGLE, 0); menu_update(&m, 0, 0);
    menu_update(&m, MI_TOGGLE, 0); menu_update(&m, 0, 0);
    CHECK(m.open && m.sel == MENU_GRAPHICS && m.page == MENU_PAGE_MAIN && m.fps == 60 && m.show_fps == 1);

    menu_state d;
    menu_init(&d, 45, 0);
    CHECK(d.fps == 30 && d.show_fps == 0);
    menu_init(&d, 120, 0);
    CHECK(d.fps == 120);
    menu_init(&d, FPS_120_EXPERIMENTAL, 0);
    CHECK(d.fps == 120);
    menu_init(&d, FPS_60_EXPERIMENTAL, 0);
    CHECK(d.fps == 60);
}

static void test_repeat(void) {
    menu_state m;
    menu_init(&m, 30, 1);
    menu_update(&m, MI_TOGGLE, 0); menu_update(&m, 0, 0);
    int moves = 0, sel = m.sel;
    for (int i = 0; i < 20 + 6 * 3; i++) {
        menu_update(&m, MI_DOWN, 0);
        if (m.sel != sel) { moves++; sel = m.sel; }
    }
    CHECK(moves == 4);
    menu_update(&m, 0, 0);
    CHECK(m.hold == 0);
}

static void test_filter(void) {
    menu_state m;
    menu_init(&m, 30, 1);
    const uint32_t CROSS = 0x4000, UP = 0x0010, CIRCLE = 0x2000;
    CHECK(menu_filter_game(&m, CROSS | UP) == (CROSS | UP));

    menu_update(&m, MI_TOGGLE, 0);
    CHECK(menu_filter_game(&m, CROSS | UP) == 0);
    CHECK(menu_filter_game(&m, CIRCLE) == 0);

    menu_update(&m, MI_BACK, 0);
    CHECK(!m.open);
    CHECK(menu_filter_game(&m, CIRCLE) == 0);
    CHECK(menu_filter_game(&m, CIRCLE | UP) == UP);
    CHECK(menu_filter_game(&m, UP) == UP);
    CHECK(menu_filter_game(&m, CIRCLE | UP) == (CIRCLE | UP));
}

static void test_buttons(void) {
    const uint32_t CIRCLE = 0x2000, CROSS = 0x4000, START = 0x0008, UP = 0x0010, DOWN = 0x0040,
                   LEFT = 0x0080, RIGHT = 0x0020, TRIANGLE = 0x1000, SQUARE = 0x8000;
    CHECK(menu_inputs_from_psp(CIRCLE, 128, 128) == MI_CONFIRM);
    CHECK(menu_inputs_from_psp(CROSS, 128, 128) == MI_BACK);
    CHECK(menu_inputs_from_psp(START, 128, 128) == MI_CONFIRM);
    CHECK(menu_inputs_from_psp(TRIANGLE | SQUARE, 128, 128) == MI_ALT);
    CHECK(menu_inputs_from_psp(UP | LEFT, 128, 128) == (MI_UP | MI_LEFT));
    CHECK(menu_inputs_from_psp(DOWN | RIGHT, 128, 128) == (MI_DOWN | MI_RIGHT));
    CHECK(menu_inputs_from_psp(0, 128, 0) == MI_UP);
    CHECK(menu_inputs_from_psp(0, 255, 128) == MI_RIGHT);
    CHECK(menu_inputs_from_psp(0, 150, 100) == 0);

    menu_state m;
    menu_init(&m, 30, 1);

#define STEP(psp) (menu_filter_game(&m, (psp)), menu_update(&m, menu_inputs_from_psp((psp), 128, 128) | toggle, 0))
    uint32_t toggle = MI_TOGGLE;
    CHECK(STEP(0) == MFX_OPENED);
    toggle = 0;
    CHECK(STEP(0) == 0);
    CHECK(STEP(CIRCLE) == 0 && m.page == MENU_PAGE_GRAPHICS);
    CHECK(STEP(0) == 0);
    CHECK(STEP(CIRCLE) == MFX_FPS_CHANGED && m.fps == 60);
    CHECK(STEP(CIRCLE) == 0 && m.fps == 60);
    CHECK(STEP(0) == 0);
    CHECK(STEP(DOWN) == 0 && m.sel == MENU_FPS_FIXES);
    CHECK(STEP(0) == 0);
    CHECK(STEP(DOWN) == 0 && m.sel == MENU_FPS_COUNTER);
    CHECK(STEP(0) == 0);
    CHECK(STEP(CIRCLE) == MFX_SHOW_FPS && m.show_fps == 0);
    CHECK(STEP(0) == 0);
    for (int k = MENU_RESOLUTION; k <= MENU_GRAPHICS_BACK; k++) {
        CHECK(STEP(DOWN) == 0 && m.sel == k);
        CHECK(STEP(0) == 0);
    }
    CHECK(STEP(CIRCLE) == 0 && m.page == MENU_PAGE_MAIN && m.sel == MENU_GRAPHICS);
    CHECK(STEP(0) == 0);
    for (int k = MENU_MASTER_VOL; k <= MENU_QUIT; k++) {
        CHECK(STEP(DOWN) == 0 && m.sel == k);
        CHECK(STEP(0) == 0);
    }
    CHECK(STEP(DOWN) == 0 && m.sel == MENU_CLOSE);
    CHECK(STEP(0) == 0);
    CHECK(STEP(CROSS) == MFX_CLOSED && !m.open);
    CHECK(menu_filter_game(&m, CROSS) == 0);
    CHECK(STEP(CROSS) == 0 && !m.open);
    CHECK(menu_filter_game(&m, 0) == 0);
    CHECK(menu_filter_game(&m, CROSS) == CROSS);
    CHECK(STEP(0) == 0);

    toggle = MI_TOGGLE;
    CHECK(STEP(0) == MFX_OPENED);
    toggle = 0;
    STEP(0);
    STEP(UP); STEP(0);
    CHECK(m.sel == MENU_CLOSE);
    CHECK(STEP(CIRCLE) == MFX_CLOSED);
    CHECK(menu_filter_game(&m, CIRCLE) == 0);
    CHECK(STEP(CIRCLE) == 0 && !m.open);
#undef STEP
}

static void test_rs_speed(void) {
    menu_state m;
    menu_init(&m, 30, 1);
    CHECK(menu_rs_speed(&m) == 1.0f);
    menu_update(&m, MI_TOGGLE, 0); menu_update(&m, 0, 0);
    menu_update(&m, MI_UP, 0); menu_update(&m, 0, 0);
    menu_update(&m, MI_UP, 0); menu_update(&m, 0, 0);
    menu_update(&m, MI_UP, 0); menu_update(&m, 0, 0);
    menu_update(&m, MI_UP, 0); menu_update(&m, 0, 0);
    menu_update(&m, MI_UP, 0); menu_update(&m, 0, 0);
    menu_update(&m, MI_UP, 0); menu_update(&m, 0, 0);
    menu_update(&m, MI_UP, 0); menu_update(&m, 0, 0);
    menu_update(&m, MI_UP, 0); menu_update(&m, 0, 0);
    menu_update(&m, MI_UP, 0); menu_update(&m, 0, 0);
    menu_update(&m, MI_CONFIRM, 0); menu_update(&m, 0, 0);
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_RS_SPEED && m.page == MENU_PAGE_CONTROLS);
    CHECK(menu_update(&m, MI_LEFT, 0) == 0 && menu_rs_speed(&m) == 1.0f);
    menu_update(&m, 0, 0);
    float want = 1.0f;
    for (int i = 0; i < 4; i++) {
        CHECK(menu_update(&m, MI_RIGHT, 0) == MFX_RS_SPEED);
        menu_update(&m, 0, 0);
        want += 0.25f;
        CHECK(menu_rs_speed(&m) == want);
    }
    CHECK(menu_rs_speed(&m) == 2.0f);
    CHECK(menu_update(&m, MI_RIGHT, 0) == 0 && menu_rs_speed(&m) == 2.0f);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_CONFIRM, 0) == MFX_RS_SPEED && menu_rs_speed(&m) == 1.0f);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, menu_inputs_from_psp(0x2000, 128, 128), 0) == MFX_RS_SPEED && menu_rs_speed(&m) == 1.25f);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, menu_inputs_from_psp(0x4000, 128, 128), 0) == 0 && m.page == MENU_PAGE_MAIN);
    CHECK(menu_rs_speed(&m) == 1.25f);
    menu_set_rs_speed(&m, 1.8f);  CHECK(menu_rs_speed(&m) == 1.75f);
    menu_set_rs_speed(&m, 9.0f);  CHECK(menu_rs_speed(&m) == 2.0f);
    menu_set_rs_speed(&m, 0.2f);  CHECK(menu_rs_speed(&m) == 1.0f);
}

static void test_camera_axis(void) {
    CHECK(camera_axis(128, 1.0f) == 0.0f);
    CHECK(camera_axis(120, 1.0f) == 0.0f);
    CHECK(camera_axis(135, 1.0f) == 0.0f);
    CHECK(camera_axis(136, 1.0f) == 8.0f / 128.0f);
    CHECK(camera_axis(119, 1.0f) == -9.0f / 128.0f);
    CHECK(camera_axis(255, 1.0f) == 127.0f / 128.0f);
    CHECK(camera_axis(0, 1.0f) == -1.0f);
    CHECK(camera_axis(255, 2.0f) == 2.0f * 127.0f / 128.0f);
    CHECK(camera_axis(0, 1.5f) == -1.5f);
}

static void test_meter(void) {
    fps_meter fm;
    fps_meter_init(&fm);
    CHECK(fps_meter_value(&fm) < 0);

    uint64_t t = 1000, flips = 0;
    const uint64_t VB = 16683;
    for (int i = 0; i < 20; i++) { fps_meter_sample(&fm, t, flips); t += VB; if (i & 1) flips++; }
    CHECK(fps_meter_value(&fm) < 0);
    for (int i = 20; i < 180; i++) { fps_meter_sample(&fm, t, flips); t += VB; if (i & 1) flips++; }
    double v = fps_meter_value(&fm);
    CHECK(v > 29.0 && v < 31.0);

    double seen_mid = 0;
    for (int i = 0; i < 120; i++) {
        flips++;
        fps_meter_sample(&fm, t, flips); t += VB;
        const double x = fps_meter_value(&fm);
        if (x > 31.0 && x < 59.0) seen_mid = x;
        CHECK(x < 61.0);
    }
    v = fps_meter_value(&fm);
    CHECK(v > 59.0 && v < 61.0);
    CHECK(seen_mid > 0);

    int changes = 0;
    double last = fps_meter_value(&fm);
    for (int i = 0; i < 120; i++) {
        flips += (uint64_t)(i & 1);
        fps_meter_sample(&fm, t, flips); t += VB;
        if (fps_meter_value(&fm) != last) { changes++; last = fps_meter_value(&fm); }
    }
    CHECK(changes <= 4);

    for (int i = 0; i < 120; i++) { fps_meter_sample(&fm, t, flips); t += VB; }
    CHECK(fps_meter_value(&fm) < 0.5);
}

static uint32_t g_img[480 * 272];

static int changed_outside(int x0, int y0, int x1, int y1) {
    for (int y = 0; y < 272; y++)
        for (int x = 0; x < 480; x++)
            if ((x < x0 || x >= x1 || y < y0 || y >= y1) && g_img[y * 480 + x] != 0xFF808080u) return 1;
    return 0;
}
static int changed_inside(int x0, int y0, int x1, int y1) {
    for (int y = y0; y < y1; y++)
        for (int x = x0; x < x1; x++)
            if (g_img[y * 480 + x] != 0xFF808080u) return 1;
    return 0;
}

static void test_draw(void) {
    menu_image img = { g_img, 480, 272 };
    menu_state m;
    fps_meter fm;
    menu_init(&m, 30, 1);
    fps_meter_init(&fm);

    for (int i = 0; i < 480 * 272; i++) g_img[i] = 0xFF808080u;
    menu_draw(&m, &img, 30, "F1");
    CHECK(!changed_inside(0, 0, 480, 272));

    m.open = 1;
    menu_draw(&m, &img, 30, "F1");
    CHECK(changed_inside(96, 11, 384, 261));
    CHECK(!changed_outside(96, 11, 384, 261));

    for (int i = 0; i < 480 * 272; i++) g_img[i] = 0xFF808080u;
    fps_draw(&fm, &img);
    CHECK(changed_inside(0, 0, 120, 16));
    CHECK(!changed_outside(0, 0, 120, 16));

    CHECK(menu_text_width("ACTUAL 60.0 FPS") == 15 * 6);
    for (int i = 0; i < 480 * 272; i++) g_img[i] = 0xFF808080u;
    menu_text(&img, 470, 268, "WW", 0xFFFFFF);
    CHECK(!changed_outside(470, 268, 480, 272));
}

#define FN_SET  0x08B81890u
#define FN_FRAME 0x08B85AB0u
static uint32_t g_orig_saw;
static int      g_set_calls, g_frame_calls;
static uint32_t g_frame_saw_a0, g_frame_saw_sp;

static void orig_set(void) {
    g_orig_saw = psp_cpu.r[4];
    g_set_calls++;
    psp_write32(0x08EDA558u, psp_cpu.r[4]);
    psp_cpu.r[4] = 0xDEAD;
    psp_cpu.r[2] = 0xBEEF;
}
static void entry_set(void) {
    psp_hook_fn h = psp_hook_find(FN_SET);
    if (h) h(orig_set); else orig_set();
}
static void orig_frame(void) { g_frame_calls++; g_frame_saw_a0 = psp_cpu.r[4]; g_frame_saw_sp = psp_cpu.r[29]; }
static void entry_frame(void) {
    psp_hook_fn h = psp_hook_find(FN_FRAME);
    if (h) h(orig_frame); else orig_frame();
}
static void game_asks(uint32_t fps) { psp_cpu.r[4] = fps; entry_set(); }
static void game_frame(void) { psp_cpu.r[4] = 0x1234; psp_cpu.r[29] = 0x09F00000u; psp_cpu.r[2] = 7; entry_frame(); }

static uint32_t g_rep_fps, g_rep_delay, g_rep_next;
static void orig_repeat(void) {
    const uint32_t o = psp_read32(0x08EE2138u);
    g_rep_fps = psp_read32(o + 4); g_rep_delay = psp_read32(0x08EE1FC4u); g_rep_next = psp_read32(0x08EE1FC8u);
}
static void entry_repeat(void) { psp_hook_fn h = psp_hook_find(0x08D5B844u); if (h) h(orig_repeat); else orig_repeat(); }

#define PAL_OBJ 0x08F10000u
static void orig_palette(void) { const uint32_t c = psp_read32(PAL_OBJ + 364); if (c) psp_write32(PAL_OBJ + 364, c - 1); }
static void entry_palette(void) { psp_cpu.r[4] = PAL_OBJ; psp_hook_fn h = psp_hook_find(0x089E1F50u); if (h) h(orig_palette); else orig_palette(); }

static void test_framerate(void) {
    if (psp_mem_init() != 0) { CHECK(!"psp_mem_init"); return; }
    psp_register(FN_SET, entry_set);
    psp_register(FN_FRAME, entry_frame);

    framerate_init(30);
    CHECK(framerate_target() == 30 && framerate_game_fps() == 0);
    game_frame();
    CHECK(g_set_calls == 0 && g_frame_calls == 1);

    game_asks(30); CHECK(g_orig_saw == 30);
    game_asks(20); CHECK(g_orig_saw == 20);
    game_asks(30); CHECK(g_orig_saw == 30 && framerate_game_fps() == 30);

    const int before = g_set_calls;
    framerate_set(60);
    CHECK(framerate_target() == 60 && g_set_calls == before);
    game_frame();
    CHECK(g_set_calls == before + 1 && g_orig_saw == 60 && framerate_game_fps() == 60);
    CHECK(g_frame_saw_a0 == 0x1234 && g_frame_saw_sp == 0x09F00000u);
    CHECK(psp_cpu.r[2] == 7);
    game_frame();
    CHECK(g_set_calls == before + 1);

    game_asks(20); CHECK(g_orig_saw == 60);
    game_asks(15); CHECK(g_orig_saw == 15);
    game_asks(30); CHECK(g_orig_saw == 60);
    framerate_set_tests(1, 0);
    {
        int seq[4];
        for (int i = 0; i < 4; i++) { game_frame(); seq[i] = (int)psp_read32(0x08EDA560u); }
        CHECK(seq[0] + seq[1] == 2 && seq[2] + seq[3] == 2 && (seq[0] == 0 || seq[0] == 2));
    }

    game_asks(20); CHECK(g_orig_saw == 60);
    framerate_set(30);
    game_frame();
    CHECK(g_orig_saw == 20 && framerate_game_fps() == 20);

    CHECK(psp_sched_vblank_rate() == 1);
    framerate_set(120);
    CHECK(framerate_target() == 120 && psp_sched_vblank_rate() == 1);
    game_frame();
    CHECK(psp_sched_vblank_rate() == 2 && g_orig_saw == 120 && framerate_game_fps() == 120);
    game_asks(60); CHECK(g_orig_saw == 120);
    game_asks(15); CHECK(g_orig_saw == 30);
    game_asks(30); CHECK(g_orig_saw == 120);
    {
        int seq[8];
        for (int i = 0; i < 8; i++) { game_frame(); seq[i] = (int)psp_read32(0x08EDA560u); }
        int ok = 1;
        for (int i = 0; i < 8; i++) ok &= seq[i] == 0 || seq[i] == 2;
        for (int i = 0; i + 4 <= 8; i++) ok &= seq[i] + seq[i + 1] + seq[i + 2] + seq[i + 3] == 2;
        CHECK(ok);
    }
    framerate_set_tests(0, 0);
    {
        int seq[4];
        for (int i = 0; i < 4; i++) { game_frame(); seq[i] = (int)psp_read32(0x08EDA560u); }
        CHECK(seq[0] + seq[1] + seq[2] + seq[3] == 2);
    }
    {
        psp_write32(PAL_OBJ + 364, 8);
        for (int i = 0; i < 16; i++) { game_frame(); entry_palette(); }
        CHECK(psp_read32(PAL_OBJ + 364) == 4);
    }
    framerate_set(30); game_frame();
    CHECK(psp_sched_vblank_rate() == 1 && g_orig_saw == 30);
    CHECK(framerate_normalize(120) == 120 && framerate_normalize(60) == 60 && framerate_normalize(90) == 30);

    psp_write32(0x08EE2138u, 0x08F00000u);
    psp_write32(0x08F00004u, 120); psp_write32(0x08EE1FC4u, 20); psp_write32(0x08EE1FC8u, 24);
    entry_repeat();
    CHECK(g_rep_fps == 60 && g_rep_delay == 40 && g_rep_next == 48);
    CHECK(psp_read32(0x08F00004u) == 120 && psp_read32(0x08EE1FC4u) == 20 && psp_read32(0x08EE1FC8u) == 24);
    psp_write32(0x08F00004u, 60);
    entry_repeat();
    CHECK(g_rep_fps == 60 && g_rep_delay == 20 && g_rep_next == 24);

    const int n = g_set_calls;
    framerate_set(30); game_frame();
    CHECK(g_set_calls == n);

    psp_mem_free();
}

#define CAM_YAW   0x08900000u
#define CAM_PITCH 0x08900004u
static float g_game_yaw, g_game_pitch;
static uint32_t g_game_active;
static void orig_cam_input(void) { psp_write_f32(psp_cpu.r[5], g_game_yaw); psp_write_f32(psp_cpu.r[6], g_game_pitch); }
static void entry_cam_input(void) { psp_hook_fn h = psp_hook_find(0x08A16794u); if (h) h(orig_cam_input); else orig_cam_input(); }
static void orig_cam_active(void) { psp_cpu.r[31] = 0xDEAD; psp_cpu.r[2] = g_game_active; }
static void entry_cam_active(void) { psp_hook_fn h = psp_hook_find(0x08AFA530u); if (h) h(orig_cam_active); else orig_cam_active(); }
static void cam_frame(void) { psp_cpu.r[5] = CAM_YAW; psp_cpu.r[6] = CAM_PITCH; entry_cam_input(); }
static uint32_t cam_active(uint32_t ra) { psp_cpu.r[31] = ra; entry_cam_active(); return psp_cpu.r[2]; }

static void test_camera_hooks(void) {
    if (psp_mem_init() != 0) { CHECK(!"psp_mem_init"); return; }
    camera_init(1.0f);
    camera_set_stick(128, 128);
    g_game_yaw = g_game_pitch = 0.0f;
    cam_frame();
    CHECK(psp_read_f32(CAM_YAW) == 0.0f && psp_read_f32(CAM_PITCH) == 0.0f);

    camera_set_stick(255, 0);
    cam_frame();
    CHECK(psp_read_f32(CAM_YAW) == -(127.0f / 128.0f));
    CHECK(psp_read_f32(CAM_PITCH) == -1.0f);

    g_game_yaw = 0.3f; g_game_pitch = -0.2f;
    cam_frame();
    CHECK(psp_read_f32(CAM_YAW) == 0.3f && psp_read_f32(CAM_PITCH) == -0.2f);
    g_game_yaw = g_game_pitch = 0.0f;

    camera_set_speed(2.0f);
    cam_frame();
    CHECK(psp_read_f32(CAM_YAW) == -2.0f * 127.0f / 128.0f && psp_read_f32(CAM_PITCH) == -1.0f);
    g_game_yaw = g_game_pitch = 0.0f;
    camera_set_speed(1.0f); camera_set_speed_y(2.0f);
    cam_frame();
    CHECK(psp_read_f32(CAM_YAW) == -(127.0f / 128.0f) && psp_read_f32(CAM_PITCH) == -2.0f);
    camera_set_speed(2.0f);
    camera_set_speed(5.0f);  CHECK(camera_speed() == 2.0f);
    camera_set_speed(0.5f);  CHECK(camera_speed() == 1.0f);
    camera_set_speed_y(5.0f);  CHECK(camera_speed_y() == 2.0f);
    camera_set_speed_y(0.5f);  CHECK(camera_speed_y() == 1.0f);

    camera_set_stick(131, 125);
    cam_frame();
    CHECK(psp_read_f32(CAM_YAW) == 0.0f && psp_read_f32(CAM_PITCH) == 0.0f);

    g_game_active = 0;
    camera_set_stick(128, 128);
    CHECK(cam_active(0x08AF8C50u) == 0);
    camera_set_stick(200, 128);
    CHECK(cam_active(0x08AF8C50u) == 1);
    CHECK(cam_active(0x08AF9000u) == 0);
    g_game_active = 1;
    camera_set_stick(128, 128);
    CHECK(cam_active(0x08AF8C50u) == 1 && cam_active(0x08AF9000u) == 1);
    psp_mem_free();
}

static void test_touch_host(void) {
    menu_state m;
    menu_init(&m, 30, 1);
    CHECK(menu_is_hidden(&m, MENU_TOUCH_COLOR) && menu_is_hidden(&m, MENU_TOUCH_ALPHA));
    menu_hide_none(&m);
    menu_hide(&m, MENU_GRAPHICS); menu_hide(&m, MENU_MUSIC_VOL); menu_hide(&m, MENU_FONT);
    CHECK(menu_update(&m, MI_TOGGLE, 0) == MFX_OPENED && m.sel == MENU_MASTER_VOL);
    menu_update(&m, 0, 0);
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_SFX_VOL);
    menu_update(&m, MI_UP, 0); menu_update(&m, 0, 0);
    menu_update(&m, MI_UP, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_CLOSE);

    int x, y, bw, bh;
    menu_box(&m, 480, 272, &x, &y, &bw, &bh);
    CHECK(bh == 261 + 11 * (12 - 16));
    int row0 = y + 8 + 9 + 8;
    CHECK(menu_touch(&m, 480, 272, x + 140, row0 + 11 + 3) == MFX_AUDIO && m.sel == MENU_SFX_VOL && m.vol[VOL_SFX] == VOL_STEPS - 1);
    CHECK(menu_touch(&m, 480, 272, x + 200, row0 + 11 + 3) == MFX_AUDIO && m.vol[VOL_SFX] == VOL_STEPS);
    CHECK(menu_touch(&m, 480, 272, x + 200, row0 + 11 * 3 + 3) == 0 && m.page == MENU_PAGE_CONTROLS);

    menu_hide_none(&m);
    menu_box(&m, 480, 272, &x, &y, &bw, &bh);
    CHECK(bh == 261 + 11 * (10 - 16));
    row0 = y + 8 + 9 + 8;
    CHECK(menu_touch(&m, 480, 272, x + 200, row0 + 3) == MFX_RS_ON && !m.rs_on);
    const int alpha_row = row0 + 11 * 8, color_row = row0 + 11 * 7;
    CHECK(menu_touch(&m, 480, 272, x + 200, alpha_row + 3) == MFX_TOUCH && m.touch_alpha == TOUCH_ALPHA_DEFAULT + 1);
    CHECK(menu_touch(&m, 480, 272, x + 140, alpha_row + 3) == MFX_TOUCH && m.touch_alpha == TOUCH_ALPHA_DEFAULT);
    for (int i = 0; i < 12; i++) menu_touch(&m, 480, 272, x + 140, alpha_row + 3);
    CHECK(m.touch_alpha == TOUCH_ALPHA_MIN);
    CHECK(menu_touch(&m, 480, 272, x + 200, color_row + 3) == MFX_TOUCH && m.touch_color == TOUCH_WHITE);
    CHECK(menu_touch(&m, 480, 272, x + 140, color_row + 3) == MFX_TOUCH && m.touch_color == TOUCH_DEFAULT);
    CHECK(menu_touch_color_parse("yellow") == TOUCH_YELLOW && menu_touch_color_parse("nope") < 0);
    CHECK(menu_touch(&m, 480, 272, x + 200, row0 + 11 * 4 + 3) == MFX_MOUSE_CAM && m.mouse_cam);
    CHECK(menu_touch(&m, 480, 272, x + 200, row0 + 11 * 5 + 3) == 0 && m.page == MENU_PAGE_KEYS);
    menu_box(&m, 480, 272, &x, &y, &bw, &bh);
    row0 = y + 8 + 9 + 8;
    CHECK(menu_touch(&m, 480, 272, x + 140, row0 + 11 * KB_CROSS + 3) == MFX_KEY_WAIT && m.key_wait == MENU_KEY_FIRST + KB_CROSS);
    CHECK(menu_touch(&m, 480, 272, x + 200, row0 + 3) == 0 && !m.key_wait);
    CHECK(menu_touch(&m, 480, 272, x + 200, row0 + 11 * 16 + 3) == MFX_KEYS_RESET);
    CHECK(menu_touch(&m, 480, 272, 2, 2) == 0 && m.page == MENU_PAGE_CONTROLS && m.sel == MENU_KEYS);
    menu_box(&m, 480, 272, &x, &y, &bw, &bh);
    row0 = y + 8 + 9 + 8;
    CHECK(menu_touch(&m, 480, 272, x + 200, row0 + 11 * 9 + 3) == 0 && m.page == MENU_PAGE_MAIN && m.sel == MENU_CONTROLS);
    menu_box(&m, 480, 272, &x, &y, &bw, &bh);
    row0 = y + 8 + 9 + 8;
    CHECK(menu_touch(&m, 480, 272, x + 200, row0 + 11 * 6 + 3) == 0 && m.page == MENU_PAGE_CONTROLS);
    CHECK(menu_touch(&m, 480, 272, 2, 2) == 0 && m.open && m.page == MENU_PAGE_MAIN);
    CHECK(menu_touch(&m, 480, 272, 2, 2) == MFX_CLOSED && !m.open);
}

int main(void) {
    test_open_close();
    test_values();
    test_repeat();
    test_filter();
    test_buttons();
    test_rs_speed();
    test_camera_axis();
    test_meter();
    test_draw();
    test_framerate();
    test_camera_hooks();
    test_touch_host();
    printf("test_menu: %d checks, %d failed\n", g_run, g_fail);
    return g_fail ? 1 : 0;
}
