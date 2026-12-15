

#include "framerate.h"

#include <psprecomp/cpu.h>
#include <psprecomp/dispatch.h>
#include <psprecomp/hle.h>
#include <psprecomp/mem.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FN_SET_FRAME_RATE 0x08B81890u
#define FN_FRAME          0x08B85AB0u
#define TIMING_FPS_INT    0x08EDA558u
#define FN_TIMING_FILL    0x08B81830u
#define TIMING_STATE      0x08EDA54Cu
#define FRAME_END_VCOUNT  0x08EDA698u
#define FPS_OBJECT_PTR    0x08EE2138u
#define TIMING_TICKS      0x08EDA560u

static int g_target = 30;
static int g_asked;
static int g_pending;
static int g_base;
static int g_applied;
static int g_adapt_log;
static double g_tick_acc;
static int g_tick_log;
static uint32_t g_ticks_now = 2;
static double g_debt;
static uint64_t g_frame_end_us;
static uint64_t g_late_frames;
static int g_test_ticks, g_test_logic;
static int g_ticks_ours;

void framerate_set_tests(int ticks, int logic) {
    g_test_ticks = ticks != 0;
    g_test_logic = logic != 0;
    fprintf(stderr, "framerate: tests -- tick pacing %s, 30 Hz logic %s\n", g_test_ticks ? "on" : "off", g_test_logic ? "on" : "off");
}

static const uint32_t LOGIC_30HZ[] = {
    0x08B20E34u,
};
static int g_gate_log;

static void hook_30hz(void (*original)(void)) {
    if (!g_test_logic || g_applied <= 30 || g_ticks_now == 2) { original(); return; }
    if (!g_gate_log) {
        g_gate_log = 1;
        fprintf(stderr, "framerate: frame-counted logic (character select ...) runs on every %d%s frame only, as at 30\n",
                g_applied / 30, g_applied / 30 == 2 ? "nd" : "th");
    }
}

#define FN_PALETTE_UPDATE 0x089E1F50u

static void hook_palette_update(void (*original)(void)) {
    const uint32_t obj = psp_cpu.r[4];
    const uint32_t before = obj ? psp_read32(obj + 364) : 0;
    original();
    if (g_applied > 30 && g_ticks_now != 2 && before > 0 && psp_read32(obj + 364) == before - 1)
        psp_write32(obj + 364, before);
}

#define FN_HAZARD_UPDATE 0x08A94C30u
static const uint32_t SHOT_UPDATES[] = {
    0x08A954B0u,
    0x08A95B5Cu,
    0x08A968FCu,
};
#define FN_STEPPED_NEW   0x08933CECu
#define FN_STEPPED_UPD   0x08933F18u
static uint32_t g_frame_no;

static void as_60(void (*original)(void)) {
    const uint32_t fps = psp_read32(TIMING_FPS_INT);
    psp_write32(TIMING_FPS_INT, 60);
    original();
    psp_write32(TIMING_FPS_INT, fps);
}

static void hook_hazard_update(void (*original)(void)) {
    if (psp_read32(TIMING_FPS_INT) > 60 && (g_frame_no & 1)) as_60(original);
    else original();
}

static void hook_stepped_new(void (*original)(void)) {
    if (psp_read32(TIMING_FPS_INT) > 60) as_60(original);
    else original();
}

static void hook_stepped_update(void (*original)(void)) {
    if (psp_read32(TIMING_FPS_INT) > 60 && !(g_frame_no & 1)) return;
    original();
}

static void (*g_log)(const char *fmt, ...);
static int g_arrival_on = 1, g_sites_on = 1, g_period_on = 1;

#define FN_HUD_SHOW 0x089EC5D4u
static void hook_hud_show(void (*original)(void)) {
    const uint32_t obj = psp_cpu.r[4];
    if (g_ticks_ours && g_ticks_now == 0 && obj && (int32_t)psp_read32(obj + 44) >= 0) return;
    original();
}

