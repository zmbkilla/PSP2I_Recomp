/* Object lifetimes by kind and frame rate (not in prod).
 *
 * Every block from the game's two allocators is timed from allocation to
 * free: the general heap (0x08D5D46C, freed by 0x08D5D5AC; effects and most
 * objects) and the object heap (0x08D5C914 / 0x08D5CAA4, behind new / delete
 * 0x089F7EE8 / 0x089F7F1C). A kind is the code that asked (past the
 * allocator's wrappers), the size, the effect being played when it was made
 * (0x08AE4FFC) and the first word at free when it is a vtable (0x08E0xxxx..
 * 0x08E9xxxx; a destructor leaves its base class's there). Each kind's count
 * and mean life are kept per frame rate (30 / 60 / 120, the game's fps at
 * allocation), and every 5 s (and at exit) logs/lifetimes.txt is rewritten: kinds that
 * live longer at 120 than at 60 first, then what is still alive the longest.
 *
 * Leaving an area frees hundreds of blocks at once, and their "life" is only
 * how long the player stayed there. Frees wait 0.5 s in a queue: those in a
 * 250 ms window with over 400 frees (an area change) are dropped, the rest
 * counted -- what dies in play, as a shot does.
 *
 * Made for the 120 fps bug where a homing shot outlives its barrage: playing
 * at 120 and at 60 where it happens is all it needs, nothing to time. */
#include "lifetime.h"
#include "logfile.h"

#include <psprecomp/cpu.h>
#include <psprecomp/dispatch.h>
#include <psprecomp/hle.h>
#include <psprecomp/mem.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FPS_INT   0x08EDA558u              /* the game's frame rate (int) */
#define LIVE_SLOTS (1u << 16)              /* power of two */
#define KIND_SLOTS (1u << 13)
#define REPORT_US 5000000ull
#define WIN_US    250000ull                /* free-burst window */
#define BURST     400                      /* frees in one window: an area change */
#define PEND      (1u << 15)               /* frees waiting for their window to close (power of two) */

typedef struct { uint32_t ptr, size, caller, res; uint64_t t0; uint8_t rate, used; } live_t;   /* used: 0 free, 1 live, 2 removed */
typedef struct { uint32_t caller, size, res, vt; uint32_t n[3]; double sum[3], max[3]; } kind_t;

static live_t *g_live;
static kind_t *g_kind;
static uint32_t g_live_used, g_live_dead, g_kinds, g_res;
static uint64_t g_next_report;
static char g_dir[700];

typedef struct { uint32_t caller, size, res, vt; double life; uint64_t slot; uint8_t rate; } pend_t;
static pend_t *g_pend;
static uint32_t g_ph, g_pt, g_wcount[64];
static uint64_t g_wslot[64], g_dropped, g_counted;
static void settle(uint64_t now_slot, int all);

static uint32_t mix(uint32_t a, uint32_t b, uint32_t c, uint32_t d) {
    uint32_t h = a * 2654435761u;
    h ^= b + 0x9E3779B9u + (h << 6) + (h >> 2);
    h ^= c + 0x9E3779B9u + (h << 6) + (h >> 2);
    h ^= d + 0x9E3779B9u + (h << 6) + (h >> 2);
    return h;
}

static int rate_index(void) {
    const int32_t fps = (int32_t)psp_read32(FPS_INT);
    return fps <= 45 ? 0 : fps <= 90 ? 1 : 2;
}

static void live_rebuild(void) {                 /* drops the removed entries */
    live_t *old = g_live;
    g_live = (live_t *)calloc(LIVE_SLOTS, sizeof *g_live);
    g_live_used = g_live_dead = 0;
    if (!g_live) { g_live = old; return; }
    for (uint32_t i = 0; i < LIVE_SLOTS; i++) {
        if (old[i].used != 1) continue;
        uint32_t j = (old[i].ptr * 2654435761u) & (LIVE_SLOTS - 1);
        while (g_live[j].used) j = (j + 1) & (LIVE_SLOTS - 1);
        g_live[j] = old[i];
        g_live_used++;
    }
    free(old);
}

static live_t *live_find(uint32_t ptr) {
    for (uint32_t j = (ptr * 2654435761u) & (LIVE_SLOTS - 1), k = 0; k < LIVE_SLOTS; j = (j + 1) & (LIVE_SLOTS - 1), k++) {
        if (!g_live[j].used) return NULL;
        if (g_live[j].used == 1 && g_live[j].ptr == ptr) return &g_live[j];
    }
    return NULL;
}

