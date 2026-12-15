#include "extram.h"

#include <stdlib.h>
#include <string.h>

#include "psprecomp/mem.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
static SRWLOCK g_lk = SRWLOCK_INIT;
#define LOCK()   AcquireSRWLockExclusive(&g_lk)
#define UNLOCK() ReleaseSRWLockExclusive(&g_lk)
#else
#include <pthread.h>
static pthread_mutex_t g_lk = PTHREAD_MUTEX_INITIALIZER;
#define LOCK()   pthread_mutex_lock(&g_lk)
#define UNLOCK() pthread_mutex_unlock(&g_lk)
#endif

typedef struct { uint32_t addr, size; int used; } block;

static block *g_b;
static int g_n, g_cap;

static int insert_at(int i, uint32_t addr, uint32_t size, int used) {
    if (g_n == g_cap) {
        const int cap = g_cap ? g_cap * 2 : 256;
        block *p = (block *)realloc(g_b, sizeof *p * (size_t)cap);
        if (!p) return 0;
        g_b = p; g_cap = cap;
    }
    memmove(g_b + i + 1, g_b + i, sizeof *g_b * (size_t)(g_n - i));
    g_b[i].addr = addr; g_b[i].size = size; g_b[i].used = used;
    g_n++;
    return 1;
}

static void remove_at(int i) {
    memmove(g_b + i, g_b + i + 1, sizeof *g_b * (size_t)(g_n - i - 1));
    g_n--;
}

#define RAM_END (PSP_RAM_BASE + PSP_RAM_SIZE)
static uint32_t g_top = PSP_HOST_RAM_BASE;

static int same_area(uint32_t a, uint32_t b) { return (a < PSP_GE_RAM_TOP) == (b < PSP_GE_RAM_TOP); }

static int init_blocks(void) {
    if (g_n) return 1;
    const uint32_t low_end = RAM_END < PSP_GE_RAM_TOP ? RAM_END : PSP_GE_RAM_TOP;
    if (!insert_at(0, PSP_HOST_RAM_BASE, low_end - PSP_HOST_RAM_BASE, 0)) return 0;
    if (RAM_END > PSP_GE_RAM_TOP && !insert_at(1, PSP_GE_RAM_TOP, RAM_END - PSP_GE_RAM_TOP, 0)) return 0;
    return 1;
}

static uint32_t alloc_in(uint32_t size, int high) {
    if (!size || size > RAM_END - PSP_HOST_RAM_BASE || !init_blocks()) return 0;
    size = (size + 15u) & ~15u;
    for (int i = 0; i < g_n; i++) {
        if (g_b[i].used || g_b[i].size < size || (g_b[i].addr >= PSP_GE_RAM_TOP) != high) continue;
        const uint32_t a = g_b[i].addr;
        if (g_b[i].size > size) {
            if (!insert_at(i + 1, a + size, g_b[i].size - size, 0)) return 0;
            g_b[i].size = size;
        }
        g_b[i].used = 1;
        if (a + size > g_top) g_top = a + size;
        void *p = psp_mem_ptr(a, size);
        if (p) memset(p, 0, size);
        return a;
    }
    return 0;
}

static void free_in(uint32_t addr) {
    for (int i = 0; i < g_n; i++) {
        if (g_b[i].addr != addr || !g_b[i].used) continue;
        g_b[i].used = 0;
        if (i + 1 < g_n && !g_b[i + 1].used && same_area(g_b[i].addr, g_b[i + 1].addr)) { g_b[i].size += g_b[i + 1].size; remove_at(i + 1); }
        if (i > 0 && !g_b[i - 1].used && same_area(g_b[i - 1].addr, g_b[i].addr)) { g_b[i - 1].size += g_b[i].size; remove_at(i); }
        return;
    }
}

static uint32_t used_in(void) {
    uint32_t n = 0;
    for (int i = 0; i < g_n; i++) if (g_b[i].used) n += g_b[i].size;
    return n;
}

uint32_t extram_alloc(uint32_t size) {
    LOCK();
    const uint32_t a = alloc_in(size, 0);
    UNLOCK();
    return a;
}

uint32_t extram_alloc_cpu(uint32_t size) {
    LOCK();
    uint32_t a = RAM_END > PSP_GE_RAM_TOP ? alloc_in(size, 1) : 0;
    if (!a) a = alloc_in(size, 0);
    UNLOCK();
    return a;
}

uint32_t extram_top(void) {
    LOCK();
    const uint32_t t = g_top;
    UNLOCK();
    return t;
}

void extram_free(uint32_t addr) {
    LOCK();
    free_in(addr);
    UNLOCK();
}

uint32_t extram_used(void) {
    LOCK();
    const uint32_t n = used_in();
    UNLOCK();
    return n;
}