#define FN_SLOT_CALL 0x08AC1BD8u
static int slot_code(uint32_t a) { return a >= 0x08804000u && a < 0x08E00000u && !(a & 3); }
static int slot_data(uint32_t a) { return a >= 0x08800000u && a < 0x0A000000u && !(a & 3); }
static void hook_slot_call(void (*original)(void)) {
    const uint32_t owner = psp_cpu.r[4], slot = psp_cpu.r[5];
    const uint32_t obj = slot_data(owner) ? psp_read32(owner + (slot << 6) + 24) : 0;
    if (obj) {
        const uint32_t table = slot_data(obj) ? psp_read32(obj) : 0;
        const uint32_t fn = slot_data(table) ? psp_read32(table + 28) : 0;
        if (!slot_code(fn)) {
            static int logged;
            if (g_log && logged++ < 20)
                g_log("[slot] owner 0x%08X slot %u: object 0x%08X, table 0x%08X, handler 0x%08X -- not game code: "
                      "passed over (from 0x%08X)", owner, slot, obj, table, fn, psp_cpu.r[31]);
            psp_cpu.r[2] = 0;
            return;
        }
    }
    original();
}

#define EFFECT_GLOBAL 0x08ED92FCu
static double g_eff_acc;
static uint32_t g_eff_ours;

static void effect_step(void) {
    const uint32_t g = psp_read32(EFFECT_GLOBAL);
    const uint32_t mgr = g ? psp_read32(g) : 0;
    if (!mgr || g_applied <= 60) { g_eff_ours = 0; g_eff_acc = 0; return; }
    const uint32_t cur = psp_read32(mgr + 4);
    const uint32_t game = 300u / (uint32_t)g_applied ? 300u / (uint32_t)g_applied : 1u;
    if (cur != game && cur != g_eff_ours) { g_eff_ours = 0; return; }
    g_eff_acc += 300.0 / (double)g_applied;
    uint32_t step = (uint32_t)g_eff_acc;
    g_eff_acc -= step;
    if (!step) step = 1;
    psp_write32(mgr + 4, step);
    g_eff_ours = step;
}

#define FN_FIO_REQUEST  0x08B8D6B0u
#define FN_FIO_TAKE     0x08B8BF74u
#define FN_FIO_DONE_A   0x08B8C0C8u
#define FN_FIO_DONE_B   0x08B8C064u
#define FN_FIO_CHECK    0x08B8C3B4u
#define FIO_QUEUE       0x08EDE9D0u
#define FIO_RING 16
static uint64_t g_fio_at[FIO_RING];
static unsigned g_fio_n;
static int g_fio_holding;
static uint32_t g_fio_req;
static int g_serving;
static int g_dlc_spin;
static uint64_t g_served;

void framerate_set_log(void (*fn)(const char *fmt, ...)) { g_log = fn; }

static void hook_fio_request(void (*original)(void)) {
    const uint64_t t0 = psp_sched_now_us();
    const uint64_t prev = g_fio_n ? g_fio_at[(g_fio_n - 1) % FIO_RING] : t0;
    const uint32_t req = psp_cpu.r[4];
    const uint32_t type = req ? psp_read16(req + 20) & 0x7F : 0;
    g_fio_at[g_fio_n++ % FIO_RING] = t0;
    original();
    static int file_log = -1;
    if (file_log < 0) { const char *e = getenv("PSP2I_FILE_LOG"); file_log = e && *e == '1'; }
    if (g_log && file_log && g_fio_n <= 400)
        g_log("[fio] request %u type %u: %.1f ms after the previous, served in %.2f ms by the %s (vblank %llu)", g_fio_n,
              type, (double)(t0 - prev) / 1000.0, (double)(psp_sched_now_us() - t0) / 1000.0,
              g_serving ? "check" : "file thread", (unsigned long long)psp_sched_vblank_count());
}

static void hook_fio_take(void (*original)(void)) {

    if (g_dlc_spin && !g_serving) {
        if (psp_cpu.r[5]) psp_write32(psp_cpu.r[5], 0);
        psp_cpu.r[2] = 0xFFFFFFFFu;
        return;
    }
    const uint32_t out = psp_cpu.r[5];
    original();
    if (!g_serving && (int32_t)psp_cpu.r[2] != -1 && out) { g_fio_holding = 1; g_fio_req = psp_read32(out); }
}

static void hook_fio_done(void (*original)(void)) {
    const uint32_t req = psp_cpu.r[5];
    original();
    if (g_fio_holding && req == g_fio_req) g_fio_holding = 0;
}

static uint32_t guest_call(uint32_t fn, uint32_t a0, uint32_t a1) {
    psp_fn_t f = psp_lookup(fn);
    if (!f) return 0xFFFFFFFFu;
    psp_cpu.r[4] = a0;
    psp_cpu.r[5] = a1;
    psp_cpu.r[31] = 0;
    f();
    return psp_cpu.r[2];
}

