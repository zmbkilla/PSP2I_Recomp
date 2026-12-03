/* The game's own debug messages.
 *
 * PSP2i keeps its debug printf calls (0x0886EA30) in the release build, but
 * the function is a stub that discards them. Hooked at entry (port/hooks.txt),
 * the message is formatted here from the game's arguments and written to
 * game_log.txt next to the exe -- the game narrating what it is doing, e.g.
 * "TPspNpMatching2::getWorldInfoListCb(): ...". A line repeated back to back
 * is written once with a count.
 *
 * Arguments follow the PSP EABI: a1..a3, t0..t3, then the caller's stack; a
 * 64-bit value takes an even/odd register pair (or an 8-byte-aligned stack
 * slot). */

#include "gamelog.h"
#include "logfile.h"
#include "lifetime.h"

#include <psprecomp/cpu.h>
#include <psprecomp/dispatch.h>
#include <psprecomp/hle.h>

#include <ctype.h>
#include <stdarg.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#define FN_GAME_PRINTF 0x0886EA30u

static FILE *g_file;
static char g_dir[600];
static char g_last[1024];
static unsigned g_repeat;

typedef struct { int slot; } va;          /* next argument slot: 0 = $a1 */

static uint32_t arg32(va *v) {
    const int s = v->slot++;
    if (s < 7) return psp_cpu.r[5 + s];   /* $a1..$a3 = r5..r7, $t0..$t3 = r8..r11 */
    return psp_read32(psp_cpu.r[29] + (uint32_t)(s - 7) * 4u);
}

static uint64_t arg64(va *v) {
    if (v->slot < 7) { if ((5 + v->slot) & 1) v->slot++; }   /* even register first */
    else if ((v->slot - 7) & 1) v->slot++;                    /* 8-byte stack slot */
    const uint64_t lo = arg32(v), hi = arg32(v);
    return lo | hi << 32;
}

/* printf with the guest's format and arguments. */
static void format(char *out, size_t cap, uint32_t fmt_addr) {
    char fmt[512];
    psp_str(fmt_addr, fmt, sizeof fmt);
    va v = { 0 };
    size_t n = 0;
    for (const char *p = fmt; *p && n + 1 < cap;) {
        if (*p != '%') { out[n++] = *p++; continue; }
        char spec[32];
        size_t k = 0;
        spec[k++] = *p++;
        while (*p && strchr("-+ #0", *p) && k < 20) spec[k++] = *p++;
        if (*p == '*') { p++; k += (size_t)snprintf(spec + k, sizeof spec - k, "%d", (int)arg32(&v)); }
        while (*p && isdigit((unsigned char)*p) && k < 24) spec[k++] = *p++;
        if (*p == '.') {
            spec[k++] = *p++;
            if (*p == '*') { p++; k += (size_t)snprintf(spec + k, sizeof spec - k, "%d", (int)arg32(&v)); }
            while (*p && isdigit((unsigned char)*p) && k < 28) spec[k++] = *p++;
        }
        int longs = 0;
        while (*p == 'l' || *p == 'h' || *p == 'z' || *p == 'j' || *p == 't') { if (*p == 'l') longs++; p++; }
        const char c = *p ? *p++ : '\0';
        char piece[600];
        piece[0] = '\0';
        switch (c) {
        case '%': snprintf(piece, sizeof piece, "%%"); break;
        case 'd': case 'i': case 'u': case 'x': case 'X': case 'o': {
            if (longs >= 2) {
                spec[k++] = 'l'; spec[k++] = 'l'; spec[k++] = c; spec[k] = '\0';
                const uint64_t x = arg64(&v);
                if (c == 'd' || c == 'i') snprintf(piece, sizeof piece, spec, (long long)x);
                else snprintf(piece, sizeof piece, spec, (unsigned long long)x);
            } else {
                spec[k++] = c; spec[k] = '\0';
                const uint32_t x = arg32(&v);
                if (c == 'd' || c == 'i') snprintf(piece, sizeof piece, spec, (int)x);
                else snprintf(piece, sizeof piece, spec, (unsigned)x);
            }
            break;
        }
        case 'c': spec[k++] = 'c'; spec[k] = '\0'; snprintf(piece, sizeof piece, spec, (int)(arg32(&v) & 0xFF)); break;
        case 'p': snprintf(piece, sizeof piece, "0x%08X", arg32(&v)); break;
        case 's': {
            const uint32_t a = arg32(&v);
            char s[512];
            if (a) psp_str(a, s, sizeof s); else snprintf(s, sizeof s, "(null)");
            spec[k++] = 's'; spec[k] = '\0';
            snprintf(piece, sizeof piece, spec, s);
            break;
        }
        case 'f': case 'g': case 'e': {               /* doubles: an even register pair */
            uint64_t bits = arg64(&v);
            double d;
            memcpy(&d, &bits, 8);
            spec[k++] = c; spec[k] = '\0';
            snprintf(piece, sizeof piece, spec, d);
            break;
        }
        default: snprintf(piece, sizeof piece, "%%%c", c); break;
        }
        for (const char *q = piece; *q && n + 1 < cap;) out[n++] = *q++;
    }
    out[n] = '\0';
}