static kind_t *kind_get(uint32_t caller, uint32_t size, uint32_t res, uint32_t vt) {
    for (uint32_t j = mix(caller, size, res, vt) & (KIND_SLOTS - 1), k = 0; k < KIND_SLOTS; j = (j + 1) & (KIND_SLOTS - 1), k++) {
        kind_t *e = &g_kind[j];
        if (!e->caller) {
            if (g_kinds >= KIND_SLOTS * 3 / 4) return NULL;
            e->caller = caller; e->size = size; e->res = res; e->vt = vt;
            g_kinds++;
            return e;
        }
        if (e->caller == caller && e->size == size && e->res == res && e->vt == vt) return e;
    }
    return NULL;
}

static double mean(const kind_t *k, int r) { return k->n[r] ? k->sum[r] / k->n[r] : 0.0; }

static double ratio(const kind_t *k) {           /* 120 against 60; 0 when either has under 3 */
    return k->n[1] >= 3 && k->n[2] >= 3 && mean(k, 1) > 0 ? mean(k, 2) / mean(k, 1) : 0.0;
}

static int by_ratio(const void *a, const void *b) {
    const double x = ratio(*(const kind_t *const *)a), y = ratio(*(const kind_t *const *)b);
    return x < y ? 1 : x > y ? -1 : 0;
}

static int by_age(const void *a, const void *b) {
    const live_t *x = *(const live_t *const *)a, *y = *(const live_t *const *)b;
    return x->t0 > y->t0 ? 1 : x->t0 < y->t0 ? -1 : 0;
}

static void kind_line(FILE *f, const kind_t *k) {
    fprintf(f, "  caller 0x%08X size %6u res 0x%08X vt 0x%08X |", k->caller, k->size, k->res, k->vt);
    for (int r = 0; r < 3; r++)
        fprintf(f, " %5u x %7.2fs (max %7.2f) |", k->n[r], mean(k, r), k->max[r]);
    const double q = ratio(k);
    if (q > 0) fprintf(f, " 120/60 %.2f", q);
    fputc('\n', f);
}

static void report(uint64_t now) {
    char path[800];
    log_path(path, sizeof path, g_dir, "lifetimes.txt");
    FILE *f = fopen(path, "w");
    if (!f) return;
    kind_t **ks = (kind_t **)malloc((size_t)(g_kinds ? g_kinds : 1) * sizeof *ks);
    live_t **ls = (live_t **)malloc((size_t)(g_live_used ? g_live_used : 1) * sizeof *ls);
    uint32_t nk = 0, nl = 0;
    for (uint32_t i = 0; ks && i < KIND_SLOTS; i++) if (g_kind[i].caller) ks[nk++] = &g_kind[i];
    for (uint32_t i = 0; ls && i < LIVE_SLOTS; i++) if (g_live[i].used == 1) ls[nl++] = &g_live[i];
    fprintf(f, "# object lifetimes after %.0f s of play: %u kinds, %u blocks alive. Columns: 30 | 60 | 120 fps,"
               " count x mean life (longest).\n", (double)now / 1e6, nk, nl);
    fprintf(f, "# frees counted %llu; dropped as area changes (over %d in %llu ms) %llu\n",
            (unsigned long long)g_counted, BURST, (unsigned long long)(WIN_US / 1000), (unsigned long long)g_dropped);
    fprintf(f, "# caller = the game code that asked for the block; res = the effect being played (0 none);"
               " vt = an object's vtable when freed (a base class's; 0 none)\n\n");
    if (ks) {
        qsort(ks, nk, sizeof *ks, by_ratio);
        fprintf(f, "## kinds seen at both 60 and 120 fps, longest-lived at 120 relative to 60 first\n");
        for (uint32_t i = 0; i < nk && ratio(ks[i]) > 0; i++) kind_line(f, ks[i]);
        fprintf(f, "\n## kinds seen at one rate only, living 1 s or more\n");
        for (uint32_t i = 0; i < nk; i++)
            if (!ratio(ks[i]) && (mean(ks[i], 0) >= 1 || mean(ks[i], 1) >= 1 || mean(ks[i], 2) >= 1)) kind_line(f, ks[i]);
    }
    if (ls) {
        qsort(ls, nl, sizeof *ls, by_age);
        fprintf(f, "\n## alive now, oldest first (made at 30 / 60 / 120: the fps then)\n");
        for (uint32_t i = 0; i < nl && i < 300; i++) {
            const live_t *l = ls[i];
            fprintf(f, "  0x%08X age %8.2fs caller 0x%08X size %6u res 0x%08X first word 0x%08X made at %d\n",
                    l->ptr, (double)(now - l->t0) / 1e6, l->caller, l->size, l->res, psp_read32(l->ptr),
                    l->rate == 0 ? 30 : l->rate == 1 ? 60 : 120);
        }
    }
    free(ks);
    free(ls);
    fclose(f);
}