static void hook_fio_check(void (*original)(void)) {

    for (int k = 0; k < 10 && g_fio_holding && !g_serving; k++) {
        psp_sched_sleep_until(psp_sched_now_us() + 500);
    }
    if (!g_fio_holding && !g_serving) {
        const psp_cpu_state saved = psp_cpu;
        g_serving = 1;
        const uint32_t out = psp_cpu.r[29] - 64;
        for (int k = 0; k < 64; k++) {
            psp_cpu = saved;
            if ((int32_t)guest_call(FN_FIO_TAKE, FIO_QUEUE, out) == -1) break;
            const uint32_t req = psp_read32(out);
            if (!req) break;
            psp_cpu = saved;
            const uint32_t res = guest_call(FN_FIO_REQUEST, req, 0);
            psp_write32(req + 24, res);
            psp_cpu = saved;
            if ((psp_read16(req + 20) & 0x80) || (int32_t)res == -8) guest_call(FN_FIO_DONE_A, FIO_QUEUE, req);
            else guest_call(FN_FIO_DONE_B, FIO_QUEUE, req);
            g_served++;
        }
        g_serving = 0;
        psp_cpu = saved;
    }
    original();
}

unsigned long long framerate_served_at_check(void) { return g_served; }

#define FN_LOAD_WAIT    0x08D56B5Cu
#define FN_LIB_UPDATE   0x08DA1264u
static uint64_t g_dlc_files_quick;

static const uint32_t DLC_LOAD_RA[] = { 0x08A0AB10u, 0x08A0AC14u, 0x08A0B1A8u, 0x08CBDA0Cu };

static int dlc_load_site(uint32_t ra) {
    for (size_t k = 0; k < sizeof DLC_LOAD_RA / sizeof DLC_LOAD_RA[0]; k++) if (ra == DLC_LOAD_RA[k]) return 1;
    return 0;
}

static void hook_load_wait(void (*original)(void)) {
    const uint32_t obj = psp_cpu.r[4], ra = psp_cpu.r[31];
    const int dlc = obj && psp_cpu.r[5] == 0 && dlc_load_site(ra);
    if (dlc) {
        const psp_cpu_state saved = psp_cpu;
        g_dlc_spin = 1;
        for (int k = 0; k < 16; k++) {
            psp_cpu = saved;
            const uint32_t vt = psp_read32(obj), step = vt ? psp_read32(vt) : 0;
            if (!step || guest_call(step, obj, 0) != 0) { if (step) g_dlc_files_quick++; break; }
            psp_cpu = saved;
            guest_call(FN_LIB_UPDATE, 0, 0);
        }
        g_dlc_spin = 0;
        psp_cpu = saved;
    }
    original();
}

unsigned long long framerate_dlc_files_quick(void) { return g_dlc_files_quick; }

#define FN_LOAD_FRAME   0x0896E8F8u
#define PDR_FRAME_RA    0x08A0ACA4u
static uint64_t g_load_frame_end;
static void hook_load_frame(void (*original)(void)) {
    if (psp_cpu.r[31] == PDR_FRAME_RA) {
        const uint64_t now = psp_sched_now_us();
        const uint64_t budget = 1000000u / (uint64_t)(g_target > 0 ? g_target : 30);
        if (g_load_frame_end && now - g_load_frame_end + 6000u < budget) { psp_cpu.r[2] = 0; return; }
        original();
        g_load_frame_end = psp_sched_now_us();
        return;
    }
    original();
}

#define FN_INPUT_REPEAT  0x08D5B844u
#define REPEAT_DELAY_AT  0x08EE1FC4u
#define REPEAT_NEXT_AT   0x08EE1FC8u

static void hook_input_repeat(void (*original)(void)) {
    const uint32_t obj = psp_read32(FPS_OBJECT_PTR);
    const uint32_t fps = obj ? psp_read32(obj + 4) : 0;
    if (fps <= 60) { original(); return; }
    const uint32_t k = fps / 60;
    const uint32_t delay = psp_read32(REPEAT_DELAY_AT), next = psp_read32(REPEAT_NEXT_AT);
    psp_write32(obj + 4, 60);
    psp_write32(REPEAT_DELAY_AT, delay * k);
    psp_write32(REPEAT_NEXT_AT, next * k);
    original();
    psp_write32(obj + 4, fps);
    psp_write32(REPEAT_DELAY_AT, delay);
    psp_write32(REPEAT_NEXT_AT, next);
}