static void emit(const char *line, unsigned repeat) {
    if (!g_file) {
        char p[700];
        log_path(p, sizeof p, g_dir, "game_log.txt");
        g_file = log_open_rotated(p);
        if (g_file) { time_t t = time(NULL); fprintf(g_file, "\n==== session %s", ctime(&t)); }
    }
    time_t t = time(NULL);
    struct tm *tm = localtime(&t);
    if (g_file) {
        if (repeat > 1) fprintf(g_file, "[%02d:%02d:%02d] (previous line x%u)\n", tm->tm_hour, tm->tm_min, tm->tm_sec, repeat);
        else fprintf(g_file, "[%02d:%02d:%02d] %s\n", tm->tm_hour, tm->tm_min, tm->tm_sec, line);
        fflush(g_file);
    }
}

static void hook_printf(void (*original)(void)) {
    char line[1024];
    format(line, sizeof line, psp_cpu.r[4]);
    size_t n = strlen(line);
    while (n && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = '\0';
    if (n) {
        if (!strcmp(line, g_last)) g_repeat++;
        else {
            if (g_repeat > 1) emit(g_last, g_repeat);
            g_repeat = 1;
            snprintf(g_last, sizeof g_last, "%s", line);
            emit(line, 1);
        }
    }
    original();                                   /* the stub: returns */
}

static void logf_line(const char *fmt, ...) {
    char line[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    emit(line, 1);
}

void gamelog_note(const char *fmt, ...) {
    char line[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    logf_line("%s", line);
}

/* ---- the game's own error reports and hang loops ----------------------------
 * 0x08D3F3B4 report(fmt, ...) and 0x08D3F418 fatal(fmt, ...) format a message
 * (vsnprintf 0x08DF8B94) for an error-report object; fatal() then spins in
 * `j self` at 0x08D3F470. 0x08D4C5C0 (pattern key: index*?+...) reports "Large
 * PatternIndex Error." for an index above 10000 and spins at 0x08D4C604.
 * 0x08B8D840 is `break` + `j self` after a failed check. On a PSP these loops
 * freeze the game; recompiled, `j self` is a self call, so they overflowed
 * the host stack (exception 0xC00000FD). Now: log, then park the thread. */

/* The format string with its integer/string arguments filled in (a1..a3,
 * t0..t3); floats print as <float>. */
static void format_guest(char *out, size_t cap, uint32_t fmt_addr, int first_arg_reg) {
    char fmt[256];
    psp_str(fmt_addr, fmt, sizeof fmt);
    int reg = first_arg_reg;
    size_t n = 0;
    for (const char *p = fmt; *p && n + 1 < cap; p++) {
        if (*p != '%') { out[n++] = *p; continue; }
        const char *spec = p++;
        while (*p && strchr("-+ #0123456789.lhz", *p)) p++;
        if (!*p) break;
        char one[160] = "";
        const uint32_t arg = reg <= 11 ? psp_cpu.r[reg] : 0;
        switch (*p) {
        case '%': snprintf(one, sizeof one, "%%"); break;
        case 's': { char s[120]; psp_str(arg, s, sizeof s); snprintf(one, sizeof one, "%s", s); reg++; break; }
        case 'd': case 'i': snprintf(one, sizeof one, "%d", (int32_t)arg); reg++; break;
        case 'u': snprintf(one, sizeof one, "%u", arg); reg++; break;
        case 'x': case 'X': case 'p': snprintf(one, sizeof one, "0x%X", arg); reg++; break;
        case 'c': snprintf(one, sizeof one, "%c", (char)arg); reg++; break;
        case 'f': case 'g': case 'e': snprintf(one, sizeof one, "<float>"); reg += 2; break;
        default: snprintf(one, sizeof one, "%.*s", (int)(p - spec + 1), spec); break;
        }
        for (const char *q = one; *q && n + 1 < cap; q++) out[n++] = *q;
    }
    out[n] = 0;
}

static void hook_game_report(void (*original)(void)) {
    char msg[600], where[400] = "";
    format_guest(msg, sizeof msg, psp_cpu.r[4], 5);
    game_stack(where, sizeof where, 16);
    logf_line("[game error] report: %s  [game: %s]", msg, where);
    original();
}

static void hook_game_fatal(void (*original)(void)) {
    char msg[600], where[400] = "";
    format_guest(msg, sizeof msg, psp_cpu.r[4], 5);
    game_stack(where, sizeof where, 16);
    logf_line("[game error] FATAL: %s  [game: %s]", msg, where);
    original();
}

/* __cxa_pure_virtual: a virtual call on an object being destroyed (its vtable
 * already the base class's). The game would print "pure virtual method called"
 * and abort; log the object and the callers, and return 0 instead. */
static void hook_pure_virtual(void (*original)(void)) {
    (void)original;
    static int count;
    const uint32_t obj = psp_cpu.r[4];
    if (count++ < 20) {
        char where[400] = "";
        game_stack(where, sizeof where, 16);
        const uint32_t vt = obj >= 0x08800000u && obj < 0x0A000000u ? psp_read32(obj) : 0;
        logf_line("[game error] pure virtual call (skipped, %d so far): object 0x%08X vtable 0x%08X, called from 0x%08X,"
                  " draw distance %s  [game: %s]", count, obj, vt, psp_cpu.r[31] - 8, psp_switch[0] ? "far" : "normal", where);
    }
    psp_cpu.r[2] = 0;
}

static void hook_pattern_key(void (*original)(void)) {
    const int32_t index = (int32_t)psp_cpu.r[4];
    if (index > 10000) {                /* the game's own "Large PatternIndex Error." case; -1 is normal ("no pattern") */
        char where[400] = "";
        game_stack(where, sizeof where, 16);
        logf_line("[game error] pattern key: index %d (limit 10000), a1 %d, f12 %f, a2 0x%08X a3 0x%08X  [game: %s]",
                  index, (int32_t)psp_cpu.r[5], (double)psp_cpu.f[12], psp_cpu.r[6], psp_cpu.r[7], where);
    }
    original();
}

/* A hang loop: log it once with the stack, then wait for vblanks forever --
 * the thread stops as it would on a PSP, the window and the log stay alive. */
static void park_hang(uint32_t at) {
    char where[400] = "";
    game_stack(where, sizeof where, 16);
    logf_line("[game error] HANG: the game stopped itself at 0x%08X (a deliberate infinite loop) at vblank %llu; "
              "a0 0x%08X a1 0x%08X a2 0x%08X a3 0x%08X ra 0x%08X  [game: %s]", at,
              (unsigned long long)psp_sched_vblank_count(), psp_cpu.r[4], psp_cpu.r[5], psp_cpu.r[6], psp_cpu.r[7],
              psp_cpu.r[31], where);
    logf_line("[game error] this thread is parked; the rest keeps running. Please send game_log.txt.");
    for (;;) psp_sched_wait_vblank(0);
}
static void hook_hang_fatal(void (*original)(void))   { (void)original; park_hang(0x08D3F470u); }
static void hook_hang_pattern(void (*original)(void)) { (void)original; park_hang(0x08D4C604u); }
static void hook_hang_break(void (*original)(void))   { (void)original; park_hang(0x08B8D840u); }

#ifndef PSP2I_PROD
/* ---- effects that do not appear (spells that do not fire) --------------------
 * 0x08AE4FFC plays an effect from a loaded resource and returns its handle,
 * or -1 (a loading/pause state, no resource, or none made); the effect object
 * (188 bytes) comes from the game's allocator 0x08D5D46C, which returns 0 when
 * its heap is out. Both failures are logged with the game's stack, so a run
 * where a spell does not fire shows which it is. */
static unsigned g_fx_fails, g_alloc_fails;

static void hook_play_effect(void (*original)(void)) {
    const uint32_t res = psp_cpu.r[5];
    lifetime_effect(res);
    original();
    lifetime_effect(0);
    if (psp_cpu.r[2] != 0xFFFFFFFFu || g_fx_fails >= 200) return;
    char where[400] = "";
    game_stack(where, sizeof where, 14);
    logf_line("[effect] play failed (#%u): resource 0x%08X at vblank %llu  [game: %s]", ++g_fx_fails, res,
              (unsigned long long)psp_sched_vblank_count(), where);
}

/* The DLC item scanner (0x08CBC59C, a0 = its state, a1 = 1 PSP2i / 2 PSP2
 * folder): it lists ms0:/PSP/GAME/<id>/ only while its item count
 * (a0 + 0x28000 + 16284) is below 600. Logged: the count going in, and the
 * result (1 done, 0 failed). */
static void hook_dlc_scan(void (*original)(void)) {
    static int n;
    const uint32_t st = psp_cpu.r[4], which = psp_cpu.r[5];
    const uint32_t cnt_at = st + 0x28000u + 16284u;
    const int32_t before = st ? (int32_t)psp_read32(cnt_at) : -1;
    original();
    if (n++ < 40)
        logf_line("[dlc items] scan folder %u: state 0x%08X, count %d -> %d (limit 600), result %d",
                  which, st, before, st ? (int32_t)psp_read32(cnt_at) : -1, (int32_t)psp_cpu.r[2]);
}

static void hook_alloc(void (*original)(void)) {
    const uint32_t size = psp_cpu.r[4], align = psp_cpu.r[5], ra = psp_cpu.r[31];
    /* the code that asked: past the malloc wrappers 0x08D5D3FC / 0x08D5D434, which keep their ra at 0($sp) */
    const uint32_t caller = (ra >= 0x08D5D3FCu && ra < 0x08D5D46Cu ? psp_read32(psp_cpu.r[29]) : ra) - 8;
    original();
    lifetime_alloc(psp_cpu.r[2], size, caller);
    if (psp_cpu.r[2] || !size || g_alloc_fails >= 200) return;
    char where[400] = "";
    game_stack(where, sizeof where, 14);
    logf_line("[effect] allocation of %u bytes (align %u) failed (#%u): the heap is out, at vblank %llu  [game: %s]",
              size, align, ++g_alloc_fails, (unsigned long long)psp_sched_vblank_count(), where);
}
#endif

static void ms_line(const char *line) { logf_line("[file] %s", line); }
static void atrac_line(const char *line) { logf_line("[atrac] %s", line); }

void gamelog_init(const char *exe_dir) {
    snprintf(g_dir, sizeof g_dir, "%s", exe_dir);
    psp_hook_set(FN_GAME_PRINTF, hook_printf);
    psp_hook_set(0x08D99A88u, hook_printf);       /* the network module's own printf */
    psp_hook_set(0x08D3F3B4u, hook_game_report);
    psp_hook_set(0x08D3F418u, hook_game_fatal);
    psp_hook_set(0x08D4C5C0u, hook_pattern_key);
    psp_hook_set(0x08DD8524u, hook_pure_virtual);
    psp_hook_set(0x08D3F470u, hook_hang_fatal);
    psp_hook_set(0x08D4C604u, hook_hang_pattern);
    psp_hook_set(0x08B8D840u, hook_hang_break);
#ifndef PSP2I_PROD
    psp_hook_set(0x08AE4FFCu, hook_play_effect);
    psp_hook_set(0x08D5D46Cu, hook_alloc);
    psp_hook_set(0x08CBC59Cu, hook_dlc_scan);
#endif
    psp_io_set_ms_log(ms_line);
    psp_atrac_set_log(atrac_line);
}