void lifetime_alloc(uint32_t ptr, uint32_t size, uint32_t caller) {
    if (!g_live || !ptr) return;
    if (g_live_used + g_live_dead >= LIVE_SLOTS * 3 / 4) live_rebuild();
    if (g_live_used >= LIVE_SLOTS * 3 / 4) return;
    live_t *e = live_find(ptr);                  /* a block the game freed past our hooks */
    if (!e) {
        uint32_t j = (ptr * 2654435761u) & (LIVE_SLOTS - 1);
        while (g_live[j].used == 1) j = (j + 1) & (LIVE_SLOTS - 1);
        if (g_live[j].used == 2) g_live_dead--;
        e = &g_live[j];
        g_live_used++;
    }
    const uint64_t now = psp_sched_now_us();
    settle(now / WIN_US, 0);
    *e = (live_t){ ptr, size, caller, g_res, now, (uint8_t)rate_index(), 1 };
    if (now >= g_next_report) { g_next_report = now + REPORT_US; report(now); }
}

static void count_kind(const pend_t *p) {
    kind_t *k = kind_get(p->caller, p->size, p->res, p->vt);
    if (!k) return;
    k->n[p->rate]++;
    k->sum[p->rate] += p->life;
    if (p->life > k->max[p->rate]) k->max[p->rate] = p->life;
}

/* Frees whose window has closed (two windows ago): counted, or dropped in a burst. */
static void settle(uint64_t now_slot, int all) {
    while (g_pt != g_ph) {
        const pend_t *p = &g_pend[g_pt];
        if (!all && p->slot + 2 > now_slot) break;
        const uint32_t w = (uint32_t)(p->slot & 63);
        if (g_wslot[w] == p->slot && g_wcount[w] > BURST) g_dropped++;
        else { count_kind(p); g_counted++; }
        g_pt = (g_pt + 1) & (PEND - 1);
    }
}

static void lifetime_free(uint32_t ptr) {
    live_t *e = g_live && ptr ? live_find(ptr) : NULL;
    if (!e) return;
    const uint64_t now = psp_sched_now_us(), slot = now / WIN_US;
    const uint32_t w = (uint32_t)(slot & 63), first = psp_read32(ptr);
    if (g_wslot[w] != slot) { g_wslot[w] = slot; g_wcount[w] = 0; }
    g_wcount[w]++;
    if (((g_ph + 1) & (PEND - 1)) == g_pt) settle(slot, 1);   /* full: settle all now */
    g_pend[g_ph] = (pend_t){ e->caller, e->size, e->res, first >= 0x08E00000u && first < 0x08EA0000u ? first : 0,
                             (double)(now - e->t0) / 1e6, slot, e->rate };
    g_ph = (g_ph + 1) & (PEND - 1);
    settle(slot, 0);
    e->used = 2;
    g_live_used--;
    g_live_dead++;
}

void lifetime_effect(uint32_t res) { g_res = res; }

void lifetime_finish(void) {
    if (!g_live) return;
    settle(0, 1);
    report(psp_sched_now_us());
}

/* the code that asked: past new's wrapper, which keeps its ra at 0($sp) */
static uint32_t object_caller(void) {
    const uint32_t ra = psp_cpu.r[31];
    return ra >= 0x089F7EE8u && ra < 0x089F7F1Cu ? psp_read32(psp_cpu.r[29]) - 8 : ra - 8;
}

static void hook_obj_alloc(void (*original)(void)) {
    const uint32_t size = psp_cpu.r[5], caller = object_caller();
    original();
    lifetime_alloc(psp_cpu.r[2], size, caller);
}
static void hook_obj_free(void (*original)(void)) { lifetime_free(psp_cpu.r[5]); original(); }
static void hook_free(void (*original)(void))     { lifetime_free(psp_cpu.r[4]); original(); }

void lifetime_init(const char *exe_dir) {
    snprintf(g_dir, sizeof g_dir, "%s", exe_dir);
    g_live = (live_t *)calloc(LIVE_SLOTS, sizeof *g_live);
    g_kind = (kind_t *)calloc(KIND_SLOTS, sizeof *g_kind);
    g_pend = (pend_t *)calloc(PEND, sizeof *g_pend);
    if (!g_live || !g_kind || !g_pend) {
        free(g_live); free(g_kind); free(g_pend);
        g_live = NULL; g_kind = NULL; g_pend = NULL;
        return;
    }
    g_next_report = psp_sched_now_us() + REPORT_US;
    psp_hook_set(0x08D5D5ACu, hook_free);
    psp_hook_set(0x08D5C914u, hook_obj_alloc);
    psp_hook_set(0x08D5CAA4u, hook_obj_free);
}