#define TIMING_STEP60 0x08EDA55Cu
static int g_fps30_on;
static uint32_t g_whole1 = 2, g_whole4 = 2;
static double g_whole1_acc, g_whole4_acc, g_whole4_blk, g_is30_acc;
static int g_whole4_n, g_is30 = 1;

static void whole_steps(void) {
    const double s = psp_read_f32(TIMING_STEP60);
    if (!(s > 0 && s < 16)) return;
    g_whole1_acc += s;
    g_whole1 = (uint32_t)(g_whole1_acc + 1e-6);
    g_whole1_acc -= g_whole1;
    g_whole4_blk += s;
    if (++g_whole4_n == 4) {
        g_whole4_acc += g_whole4_blk / 4.0;
        g_whole4 = (uint32_t)(g_whole4_acc + 1e-6);
        g_whole4_acc -= g_whole4;
        g_whole4_blk = 0;
        g_whole4_n = 0;
    }
    g_is30_acc += s / 2.0;
    g_is30 = g_is30_acc >= 1.0 - 1e-6;
    if (g_is30) g_is30_acc -= 1.0;
}

#define FN_SET_PERIOD360 0x08B47058u
#define PERIOD_MARK      0x7FFFFFF5u
static void hook_period360(void (*original)(void)) {
    const uint32_t obj = psp_cpu.r[4];
    const float s = psp_read_f32(TIMING_STEP60);
    if (!g_period_on || !obj || (s >= 1.0f && s == (float)(int)s)) { original(); return; }
    const uint32_t before = psp_read32(obj + 564);
    psp_write32(obj + 564, PERIOD_MARK);
    psp_write_f32(TIMING_STEP60, 1.0f);
    original();
    psp_write_f32(TIMING_STEP60, s);
    if (psp_read32(obj + 564) != PERIOD_MARK) psp_write32(obj + 564, (uint32_t)(360.0f / s + 0.5f));
    else psp_write32(obj + 564, before);
}

static int g_step1 = -1;
static double g_tick1_acc;
static void pace_ticks(void) {
    if (g_step1 < 0) {
        const char *e = getenv("PSP2I_TICK_STEP1");
        g_step1 = e && e[0] == '1';
        if (g_step1) fprintf(stderr, "framerate: the game's tick counters get single ticks (PSP2I_TICK_STEP1)\n");
    }
    if (g_applied <= 30 || (g_applied <= 60 && !g_test_ticks)) {
        if (g_ticks_ours && g_applied > 0) {
            psp_write32(TIMING_TICKS, (uint32_t)(60.0 / (double)g_applied + 0.5));
            g_ticks_ours = 0;
        }
        g_tick_acc = 0;
        g_ticks_now = 2;
        return;
    }
    g_ticks_ours = 1;
    g_tick_acc += 60.0 / (double)g_applied;
    uint32_t ticks = 0;
    if (g_tick_acc >= 2.0 - 1e-9) { ticks = 2; g_tick_acc -= 2.0; }
    uint32_t give = ticks;
    if (g_step1) {
        g_tick1_acc += 60.0 / (double)g_applied;
        give = 0;
        while (g_tick1_acc >= 1.0 - 1e-9) { give++; g_tick1_acc -= 1.0; }
    }
    psp_write32(TIMING_TICKS, give);
    g_ticks_now = ticks;
    if (!g_tick_log) {
        g_tick_log = 1;
        fprintf(stderr, "framerate: the game's 1/60 s tick counters paced as at 30 fps (2 ticks every %d frames)\n",
                g_applied / 30);
    }
}

int framerate_normalize(int fps) { return fps >= 120 ? 120 : fps == 60 ? 60 : 30; }

static int rate_for(int target) { return target == 120 ? 2 : 1; }

static int g_reissuing;

static void hook_set_frame_rate(void (*original)(void)) {
    const uint32_t asked = psp_cpu.r[4];

    if (!g_reissuing && g_base > 0 && (int)asked == g_asked) return;
    g_asked = (int)asked;
    if (g_target >= 60 && (asked == 30 || asked == 20 || asked == 60)) psp_cpu.r[4] = (uint32_t)g_target;
    else if (rate_for(g_target) == 2 && asked > 0 && asked < 30) psp_cpu.r[4] = asked * 2;
    g_base = g_applied = (int)psp_cpu.r[4];
    g_debt = 0;
    original();
}

