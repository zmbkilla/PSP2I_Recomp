/* Right-stick camera control, reconstructed natively from the community cheat
 * code for PSP2i in rightstick.txt (not applied as a memory patch).
 *
 * What the cheat does (addresses are 0x08800000 + the cheat offset):
 *
 *   - 0x08D64074 (the pad update 0x08D64068) calls a routine in a code cave
 *     (0x08803940) that reads the right stick from the two spare bytes of
 *     SceCtrlData (sp+0x1A/0x1B, which the emulator it was written for
 *     fills), and for each axis:
 *     v = byte - 128; v = 0 if -8 <= v <= 7; camX/camY = v / 128 * speed
 *     (speed = the floats at 0x08803908/0C: 1.0, 1.25 or 1.5), stored at
 *     0x08803900/04.
 *   - 0x08A167DC / 0x08A16800, in 0x08A16794: that function computes the
 *     camera's yaw and pitch input (0x08A1681C, then a signed-square curve)
 *     and stores them to *a1 and *a2. The cheat adds: if the stored yaw is
 *     0 and camX != 0, store -camX; if the stored pitch is 0 and camY != 0,
 *     store camY. The game's own camera input keeps priority.
 *   - 0x08AF8C48: the call to 0x08AFA530 (a "camera is being controlled"
 *     test, from 0x08AF8BD0) also answers yes while the right stick is
 *     deflected: v0 = original || camX != 0 || camY != 0.
 *
 * Here the stick comes from SDL (input_sdl_right_stick), converted to the
 * same PSP-style byte, and the two game functions are hooked at entry
 * (port/hooks.txt): 0x08A16794 runs the original and then applies the
 * cheat's rule to its outputs; 0x08AFA530 runs the original and ORs in the
 * stick only for the call the cheat patched (return address 0x08AF8C50) --
 * its other four callers are left alone, as with the cheat.
 *
 * First person (not in the cheat): 0x08A16404, the look, gets its stick
 * from 0x08A165A0 (obj, float *x, float *y), which stores the left stick
 * as the pad update makes it (0x08D641E8: x = byte - 128, y = 128 - byte,
 * so up is positive), then scaled to -1..1. Both have one caller each. The
 * hook runs the original and, when it stored nothing and input is on
 * (obj+84), stores the right stick instead, the y negated to that
 * convention and clamped to -1..1; the look's own speed-up and limits then
 * apply as for the left stick. The mouse skips them: 0x08A16404's outputs
 * are a turn rate (its caller 0x08A2F3AC scales them per frame and adds
 * them to the yaw and pitch), so its hook adds the mouse's speed to them
 * after the original, and a faster mouse turns faster. */

#include "camera.h"

#include <psprecomp/cpu.h>
#include <psprecomp/dispatch.h>
#include <psprecomp/mem.h>

#include <math.h>
#include <stdio.h>

#define FN_CAMERA_INPUT  0x08A16794u   /* (?, float *yaw, float *pitch) */
#define FN_CAMERA_ACTIVE 0x08AFA530u
#define RA_CAMERA_ACTIVE 0x08AF8C50u   /* return address of the call at 0x08AF8C48 */
#define FN_FP_STICK      0x08A165A0u   /* (obj, float *x, float *y): the first-person look's stick */
#define FN_FP_LOOK       0x08A16404u   /* (obj, float *yaw, float *pitch): the first-person look's turn rate */

static float   g_speed = CAMERA_SPEED_MIN;
static uint64_t n_input_calls, n_yaw_set, n_pitch_set, n_active_calls, n_active_set, n_fp_calls, n_fp_set;
static uint8_t g_rx = 128, g_ry = 128;
static float   g_mx, g_my;            /* the mouse, as stick units (camera_mouse) */
static float   g_mx_raw, g_my_raw;    /* the same up to MOUSE_FP_MAX: first person turns by them directly */
static uint64_t n_fp_mouse;
#define MOUSE_FP_MAX 30.0f

float camera_axis(uint8_t byte, float speed) {
    int v = (int)byte - 128;
    if (v >= -8 && v < 8) v = 0;
    return (float)v / 128.0f * speed;
}

float camera_x(void) { return camera_axis(g_rx, g_speed) + g_mx * g_speed; }
float camera_y(void) { return camera_axis(g_ry, g_speed) + g_my * g_speed; }

void camera_mouse(int dx, int dy, double dt) {
    if (!(dt > 0.0 && dt < 0.25)) dt = 1.0 / 60.0;
    float x = (float)((double)dx / dt) / MOUSE_FULL_SPEED, y = (float)((double)dy / dt) / MOUSE_FULL_SPEED;
    g_mx = x > MOUSE_MAX ? MOUSE_MAX : x < -MOUSE_MAX ? -MOUSE_MAX : x;
    g_my = y > MOUSE_MAX ? MOUSE_MAX : y < -MOUSE_MAX ? -MOUSE_MAX : y;
    g_mx_raw = x > MOUSE_FP_MAX ? MOUSE_FP_MAX : x < -MOUSE_FP_MAX ? -MOUSE_FP_MAX : x;
    g_my_raw = y > MOUSE_FP_MAX ? MOUSE_FP_MAX : y < -MOUSE_FP_MAX ? -MOUSE_FP_MAX : y;
}