static void adapt(double secs) {
    if (g_base <= 0) return;
    static const int RATES[] = { 120, 60, 30, 20, 15 };
    g_debt += secs;
    if (g_debt > 1.0 / 15.0) g_debt = 1.0 / 15.0;
    int eff = 15;
    double best = 1e9;
    for (size_t k = 0; k < sizeof RATES / sizeof RATES[0]; k++) {
        if (RATES[k] > g_base) continue;
        const double d = g_debt > 1.0 / RATES[k] ? g_debt - 1.0 / RATES[k] : 1.0 / RATES[k] - g_debt;
        if (d < best - 1e-9) { best = d; eff = RATES[k]; }
    }
    g_debt -= 1.0 / eff;
    if (g_debt < -1.0 / 30.0) g_debt = -1.0 / 30.0;
    if (eff == g_applied) return;
    psp_fn_t fill = psp_lookup(FN_TIMING_FILL);
    if (!fill) return;
    const psp_cpu_state saved = psp_cpu;
    psp_cpu.r[4] = TIMING_STATE;
    psp_cpu.r[5] = (uint32_t)eff;
    psp_cpu.r[31] = 0;
    fill();
    psp_cpu = saved;
    const uint32_t obj = psp_read32(FPS_OBJECT_PTR);
    if (obj) psp_write32(obj + 4, (uint32_t)eff);
    if (g_adapt_log < 20) {
        g_adapt_log++;
        fprintf(stderr, "framerate: a frame took %.1f ms; the next one steps as %d fps (the game runs at %d)%s\n",
                secs * 1000.0, eff, g_base, g_adapt_log == 20 ? " -- further changes not logged" : "");
    }
    g_applied = eff;
}

static void hook_frame(void (*original)(void)) {
    if (g_pending) {
        g_pending = 0;
        psp_sched_set_vblank_rate(rate_for(g_target));
        psp_fn_t set = g_asked ? psp_lookup(FN_SET_FRAME_RATE) : NULL;
        if (set) {
            const psp_cpu_state saved = psp_cpu;
            psp_cpu.r[4] = (uint32_t)g_asked;
            psp_cpu.r[31] = 0;
            g_reissuing = 1;
            set();
            g_reissuing = 0;
            psp_cpu = saved;
            fprintf(stderr, "framerate: switched to a %d fps target (game timing now %d fps)\n",
                    g_target, framerate_game_fps());
        }
    }
    const uint32_t before = psp_read32(FRAME_END_VCOUNT);
    if (before && rate_for(g_target) == 2 && (uint32_t)psp_sched_vblank_count() != before) g_late_frames++;

    static int vrr = -1;
    if (vrr < 0) { const char *e = getenv("PSP2I_VRR"); vrr = !(e && *e == '0'); }
    const int hold = vrr && rate_for(g_target) == 2;
    psp_sched_hold_vblank(0, 1000);
    original();
    if (hold) psp_sched_hold_vblank(1, 1000);
    const uint64_t now = psp_sched_now_us();
    if (g_frame_end_us) adapt((double)(now - g_frame_end_us) / 1e6);
    g_frame_end_us = now;
    pace_ticks();
    whole_steps();
    g_frame_no++;
    effect_step();
}

unsigned long long framerate_late_frames(void) { return g_late_frames; }

void framerate_init(int fps) {
    g_target = framerate_normalize(fps);
    psp_sched_set_vblank_rate(rate_for(g_target));

    psp_hook_set(FN_SET_FRAME_RATE, hook_set_frame_rate);
    psp_hook_set(FN_FRAME, hook_frame);
    for (size_t i = 0; i < sizeof LOGIC_30HZ / sizeof LOGIC_30HZ[0]; i++) psp_hook_set(LOGIC_30HZ[i], hook_30hz);
    psp_hook_set(FN_INPUT_REPEAT, hook_input_repeat);
    psp_hook_set(FN_PALETTE_UPDATE, hook_palette_update);
    psp_hook_set(FN_HAZARD_UPDATE, hook_hazard_update);
    for (size_t i = 0; i < sizeof SHOT_UPDATES / sizeof SHOT_UPDATES[0]; i++) psp_hook_set(SHOT_UPDATES[i], hook_hazard_update);
    psp_hook_set(FN_STEPPED_NEW, hook_stepped_new);
    psp_hook_set(FN_STEPPED_UPD, hook_stepped_update);
    psp_hook_set(FN_HUD_SHOW, hook_hud_show);
    psp_hook_set(FN_SET_PERIOD360, hook_period360);
    psp_hook_set(FN_SLOT_CALL, hook_slot_call);
    psp_hook_set(FN_FIO_REQUEST, hook_fio_request);
    psp_hook_set(FN_FIO_TAKE, hook_fio_take);
    psp_hook_set(FN_FIO_DONE_A, hook_fio_done);
    psp_hook_set(FN_FIO_DONE_B, hook_fio_done);
    psp_hook_set(FN_FIO_CHECK, hook_fio_check);
    psp_hook_set(FN_LOAD_WAIT, hook_load_wait);
    psp_hook_set(FN_LOAD_FRAME, hook_load_frame);
    if (g_target >= 60)
        fprintf(stderr, "framerate: %d fps (the game's 30/20 fps requests run at %d through its own timing%s)\n",
                g_target, g_target, g_target == 120 ? "; the display refreshes at 120 Hz" : "");
}

void framerate_set(int fps) {
    fps = framerate_normalize(fps);
    if (fps == g_target) return;
    g_target = fps;
    g_pending = 1;
}

void framerate_reapply(void) { g_pending = 1; }

int framerate_target(void) { return g_target; }

int framerate_game_fps(void) { return g_asked ? (int)psp_read32(TIMING_FPS_INT) : 0; }

static int g_fps30_on = 1;
static int g_fps30_depth, g_fps30_saved_ok;
static uint32_t g_fps30_saved[6];

void framerate_set_fps_fixes(int on) {
    g_fps30_on = on != 0;
    g_arrival_on = on == 1 || on == 3 || on == 5 || on == 6;
    g_sites_on = on == 1 || on == 3 || on == 4 || on == 6;
    g_period_on = on == 1 || on == 3 || on == 4 || on == 5;
    psp_switch[3] = (uint8_t)(on != 0 && on != 3);
    static const char *const NAMES[] = { "OFF", "ON", "MOTION ONLY", "TIMING ONLY", "NO ARRIVAL", "NO SITES", "NO PERIOD" };
    const char *name = on >= 0 && on < 7 ? NAMES[on] : "ON";
    fprintf(stderr, "framerate: fps fixes %s\n", name);
    if (g_log) g_log("[fps] FPS FIXES %s", name);
}
int framerate_fps_fixes(void) { return g_fps30_on; }

static int fps30_active(void) { return g_arrival_on && g_applied > 30; }

static int fps30_value(uint32_t addr, uint32_t *w) {
    float f;
    switch (addr - TIMING_STATE) {
    case 0x08: f = 30.0f; break;
    case 0x0C: *w = 30; return 1;
    case 0x10: f = 2.0f; break;
    case 0x14: *w = 2; return 1;
    case 0x18: f = 1.0f; break;
    case 0x1C: f = 1.0f / 30.0f; break;
    default: return 0;
    }
    memcpy(w, &f, 4);
    return 1;
}

uint32_t psp_fps30_read32(uint32_t addr) {
    uint32_t w;
    if (fps30_active() && fps30_value(addr, &w)) return w;
    return psp_read32(addr);
}

float psp_fps30_read_f32(uint32_t addr) {
    uint32_t w;
    if (fps30_active() && fps30_value(addr, &w)) { float f; memcpy(&f, &w, 4); return f; }
    return psp_read_f32(addr);
}

void psp_fps30_begin(void) {
    if (g_fps30_depth++ || !fps30_active()) return;
    for (int k = 0; k < 6; k++) {
        const uint32_t a = TIMING_STATE + 0x08u + 4u * (uint32_t)k;
        uint32_t w;
        g_fps30_saved[k] = psp_read32(a);
        if (fps30_value(a, &w)) psp_write32(a, w);
    }
    g_fps30_saved_ok = 1;
}

void psp_fps30_end(void) {
    if (!g_fps30_depth || --g_fps30_depth) return;
    if (!g_fps30_saved_ok) return;
    for (int k = 0; k < 6; k++) psp_write32(TIMING_STATE + 0x08u + 4u * (uint32_t)k, g_fps30_saved[k]);
    g_fps30_saved_ok = 0;
}

float psp_site_read_f32(uint32_t site, uint32_t addr) {
    if (g_sites_on) switch (site) {
    case 0x08A8AF74u: return 0.0f;
    case 0x08D0884Cu: case 0x08D08A30u: return (float)g_whole4;
    case 0x08A350ECu: return (float)g_whole1;
    case 0x08A4C94Cu: return psp_read_f32(TIMING_STEP60);
    default: break;
    }
    return psp_read_f32(addr);
}

uint32_t psp_site_read32(uint32_t site, uint32_t addr) {
    (void)site;
    return psp_read32(addr);
}