void stick_deadzone(uint8_t *x, uint8_t *y, int pct) {
    if (pct <= 0) return;
    const float fx = ((float)*x - 128.0f) / 127.0f, fy = ((float)*y - 128.0f) / 127.0f;
    const float mag = sqrtf(fx * fx + fy * fy), dz = (float)pct / 100.0f;
    if (mag <= dz) { *x = *y = 128; return; }
    float k = (mag - dz) / (1.0f - dz) / mag;
    float nx = fx * k, ny = fy * k;
    if (nx > 1.0f) nx = 1.0f; else if (nx < -1.0f) nx = -1.0f;
    if (ny > 1.0f) ny = 1.0f; else if (ny < -1.0f) ny = -1.0f;
    *x = (uint8_t)lrintf(128.0f + nx * 127.0f);
    *y = (uint8_t)lrintf(128.0f + ny * 127.0f);
}

void camera_set_stick(uint8_t rx, uint8_t ry) { g_rx = rx; g_ry = ry; }

void camera_set_speed(float speed) {
    if (speed < CAMERA_SPEED_MIN) speed = CAMERA_SPEED_MIN;
    if (speed > CAMERA_SPEED_MAX) speed = CAMERA_SPEED_MAX;
    g_speed = speed;
}
float camera_speed(void) { return g_speed; }

static void hook_camera_input(void (*original)(void)) {
    const uint32_t yaw = psp_cpu.r[5], pitch = psp_cpu.r[6];   /* $a1, $a2 */
    original();
    n_input_calls++;
    const float cx = camera_x(), cy = camera_y();
    if (cx != 0.0f && psp_read_f32(yaw) == 0.0f) { psp_write_f32(yaw, -cx); n_yaw_set++; }
    if (cy != 0.0f && psp_read_f32(pitch) == 0.0f) { psp_write_f32(pitch, cy); n_pitch_set++; }
}

static void hook_camera_active(void (*original)(void)) {
    const uint32_t ra = psp_cpu.r[31];
    original();
    if (ra == RA_CAMERA_ACTIVE) n_active_calls++;
    if (ra == RA_CAMERA_ACTIVE && psp_cpu.r[2] == 0 && (camera_x() != 0.0f || camera_y() != 0.0f)) {
        psp_cpu.r[2] = 1;
        n_active_set++;
    }
}

static float unit(float v) { return v > 1.0f ? 1.0f : v < -1.0f ? -1.0f : v; }

static void hook_fp_stick(void (*original)(void)) {
    const uint32_t obj = psp_cpu.r[4], x = psp_cpu.r[5], y = psp_cpu.r[6];
    original();
    n_fp_calls++;
    const float cx = camera_axis(g_rx, g_speed), cy = camera_axis(g_ry, g_speed);
    if ((cx == 0.0f && cy == 0.0f) || !psp_read8(obj + 84)) return;
    if (psp_read_f32(x) != 0.0f || psp_read_f32(y) != 0.0f) return;   /* the left stick keeps priority */
    psp_write_f32(x, unit(cx));
    psp_write_f32(y, unit(-cy));
    n_fp_set++;
}

static void hook_fp_look(void (*original)(void)) {
    const uint32_t obj = psp_cpu.r[4], x = psp_cpu.r[5], y = psp_cpu.r[6];
    original();
    const float mx = g_mx_raw * g_speed, my = g_my_raw * g_speed;
    if ((mx == 0.0f && my == 0.0f) || !psp_read8(obj + 84)) return;
    psp_write_f32(x, psp_read_f32(x) + mx);
    psp_write_f32(y, psp_read_f32(y) - my);
    n_fp_mouse++;
}

void camera_init(float speed) {
    camera_set_speed(speed);
    psp_hook_set(FN_CAMERA_INPUT, hook_camera_input);
    psp_hook_set(FN_CAMERA_ACTIVE, hook_camera_active);
    psp_hook_set(FN_FP_STICK, hook_fp_stick);
    psp_hook_set(FN_FP_LOOK, hook_fp_look);
}

void camera_report(FILE *out) {
    fprintf(out, "  right-stick camera  input calls %llu (yaw set %llu, pitch set %llu); camera-active calls %llu (forced %llu); first-person calls %llu (set %llu, mouse %llu); %.2fx\n",
            (unsigned long long)n_input_calls, (unsigned long long)n_yaw_set, (unsigned long long)n_pitch_set,
            (unsigned long long)n_active_calls, (unsigned long long)n_active_set,
            (unsigned long long)n_fp_calls, (unsigned long long)n_fp_set, (unsigned long long)n_fp_mouse, (double)g_speed);
}
