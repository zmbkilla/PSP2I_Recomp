/* Model extraction (engine menu EXTRACT MODELS, PC builds): every model the
 * game has loaded, written as Data/<group>/<name>.glb next to the exe, with
 * its skeleton, skin weights, materials and textures. A file that exists is
 * left alone.
 *
 * Where things are (found in a running game; port/testwork has the notes):
 *
 *   - Names. The game loads files from packages inside file.fpb; its package
 *     loader creates one resource per file at 0x08D57B48(package, i). The
 *     package holds a directory at +5C (20 bytes a file: resource, offset,
 *     type tag "UNJ\0" / "UNT\0" / "UVR\0" ..., size, name offset in the low
 *     16 bits of +10) and the names at +60. The hook below keeps name, type
 *     and resource for every file; a resource's +0C is its data, a model's
 *     +10 its object.
 *
 *   - Models are Sega's Ninja format for the PSP (.unj): the object (centre,
 *     radius, materials, vertex lists, nodes, sub-objects with mesh sets),
 *     with pointers already absolute in memory. Nodes are 0x90 bytes and hold
 *     their inverse bind matrix (column-major, as glTF's). A vertex list holds
 *     the GE vertex type, its strip lengths, the vertices, a bone table (for
 *     skinned lists: matrix-palette indices) and the position scale. A mesh
 *     set names its node, material and vertex list. A material is a block of
 *     GE commands (UV scale and offset at 0x48-0x4B) ending in RET, followed
 *     by its texture index.
 *
 *   - Textures are .uvr files: GBIX + UVRT (colour format -- 0 ARGB1555,
 *     1 RGB565, 2 ARGB4444, 3 ARGB8888, as Dreamcast PVR -- data format (4 / 8
 *     bit palette or direct), size, palette, pixels in the PSP's swizzled
 *     layout). The model's texture list
 *     (NUTL, in its .unt file) names them.
 *
 *   - Groups come from the name's prefix: map (sn_ sa_ st_ ...), object
 *     (ob_), creature (en_), npc (np_), player (pl_), weapon (wp_), effect
 *     (eff_), else other. */

#include "modelx.h"

#include <psprecomp/cpu.h>
#include <psprecomp/dispatch.h>
#include <psprecomp/hle.h>
#include <psprecomp/mem.h>
#include <psprecomp/render.h>

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <pthread.h>
#endif
#ifdef _WIN32
#include <direct.h>
#include <io.h>
#include <sys/stat.h>
#define mkdir_one(p) _mkdir(p)
#define file_exists(p) (_access(p, 0) == 0)
#else
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#define mkdir_one(p) mkdir(p, 0777)
#define file_exists(p) (access(p, 0) == 0)
#endif

/* A file's size and modification time as one number (0 = missing): a GLB read
 * earlier is used again while it is unchanged. */
static long long file_stamp(const char *path) {
#ifdef _WIN32
    struct _stat64 st;
    if (_stat64(path, &st) != 0) return 0;
#else
    struct stat st;
    if (stat(path, &st) != 0) return 0;
#endif
    return (long long)st.st_mtime * 1000003LL + (long long)st.st_size + 1;
}

#define TAG_UNJ 0x004A4E55u
#define TAG_UNT 0x00544E55u

static double now_ms(void) {
    struct timespec t;
    timespec_get(&t, TIME_UTC);
    return (double)t.tv_sec * 1000.0 + (double)t.tv_nsec / 1e6;
}

/* ---- names, as packages load ------------------------------------------------ */

typedef struct { uint32_t res, tag, pkg, size; char name[48]; } rec;
static rec *g_rec;
static int g_nrec, g_caprec;

static void read_str(uint32_t a, char *out, int cap) {
    int n = 0;
    for (; n < cap - 1; n++) {
        const uint8_t c = psp_read8(a + (uint32_t)n);
        if (!c || c < 32 || c > 126) break;
        out[n] = (char)c;
    }
    out[n] = 0;
}

static int g_scan_due;                     /* files loaded: replaced textures may have moved */
static char g_data_dir[700];                /* (defined again below: the folder Data/ is in) */

static void hook_package_file(void (*original)(void)) {
    const uint32_t pkg = psp_cpu.r[4], idx = psp_cpu.r[5], ra = psp_cpu.r[31];
    original();
    const uint32_t e = psp_read32(pkg + 0x5C) + idx * 20u;
    const uint32_t res = psp_read32(e), tag = psp_read32(e + 8);
    if (!res) return;
    rec r;
    r.res = res; r.tag = tag; r.pkg = pkg; r.size = psp_read32(e + 12);
    read_str(psp_read32(pkg + 0x60) + (psp_read32(e + 16) & 0xFFFFu), r.name, sizeof r.name);
    if (!r.name[0]) {                          /* diagnostics (26g): files with no name */
        static int nlog;
        if (nlog < 300) { nlog++; fprintf(stderr, "models: unnamed file pkg 0x%08X #%u tag 0x%08X res 0x%08X (from 0x%08X)\n", pkg, idx, tag, res, ra); }
        return;
    }
    g_scan_due = 1;
    for (int i = 0; i < g_nrec; i++)            /* a resource address used again: the newer file */
        if (g_rec[i].res == res) { g_rec[i] = r; return; }
    if (g_nrec == g_caprec) {
        const int cap = g_caprec ? g_caprec * 2 : 4096;
        rec *p = (rec *)realloc(g_rec, (size_t)cap * sizeof *p);
        if (!p) return;
        g_rec = p; g_caprec = cap;
    }
    g_rec[g_nrec++] = r;
}

void modelx_init(void) { psp_hook_set(0x08D57B48u, hook_package_file); }

/* A recorded resource that is still the same file: its data, else 0. */
static uint32_t rec_data(const rec *r) {
    if (!psp_mem_ptr(r->res, 0x14)) return 0;
    const uint32_t t = psp_read32(r->res + 4);
    if (((t >> 8) & 0xFFFFu) != ((r->tag >> 8) & 0xFFFFu)) return 0;
    const uint32_t data = psp_read32(r->res + 0x0C);
    return psp_mem_ptr(data, 16) ? data : 0;
}

static const rec *find_rec(const char *name, uint32_t tag) {
    for (int i = g_nrec - 1; i >= 0; i--)
        if ((!tag || g_rec[i].tag == tag) && !strcmp(g_rec[i].name, name) && rec_data(&g_rec[i])) return &g_rec[i];
    return NULL;
}

/* ---- a growing byte buffer ------------------------------------------------- */

typedef struct { uint8_t *p; size_t n, cap; } buf;
static int bput(buf *b, const void *src, size_t n) {
    if (b->n + n > b->cap) {
        size_t cap = b->cap ? b->cap * 2 : 4096;
        while (cap < b->n + n) cap *= 2;
        uint8_t *p = (uint8_t *)realloc(b->p, cap);
        if (!p) return -1;
        b->p = p; b->cap = cap;
    }
    if (src) memcpy(b->p + b->n, src, n); else memset(b->p + b->n, 0, n);
    b->n += n;
    return 0;
}
static void balign(buf *b, size_t a, uint8_t fill) { while (b->n % a) bput(b, &fill, 1); }
static int bprintf(buf *b, const char *fmt, ...) {
    char tmp[1024];
    va_list ap;
    va_start(ap, fmt);
    const int n = vsnprintf(tmp, sizeof tmp, fmt, ap);
    va_end(ap);
    return n > 0 ? bput(b, tmp, (size_t)(n < (int)sizeof tmp ? n : (int)sizeof tmp - 1)) : 0;
}

/* ---- PNG (stored deflate: no compression library) -------------------------- */

static uint32_t crc_table[256];
static uint32_t crc32_of(const uint8_t *p, size_t n, uint32_t c) {
    if (!crc_table[1])
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t v = i;
            for (int k = 0; k < 8; k++) v = v & 1 ? 0xEDB88320u ^ (v >> 1) : v >> 1;
            crc_table[i] = v;
        }
    c = ~c;
    for (size_t i = 0; i < n; i++) c = crc_table[(c ^ p[i]) & 0xFF] ^ (c >> 8);
    return ~c;
}
static void be32(buf *b, uint32_t v) { const uint8_t x[4] = { (uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v }; bput(b, x, 4); }
static void png_chunk(buf *b, const char *type, const uint8_t *data, size_t n) {
    be32(b, (uint32_t)n);
    const size_t at = b->n;
    bput(b, type, 4);
    bput(b, data, n);
    be32(b, crc32_of(b->p + at, n + 4, 0));
}
static void png_rgba(buf *out, const uint8_t *rgba, int w, int h) {
    static const uint8_t sig[8] = { 0x89, 'P', 'N', 'G', 13, 10, 26, 10 };
    bput(out, sig, 8);
    uint8_t ihdr[13] = { 0 };
    ihdr[0] = (uint8_t)(w >> 24); ihdr[1] = (uint8_t)(w >> 16); ihdr[2] = (uint8_t)(w >> 8); ihdr[3] = (uint8_t)w;
    ihdr[4] = (uint8_t)(h >> 24); ihdr[5] = (uint8_t)(h >> 16); ihdr[6] = (uint8_t)(h >> 8); ihdr[7] = (uint8_t)h;
    ihdr[8] = 8; ihdr[9] = 6;
    png_chunk(out, "IHDR", ihdr, 13);
    buf raw = { 0 }, z = { 0 };
    for (int y = 0; y < h; y++) { const uint8_t f = 0; bput(&raw, &f, 1); bput(&raw, rgba + (size_t)y * w * 4, (size_t)w * 4); }
    const uint8_t zh[2] = { 0x78, 0x01 };
    bput(&z, zh, 2);
    uint32_t a = 1, s = 0;
    for (size_t i = 0; i < raw.n; i++) { a = (a + raw.p[i]) % 65521; s = (s + a) % 65521; }
    for (size_t at = 0; at < raw.n || at == 0; ) {
        const size_t n = raw.n - at > 65535 ? 65535 : raw.n - at;
        const uint8_t hd[5] = { (uint8_t)(at + n >= raw.n), (uint8_t)n, (uint8_t)(n >> 8), (uint8_t)~n, (uint8_t)(~n >> 8) };
        bput(&z, hd, 5);
        bput(&z, raw.p + at, n);
        at += n;
        if (!n) break;
    }
    be32(&z, (s << 16) | a);
    png_chunk(out, "IDAT", z.p, z.n);
    png_chunk(out, "IEND", NULL, 0);
    free(raw.p); free(z.p);
}

/* ---- .uvr textures ---------------------------------------------------------- */

static void colour16(uint16_t v, int f, uint8_t *o) {
    switch (f) {
    case 0:  o[0] = (uint8_t)((v & 31) * 255 / 31); o[1] = (uint8_t)(((v >> 5) & 63) * 255 / 63); o[2] = (uint8_t)(((v >> 11) & 31) * 255 / 31); o[3] = 255; break;
    case 1:  o[0] = (uint8_t)((v & 31) * 255 / 31); o[1] = (uint8_t)(((v >> 5) & 31) * 255 / 31); o[2] = (uint8_t)(((v >> 10) & 31) * 255 / 31); o[3] = v & 0x8000 ? 255 : 0; break;
    default: o[0] = (uint8_t)((v & 15) * 17); o[1] = (uint8_t)(((v >> 4) & 15) * 17); o[2] = (uint8_t)(((v >> 8) & 15) * 17); o[3] = (uint8_t)((v >> 12) * 17); break;
    }
}

/* The UVRT chunk at `a` as RGBA (malloc'd), or NULL. */
static uint8_t *decode_uvr(uint32_t a, int *pw, int *ph) {
    for (int k = 0; k < 64 && psp_read32(a) != 0x54525655u; k += 4) a += 4;   /* past GBIX */
    if (psp_read32(a) != 0x54525655u) return NULL;
    const int f0 = psp_read8(a + 8), f1 = psp_read8(a + 9);
    const int w = psp_read16(a + 12), h = psp_read16(a + 14);
    if (w <= 0 || h <= 0 || w > 1024 || h > 1024 || (w & 3) || (h & 7)) return NULL;
    const int lo = f1 & 0x7F;
    const int bpp = lo == 6 || lo == 8 ? 4 : lo == 10 || lo == 12 ? 8 : f0 == 3 ? 32 : 16;
    const int psize = f0 == 3 ? 4 : 2;
    const int cf = f0 == 0 ? 1 : f0 == 1 ? 0 : 2;            /* UVR (as Dreamcast PVR): 0 ARGB1555, 1 RGB565, 2 ARGB4444 */
    uint32_t p = a + 16;
    uint8_t pal[256][4];
    if (bpp <= 8) {
        const int n = bpp == 4 ? 16 : 256;
        for (int i = 0; i < n; i++) {
            if (psize == 4) { for (int c = 0; c < 4; c++) pal[i][c] = psp_read8(p + (uint32_t)(i * 4 + c)); }
            else colour16(psp_read16(p + (uint32_t)i * 2), cf, pal[i]);
        }
        p += (uint32_t)(n * psize);
    }
    const int rowb = w * bpp / 8;
    if (rowb % 16) return NULL;
    const uint8_t *src = (const uint8_t *)psp_mem_ptr(p, (uint32_t)(rowb * h));
    if (!src) return NULL;
    uint8_t *lin = (uint8_t *)malloc((size_t)rowb * h), *rgba = (uint8_t *)malloc((size_t)w * h * 4);
    if (!lin || !rgba) { free(lin); free(rgba); return NULL; }
    for (int by = 0, i = 0; by < h / 8; by++)            /* unswizzle: 16-byte x 8-row blocks */
        for (int bx = 0; bx < rowb / 16; bx++)
            for (int r = 0; r < 8; r++, i += 16) memcpy(lin + (size_t)(by * 8 + r) * rowb + bx * 16, src + i, 16);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            uint8_t *o = rgba + ((size_t)y * w + x) * 4;
            const uint8_t *row = lin + (size_t)y * rowb;
            if (bpp == 4) memcpy(o, pal[(row[x / 2] >> (4 * (x & 1))) & 15], 4);
            else if (bpp == 8) memcpy(o, pal[row[x]], 4);
            else if (bpp == 16) colour16((uint16_t)(row[2 * x] | row[2 * x + 1] << 8), cf, o);
            else memcpy(o, row + 4 * x, 4);
        }
    free(lin);
    *pw = w; *ph = h;
    return rgba;
}

/* ---- the texture registry ----------------------------------------------------
 * Textures do not come through the package loader: the game's texture
 * registry keeps, per texture, its name (32 bytes) followed by a pointer to
 * the texture pack it came in and the file's offset in that pack. One pass
 * over RAM per extraction finds those entries: a "*.uvr" name whose pack +
 * offset is a GBIX / UVRT header. */
typedef struct { char name[32]; uint32_t data, at; } texent;
static texent *g_tex;
static int g_ntex;

static int texent_cmp(const void *a, const void *b) { return strcmp(((const texent *)a)->name, ((const texent *)b)->name); }

/* Every registry entry in RAM, sorted by name; the count. Only reads guest RAM:
 * the decode worker runs it while the game goes on (what it finds is checked). */
static int scan_textures(texent **out) {
    texent *g_tex = NULL;                                             /* (shadows the index) */
    int g_ntex = 0, cap = 0;
    *out = NULL;
    const uint8_t *ram = (const uint8_t *)psp_mem_ptr(PSP_RAM_BASE, PSP_RAM_SIZE);
    if (!ram) return 0;
    const uint8_t *end = ram + PSP_RAM_SIZE - 0x28, *q = ram + 32;
    while (q < end && (q = (const uint8_t *)memchr(q, '.', (size_t)(end - q))) != NULL) {
        const uint8_t *dot = q++;
        if (dot[1] != 'u' || dot[2] != 'v' || dot[3] != 'r' || dot[4] != 0) continue;
        /* the entry's name starts on a 4-byte boundary at most 31 bytes before its end */
        uint32_t o = (uint32_t)(dot + 4 - ram);
        o = o >= 31 ? (o - 31 + 3) & ~3u : 0;
        for (; o + 5 <= (uint32_t)(dot + 4 - ram); o += 4) {
            int printable = 1;
            for (const uint8_t *c = ram + o; c < dot && printable; c++) printable = *c >= 32 && *c < 127;
            if (!printable || (dot + 4 - ram) - (int64_t)o < 5) continue;
            uint32_t data, off;                                          /* the texture pack, the file's offset in it */
            memcpy(&data, ram + o + 32, 4);
            memcpy(&off, ram + o + 36, 4);
            if (data < PSP_RAM_BASE || off >= 0x400000u) continue;
            data += off;
            if (data >= PSP_RAM_BASE + PSP_RAM_SIZE - 32) continue;
            const uint32_t t = psp_read32(data);
            if (t != 0x58494247u && t != 0x54525655u) continue;          /* GBIX, UVRT */
            if (g_ntex == cap) {
                cap = cap ? cap * 2 : 512;
                texent *p = (texent *)realloc(g_tex, (size_t)cap * sizeof *p);
                if (!p) { *out = g_tex; return g_ntex; }
                g_tex = p;
            }
            memcpy(g_tex[g_ntex].name, ram + o, 32);
            g_tex[g_ntex].name[31] = 0;
            g_tex[g_ntex].data = data;
            g_tex[g_ntex].at = PSP_RAM_BASE + o;
            g_ntex++;
            break;
        }
    }
    if (g_ntex) qsort(g_tex, (size_t)g_ntex, sizeof *g_tex, texent_cmp);
    *out = g_tex;
    return g_ntex;
}

static void index_textures(void) {
    free(g_tex);
    g_ntex = scan_textures(&g_tex);
}

static const texent *texture_entry(const char *name) {
    texent k;
    snprintf(k.name, sizeof k.name, "%s", name);
    return g_ntex ? (const texent *)bsearch(&k, g_tex, (size_t)g_ntex, sizeof *g_tex, texent_cmp) : NULL;
}

static uint32_t texture_data(const char *name) {
    const texent *e = texture_entry(name);
    return e ? e->data : 0;
}

/* ---- the Ninja object -------------------------------------------------------- */

#define MAXN 256
#define MAXTEX 512                 /* textures in one model's list (the lobby has 157) */
typedef struct {
    int parent, imatrix;
    float inv[16], world[16], local[16];
} node;

static void mat_mul(const float *a, const float *b, float *o) {   /* column-major: o = a * b */
    float r[16];
    for (int c = 0; c < 4; c++)
        for (int rr = 0; rr < 4; rr++) {
            float s = 0;
            for (int k = 0; k < 4; k++) s += a[k * 4 + rr] * b[c * 4 + k];
            r[c * 4 + rr] = s;
        }
    memcpy(o, r, sizeof r);
}
static int mat_inv(const float *m, float *o) {
    float inv[16];
    inv[0] = m[5]*m[10]*m[15]-m[5]*m[11]*m[14]-m[9]*m[6]*m[15]+m[9]*m[7]*m[14]+m[13]*m[6]*m[11]-m[13]*m[7]*m[10];
    inv[4] = -m[4]*m[10]*m[15]+m[4]*m[11]*m[14]+m[8]*m[6]*m[15]-m[8]*m[7]*m[14]-m[12]*m[6]*m[11]+m[12]*m[7]*m[10];
    inv[8] = m[4]*m[9]*m[15]-m[4]*m[11]*m[13]-m[8]*m[5]*m[15]+m[8]*m[7]*m[13]+m[12]*m[5]*m[11]-m[12]*m[7]*m[9];
    inv[12] = -m[4]*m[9]*m[14]+m[4]*m[10]*m[13]+m[8]*m[5]*m[14]-m[8]*m[6]*m[13]-m[12]*m[5]*m[10]+m[12]*m[6]*m[9];
    inv[1] = -m[1]*m[10]*m[15]+m[1]*m[11]*m[14]+m[9]*m[2]*m[15]-m[9]*m[3]*m[14]-m[13]*m[2]*m[11]+m[13]*m[3]*m[10];
    inv[5] = m[0]*m[10]*m[15]-m[0]*m[11]*m[14]-m[8]*m[2]*m[15]+m[8]*m[3]*m[14]+m[12]*m[2]*m[11]-m[12]*m[3]*m[10];
    inv[9] = -m[0]*m[9]*m[15]+m[0]*m[11]*m[13]+m[8]*m[1]*m[15]-m[8]*m[3]*m[13]-m[12]*m[1]*m[11]+m[12]*m[3]*m[9];
    inv[13] = m[0]*m[9]*m[14]-m[0]*m[10]*m[13]-m[8]*m[1]*m[14]+m[8]*m[2]*m[13]+m[12]*m[1]*m[10]-m[12]*m[2]*m[9];
    inv[2] = m[1]*m[6]*m[15]-m[1]*m[7]*m[14]-m[5]*m[2]*m[15]+m[5]*m[3]*m[14]+m[13]*m[2]*m[7]-m[13]*m[3]*m[6];
    inv[6] = -m[0]*m[6]*m[15]+m[0]*m[7]*m[14]+m[4]*m[2]*m[15]-m[4]*m[3]*m[14]-m[12]*m[2]*m[7]+m[12]*m[3]*m[6];
    inv[10] = m[0]*m[5]*m[15]-m[0]*m[7]*m[13]-m[4]*m[1]*m[15]+m[4]*m[3]*m[13]+m[12]*m[1]*m[7]-m[12]*m[3]*m[5];
    inv[14] = -m[0]*m[5]*m[14]+m[0]*m[6]*m[13]+m[4]*m[1]*m[14]-m[4]*m[2]*m[13]-m[12]*m[1]*m[6]+m[12]*m[2]*m[5];
    inv[3] = -m[1]*m[6]*m[11]+m[1]*m[7]*m[10]+m[5]*m[2]*m[11]-m[5]*m[3]*m[10]-m[9]*m[2]*m[7]+m[9]*m[3]*m[6];
    inv[7] = m[0]*m[6]*m[11]-m[0]*m[7]*m[10]-m[4]*m[2]*m[11]+m[4]*m[3]*m[10]+m[8]*m[2]*m[7]-m[8]*m[3]*m[6];
    inv[11] = -m[0]*m[5]*m[11]+m[0]*m[7]*m[9]+m[4]*m[1]*m[11]-m[4]*m[3]*m[9]-m[8]*m[1]*m[7]+m[8]*m[3]*m[5];
    inv[15] = m[0]*m[5]*m[10]-m[0]*m[6]*m[9]-m[4]*m[1]*m[10]+m[4]*m[2]*m[9]+m[8]*m[1]*m[6]-m[8]*m[2]*m[5];
    const float det = m[0]*inv[0]+m[1]*inv[4]+m[2]*inv[8]+m[3]*inv[12];
    if (fabsf(det) < 1e-12f) return -1;
    for (int i = 0; i < 16; i++) o[i] = inv[i] / det;
    return 0;
}
static const float IDENT[16] = { 1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1 };

static float rf(uint32_t a) { return psp_read_f32(a); }
static int ok_ptr(uint32_t a, uint32_t n) { return a && psp_mem_ptr(a, n) != NULL; }

/* GE vertex type -> component layout (offsets, sizes). */
typedef struct { int wt, nw, tc, col, nrm, pos, ow, otc, ocol, onrm, opos, size; } vlayout;
static int csize(int f) { return f == 1 ? 1 : f == 2 ? 2 : f == 3 ? 4 : 0; }
static void layout_of(uint32_t vt, vlayout *L) {
    memset(L, 0, sizeof *L);
    L->tc = vt & 3; L->col = (vt >> 2) & 7; L->nrm = (vt >> 5) & 3; L->pos = (vt >> 7) & 3; L->wt = (vt >> 9) & 3;
    L->nw = L->wt ? (int)((vt >> 14) & 7) + 1 : 0;
    int off = 0, al = 1, s;
#define ALIGN(n) do { off = (off + (n) - 1) / (n) * (n); if ((n) > al) al = (n); } while (0)
    if (L->wt) { s = csize(L->wt); ALIGN(s); L->ow = off; off += s * L->nw; }
    if (L->tc) { s = csize(L->tc); ALIGN(s); L->otc = off; off += s * 2; }
    if (L->col) { s = L->col == 7 ? 4 : 2; ALIGN(s); L->ocol = off; off += s; }
    if (L->nrm) { s = csize(L->nrm); ALIGN(s); L->onrm = off; off += s * 3; }
    if (L->pos) { s = csize(L->pos); ALIGN(s); L->opos = off; off += s * 3; }
    ALIGN(al);
#undef ALIGN
    L->size = off;
}
static float comp(uint32_t a, int f, int sgn) {
    if (f == 1) return sgn ? (float)(int8_t)psp_read8(a) / 128.0f : (float)psp_read8(a) / 128.0f;
    if (f == 2) return sgn ? (float)(int16_t)psp_read16(a) / 32768.0f : (float)psp_read16(a) / 32768.0f;
    return psp_read_f32(a);
}

/* ---- GLB writing ------------------------------------------------------------- */

typedef struct {
    buf json, bin;
    int nacc, nview;
} gltf;

/* `data` as a buffer view (target 1: vertices, 2: indices, 0: none); its index. */
static int add_view(gltf *g, const void *data, size_t bytes, int target) {
    balign(&g->bin, 4, 0);
    const size_t at = g->bin.n;
    bput(&g->bin, data, bytes);
    bprintf(&g->json, "%s{\"buffer\":0,\"byteOffset\":%zu,\"byteLength\":%zu%s}", g->nview ? "," : "", at, bytes,
            target ? (target == 1 ? ",\"target\":34962" : ",\"target\":34963") : "");
    return g->nview++;
}

/* ---- one model --------------------------------------------------------------- */

static const char *group_of(const char *n) {
    static const struct { const char *pre, *grp; } G[] = {
        { "sn_", "map" }, { "sa_", "map" }, { "st_", "map" }, { "mp_", "map" }, { "map", "map" }, { "fl_", "map" },
        { "ob_", "object" }, { "en_", "creature" }, { "np_", "npc" }, { "npc", "npc" }, { "pl_", "player" },
        { "wp_", "weapon" }, { "eff_", "effect" }, { "ef_", "effect" },
    };
    for (size_t i = 0; i < sizeof G / sizeof G[0]; i++)
        if (!strncmp(n, G[i].pre, strlen(G[i].pre))) return G[i].grp;
    /* a name of digits only (0203, 0400, ...): a quest map's piece; the same
     * number names different pieces in different quests, so it is a map */
    size_t d = 0;
    while (n[d] >= '0' && n[d] <= '9') d++;
    if (d && !n[d]) return "map";
    return "other";
}

/* A skinned vertex has up to 8 bones (the GE's weight count, 1..8): joints /
 * wts hold the first 4 (glTF JOINTS_0 / WEIGHTS_0), joints2 / wts2 bones 5..8
 * (JOINTS_1 / WEIGHTS_1) when the list has more than 4. */
typedef struct {
    float *pos, *nrm, *uv, *col;
    uint16_t *joints, *joints2;
    float *wts, *wts2;
    uint32_t *idx;
    int nv, ni, has_nrm, has_uv, has_col, skinned, node, tex;
} prim;

static void prim_free(prim *p) {
    free(p->pos); free(p->nrm); free(p->uv); free(p->col);
    free(p->joints); free(p->wts); free(p->joints2); free(p->wts2); free(p->idx);
}

/* GE float24 command argument -> float. */
static float f24(uint32_t arg) { uint32_t b = arg << 8; float f; memcpy(&f, &b, 4); return f; }

/* A material: its UV transform and texture index (-1 = none). */
/* A material's GE block: UV transform, texture index (-1 = none) and how the
 * texture's alpha is used. alpha: 0 = ignored (TCC off: opaque), 1 = alpha
 * test with `cutoff` (0..1), 2 = blended. */
typedef struct { float uvs[4]; int tex, alpha; float cutoff; } matinfo;

static void material_of(uint32_t m, matinfo *mi) {
    mi->uvs[0] = mi->uvs[1] = 1.0f; mi->uvs[2] = mi->uvs[3] = 0.0f;
    mi->tex = -1; mi->alpha = 0; mi->cutoff = 0.5f;
    if (!ok_ptr(m, 0x200)) return;
    int first = 1, tcc = 0, atest = 0, blend = 0;   /* a two-layer material has two blocks: the first layer's */
    uint32_t aref = 0;
    for (uint32_t k = 0x0C; k < 0x200; k += 4) {
        const uint32_t w = psp_read32(m + k), cmd = w >> 24, arg = w & 0xFFFFFF;
        if (first) {
            if (cmd >= 0x48 && cmd <= 0x4B) {
                float v = f24(arg);
                if (cmd <= 0x49 && v == 0.0f) v = 1.0f;          /* a scale of 0: not set (the game sets it) */
                mi->uvs[cmd - 0x48] = v;
            } else if (cmd == 0x21) blend = arg & 1;
            else if (cmd == 0x22) atest = arg & 1;
            else if (cmd == 0xDB) aref = (arg >> 8) & 0xFF;
            else if (cmd == 0xC9) tcc = (arg >> 8) & 1;          /* texture function: RGBA (1) or RGB */
        }
        if (w == 0x0B000000u) {                                  /* RET: the block's end */
            const uint32_t t = psp_read32(m + k + 4);
            if (t < MAXTEX || t == 0xFFFFFFFFu) {
                mi->tex = t < MAXTEX ? (int)t : -1;
                break;
            }
            first = 0;                                           /* another block follows */
        }
    }
    if (tcc) {
        mi->alpha = atest ? 1 : blend ? 2 : 0;
        mi->cutoff = atest ? ((float)aref + 0.5f) / 255.0f : 0.5f;
    }
}

/* Decode vertex list `vl` (strip) into p, in the space of node `nodeidx` (or skinned). */
static int decode_vtxlist(uint32_t vl, const node *nodes, int nnode, float uvs[4], prim *p) {
    if (!ok_ptr(vl, 0x30)) return -1;
    const uint32_t vt = psp_read32(vl + 4), counts = psp_read32(vl + 0x10), data = psp_read32(vl + 0x14);
    const uint32_t bones = psp_read32(vl + 0x18), nbones = psp_read32(vl + 0x1C), nv = psp_read32(vl + 0x20);
    const float scale = rf(vl + 0x2C);
    if (vt & (7u << 18) || (vt >> 23) & 1 || ((vt >> 11) & 3)) return -1;   /* morphs, through mode, indexed: not here */
    vlayout L;
    layout_of(vt, &L);
    if (!L.pos || !nv || nv > 65536 || !ok_ptr(data, nv * (uint32_t)L.size)) return -1;
    p->nv = (int)nv;
    p->pos = (float *)calloc(nv * 3, sizeof(float));
    p->has_nrm = L.nrm != 0; p->has_uv = L.tc != 0; p->has_col = L.col != 0;
    p->skinned = L.wt != 0 && nbones > 0 && nbones <= 8 && ok_ptr(bones, nbones * 4);
    if (p->has_nrm) p->nrm = (float *)calloc(nv * 3, sizeof(float));
    if (p->has_uv) p->uv = (float *)calloc(nv * 2, sizeof(float));
    if (p->has_col) p->col = (float *)calloc(nv * 4, sizeof(float));
    if (p->skinned) { p->joints = (uint16_t *)calloc(nv * 4, 2); p->wts = (float *)calloc(nv * 4, sizeof(float)); }
    if (p->skinned && nbones > 4) { p->joints2 = (uint16_t *)calloc(nv * 4, 2); p->wts2 = (float *)calloc(nv * 4, sizeof(float)); }
    int palette_node[8];
    for (uint32_t b = 0; p->skinned && b < nbones; b++) {
        const int m = (int)psp_read32(bones + b * 4);
        palette_node[b] = -1;
        for (int n = 0; n < nnode; n++) if (nodes[n].imatrix == m) { palette_node[b] = n; break; }
        if (palette_node[b] < 0) {
            fprintf(stderr, "models: vertex list 0x%08X: bone slot %u (matrix %d) has no node; bound to node 0\n", vl, b, m);
            palette_node[b] = 0;
        }
    }
    const float ps = (L.pos == 3 || scale == 0.0f) ? 1.0f : scale;
    for (uint32_t i = 0; i < nv; i++) {
        const uint32_t v = data + i * (uint32_t)L.size;
        for (int k = 0; k < 3; k++) p->pos[i * 3 + k] = comp(v + L.opos + (uint32_t)(k * csize(L.pos)), L.pos, 1) * ps;
        if (p->has_nrm) {
            float n[3], l = 0;
            for (int k = 0; k < 3; k++) { n[k] = comp(v + L.onrm + (uint32_t)(k * csize(L.nrm)), L.nrm, 1); l += n[k] * n[k]; }
            l = l > 0 ? 1.0f / sqrtf(l) : 0;
            for (int k = 0; k < 3; k++) p->nrm[i * 3 + k] = n[k] * l;
            if (l == 0) p->nrm[i * 3 + 1] = 1.0f;
        }
        if (p->has_uv)
            for (int k = 0; k < 2; k++) p->uv[i * 2 + k] = comp(v + L.otc + (uint32_t)(k * csize(L.tc)), L.tc, 0) * uvs[k] + uvs[2 + k];
        if (p->has_col) {
            float *c = p->col + i * 4;
            if (L.col == 7) { for (int k = 0; k < 4; k++) c[k] = psp_read8(v + L.ocol + (uint32_t)k) / 255.0f; }
            else { uint8_t o[4]; colour16(psp_read16(v + L.ocol), L.col == 4 ? 0 : L.col == 5 ? 1 : 2, o); for (int k = 0; k < 4; k++) c[k] = o[k] / 255.0f; }
        }
        if (p->skinned) {                     /* all the list's bones (up to 8), none dropped */
            const int nk = p->wts2 ? 8 : 4;
            float w[8] = { 0 }, s = 0;
            for (int k = 0; k < nk; k++) {
                w[k] = k < L.nw && k < (int)nbones ? comp(v + L.ow + (uint32_t)(k * csize(L.wt)), L.wt, 0) : 0.0f;
                s += w[k];
            }
            if (s > 0) for (int k = 0; k < nk; k++) w[k] /= s;
            else w[0] = 1.0f;
            for (int k = 0; k < nk; k++) {
                const uint16_t j = (uint16_t)(k < (int)nbones ? palette_node[k] : 0);
                if (k < 4) { p->wts[i * 4 + k] = w[k]; p->joints[i * 4 + k] = j; }
                else { p->wts2[i * 4 + k - 4] = w[k]; p->joints2[i * 4 + k - 4] = j; }
            }
        }
    }
    /* the strips -> triangles */
    uint32_t total = 0;
    p->idx = (uint32_t *)malloc(sizeof(uint32_t) * nv * 3);
    for (int s = 0; s < 64 && total < nv && ok_ptr(counts + (uint32_t)s * 4, 4); s++) {
        const uint32_t n = psp_read32(counts + (uint32_t)s * 4);
        if (!n || total + n > nv) break;
        for (uint32_t k = 2; k < n; k++) {
            const uint32_t a = total + k - 2, b = total + k - 1, c = total + k;
            if (a == b || b == c || a == c) continue;
            const float *A = p->pos + a * 3, *B = p->pos + b * 3, *C = p->pos + c * 3;
            if (!memcmp(A, B, 12) || !memcmp(B, C, 12) || !memcmp(A, C, 12)) continue;   /* joins */
            if (k & 1) { p->idx[p->ni++] = b; p->idx[p->ni++] = a; p->idx[p->ni++] = c; }
            else { p->idx[p->ni++] = a; p->idx[p->ni++] = b; p->idx[p->ni++] = c; }
        }
        total += n;
    }
    return p->ni ? 0 : -1;
}

static void minmax3(const float *v, int n, float *mn, float *mx) {
    for (int k = 0; k < 3; k++) { mn[k] = 1e30f; mx[k] = -1e30f; }
    for (int i = 0; i < n; i++) for (int k = 0; k < 3; k++) { if (v[i * 3 + k] < mn[k]) mn[k] = v[i * 3 + k]; if (v[i * 3 + k] > mx[k]) mx[k] = v[i * 3 + k]; }
}

/* Texture names of the model's list (NUTL). */
static int texture_names(uint32_t unt, char names[][48], int max) {
    for (uint32_t k = 0; k < 0x100 && psp_read32(unt) != 0x4C54554Eu; k += 4) unt += 4;   /* "NUTL" */
    if (psp_read32(unt) != 0x4C54554Eu) return 0;
    const uint32_t list = unt + psp_read32(unt + 8);
    const uint32_t n = psp_read32(list), e = psp_read32(list + 4);
    if (!ok_ptr(e, 4)) return 0;
    int c = 0;
    for (uint32_t i = 0; i < n && c < max; i++, c++) read_str(psp_read32(e + i * 0x14 + 4), names[c], 48);
    return c;
}

/* The names in model `r`'s texture list (its .unt, else its package's). */
static int model_textures(const rec *r, char names[][48], int max) {
    char stem[48];
    snprintf(stem, sizeof stem, "%s", r->name);
    char *dot = strrchr(stem, '.');
    if (dot) strcpy(dot, ".unt");
    const rec *t = find_rec(stem, TAG_UNT);
    if (!t)
        for (int i = g_nrec - 1; i >= 0 && !t; i--)
            if (g_rec[i].pkg == r->pkg && g_rec[i].tag == TAG_UNT && rec_data(&g_rec[i])) t = &g_rec[i];
    return t ? texture_names(rec_data(t), names, max) : 0;
}

/* The whole model -> GLB. 1 written, 0 nothing to write, -1 failed. */
static int export_model(const rec *r, uint32_t obj, const char *path) {
    if (!ok_ptr(obj, 0x48)) return 0;
    const int nmat = (int)psp_read32(obj + 0x10), nvl = (int)psp_read32(obj + 0x18), nnode = (int)psp_read32(obj + 0x28);
    const uint32_t mats = psp_read32(obj + 0x14), vls = psp_read32(obj + 0x1C), nodesp = psp_read32(obj + 0x30);
    const int nsub = (int)psp_read32(obj + 0x38);
    const uint32_t subs = psp_read32(obj + 0x3C);
    if (nmat < 0 || nmat > 4096 || nvl <= 0 || nvl > 8192 || nnode <= 0 || nnode > MAXN || nsub <= 0 || nsub > 16) return 0;
    if (!ok_ptr(nodesp, (uint32_t)nnode * 0x90) || !ok_ptr(vls, (uint32_t)nvl * 8) || !ok_ptr(subs, (uint32_t)nsub * 0x14)) return 0;

    /* nodes: bind matrices from the inverse ones */
    node *nodes = (node *)calloc((size_t)nnode, sizeof *nodes);
    for (int i = 0; i < nnode; i++) {
        const uint32_t a = nodesp + (uint32_t)i * 0x90;
        nodes[i].imatrix = (int16_t)psp_read16(a + 4);
        nodes[i].parent = (int16_t)psp_read16(a + 6);
        for (int k = 0; k < 16; k++) nodes[i].inv[k] = rf(a + 0x30 + (uint32_t)k * 4);
        if (mat_inv(nodes[i].inv, nodes[i].world) != 0) { memcpy(nodes[i].world, IDENT, sizeof IDENT); memcpy(nodes[i].inv, IDENT, sizeof IDENT); }
    }
    for (int i = 0; i < nnode; i++) {
        const int pa = nodes[i].parent;
        if (pa >= 0 && pa < nnode) mat_mul(nodes[pa].inv, nodes[i].world, nodes[i].local);
        else memcpy(nodes[i].local, nodes[i].world, sizeof IDENT);
    }

    /* textures */
    static char tnames[MAXTEX][48];
    const int ntex = model_textures(r, tnames, MAXTEX);

    gltf g = { 0 };
    buf meshes = { 0 }, mats_json = { 0 }, accs = { 0 }, images = { 0 }, texs = { 0 };
    int nmesh = 0, nmatj = 0, nimg = 0, skinned_any = 0;
    static int tex_image[MAXTEX];
    for (int i = 0; i < MAXTEX; i++) tex_image[i] = -2;
    static int matkey[1024];
    int nmatkey = 0;
    static float matcut[1024];
    int *mesh_node = (int *)malloc(sizeof(int) * 4096), *mesh_skin = (int *)malloc(sizeof(int) * 4096);

    for (int s = 0; s < nsub; s++) {
        const uint32_t so = subs + (uint32_t)s * 0x14;
        const int nms = (int)psp_read32(so + 4);
        const uint32_t msl = psp_read32(so + 8);
        if (nms <= 0 || nms > 4096 || !ok_ptr(msl, (uint32_t)nms * 0x24)) continue;
        for (int m = 0; m < nms && nmesh < 4096; m++) {
            const uint32_t ms = msl + (uint32_t)m * 0x24;
            const int inode = (int)psp_read32(ms + 16), imat = (int)psp_read32(ms + 24), ivl = (int)psp_read32(ms + 28);
            if (ivl < 0 || ivl >= nvl) continue;
            matinfo mi;
            material_of(imat >= 0 && imat < nmat ? psp_read32(mats + (uint32_t)imat * 8 + 4) : 0, &mi);
            int ti = mi.tex;
            /* the material's index is into the model's texture list (NUTL) itself; the
             * sub-object's list only names the textures it uses (NPC 038: [0 2 3 4]) */
            if (ti < 0 && ntex == 1) ti = 0;                         /* no index, one texture: that one */
            prim p;
            memset(&p, 0, sizeof p);
            if (decode_vtxlist(psp_read32(vls + (uint32_t)ivl * 8 + 4), nodes, nnode, mi.uvs, &p) != 0) { prim_free(&p); continue; }
            /* the texture as an image, once */
            int img = -1;
            if (ti >= 0 && ti < ntex) {
                if (tex_image[ti] == -2) {
                    tex_image[ti] = -1;
                    const uint32_t td = texture_data(tnames[ti]);
                    int w, h;
                    uint8_t *rgba = td ? decode_uvr(td, &w, &h) : NULL;
                    if (rgba) {
                        buf png = { 0 };
                        png_rgba(&png, rgba, w, h);
                        free(rgba);
                        balign(&g.bin, 4, 0);
                        const size_t at = g.bin.n;
                        bput(&g.bin, png.p, png.n);
                        bprintf(&g.json, "%s{\"buffer\":0,\"byteOffset\":%zu,\"byteLength\":%zu}", g.nview ? "," : "", at, png.n);
                        bprintf(&images, "%s{\"bufferView\":%d,\"mimeType\":\"image/png\",\"name\":\"%s\"}", nimg ? "," : "", g.nview++, tnames[ti]);
                        bprintf(&texs, "%s{\"source\":%d,\"sampler\":0}", nimg ? "," : "", nimg);
                        tex_image[ti] = nimg++;
                        free(png.p);
                    }
                }
                img = tex_image[ti];
            }
            /* one glTF material per game material (its index in extras: LOAD MODELS
             * maps a primitive back to it), named after its texture */
            const int key = imat;
            int matj = -1;
            for (int q = 0; q < nmatkey; q++) if (matkey[q] == key) matj = q;
            if (matj < 0 && nmatkey < 1024) {
                static const char *const MODE[3] = { "OPAQUE", "MASK", "BLEND" };
                if (img >= 0) {
                    bprintf(&mats_json, "%s{\"name\":\"%s\",\"pbrMetallicRoughness\":{\"baseColorTexture\":{\"index\":%d},\"metallicFactor\":0,\"roughnessFactor\":1},\"alphaMode\":\"%s\"",
                            nmatj ? "," : "", tnames[ti], img, MODE[mi.alpha]);
                    if (mi.alpha == 1) bprintf(&mats_json, ",\"alphaCutoff\":%.3f", (double)mi.cutoff);
                } else
                    bprintf(&mats_json, "%s{\"name\":\"untextured\",\"pbrMetallicRoughness\":{\"metallicFactor\":0,\"roughnessFactor\":1}", nmatj ? "," : "");
                bprintf(&mats_json, ",\"doubleSided\":true,\"extras\":{\"psp_material\":%d}}", imat);
                matkey[nmatkey] = key; matcut[nmatkey] = mi.cutoff;
                matj = nmatkey++;
                nmatj++;
            }
            if (matj < 0) matj = 0;

            /* the primitive's data */
            float mn[3], mx[3];
            minmax3(p.pos, p.nv, mn, mx);
            const int vpos = add_view(&g, p.pos, (size_t)p.nv * 12, 1);
            const int vnrm = p.has_nrm ? add_view(&g, p.nrm, (size_t)p.nv * 12, 1) : -1;
            const int vuv = p.has_uv ? add_view(&g, p.uv, (size_t)p.nv * 8, 1) : -1;
            const int vcol = p.has_col ? add_view(&g, p.col, (size_t)p.nv * 16, 1) : -1;
            const int vjn = p.skinned ? add_view(&g, p.joints, (size_t)p.nv * 8, 1) : -1;
            const int vwt = p.skinned ? add_view(&g, p.wts, (size_t)p.nv * 16, 1) : -1;
            const int vjn2 = p.skinned && p.joints2 ? add_view(&g, p.joints2, (size_t)p.nv * 8, 1) : -1;
            const int vwt2 = p.skinned && p.wts2 ? add_view(&g, p.wts2, (size_t)p.nv * 16, 1) : -1;
            const int vix = add_view(&g, p.idx, (size_t)p.ni * 4, 2);
            /* accessors: written into a separate list, numbered as the views (one each) */
            bprintf(&meshes, "%s{\"primitives\":[{\"attributes\":{\"POSITION\":%d", nmesh ? "," : "", vpos);
            if (vnrm >= 0) bprintf(&meshes, ",\"NORMAL\":%d", vnrm);
            if (vuv >= 0) bprintf(&meshes, ",\"TEXCOORD_0\":%d", vuv);
            if (vcol >= 0) bprintf(&meshes, ",\"COLOR_0\":%d", vcol);
            if (vjn >= 0) bprintf(&meshes, ",\"JOINTS_0\":%d,\"WEIGHTS_0\":%d", vjn, vwt);
            if (vjn2 >= 0) bprintf(&meshes, ",\"JOINTS_1\":%d,\"WEIGHTS_1\":%d", vjn2, vwt2);
            bprintf(&meshes, "},\"indices\":%d,\"material\":%d}]}", vix, matj);
            mesh_node[nmesh] = p.skinned ? -1 : (inode >= 0 && inode < nnode ? inode : 0);
            mesh_skin[nmesh] = p.skinned;
            skinned_any |= p.skinned;
            /* the accessors (in `accs`), one per view; the mesh above names views, mapped below */
            {
                char tmp[512];
                int n = 0;
                n += snprintf(tmp + n, sizeof tmp - (size_t)n, "{\"bufferView\":%d,\"componentType\":5126,\"count\":%d,\"type\":\"VEC3\",\"min\":[%g,%g,%g],\"max\":[%g,%g,%g]}",
                              vpos, p.nv, mn[0], mn[1], mn[2], mx[0], mx[1], mx[2]);
                bprintf(&accs, "%s%s", g.nacc ? "," : "", tmp);
                g.nacc++;
                if (vnrm >= 0) { bprintf(&accs, ",{\"bufferView\":%d,\"componentType\":5126,\"count\":%d,\"type\":\"VEC3\"}", vnrm, p.nv); g.nacc++; }
                if (vuv >= 0) { bprintf(&accs, ",{\"bufferView\":%d,\"componentType\":5126,\"count\":%d,\"type\":\"VEC2\"}", vuv, p.nv); g.nacc++; }
                if (vcol >= 0) { bprintf(&accs, ",{\"bufferView\":%d,\"componentType\":5126,\"count\":%d,\"type\":\"VEC4\"}", vcol, p.nv); g.nacc++; }
                if (vjn >= 0) {
                    bprintf(&accs, ",{\"bufferView\":%d,\"componentType\":5123,\"count\":%d,\"type\":\"VEC4\"}", vjn, p.nv);
                    bprintf(&accs, ",{\"bufferView\":%d,\"componentType\":5126,\"count\":%d,\"type\":\"VEC4\"}", vwt, p.nv);
                    g.nacc += 2;
                }
                if (vjn2 >= 0) {
                    bprintf(&accs, ",{\"bufferView\":%d,\"componentType\":5123,\"count\":%d,\"type\":\"VEC4\"}", vjn2, p.nv);
                    bprintf(&accs, ",{\"bufferView\":%d,\"componentType\":5126,\"count\":%d,\"type\":\"VEC4\"}", vwt2, p.nv);
                    g.nacc += 2;
                }
                bprintf(&accs, ",{\"bufferView\":%d,\"componentType\":5125,\"count\":%d,\"type\":\"SCALAR\"}", vix, p.ni);
                g.nacc++;
            }
            nmesh++;
            prim_free(&p);
        }
    }
    (void)mesh_skin;

    int rc = 0;
    if (!nmesh) { rc = 0; goto done; }
    {
        /* Accessor indices: the mesh JSON used view numbers; accessors were appended in the same
         * order as their views, skipping image views. Map view -> accessor. */
        int *v2a = (int *)malloc(sizeof(int) * (size_t)(g.nview + 1));
        for (int i = 0; i <= g.nview; i++) v2a[i] = -1;
        {   /* parse "bufferView":N from the accessor list, in order */
            int a = 0;
            const char *s = (const char *)accs.p;
            const char *end = s + accs.n;
            while (s && s < end) {
                const char *q = strstr(s, "\"bufferView\":");
                if (!q || q >= end) break;
                const int v = atoi(q + 13);
                if (v >= 0 && v <= g.nview) v2a[v] = a++;
                s = q + 13;
            }
        }
        /* rewrite the mesh JSON's numbers through v2a */
        buf m2 = { 0 };
        {
            const char *s = (const char *)meshes.p, *end = s + meshes.n;
            while (s < end) {
                const char *keys[] = { "\"POSITION\":", "\"NORMAL\":", "\"TEXCOORD_0\":", "\"COLOR_0\":", "\"JOINTS_0\":", "\"WEIGHTS_0\":",
                                       "\"JOINTS_1\":", "\"WEIGHTS_1\":", "\"indices\":" };
                int hit = -1;
                for (int k = 0; k < 9; k++) if (!strncmp(s, keys[k], strlen(keys[k]))) { hit = k; break; }
                if (hit >= 0) {
                    const size_t kl = strlen(keys[hit]);
                    bput(&m2, s, kl);
                    s += kl;
                    const int v = atoi(s);
                    while (s < end && *s >= '0' && *s <= '9') s++;
                    bprintf(&m2, "%d", v >= 0 && v <= g.nview ? v2a[v] : v);
                } else { bput(&m2, s, 1); s++; }
            }
        }
        /* inverse bind matrices (all nodes are joints) */
        int ibm_acc = -1;
        if (skinned_any) {
            float *ibm = (float *)malloc(sizeof(float) * 16 * (size_t)nnode);
            for (int i = 0; i < nnode; i++) memcpy(ibm + i * 16, nodes[i].inv, 64);
            const int v = add_view(&g, ibm, (size_t)nnode * 64, 0);
            bprintf(&accs, ",{\"bufferView\":%d,\"componentType\":5126,\"count\":%d,\"type\":\"MAT4\"}", v, nnode);
            ibm_acc = g.nacc++;
            free(ibm);
        }
        /* the document */
        buf j = { 0 };
        bprintf(&j, "{\"asset\":{\"version\":\"2.0\",\"generator\":\"psp2i recomp model extraction\"},\"scene\":0,");
        /* nodes: the skeleton, then one node per mesh */
        bprintf(&j, "\"nodes\":[");
        for (int i = 0; i < nnode; i++) {
            bprintf(&j, "%s{\"name\":\"node%d\",\"matrix\":[", i ? "," : "", i);
            for (int k = 0; k < 16; k++) bprintf(&j, "%s%g", k ? "," : "", (double)nodes[i].local[k]);
            bprintf(&j, "]");
            int nch = 0;
            for (int c = 0; c < nnode; c++)
                if (nodes[c].parent == i) bprintf(&j, "%s%d", nch++ ? "," : ",\"children\":[", c);
            for (int m = 0; m < nmesh; m++)
                if (mesh_node[m] == i) bprintf(&j, "%s%d", nch++ ? "," : ",\"children\":[", nnode + m);
            if (nch) bprintf(&j, "]");
            bprintf(&j, "}");
        }
        for (int m = 0; m < nmesh; m++)
            bprintf(&j, ",{\"name\":\"mesh%d\",\"mesh\":%d%s}", m, m, mesh_node[m] < 0 ? ",\"skin\":0" : "");
        bprintf(&j, "],\"scenes\":[{\"nodes\":[");
        int first = 1;
        for (int i = 0; i < nnode; i++) if (nodes[i].parent < 0 || nodes[i].parent >= nnode) { bprintf(&j, "%s%d", first ? "" : ",", i); first = 0; }
        for (int m = 0; m < nmesh; m++) if (mesh_node[m] < 0) { bprintf(&j, "%s%d", first ? "" : ",", nnode + m); first = 0; }
        bprintf(&j, "]}],\"meshes\":[");
        bput(&j, m2.p, m2.n);
        bprintf(&j, "],\"materials\":[");
        bput(&j, mats_json.p, mats_json.n);
        bprintf(&j, "]");
        if (nimg) {
            bprintf(&j, ",\"images\":[");
            bput(&j, images.p, images.n);
            bprintf(&j, "],\"textures\":[");
            bput(&j, texs.p, texs.n);
            bprintf(&j, "],\"samplers\":[{\"magFilter\":9729,\"minFilter\":9729}]");
        }
        if (skinned_any) {
            bprintf(&j, ",\"skins\":[{\"inverseBindMatrices\":%d,\"joints\":[", ibm_acc);
            for (int i = 0; i < nnode; i++) bprintf(&j, "%s%d", i ? "," : "", i);
            bprintf(&j, "]}]");
        }
        balign(&g.bin, 4, 0);
        bprintf(&j, ",\"accessors\":[");
        bput(&j, accs.p, accs.n);
        bprintf(&j, "],\"bufferViews\":[");
        bput(&j, g.json.p, g.json.n);
        bprintf(&j, "],\"buffers\":[{\"byteLength\":%zu}]}", g.bin.n);
        balign(&j, 4, ' ');
        free(m2.p);
        free(v2a);
        /* the file */
        FILE *f = fopen(path, "wb");
        if (!f) { free(j.p); rc = -1; goto done; }
        const uint32_t total = (uint32_t)(12 + 8 + j.n + 8 + g.bin.n);
        const uint32_t hdr[3] = { 0x46546C67u, 2, total }, jh[2] = { (uint32_t)j.n, 0x4E4F534Au }, bh[2] = { (uint32_t)g.bin.n, 0x004E4942u };
        fwrite(hdr, 4, 3, f); fwrite(jh, 4, 2, f); fwrite(j.p, 1, j.n, f); fwrite(bh, 4, 2, f); fwrite(g.bin.p, 1, g.bin.n, f);
        rc = ferror(f) ? -1 : 1;
        fclose(f);
        free(j.p);
    }
done:
    free(g.json.p); free(g.bin.p); free(meshes.p); free(mats_json.p); free(accs.p); free(images.p); free(texs.p);
    free(mesh_node); free(mesh_skin); free(nodes);
    return rc;
}

/* ---- the menu action ------------------------------------------------------------ */

int modelx_extract(const char *base_dir, char *summary, size_t cap) {
    char dir[700];
    snprintf(dir, sizeof dir, "%s/Data", base_dir);
    mkdir_one(dir);
    int written = 0, skipped = 0, failed = 0, seen = 0;
    index_textures();
    for (int i = 0; i < g_nrec; i++) {
        const rec *r = &g_rec[i];
        if (r->tag != TAG_UNJ || !rec_data(r)) continue;
        int dup = 0;                                  /* the same name loaded twice: once */
        for (int k = i + 1; k < g_nrec && !dup; k++) dup = g_rec[k].tag == TAG_UNJ && !strcmp(g_rec[k].name, r->name) && rec_data(&g_rec[k]);
        if (dup) continue;
        seen++;
        char stem[48];
        snprintf(stem, sizeof stem, "%s", r->name);
        char *dot = strrchr(stem, '.');
        if (dot) *dot = 0;
        const char *grp = group_of(stem);
        char path[800];
        snprintf(path, sizeof path, "%s/%s", dir, grp);
        mkdir_one(path);
        snprintf(path, sizeof path, "%s/%s/%s.glb", dir, grp, stem);
        if (file_exists(path)) { skipped++; continue; }
        const int rc = export_model(r, psp_read32(r->res + 0x10), path);
        if (rc > 0) written++;
        else if (rc < 0) failed++;
        else fprintf(stderr, "models: %s: no geometry read\n", r->name);
    }
    snprintf(summary, cap, "%d NEW, %d KEPT", written, skipped);
    fprintf(stderr, "models: %d loaded, %d written, %d already there, %d failed -> %s\n", seen, written, skipped, failed, dir);
    return written;
}

/* ---- LOAD MODELS: a model from Data/ in place of the game's ------------------------------
 *
 * When a model finishes loading (the model resource's setup, 0x08D59624, has
 * set resource+0x10 to its object) and Data/<group>/<name>.glb exists, a new
 * object is built from it in the host's RAM (above 0x0A000000: the game's
 * heap is untouched) and put in the resource's place. It keeps the game's
 * nodes (the skeleton the motions drive) and material blocks (the draw state);
 * the GLB gives the geometry:
 *
 *   - a glTF node named "nodeN" is the game's node N (as extraction names them);
 *     a rigid mesh belongs to the node it hangs under, a skinned one is in the
 *     bind space of the skin, whose joints name nodes;
 *   - a primitive's material names its game material in extras.psp_material
 *     (else material 0);
 *   - skinned triangles are split into vertex lists of at most 4 bones, as the
 *     game's own (the bone table holds matrix-palette indices);
 *   - vertices are written as floats (weights, UV, colour 8888, normal,
 *     position) in one triangle strip per list, UVs undoing the material's
 *     scale and offset (the GE applies them again).
 *
 * Images named after one of the model's textures replace that texture where
 * the renderer samples it (modelx_texture), at any size. */

#include "glbread.h"

static int g_load_on;
static char g_data_dir[700];
static struct { uint32_t mine, orig; } g_swap[512];  /* loaded models: ours, the game's (dev A/B) */
static int g_nswap;
static uint32_t g_pool = PSP_HOST_RAM_BASE;
static uint64_t g_loaded, g_load_failed;

static void read_ahead(const char *sub);
void modelx_set_load(int on) {
    if (on && !g_load_on) read_ahead("Data");
    g_load_on = on;
}

static uint32_t pool_alloc(uint32_t n) {
    n = (n + 15u) & ~15u;
    if (g_pool + n > PSP_RAM_BASE + PSP_RAM_SIZE) return 0;
    const uint32_t a = g_pool;
    g_pool += n;
    memset(psp_mem_ptr(a, n), 0, n);
    return a;
}

/* Texture replacements: original pixel address -> RGBA. `data` is the file it
 * was found at, `sig` a hash of its header and first pixels: checked every
 * vblank, as the game loads other textures where these were. `key` = the PNG's hash. */
typedef struct { char name[32]; uint32_t addr, at, data; unsigned key, sig; uint8_t *rgba; int w, h; int rev; } texrep;
static texrep *g_rep;
static int g_nrep, g_rep_pending;
static unsigned g_rep_gen;

/* The pixel data of a .uvr file: past GBIX, UVRT's header and its palette. */
static uint32_t uvr_pixels(uint32_t a) {
    for (int k = 0; k < 64 && psp_read32(a) != 0x54525655u; k += 4) a += 4;
    if (psp_read32(a) != 0x54525655u) return 0;
    const int f0 = psp_read8(a + 8), lo = psp_read8(a + 9) & 0x7F;
    const int ps = f0 == 3 ? 4 : 2, n = lo == 6 || lo == 8 ? 16 : lo == 10 || lo == 12 ? 256 : 0;
    return a + 16 + (uint32_t)(n * ps);
}

static unsigned fnv(const uint8_t *p, size_t n);
static unsigned tex_sig(uint32_t data, uint32_t px) {
    const uint8_t *h = (const uint8_t *)psp_mem_ptr(data, 32), *q = (const uint8_t *)psp_mem_ptr(px, 256);
    return h && q ? fnv(h, 32) * 31u + fnv(q, 256) : 0;
}

/* Content packs (modelx_pack, for plugins): while one is on, a model in its
 * folder takes precedence over the game's, even with LOAD MODELS off; the
 * textures pack models bring (rev) are dropped again when a pack goes off. */
#define MAX_PACKS 8
static char g_pack[MAX_PACKS][256];            /* the packs on, folders under the game folder; first wins */
static int g_npack, g_queue_rev;
static uint32_t g_rev_obj[16];                 /* the objects pack models became */
static int g_nrev_obj;

static void rep_add(const char *name, unsigned key, uint8_t *rgba, int w, int h, int rev) {
    for (int i = 0; i < g_nrep; i++)
        if (!strcmp(g_rep[i].name, name)) {
            free(g_rep[i].rgba);
            g_rep[i].rgba = rgba; g_rep[i].w = w; g_rep[i].h = h; g_rep[i].key = key; g_rep[i].rev = rev;
            g_rep[i].addr = g_rep[i].at = g_rep[i].data = 0;
            g_rep_pending = g_scan_due = 1; g_rep_gen++;
            return;
        }
    texrep *p = (texrep *)realloc(g_rep, sizeof *p * (size_t)(g_nrep + 1));
    if (!p) { free(rgba); return; }
    g_rep = p;
    memset(&g_rep[g_nrep], 0, sizeof g_rep[g_nrep]);
    snprintf(g_rep[g_nrep].name, sizeof g_rep[g_nrep].name, "%s", name);
    g_rep[g_nrep].rgba = rgba; g_rep[g_nrep].w = w; g_rep[g_nrep].h = h; g_rep[g_nrep].key = key;
    g_rep[g_nrep].rev = rev;
    g_nrep++;
    g_rep_pending = g_scan_due = 1;
}

/* Where the replaced textures are now (the texture registry). */
static void rep_resolve(void) {
    const double t0 = now_ms();
    int left = 0;
    for (int i = 0; i < g_nrep; i++) {
        const texent *e = texture_entry(g_rep[i].name);
        const uint32_t px = e ? uvr_pixels(e->data) : 0;
        if (px != g_rep[i].addr) {
            static int verbose = -1;
            if (verbose < 0) verbose = getenv("PSP2I_MODELX_VERBOSE") != NULL;
            if (verbose) fprintf(stderr, "models: texture %s now at %08X\n", g_rep[i].name, px);
            g_rep[i].addr = px; g_rep_gen++;
        }
        g_rep[i].at = e ? e->at : 0;
        g_rep[i].data = e ? e->data : 0;
        g_rep[i].sig = px ? tex_sig(e->data, px) : 0;
        if (!px) left++;
    }
    g_rep_pending = left > 0;
    (void)t0;
}

/* A replacement whose texture is no longer where it was: unknown again. */
static void rep_check(void) {
    for (int i = 0; i < g_nrep; i++) {
        if (!g_rep[i].addr) continue;
        if (tex_sig(g_rep[i].data, g_rep[i].addr) == g_rep[i].sig) continue;   /* the same texture still there */
        g_rep[i].addr = 0;
        g_rep_gen++;
        g_rep_pending = g_scan_due = 1;
    }
}

/* ---- GLB images, decoded off the game thread -------------------------------- */

typedef struct { char name[32]; unsigned key; uint8_t *png; size_t n; uint8_t *rgba; int w, h, done, rev; } imgjob;
static imgjob *g_job;
static int g_njob, g_capjob, g_worker;
static int g_scan_req, g_scan_ready, g_scan_n;       /* a texture scan asked for / finished, under the lock */
static texent *g_scan_out;

/* GLBs read and parsed ahead by the worker (all of Data/ when LOAD MODELS is on),
 * so a model loads without waiting for its file. Kept while unchanged. */
typedef struct { char path[600]; long long stamp; glb g; } glbent;
static glbent *g_glbs;
static int g_nglb, g_capglb;
static char (*g_ahead)[600];                         /* paths still to read ahead */
static int g_nahead;
#ifdef _WIN32
static CRITICAL_SECTION g_jl;
static CONDITION_VARIABLE g_jc;
#define JLOCK()   EnterCriticalSection(&g_jl)
#define JUNLOCK() LeaveCriticalSection(&g_jl)
#define JWAIT()   SleepConditionVariableCS(&g_jc, &g_jl, INFINITE)
#define JWAKE()   WakeConditionVariable(&g_jc)
#else
static pthread_mutex_t g_jl = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_jc = PTHREAD_COND_INITIALIZER;
#define JLOCK()   pthread_mutex_lock(&g_jl)
#define JUNLOCK() pthread_mutex_unlock(&g_jl)
#define JWAIT()   pthread_cond_wait(&g_jc, &g_jl)
#define JWAKE()   pthread_cond_signal(&g_jc)
#endif

/* Under the lock: `g` kept for `path`; 0 when there's no room (then not kept). */
static int glb_keep(const char *path, long long stamp, const glb *g) {
    if (g_nglb == g_capglb) {
        const int cap = g_capglb ? g_capglb * 2 : 64;
        glbent *p = (glbent *)realloc(g_glbs, sizeof *p * (size_t)cap);
        if (!p) return 0;
        g_glbs = p; g_capglb = cap;
    }
    glbent *e = &g_glbs[g_nglb++];
    snprintf(e->path, sizeof e->path, "%s", path);
    e->stamp = stamp;
    e->g = *g;
    return 1;
}

static void decode_jobs(void) {
    JLOCK();
    for (;;) {
        if (g_scan_req) {
            g_scan_req = 0;
            JUNLOCK();
            texent *t;
            const int n = scan_textures(&t);
            JLOCK();
            free(g_scan_out);
            g_scan_out = t; g_scan_n = n; g_scan_ready = 1;
            continue;
        }
        int i = 0;
        while (i < g_njob && (g_job[i].done || !g_job[i].png)) i++;
        if (i == g_njob && g_nahead) {                                /* idle: read a GLB ahead */
            char path[600];
            memcpy(path, g_ahead[--g_nahead], sizeof path);
            int have = 0;
            for (int k = 0; k < g_nglb; k++) have |= !strcmp(g_glbs[k].path, path);
            if (have) continue;
            JUNLOCK();
            const long long st = file_stamp(path);
            glb g;
            const int ok = st && glb_load(path, &g) == 0;
            JLOCK();
            have = 0;
            for (int k = 0; k < g_nglb; k++) have |= !strcmp(g_glbs[k].path, path);
            if (ok && !have && glb_keep(path, st, &g)) continue;
            if (ok) glb_free(&g);
            continue;
        }
        if (i == g_njob) { JWAIT(); continue; }
        uint8_t *png = g_job[i].png;
        const size_t n = g_job[i].n;
        const unsigned key = g_job[i].key;
        g_job[i].png = NULL;                                          /* taken */
        JUNLOCK();
        int w = 0, h = 0;
        uint8_t *rgba = png_decode(png, n, &w, &h);
        free(png);
        JLOCK();
        for (int k = 0; k < g_njob; k++)                              /* the array may have moved */
            if (!g_job[k].done && !g_job[k].png && g_job[k].key == key && !g_job[k].rgba) {
                g_job[k].rgba = rgba; g_job[k].w = w; g_job[k].h = h; g_job[k].done = 1;
                rgba = NULL;
                break;
            }
        free(rgba);
    }
}
#ifdef _WIN32
static DWORD WINAPI worker_main(LPVOID a) { (void)a; decode_jobs(); return 0; }
#else
static void *worker_main(void *a) { (void)a; decode_jobs(); return NULL; }
#endif

static unsigned fnv(const uint8_t *p, size_t n) {
    unsigned h = 2166136261u;
    for (size_t i = 0; i < n; i++) h = (h ^ p[i]) * 16777619u;
    return h ? h : 1;
}

static void start_worker(void) {
    if (g_worker) return;
#ifdef _WIN32
    InitializeCriticalSection(&g_jl);
    InitializeConditionVariable(&g_jc);
    HANDLE t = CreateThread(NULL, 0, worker_main, NULL, 0, NULL);
    if (t) CloseHandle(t);
#else
    pthread_t t;
    if (pthread_create(&t, NULL, worker_main, NULL) == 0) pthread_detach(t);
#endif
    g_worker = 1;
}

/* The GLB at `path`, read ahead or now (and kept); 0 ok. Not to be freed. */
static int glb_get(const char *path, glb *out) {
    const long long st = file_stamp(path);
    if (!st) return -1;
    start_worker();
    JLOCK();
    for (int k = 0; k < g_nglb; k++)
        if (!strcmp(g_glbs[k].path, path)) {
            if (g_glbs[k].stamp == st) { *out = g_glbs[k].g; JUNLOCK(); return 0; }
            glb_free(&g_glbs[k].g);                                   /* changed: read again */
            g_glbs[k] = g_glbs[--g_nglb];
            break;
        }
    JUNLOCK();
    glb g;
    if (glb_load(path, &g) != 0) return -1;
    JLOCK();
    int have = 0;
    for (int k = 0; k < g_nglb && !have; k++)
        if (!strcmp(g_glbs[k].path, path)) {                          /* the worker read it meanwhile */
            glb_free(&g_glbs[k].g);
            g_glbs[k].g = g; g_glbs[k].stamp = st;
            have = 1;
        }
    if (!have && !glb_keep(path, st, &g)) { JUNLOCK(); glb_free(&g); return -1; }
    *out = g;
    JUNLOCK();
    return 0;
}

/* Every <sub>/<group>/*.glb to be read ahead (added to what is queued). */
static void read_ahead(const char *sub) {
    if (!g_data_dir[0]) return;
    char dir[700];
    snprintf(dir, sizeof dir, "%s/%s", g_data_dir, sub);
    char (*list)[600] = NULL;
    int n = 0, cap = 0;
#ifdef _WIN32
    char pat[760];
    snprintf(pat, sizeof pat, "%s/*", dir);
    WIN32_FIND_DATAA gd;
    HANDLE hg = FindFirstFileA(pat, &gd);
    if (hg == INVALID_HANDLE_VALUE) return;
    do {
        if (!(gd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || gd.cFileName[0] == '.') continue;
        snprintf(pat, sizeof pat, "%s/%s/*.glb", dir, gd.cFileName);
        WIN32_FIND_DATAA fd;
        HANDLE hf = FindFirstFileA(pat, &fd);
        if (hf == INVALID_HANDLE_VALUE) continue;
        do {
            if (n == cap) { cap = cap ? cap * 2 : 128; void *q = realloc(list, sizeof *list * (size_t)cap); if (!q) break; list = (char (*)[600])q; }
            snprintf(list[n++], 600, "%s/%s/%s", dir, gd.cFileName, fd.cFileName);
        } while (FindNextFileA(hf, &fd));
        FindClose(hf);
    } while (FindNextFileA(hg, &gd));
    FindClose(hg);
#else
    DIR *dg = opendir(dir);
    if (!dg) return;
    struct dirent *ge;
    while ((ge = readdir(dg)) != NULL) {
        if (ge->d_name[0] == '.') continue;
        char sub[760];
        snprintf(sub, sizeof sub, "%s/%s", dir, ge->d_name);
        DIR *df = opendir(sub);
        if (!df) continue;
        struct dirent *fe;
        while ((fe = readdir(df)) != NULL) {
            const size_t l = strlen(fe->d_name);
            if (l < 5 || strcmp(fe->d_name + l - 4, ".glb")) continue;
            if (n == cap) { cap = cap ? cap * 2 : 128; void *q = realloc(list, sizeof *list * (size_t)cap); if (!q) break; list = (char (*)[600])q; }
            snprintf(list[n++], 600, "%s/%s", sub, fe->d_name);
        }
        closedir(df);
    }
    closedir(dg);
#endif
    if (!n) { free(list); return; }
    start_worker();
    JLOCK();
    char (*all)[600] = (char (*)[600])realloc(g_ahead, sizeof *all * (size_t)(g_nahead + n));
    if (all) {
        memcpy(all + g_nahead, list, sizeof *list * (size_t)n);
        g_ahead = all; g_nahead += n;
    }
    free(list);
    JWAKE();
    JUNLOCK();
}

/* Texture `name` replaced by PNG `png`: decoded on the worker, unless it already is. */
static void queue_image(const char *name, const uint8_t *png, size_t n) {
    if (!png || !n) return;
    const unsigned key = fnv(png, n);
    for (int i = 0; i < g_nrep; i++)
        if (!strcmp(g_rep[i].name, name) && g_rep[i].key == key && g_rep[i].rev == !!g_queue_rev) return;
    start_worker();
    JLOCK();
    int dup = 0;
    for (int i = 0; i < g_njob; i++) dup |= !strcmp(g_job[i].name, name) && g_job[i].key == key;
    if (!dup && g_njob == g_capjob) {
        const int cap = g_capjob ? g_capjob * 2 : 64;
        imgjob *p = (imgjob *)realloc(g_job, sizeof *p * (size_t)cap);
        if (p) { g_job = p; g_capjob = cap; } else dup = 1;
    }
    uint8_t *copy = dup ? NULL : (uint8_t *)malloc(n);
    if (copy) {
        memcpy(copy, png, n);
        imgjob *j = &g_job[g_njob++];
        memset(j, 0, sizeof *j);
        snprintf(j->name, sizeof j->name, "%s", name);
        j->key = key; j->png = copy; j->n = n; j->rev = !!g_queue_rev;
        JWAKE();
    }
    JUNLOCK();
}

/* Decoded images become replacements, in the order they were queued. */
static void take_images(void) {
    if (!g_worker) return;
    JLOCK();
    int k = 0;
    while (k < g_njob && g_job[k].done) {
        if (g_job[k].rgba && (!g_job[k].rev || g_npack)) rep_add(g_job[k].name, g_job[k].key, g_job[k].rgba, g_job[k].w, g_job[k].h, g_job[k].rev);
        else free(g_job[k].rgba);                    /* its pack went off before it was decoded */
        k++;
    }
    if (k) { memmove(g_job, g_job + k, sizeof *g_job * (size_t)(g_njob - k)); g_njob -= k; }
    JUNLOCK();
}

const uint8_t *modelx_texture(uint32_t addr, int *w, int *h) {
    addr &= 0x0FFFFFFFu;
    for (int i = 0; i < g_nrep; i++)
        if (g_rep[i].addr && g_rep[i].addr == addr) { *w = g_rep[i].w; *h = g_rep[i].h; return g_rep[i].rgba; }
    return NULL;
}
unsigned modelx_texture_gen(void) { return g_rep_gen; }

/* Dev A/B (PSP2I_MODELX_FLIP_AT=v1,v2,...): at those vblanks the loaded models
 * switch between the rebuilt geometry and the game's own, in the object and in
 * every copy of its header the game made (instances), so one run can show the
 * same view both ways. */
static void flip_models(void) {
    static int showing_orig;
    const uint8_t *ram = (const uint8_t *)psp_mem_ptr(PSP_RAM_BASE, PSP_RAM_SIZE);
    int n = 0;
    for (int i = 0; i < g_nswap && ram; i++) {
        const uint32_t from = showing_orig ? g_swap[i].orig : g_swap[i].mine, to = showing_orig ? g_swap[i].mine : g_swap[i].orig;
        const uint32_t fv = psp_read32(from + 0x1C), fs = psp_read32(from + 0x3C);
        static const uint32_t F[] = { 0x18, 0x1C, 0x20, 0x24, 0x38, 0x3C };
        uint32_t want[6];
        for (int k = 0; k < 6; k++) want[k] = psp_read32(to + F[k]);
        for (uint32_t o = 0; o + 0x60 < PSP_RAM_SIZE; o += 4) {   /* headers showing `from`: the object and its instances */
            uint32_t a, b;
            memcpy(&a, ram + o + 0x1C, 4);
            if (a != fv) continue;
            memcpy(&b, ram + o + 0x3C, 4);
            if (b != fs) continue;
            for (int k = 0; k < 6; k++) psp_write32(PSP_RAM_BASE + o + F[k], want[k]);
            n++;
        }
    }
    showing_orig = !showing_orig;
    fprintf(stderr, "models: flip -> showing the %s models (%d headers)\n", showing_orig ? "game's own" : "loaded", n);
}

void modelx_vblank(void) {
    {
        static const char *flips = (const char *)1;
        static unsigned vb;
        if (flips == (const char *)1) flips = getenv("PSP2I_MODELX_FLIP_AT");
        vb++;
        for (const char *c = flips; c && *c; ) {
            if ((unsigned)strtoul(c, NULL, 10) == vb) flip_models();
            c = strchr(c, ',');
            if (c) c++;
        }
    }
    static unsigned n, last;
    n++;
    take_images();
    rep_check();
    if (g_npack && n % 600 == 0) {               /* (28ze) pack textures: decoded and placed? (every 10 s) */
        int nrev = 0, placed = 0, pending = 0;
        for (int i = 0; i < g_nrep; i++) if (g_rep[i].rev) { nrev++; placed += g_rep[i].addr != 0; }
        if (g_worker) {                          /* (the worker's lock exists once it started) */
            JLOCK();
            for (int i = 0; i < g_njob; i++) pending += g_job[i].rev;
            JUNLOCK();
        }
        if (nrev || pending)
            fprintf(stderr, "models: pack textures: %d decoded, %d placed on the game's, %d still decoding\n", nrev, placed, pending);
    }
    /* look for the textures (on the worker) when files have loaded, at most twice a second */
    if (!g_worker) return;
    JLOCK();
    if (g_scan_ready) {
        g_scan_ready = 0;
        free(g_tex);
        g_tex = g_scan_out; g_ntex = g_scan_n;
        g_scan_out = NULL;
        JUNLOCK();
        rep_resolve();
        JLOCK();
    }
    if (g_rep_pending && g_scan_due && n - last >= 30 && !g_scan_req) {
        g_scan_due = 0; last = n;
        g_scan_req = 1;
        JWAKE();
    }
    JUNLOCK();
}

/* glTF node -> its local matrix (column-major). */
static void node_matrix(const js *nd, float *m) {
    const js *mt = js_get(nd, "matrix");
    if (mt && mt->n == 16) { for (int k = 0; k < 16; k++) m[k] = (float)js_num(js_at(mt, k), 0); return; }
    const js *t = js_get(nd, "translation"), *r = js_get(nd, "rotation"), *s = js_get(nd, "scale");
    const double x = js_num(js_at(r, 0), 0), y = js_num(js_at(r, 1), 0), z = js_num(js_at(r, 2), 0), w = r ? js_num(js_at(r, 3), 1) : 1;
    const double sx = s ? js_num(js_at(s, 0), 1) : 1, sy = s ? js_num(js_at(s, 1), 1) : 1, sz = s ? js_num(js_at(s, 2), 1) : 1;
    const double R[9] = { 1 - 2 * (y * y + z * z), 2 * (x * y + z * w), 2 * (x * z - y * w),
                          2 * (x * y - z * w), 1 - 2 * (x * x + z * z), 2 * (y * z + x * w),
                          2 * (x * z + y * w), 2 * (y * z - x * w), 1 - 2 * (x * x + y * y) };
    for (int c = 0; c < 3; c++) {
        const double sc = c == 0 ? sx : c == 1 ? sy : sz;
        for (int rr = 0; rr < 3; rr++) m[c * 4 + rr] = (float)(R[c * 3 + rr] * sc);
        m[c * 4 + 3] = 0;
    }
    m[12] = (float)js_num(js_at(t, 0), 0); m[13] = (float)js_num(js_at(t, 1), 0); m[14] = (float)js_num(js_at(t, 2), 0); m[15] = 1;
}

/* One vertex list to write. A vertex is NLV floats: up to 8 bone weights (the
 * GE's limit; the game's own lists use up to 8, and a list split at 4 lost the
 * game's list layout -- decals drawn with another list's bones), then u v,
 * r g b a, the normal and the position. */
#define NLV  20
#define NL_W   0
#define NL_UV  8
#define NL_COL 10
#define NL_NRM 14
#define NL_POS 17
#define NL_BONES 8
typedef struct {
    float *v;                 /* NLV floats per vertex (above) */
    int nv, cap;
    uint32_t *strip;          /* vertex numbers in strip order */
    int ns, scap;
    int bones[NL_BONES], nb;  /* palette indices */
    uint32_t *tri;            /* triangles (3 vertex numbers each), made into the strip at the end */
    int nt, tcap;
    int material, node, skinned, has_col, has_nrm;
    int mesh;                 /* the glTF mesh it came from */
    int see_through;          /* a blended glTF material (glass, glow, light beams): no collision */
    int gmat;                 /* its glTF material (-1: none) */
} newlist;

static int nl_vertex(newlist *l, const float *f) {
    if (l->nv == l->cap) { l->cap = l->cap ? l->cap * 2 : 256; l->v = (float *)realloc(l->v, sizeof(float) * NLV * (size_t)l->cap); }
    memcpy(l->v + NLV * l->nv, f, sizeof(float) * NLV);
    return l->nv++;
}
static void nl_strip(newlist *l, uint32_t a) {
    if (l->ns == l->scap) { l->scap = l->scap ? l->scap * 2 : 512; l->strip = (uint32_t *)realloc(l->strip, sizeof(uint32_t) * (size_t)l->scap); }
    l->strip[l->ns++] = a;
}
/* Triangle (a, b, c) onto the strip, joined to the last one by degenerate triangles. */
static void nl_triangle(newlist *l, uint32_t a, uint32_t b, uint32_t c) {
    if (l->nt == l->tcap) { l->tcap = l->tcap ? l->tcap * 2 : 256; l->tri = (uint32_t *)realloc(l->tri, sizeof(uint32_t) * 3 * (size_t)l->tcap); }
    l->tri[3 * l->nt] = a; l->tri[3 * l->nt + 1] = b; l->tri[3 * l->nt + 2] = c;
    l->nt++;
}

/* The vertex that adds triangle t to a strip ending (x, y) with n entries, or -1:
 * the triangle at n-2 is (x, y, new), reversed when n-2 is odd. */
static int strip_next(uint32_t x, uint32_t y, int n, const uint32_t *t) {
    const uint32_t p0 = (n & 1) ? y : x, p1 = (n & 1) ? x : y;
    for (int r = 0; r < 3; r++)
        if (t[r] == p0 && t[(r + 1) % 3] == p1) return (int)t[(r + 2) % 3];
    return -1;
}

/* Triangles by shared edge (nl_build): each edge (vertex pair) to up to four
 * of the list's triangles. */
static long g_nl_runs;                         /* strip runs made (pieces), for the log */
typedef struct { uint64_t key; int tri[4]; int n; } nl_edge;
static uint64_t nl_ekey(uint32_t a, uint32_t b) { return a < b ? (uint64_t)a << 32 | b : (uint64_t)b << 32 | a; }
static nl_edge *nl_edge_at(nl_edge *tab, uint32_t mask, uint64_t key, int add) {
    for (uint32_t h = (uint32_t)((key * 0x9E3779B97F4A7C15ull) >> 40) & mask;; h = (h + 1) & mask) {
        if (tab[h].n && tab[h].key == key) return &tab[h];
        if (!tab[h].n) {
            if (!add) return NULL;
            tab[h].key = key;
            return &tab[h];
        }
    }
}

/* The list's triangles as one strip: each continues it when it can (one vertex,
 * or two to turn the winding), else a new run joined by degenerate triangles,
 * started on the turn that lets a neighbour continue it. The next triangle is
 * one sharing the strip's last edge when one fits, so runs follow the surface
 * instead of the file's order: far fewer runs (pieces), which the map builder
 * (0x08A83060) keeps in a tree with 16-bit links -- Feldspar's ~49000 pieces
 * in file order were more than it can address. */
static void nl_build(newlist *l) {
    const int nt = l->nt;
    if (nt <= 0) return;
    uint32_t cap = 16;
    while (cap < (uint32_t)nt * 6u) cap <<= 1;
    nl_edge *tab = (nl_edge *)calloc(cap, sizeof *tab);
    char *used = (char *)calloc((size_t)nt, 1);
    if (!tab || !used) { free(tab); free(used); tab = NULL; used = NULL; }
    for (int i = 0; tab && i < nt; i++)
        for (int k = 0; k < 3; k++) {
            const uint32_t *t = l->tri + 3 * i;
            nl_edge *e = nl_edge_at(tab, cap - 1, nl_ekey(t[k], t[(k + 1) % 3]), 1);
            if (e->n < 4) e->tri[e->n++] = i;
            else if (e->n == 4) e->n = 4;               /* more than four on one edge: the rest by order */
        }
    int next_free = 0, last = -1;
    for (int done = 0; done < nt; done++) {
        int i = -1;
        if (tab && l->ns >= 2) {                        /* a neighbour across the strip's last edge that fits */
            const uint32_t x = l->strip[l->ns - 2], y = l->strip[l->ns - 1];
            const nl_edge *e = nl_edge_at(tab, cap - 1, nl_ekey(x, y), 0);
            for (int pass = 0; e && pass < 2 && i < 0; pass++)
                for (int k = 0; k < e->n && i < 0; k++) {
                    const int c = e->tri[k];
                    if (used[c]) continue;
                    const uint32_t *t = l->tri + 3 * c;
                    if (pass == 0 ? strip_next(x, y, l->ns, t) >= 0 : strip_next(y, x, l->ns + 1, t) >= 0) i = c;
                }
        }
        if (i < 0) {                                    /* none fits: the next in the file's order (it is local) */
            if (used && last + 1 < nt && !used[last + 1]) i = last + 1;
            else if (used) { while (next_free < nt && used[next_free]) next_free++; i = next_free; }
            else i = done;
        }
        last = i;
        if (used) used[i] = 1;
        const uint32_t *t = l->tri + 3 * i;
        if (l->ns >= 2) {
            const uint32_t x = l->strip[l->ns - 2], y = l->strip[l->ns - 1];
            const int v = strip_next(x, y, l->ns, t);
            if (v >= 0) { nl_strip(l, (uint32_t)v); continue; }
            const int w = strip_next(y, x, l->ns + 1, t);             /* (x y x): the winding turned */
            if (w >= 0) { nl_strip(l, x); nl_strip(l, (uint32_t)w); continue; }
            int ok = 0;                                               /* (x y z) with no area: z a copy of x or y */
            for (int k = 0; k < 3 && !ok; k++) {
                const uint32_t z = t[k];
                if (z == y) continue;
                /* a copy in position and bone weights: otherwise the two part as the
                 * model animates and the triangle shows (a spike on NPC 914) */
                const float *Z = l->v + NLV * z;
                const size_t wsz = sizeof(float) * NL_BONES, psz = sizeof(float) * 3;
                const int same_x = !memcmp(Z + NL_POS, l->v + NLV * x + NL_POS, psz) && !memcmp(Z + NL_W, l->v + NLV * x + NL_W, wsz);
                const int same_y = !memcmp(Z + NL_POS, l->v + NLV * y + NL_POS, psz) && !memcmp(Z + NL_W, l->v + NLV * y + NL_W, wsz);
                if (!same_x && !same_y) continue;
                const int u = strip_next(y, z, l->ns + 1, t);
                if (u >= 0) { nl_strip(l, z); nl_strip(l, (uint32_t)u); ok = 1; }
            }
            if (ok) continue;
        }
        int rot = 0;                                                  /* the turn an unused neighbour follows */
        for (int r = 0; r < 3 && tab; r++) {
            const uint32_t q1 = t[(r + 1) % 3], q2 = t[(r + 2) % 3];
            const nl_edge *e = nl_edge_at(tab, cap - 1, nl_ekey(q1, q2), 0);
            int found = 0;
            for (int k = 0; e && k < e->n && !found; k++)
                found = !used[e->tri[k]] && strip_next(q1, q2, 3, l->tri + 3 * e->tri[k]) >= 0;
            if (found) { rot = r; break; }
        }
        if (!tab && i + 1 < nt)                                       /* (no table: the next in order) */
            for (int r = 0; r < 3; r++)
                if (strip_next(t[(r + 1) % 3], t[(r + 2) % 3], 3, l->tri + 3 * (i + 1)) >= 0) { rot = r; break; }
        const uint32_t a = t[rot], b = t[(rot + 1) % 3], c = t[(rot + 2) % 3];
        if (l->ns) {
            nl_strip(l, l->strip[l->ns - 1]);
            nl_strip(l, a);
            if (l->ns & 1) nl_strip(l, a);     /* keep the winding: triangles start on even positions */
        }
        nl_strip(l, a); nl_strip(l, b); nl_strip(l, c);
        g_nl_runs++;
    }
    free(tab);
    free(used);
}

/* A pack map's float positions (psp_gpu_pos_override_add): dropped when the next one imports. */
static float **g_fpos;
static int g_nfpos, g_capfpos;
static void fpos_clear(void) {
    psp_gpu_pos_override_clear();
    for (int i = 0; i < g_nfpos; i++) free(g_fpos[i]);
    g_nfpos = 0;
}

/* Write a list as a GE vertex list; its address, or 0. */
static uint32_t write_vtxlist(const newlist *l, uint32_t tmpl, float scale) {
    /* UVs as the template list has them (8 or 16-bit: x/128, x/32768) when they
     * fit there, so the list is laid out as the game's own; else float */
    const uint32_t ttc = tmpl ? psp_read32(tmpl + 4) & 3u : 2u;
    int uvf = ttc == 1 || ttc == 2 ? (int)ttc : 2;
    for (int pass = 0; pass < 2 && uvf != 3; pass++) {
        const float top = uvf == 1 ? 255.0f / 128.0f : 65535.0f / 32768.0f;
        int fits = 1;
        for (int i = 0; i < l->nv && fits; i++)
            for (int k = NL_UV; k < NL_UV + 2; k++) { const float u = l->v[NLV * i + k]; if (!(u >= 0.0f && u <= top)) fits = 0; }
        if (fits) break;
        uvf = uvf == 1 ? 2 : 3;                                    /* wider */
    }
    uint32_t vt = (uint32_t)uvf | 2u << 7;                        /* UV, 16-bit position */
    if (l->has_nrm) vt |= 1u << 5;                                /* 8-bit normal */
    /* colours in the template list's format (the game's own map lists: 4444),
     * else 8888 */
    const uint32_t tcol = tmpl ? (psp_read32(tmpl + 4) >> 2) & 7u : 0;
    const uint32_t cfmt = tcol >= 4 && tcol <= 7 ? tcol : 7u;
    if (l->has_col) vt |= cfmt << 2;
    /* Bones: the game sets a list's bone matrices up from its OWN list (its
     * table and count), whatever ours says -- in another order the weights moved
     * the wrong bones (a spike on NPC 914), and a slot past the game's count is
     * never set for this draw: the GE keeps the previous draw's matrix there
     * (the player's), and those vertices sat at a fixed spot under the player
     * (decals, 2026-11-26). So with the template's table: its table and count
     * are written, and each of our bones goes in the slot where the template has
     * it (onb = the template's count). slot[k]: where our bone k goes. */
    int slot[NL_BONES], order[NL_BONES], onb = l->nb;
    for (int k = 0; k < NL_BONES; k++) slot[k] = k;
    for (int k = 0; k < l->nb; k++) order[k] = l->bones[k];
    const int tnb = l->skinned && tmpl ? (int)psp_read32(tmpl + 0x1C) : 0;
    if (tnb > 0 && tnb <= NL_BONES && ok_ptr(psp_read32(tmpl + 0x18), (uint32_t)tnb * 4)) {
        int tb[NL_BONES], all = 1;
        for (int k = 0; k < tnb; k++) tb[k] = (int)psp_read32(psp_read32(tmpl + 0x18) + (uint32_t)k * 4);
        for (int k = 0; k < l->nb && all; k++) {
            int at = -1;
            for (int q = 0; q < tnb; q++) if (tb[q] == l->bones[k]) at = q;
            if (at < 0) all = 0; else slot[k] = at;
        }
        if (all) { onb = tnb; for (int k = 0; k < tnb; k++) order[k] = tb[k]; }
        else {
            for (int k = 0; k < NL_BONES; k++) slot[k] = k;
            fprintf(stderr, "models: a list's bones are not all in the game's list it replaces (%d vs %d): own order\n", l->nb, tnb);
        }
    }
    if (l->skinned) vt |= 1u << 9 | (uint32_t)(onb - 1) << 14;     /* 8-bit weights (128 = 1); unused slots 0 */
    vlayout L;
    layout_of(vt, &L);
    /* Room for two blocks: a two-pass material (an overlay, shine...) draws the
     * list a second time from right after its vertices, with the same count --
     * the game's lists carry that second block; without it the pass read zeroed
     * memory (triangles to one spot on screen, 26d log). It is a copy of the
     * first (the same geometry; the overlay takes the first block's UVs). */
    const uint32_t data = pool_alloc((uint32_t)(L.size * l->ns) * 2u);
    /* a pack map's positions also as floats (both blocks): the GPU path draws
     * those, so layers closer than the 16-bit step stay apart (paintings, trims) */
    float *fpos = g_queue_rev == 2 ? (float *)malloc(sizeof(float) * 6u * (size_t)l->ns) : NULL;
    const uint32_t vl = pool_alloc(0x30), counts = pool_alloc(4), bones = l->skinned ? pool_alloc(4 * NL_BONES) : 0;
    if (!data || !vl || !counts || (l->skinned && !bones)) return 0;
    /* positions are s16/32768 * scale, as the game's -- one scale for the whole
     * model (the caller's): the game clips a model's lists near the camera with
     * one matrix built for its scale (lists of another scale lost walls there) */
    int16_t prevp[3] = { 0, 0, 0 };                               /* the entry before's position (pack maps' joins) */
    for (int i = 0; i < l->ns; i++) {                             /* the strip's vertices, in order */
        const float *f = l->v + NLV * l->strip[i];
        const uint32_t v = data + (uint32_t)(i * L.size);
        if (l->skinned) {           /* rounded to sum to 127, as the game's: 0x80 reads as -1 (spikes) */
            int sum = 0, big = 0;
            uint8_t w8[NL_BONES];
            for (int k = 0; k < l->nb; k++) {
                const int q = (int)lrintf(f[NL_W + k] * 127.0f);
                w8[k] = (uint8_t)(q < 0 ? 0 : q > 127 ? 127 : q);
                sum += w8[k];
                if (f[NL_W + k] > f[NL_W + big]) big = k;
            }
            w8[big] = (uint8_t)(w8[big] + 127 - sum);
            for (int k = 0; k < l->nb; k++) psp_write8(v + (uint32_t)L.ow + (uint32_t)slot[k], w8[k]);
        }
        const float *uvp = f + NL_UV, *cp = f + NL_COL;
        if (uvf == 1) for (int k = 0; k < 2; k++) psp_write8(v + (uint32_t)L.otc + (uint32_t)k, (uint8_t)lrintf(uvp[k] * 128.0f));
        else if (uvf == 2) for (int k = 0; k < 2; k++) psp_write16(v + (uint32_t)L.otc + (uint32_t)k * 2, (uint16_t)lrintf(uvp[k] * 32768.0f));
        else { psp_write_f32(v + (uint32_t)L.otc, uvp[0]); psp_write_f32(v + (uint32_t)L.otc + 4, uvp[1]); }
        if (l->has_col) {
            int c8[4];
            for (int k = 0; k < 4; k++) c8[k] = cp[k] < 0 ? 0 : cp[k] > 1 ? 255 : (int)(cp[k] * 255.0f + 0.5f);
            if (cfmt == 7) for (int k = 0; k < 4; k++) psp_write8(v + (uint32_t)L.ocol + (uint32_t)k, (uint8_t)c8[k]);
            else {                                                    /* 4: 565, 5: 5551, 6: 4444 */
                uint16_t c;
                if (cfmt == 4) c = (uint16_t)((c8[0] * 31 + 127) / 255 | (c8[1] * 63 + 127) / 255 << 5 | (c8[2] * 31 + 127) / 255 << 11);
                else if (cfmt == 5) c = (uint16_t)((c8[0] * 31 + 127) / 255 | (c8[1] * 31 + 127) / 255 << 5 | (c8[2] * 31 + 127) / 255 << 10 | (c8[3] >= 128) << 15);
                else c = (uint16_t)((c8[0] * 15 + 127) / 255 | (c8[1] * 15 + 127) / 255 << 4 | (c8[2] * 15 + 127) / 255 << 8 | (c8[3] * 15 + 127) / 255 << 12);
                psp_write16(v + (uint32_t)L.ocol, c);
            }
        }
        for (int k = 0; k < 3 && l->has_nrm; k++) {
            const float q = f[NL_NRM + k] * 127.0f;
            psp_write8(v + (uint32_t)L.onrm + (uint32_t)k, (uint8_t)(int8_t)(q > 127 ? 127 : q < -127 ? -127 : lrintf(q)));
        }
        int16_t qp[3];
        for (int k = 0; k < 3; k++) {
            const float q = f[NL_POS + k] / scale * 32768.0f;
            qp[k] = (int16_t)(q > 32767 ? 32767 : q < -32768 ? -32768 : lrintf(q));
            if (fpos) fpos[3 * i + k] = fpos[3 * (l->ns + i) + k] = f[NL_POS + k] / scale;
        }
        /* pack maps: the map builder (0x08A827A0) cuts a list into pieces where
         * two strip entries in a row have the same position (our joins), and keeps
         * the pieces in a tree with 16-bit links that a big map overflows. A join's
         * repeat is moved one step (1/32768 of the scale): a hair-thin triangle
         * instead of none, and the list stays one piece. */
        if (g_queue_rev && i > 0 && qp[0] == prevp[0] && qp[1] == prevp[1] && qp[2] == prevp[2])
            qp[0] = (int16_t)(qp[0] < 32767 ? qp[0] + 1 : qp[0] - 1);
        for (int k = 0; k < 3; k++) { psp_write16(v + (uint32_t)L.opos + (uint32_t)k * 2, (uint16_t)qp[k]); prevp[k] = qp[k]; }
    }
    {                                                             /* the second block (above) */
        const uint32_t n = (uint32_t)(L.size * l->ns);
        memcpy(psp_mem_ptr(data + n, n), psp_mem_ptr(data, n), n);
    }
    psp_write32(counts, (uint32_t)l->ns);
    for (int k = 0; k < onb; k++) psp_write32(bones + (uint32_t)k * 4, (uint32_t)order[k]);
    for (uint32_t k = 0; k < 0x30; k += 4) psp_write32(vl + k, tmpl ? psp_read32(tmpl + k) : 0);   /* the game's own fields */
    /* the layout as the game describes it: +0 0x10 = 16-bit positions (scaled by +2C), 0x100|2 = UVs;
     * +8 bytes = UV offset, then the UV, color and normal sizes with padding; +C low byte = position size */
    uint32_t kind = psp_read32(vl) & ~0x1FFu;
    kind |= (psp_read32(vl) & 0xEu) && !(psp_read32(vl) & 1u) ? psp_read32(vl) & 0xEu : 2u;
    psp_write32(vl, kind | 0x110u);
    psp_write32(vl + 4, vt);
    const int after_col = L.nrm ? L.onrm : L.opos, after_tc = L.col ? L.ocol : after_col;
    psp_write32(vl + 8, (uint32_t)L.otc | (uint32_t)(after_tc - L.otc) << 8
                        | (uint32_t)(L.col ? after_col - L.ocol : 0) << 16 | (uint32_t)(L.nrm ? L.opos - L.onrm : 0) << 24);
    /* +0C position size, +0D vertex size, +0E u16 the number of strips: one
     * (the list is one joined strip). The template's count was kept before;
     * the map geometry builder (0x08A827A0) reads that many strip lengths, so
     * a template with more strips made it read past ours and overrun its
     * buffers (Feldspar: the heap corruption of 28a-28j). */
    psp_write32(vl + 0x0C, 1u << 16 | (uint32_t)L.size << 8 | 6u);
    psp_write32(vl + 0x10, counts);
    psp_write32(vl + 0x14, data);
    psp_write32(vl + 0x18, bones);
    psp_write32(vl + 0x1C, l->skinned ? (uint32_t)onb : 0);
    psp_write32(vl + 0x20, (uint32_t)l->ns);
    psp_write_f32(vl + 0x2C, scale);
    if (fpos) {
        psp_gpu_pos_override_add(data, (uint32_t)L.size, (uint32_t)l->ns * 2u, fpos);
        if (g_nfpos == g_capfpos) {
            const int c = g_capfpos ? g_capfpos * 2 : 256;
            float **q = (float **)realloc(g_fpos, sizeof *q * (size_t)c);
            if (q) { g_fpos = q; g_capfpos = c; }
        }
        if (g_nfpos < g_capfpos) g_fpos[g_nfpos++] = fpos;
    }
    return vl;
}

/* ---- draw log (diagnostics, LOAD MODELS): which draws read a rebuilt list ----
 * Each rebuilt list is kept with the game's list it replaced; psp_gpu's PRIM
 * hook (modelx_prim) checks every draw that reads either one's vertex data and
 * logs each distinct case once: where it starts, how many vertices it draws
 * against how many the list has, its vertex type and texture. */
typedef struct {
    char model[40];
    int list, same;
    uint32_t vl, data, end, nv, vt, stride;      /* ours */
    uint32_t odata, oend, onv, ovt, ostride;     /* the game's (same: its own list) */
} drawreg;
static drawreg g_dreg[4096];
static int g_ndreg;
static uint32_t g_dlo = 0xFFFFFFFFu, g_dhi;
static struct { int reg; uint32_t start, count, vt, tex; int orig; } g_dseen[2048];
static int g_ndseen;

static uint32_t stride_of(uint32_t vt) { vlayout L; layout_of(vt, &L); return (uint32_t)L.size; }

static void drawlog_add(const char *model, int list, int same, uint32_t vl, uint32_t tmpl) {
    if (g_ndreg >= (int)(sizeof g_dreg / sizeof g_dreg[0])) return;
    drawreg *d = &g_dreg[g_ndreg++];
    memset(d, 0, sizeof *d);
    snprintf(d->model, sizeof d->model, "%s", model);
    d->list = list; d->same = same; d->vl = vl;
    d->vt = psp_read32(vl + 4); d->stride = stride_of(d->vt);
    d->data = psp_read32(vl + 0x14); d->nv = psp_read32(vl + 0x20);
    d->end = d->data + d->nv * d->stride;
    if (tmpl && ok_ptr(tmpl, 0x30)) {
        d->ovt = psp_read32(tmpl + 4); d->ostride = stride_of(d->ovt);
        d->odata = psp_read32(tmpl + 0x14); d->onv = psp_read32(tmpl + 0x20);
        d->oend = d->odata + d->onv * d->ostride;
    }
    if (d->data < g_dlo) g_dlo = d->data;
    if (d->end > g_dhi) g_dhi = d->end;
    if (d->odata && d->odata < g_dlo) g_dlo = d->odata;
    if (d->oend > g_dhi) g_dhi = d->oend;
}

void modelx_prim(uint32_t vaddr, uint32_t count, uint32_t vt, uint32_t iaddr, uint32_t tex) {
    /* A draw of the same count right after one of a rebuilt list, from memory
     * that is neither list's (an extra pass from a buffer of its own): logged
     * once per address, with that list's ranges. */
    static int last = -1;
    static uint32_t last_count;
    int hit = -1;
    if (g_ndreg && vaddr >= g_dlo && vaddr < g_dhi)
        for (int r = 0; r < g_ndreg && hit < 0; r++)
            if ((vaddr >= g_dreg[r].data && vaddr < g_dreg[r].end) || (g_dreg[r].odata && vaddr >= g_dreg[r].odata && vaddr < g_dreg[r].oend)) hit = r;
    if (hit < 0) {
        if (last >= 0 && count == last_count) {
            static uint32_t seen[256];
            static int nseen;
            int dup = 0;
            for (int s = 0; s < nseen; s++) dup |= seen[s] == vaddr;
            if (!dup) {
                if (nseen < 256) seen[nseen++] = vaddr;
                const drawreg *d = &g_dreg[last];
                fprintf(stderr, "models: EXTRA PASS after %s list %d: vertices at 0x%08X (%u, vt 0x%06X, tex 0x%08X%s); "
                                "our list 0x%08X-0x%08X, the game's list data 0x%08X-0x%08X (vt 0x%06X, %u vertices), "
                                "from the game's data: %+d bytes\n",
                        d->model, d->list, vaddr, count, vt, tex, iaddr ? ", indexed" : "",
                        d->data, d->end, d->odata, d->oend, d->ovt, d->onv, (int)(vaddr - d->odata));
            }
        }
        last = -1;
        return;
    }
    last = hit;
    last_count = count;
    for (int r = hit; r < g_ndreg; r++) {
        const drawreg *d = &g_dreg[r];
        const int ours = vaddr >= d->data && vaddr < d->end, orig = d->odata && vaddr >= d->odata && vaddr < d->oend;
        if (!ours && !orig) continue;
        const uint32_t base = ours ? d->data : d->odata, st = ours ? d->stride : d->ostride;
        const uint32_t start = st ? (vaddr - base) / st : 0;
        for (int s = 0; s < g_ndseen; s++)
            if (g_dseen[s].reg == r && g_dseen[s].start == start && g_dseen[s].count == count && g_dseen[s].vt == vt
                && g_dseen[s].tex == tex && g_dseen[s].orig == orig) return;
        if (g_ndseen < (int)(sizeof g_dseen / sizeof g_dseen[0])) {
            g_dseen[g_ndseen].reg = r; g_dseen[g_ndseen].start = start; g_dseen[g_ndseen].count = count;
            g_dseen[g_ndseen].vt = vt; g_dseen[g_ndseen].tex = tex; g_dseen[g_ndseen].orig = orig; g_ndseen++;
        }
        const uint32_t have = ours ? d->nv : d->onv;
        fprintf(stderr, "models: draw %s list %d%s: %s data, vertices %u..%u of %u, vt 0x%06X (list's 0x%06X)%s, tex 0x%08X%s%s\n",
                d->model, d->list, d->same ? "" : " (new layout)", ours ? "OUR" : "the GAME'S OLD",
                start, start + count, have, vt, ours ? d->vt : d->ovt, iaddr ? " indexed" : "", tex,
                start + count > have ? " OVERRUN" : "", vt != (ours ? d->vt : d->ovt) ? " VT DIFFERS" : "");
        return;
    }
}

/* The palette index a glTF joint stands for. */
static int joint_palette(const js *joints, uint32_t j, const int *game_of, int ngn, const int *imatrix, const int *parent) {
    const int jnode = js_int(js_at(joints, (int)j), -1);
    int gnode = jnode >= 0 && jnode < ngn ? game_of[jnode] : -1;
    while (gnode >= 0 && imatrix[gnode] < 0) gnode = parent[gnode];
    return gnode >= 0 ? imatrix[gnode] : 0;
}

/* Whether image `img` is model `model`'s own by its name ("np_xxx_026_wh_body.uvr"). */
static int own_image(const char *img, const char *model) {
    const char *dot = strrchr(model, '.');
    const size_t n = dot ? (size_t)(dot - model) : strlen(model);
    return n && !strncmp(img, model, n);
}

/* ---- collision for pack maps ------------------------------------------------------------
 * A map's collision is its package's collision.unr (Clad 6's decoded in
 * port/HANDOFF.md): a quadtree over (z, x) whose leaves list faces, the
 * faces (three u16 vertex numbers, a surface flag) and the vertices. The
 * field setup builds the game's collision object from it with
 * 0x08ACE4FC(object, data); for a pack map the data is ours, built here
 * from the model's own triangles. Vertex and face numbers and the leaves'
 * starts are 16-bit, so a big map's triangles are simplified first: edges
 * merged where that changes the shape least, until everything fits. */
static uint32_t g_rev_collision;              /* our collision.unr in guest memory (0: none) */
static uint32_t g_rev_collision_obj;          /* its object block (what 0x08ACE4FC is given) */
static uint64_t g_ld_calls, g_ld_rev, g_ld_unclip;   /* hook_list_draw: lists drawn, of a pack map, CPU clip skipped */
static double g_ld_t;

typedef struct { uint64_t key; int id; } col_cell;
typedef struct { int is_node, index; } col_ref;

static float *g_cv; static int g_ncv;         /* vertices (x y z) */
static int *g_cf; static int g_ncf;           /* faces (3 vertex numbers) */
static uint8_t *g_cn; static int g_ncn, g_capcn;   /* nodes, 28 bytes each */
static uint16_t *g_cl; static int g_ncl, g_capcl;  /* leaves: count, start */
static uint16_t *g_cr; static int g_ncr, g_capcr;  /* face numbers in the leaves */
static int g_col_over;                        /* a 16-bit limit was passed */
static float g_col_minq;                      /* smallest quadrant split (extent / 128) */
static int g_col_maxdepth = 7;                /* deepest split (tried 7 .. 4 before simplifying more) */
static int g_col_big;                         /* background faces left out */

static void *col_grow(void *p, int *cap, int need, size_t sz) {
    if (p && need <= *cap) return p;              /* (an empty first request still allocates) */
    int c = *cap ? *cap : 256;
    while (c < need) c *= 2;
    void *q = realloc(p, (size_t)c * sz);
    if (!q) return NULL;
    *cap = c;
    return q;
}

/* the faces overlapping box (a = z, b = x) */
static col_ref col_build(const int *faces, int n, float a0, float b0, float a1, float b1, int depth, int force_node) {
    col_ref r = { 0, 0 };
    if (!force_node && (n <= 32 || depth >= g_col_maxdepth || (a1 - a0) < g_col_minq || (b1 - b0) < g_col_minq)) {   /* a leaf */
        if (g_ncl >= 65535 || g_ncr + n > 65535) { g_col_over = 1; return r; }
        g_cl = (uint16_t *)col_grow(g_cl, &g_capcl, (g_ncl + 1) * 2, 2);
        g_cr = (uint16_t *)col_grow(g_cr, &g_capcr, g_ncr + n, 2);
        if (!g_cl || !g_cr) { g_col_over = 1; return r; }
        g_cl[g_ncl * 2] = (uint16_t)n;
        g_cl[g_ncl * 2 + 1] = (uint16_t)g_ncr;
        for (int i = 0; i < n; i++) g_cr[g_ncr++] = (uint16_t)faces[i];
        r.is_node = 0; r.index = g_ncl++;
        return r;
    }
    if (g_ncn >= 65535) { g_col_over = 1; return r; }
    const int me = g_ncn++;
    g_cn = (uint8_t *)col_grow(g_cn, &g_capcn, g_ncn * 28, 1);
    if (!g_cn) { g_col_over = 1; return r; }
    memset(g_cn + me * 28, 0, 28);
    const float am = (a0 + a1) * 0.5f, bm = (b0 + b1) * 0.5f;
    int *sub = (int *)malloc(sizeof(int) * (size_t)(n ? n : 1));
    for (int s = 0; s < 4 && !g_col_over; s++) {                /* slots: (a lo, b lo), (a hi, b lo), (a lo, b hi), (a hi, b hi) */
        const float qa0 = (s & 1) ? am : a0, qa1 = (s & 1) ? a1 : am;
        const float qb0 = (s & 2) ? bm : b0, qb1 = (s & 2) ? b1 : bm;
        int m = 0;
        for (int i = 0; sub && i < n; i++) {
            const int *f = g_cf + 3 * faces[i];
            float fa0 = 1e30f, fa1 = -1e30f, fb0 = 1e30f, fb1 = -1e30f;
            for (int k = 0; k < 3; k++) {
                const float za = g_cv[3 * f[k] + 2], xb = g_cv[3 * f[k]];
                if (za < fa0) fa0 = za; if (za > fa1) fa1 = za;
                if (xb < fb0) fb0 = xb; if (xb > fb1) fb1 = xb;
            }
            if (fa1 >= qa0 && fa0 <= qa1 && fb1 >= qb0 && fb0 <= qb1) sub[m++] = faces[i];
        }
        /* a quadrant holding every face (big triangles) is not split again */
        const col_ref c = col_build(sub, m, qa0, qb0, qa1, qb1, m >= n ? 99 : depth + 1, 0);
        uint8_t *nd = g_cn + me * 28;                             /* (g_cn may have moved) */
        nd[s] = (uint8_t)c.is_node;
        nd[4 + 2 * s] = (uint8_t)c.index; nd[5 + 2 * s] = (uint8_t)(c.index >> 8);
    }
    free(sub);
    if (g_col_over) return r;
    uint8_t *nd = g_cn + me * 28;
    const float box[4] = { a0, b0, a1, b1 };
    memcpy(nd + 12, box, 16);
    r.is_node = 1; r.index = me;
    return r;
}

static void col_free(void) {
    free(g_cv); free(g_cf); free(g_cn); free(g_cl); free(g_cr);
    g_cv = NULL; g_cf = NULL; g_cn = NULL; g_cl = NULL; g_cr = NULL;
    g_ncv = g_ncf = g_ncn = g_ncl = g_ncr = 0; g_capcn = g_capcl = g_capcr = 0;
}

/* ---- simplification: an edge's two vertices merged where that changes the shape least.
 * Each vertex keeps the sum of its faces' plane quadrics (squared distance to those
 * planes); open edges add a plane across them so outlines stay put. A merge is refused
 * when a face around it would turn over, become a sliver, or get wider than span. ---- */
typedef struct { float cost; int a, b; uint16_t sa, sb; } col_edge;
typedef struct { int *f; int n, cap; } col_vf;
static struct {
    float *p; double *q; uint8_t *alive; uint16_t *ver; col_vf *vf; int nv;
    int *f; uint8_t *dead; int nf, live;
    col_edge *h; size_t nh, caph;
    float span_x, span_z;                     /* the widest a merged face may get (x, z) */
} g_cs;

static void cs_free(void) {
    for (int v = 0; g_cs.vf && v < g_cs.nv; v++) free(g_cs.vf[v].f);
    free(g_cs.p); free(g_cs.q); free(g_cs.alive); free(g_cs.ver); free(g_cs.vf);
    free(g_cs.f); free(g_cs.dead); free(g_cs.h);
    memset(&g_cs, 0, sizeof g_cs);
}

static void cs_plane(int v, double a, double b, double c, double d, double w) {
    double *q = g_cs.q + 10 * (size_t)v;
    q[0] += w * a * a; q[1] += w * a * b; q[2] += w * a * c; q[3] += w * a * d;
    q[4] += w * b * b; q[5] += w * b * c; q[6] += w * b * d;
    q[7] += w * c * c; q[8] += w * c * d; q[9] += w * d * d;
}

static double cs_err(const double *q, const float *p) {
    const double x = p[0], y = p[1], z = p[2];
    return q[0] * x * x + 2 * q[1] * x * y + 2 * q[2] * x * z + 2 * q[3] * x
         + q[4] * y * y + 2 * q[5] * y * z + 2 * q[6] * y + q[7] * z * z + 2 * q[8] * z + q[9];
}

/* the cost of merging b into a, and where the merged vertex goes (a's place, b's or between) */
static double cs_cost(int a, int b, float *at) {
    double q[10];
    for (int k = 0; k < 10; k++) q[k] = g_cs.q[10 * (size_t)a + k] + g_cs.q[10 * (size_t)b + k];
    const float *pa = g_cs.p + 3 * (size_t)a, *pb = g_cs.p + 3 * (size_t)b;
    const float mid[3] = { (pa[0] + pb[0]) * 0.5f, (pa[1] + pb[1]) * 0.5f, (pa[2] + pb[2]) * 0.5f };
    const float *cand[3] = { pa, pb, mid };
    double best = 1e300;
    for (int k = 0; k < 3; k++) {
        const double e = cs_err(q, cand[k]);
        if (e < best) { best = e; memcpy(at, cand[k], sizeof(float) * 3); }
    }
    return best < 0 ? 0 : best;
}

static void cs_push(int a, int b) {
    if (g_cs.nh == g_cs.caph) {
        const size_t c = g_cs.caph ? g_cs.caph * 2 : (size_t)1 << 16;
        col_edge *h = (col_edge *)realloc(g_cs.h, c * sizeof *h);
        if (!h) return;
        g_cs.h = h; g_cs.caph = c;
    }
    float at[3];
    const col_edge e = { (float)cs_cost(a, b, at), a, b, g_cs.ver[a], g_cs.ver[b] };
    size_t i = g_cs.nh++;
    while (i > 0) {                                               /* a min-heap on cost */
        const size_t up = (i - 1) / 2;
        if (g_cs.h[up].cost <= e.cost) break;
        g_cs.h[i] = g_cs.h[up]; i = up;
    }
    g_cs.h[i] = e;
}

static int cs_pop(col_edge *out) {
    if (!g_cs.nh) return 0;
    *out = g_cs.h[0];
    const col_edge last = g_cs.h[--g_cs.nh];
    size_t i = 0;
    for (;;) {
        size_t c = 2 * i + 1;
        if (c >= g_cs.nh) break;
        if (c + 1 < g_cs.nh && g_cs.h[c + 1].cost < g_cs.h[c].cost) c++;
        if (g_cs.h[c].cost >= last.cost) break;
        g_cs.h[i] = g_cs.h[c]; i = c;
    }
    if (g_cs.nh) g_cs.h[i] = last;
    return 1;
}

static void cs_vf_add(int v, int f) {
    col_vf *l = &g_cs.vf[v];
    if (l->n == l->cap) {
        const int c = l->cap ? l->cap * 2 : 8;
        int *n = (int *)realloc(l->f, sizeof(int) * (size_t)c);
        if (!n) return;
        l->f = n; l->cap = c;
    }
    l->f[l->n++] = f;
}

static void cs_push_edges(int a) {
    const col_vf *l = &g_cs.vf[a];
    for (int i = 0; i < l->n; i++) {
        if (g_cs.dead[l->f[i]]) continue;
        const int *t = g_cs.f + 3 * (size_t)l->f[i];
        for (int k = 0; k < 3; k++) if (t[k] != a) cs_push(a, t[k]);
    }
}

static void cs_normal(const float *const *v, double *n) {
    const double u[3] = { v[1][0] - v[0][0], v[1][1] - v[0][1], v[1][2] - v[0][2] };
    const double w[3] = { v[2][0] - v[0][0], v[2][1] - v[0][1], v[2][2] - v[0][2] };
    n[0] = u[1] * w[2] - u[2] * w[1]; n[1] = u[2] * w[0] - u[0] * w[2]; n[2] = u[0] * w[1] - u[1] * w[0];
}

static int cs_ok(int a, int b, const float *at) {
    for (int s = 0; s < 2; s++) {
        const int v = s ? b : a;
        const col_vf *l = &g_cs.vf[v];
        for (int i = 0; i < l->n; i++) {
            const int f = l->f[i];
            if (g_cs.dead[f]) continue;
            const int *t = g_cs.f + 3 * (size_t)f;
            if ((t[0] == a || t[1] == a || t[2] == a) && (t[0] == b || t[1] == b || t[2] == b)) continue;   /* goes away */
            const float *o[3], *nw[3];
            for (int k = 0; k < 3; k++) { o[k] = g_cs.p + 3 * (size_t)t[k]; nw[k] = t[k] == v ? at : o[k]; }
            double n0[3], n1[3];
            cs_normal(o, n0); cs_normal(nw, n1);
            const double l0 = sqrt(n0[0] * n0[0] + n0[1] * n0[1] + n0[2] * n0[2]);
            const double l1 = sqrt(n1[0] * n1[0] + n1[1] * n1[1] + n1[2] * n1[2]);
            if (l1 < l0 * 1e-4) return 0;                             /* a sliver */
            if (n0[0] * n1[0] + n0[1] * n1[1] + n0[2] * n1[2] < 0.2 * l0 * l1) return 0;   /* turned */
            float ox0 = 1e30f, ox1 = -1e30f, oz0 = 1e30f, oz1 = -1e30f, nx0 = 1e30f, nx1 = -1e30f, nz0 = 1e30f, nz1 = -1e30f;
            for (int k = 0; k < 3; k++) {
                if (o[k][0] < ox0) ox0 = o[k][0]; if (o[k][0] > ox1) ox1 = o[k][0];
                if (o[k][2] < oz0) oz0 = o[k][2]; if (o[k][2] > oz1) oz1 = o[k][2];
                if (nw[k][0] < nx0) nx0 = nw[k][0]; if (nw[k][0] > nx1) nx1 = nw[k][0];
                if (nw[k][2] < nz0) nz0 = nw[k][2]; if (nw[k][2] > nz1) nz1 = nw[k][2];
            }
            if ((nx1 - nx0 > g_cs.span_x && nx1 - nx0 > ox1 - ox0) || (nz1 - nz0 > g_cs.span_z && nz1 - nz0 > oz1 - oz0)) return 0;
        }
    }
    return 1;
}

static void cs_collapse(int a, int b, const float *at) {
    col_vf *lb = &g_cs.vf[b];
    for (int i = 0; i < lb->n; i++) {
        const int f = lb->f[i];
        if (g_cs.dead[f]) continue;
        int *t = g_cs.f + 3 * (size_t)f;
        if (t[0] == a || t[1] == a || t[2] == a) { g_cs.dead[f] = 1; g_cs.live--; continue; }
        for (int k = 0; k < 3; k++) if (t[k] == b) t[k] = a;
        cs_vf_add(a, f);
    }
    free(lb->f); lb->f = NULL; lb->n = lb->cap = 0;
    col_vf *la = &g_cs.vf[a];                                     /* a's list without the dead */
    int m = 0;
    for (int i = 0; i < la->n; i++) if (!g_cs.dead[la->f[i]]) la->f[m++] = la->f[i];
    la->n = m;
    memcpy(g_cs.p + 3 * (size_t)a, at, sizeof(float) * 3);
    for (int k = 0; k < 10; k++) g_cs.q[10 * (size_t)a + k] += g_cs.q[10 * (size_t)b + k];
    g_cs.alive[b] = 0; g_cs.ver[a]++; g_cs.ver[b]++;
    cs_push_edges(a);
}

static void cs_decimate(int target) {
    col_edge e;
    while (g_cs.live > target && cs_pop(&e)) {
        if (!g_cs.alive[e.a] || !g_cs.alive[e.b] || g_cs.ver[e.a] != e.sa || g_cs.ver[e.b] != e.sb) continue;   /* out of date */
        float at[3];
        cs_cost(e.a, e.b, at);
        if (cs_ok(e.a, e.b, at)) cs_collapse(e.a, e.b, at);
    }
}

/* the live faces and their vertices into g_cv / g_cf */
static int cs_compact(void) {
    int *map = (int *)malloc(sizeof(int) * (size_t)(g_cs.nv ? g_cs.nv : 1));
    g_cv = (float *)malloc(sizeof(float) * 3 * (size_t)(g_cs.nv ? g_cs.nv : 1));
    g_cf = (int *)malloc(sizeof(int) * 3 * (size_t)(g_cs.live ? g_cs.live : 1));
    if (!map || !g_cv || !g_cf) { free(map); return 0; }
    for (int v = 0; v < g_cs.nv; v++) map[v] = -1;
    for (int f = 0; f < g_cs.nf; f++) {
        if (g_cs.dead[f]) continue;
        for (int k = 0; k < 3; k++) {
            const int v = g_cs.f[3 * (size_t)f + k];
            if (map[v] < 0) { map[v] = g_ncv; memcpy(g_cv + 3 * g_ncv, g_cs.p + 3 * (size_t)v, sizeof(float) * 3); g_ncv++; }
            g_cf[3 * g_ncf + k] = map[v];
        }
        g_ncf++;
    }
    free(map);
    return 1;
}

typedef struct { uint64_t key; int f; } cs_side;
static int cs_side_cmp(const void *x, const void *y) {
    const uint64_t a = ((const cs_side *)x)->key, b = ((const cs_side *)y)->key;
    return a < b ? -1 : a > b;
}

/* Our collision.unr from the lists' triangles; its guest address, or 0. */
/* The built collision is kept in <data>/cache, keyed by its source triangles
 * (building it takes most of a big map's import, and froze the loading screen). */
#define COL_CACHE_MAGIC 0x37434350u               /* "PCC7": layout and builder version (7: risers found by the floor at their edges) */
static unsigned col_key(const newlist *lists, int nlists) {
    unsigned h = 2166136261u;
    for (int i = 0; i < nlists; i++) {
        if (lists[i].see_through) continue;
        for (int t = 0; t < lists[i].nt * 3; t++) {
            const uint8_t *b = (const uint8_t *)(lists[i].v + NLV * lists[i].tri[t] + NL_POS);
            for (int q = 0; q < 12; q++) h = (h ^ b[q]) * 16777619u;
        }
    }
    return h;
}

static void col_cache_path(char *path, size_t n, const char *name) {
    snprintf(path, n, "%s/cache/revised_collision_%s.bin", g_data_dir, name);
}

/* the cached file at a new base: its absolute pointers moved */
static uint32_t col_cache_load(unsigned key, const char *name) {
    if (!g_data_dir[0]) return 0;
    char path[800];
    col_cache_path(path, sizeof path, name);
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    uint32_t hd[4];
    uint8_t *d = NULL;
    uint32_t base = 0;
    if (fread(hd, 4, 4, f) == 4 && hd[0] == COL_CACHE_MAGIC && hd[1] == key && hd[3] >= 64 && hd[3] < (64u << 20) &&
        (d = (uint8_t *)malloc(hd[3])) && fread(d, 1, hd[3], f) == hd[3]) {
        const uint32_t ob = hd[2], size = hd[3];
#define CC_AT(o) (*(uint32_t *)(d + (o)))
#define CC_OK(o) ((o) + 4u <= size)
        const uint32_t o_obj = CC_AT(8);
        int ok = CC_OK(o_obj + 44);
        const uint32_t o_pre = ok ? CC_AT(o_obj + 44) - ob : 0;
        ok = ok && CC_OK(o_pre + 4);
        const uint32_t o_qua = ok ? CC_AT(o_pre + 4) - ob : 0;
        ok = ok && CC_OK(o_qua + 4);
        const uint32_t o_qh = ok ? CC_AT(o_qua + 4) - ob : 0;
        ok = ok && CC_OK(o_qh + 20);
        if (ok && (base = pool_alloc(size)) != 0) {
            const uint32_t dl = base - ob;
            CC_AT(o_obj + 4) += dl; CC_AT(o_obj + 12) += dl; CC_AT(o_obj + 44) += dl;
            CC_AT(o_pre + 4) += dl; CC_AT(o_qua + 4) += dl;
            CC_AT(o_qh + 8) += dl; CC_AT(o_qh + 12) += dl; CC_AT(o_qh + 20) += dl;
            memcpy(psp_mem_ptr(base, size), d, size);
            g_rev_collision_obj = base + o_obj;
        }
#undef CC_AT
#undef CC_OK
    }
    free(d);
    fclose(f);
    return base;
}

static void col_cache_save(unsigned key, const char *name, uint32_t base, uint32_t size) {
    if (!g_data_dir[0]) return;
    char path[800];
    snprintf(path, sizeof path, "%s/cache", g_data_dir);
    mkdir_one(path);
    col_cache_path(path, sizeof path, name);
    FILE *f = fopen(path, "wb");
    if (!f) return;
    const uint32_t hd[4] = { COL_CACHE_MAGIC, key, base, size };
    fwrite(hd, 4, 4, f);
    fwrite(psp_mem_ptr(base, size), 1, size, f);
    fclose(f);
}

/* ---- Floors cut where something stands on them. The game stops the player
 * where there is no floor under the next step (Clad 6's floors end at its walls:
 * none of its walls has floor behind it); a model's floor usually runs on under
 * its walls, pillars and furniture, so they were walked through. A floor point
 * is cut away when any face that is not a floor has a part between CUT_STEP
 * (what the player steps onto) and CUT_BODY (the player's height) above it,
 * within CUT_BAND of that part in x/z: walls, pillars on plinths, furniture,
 * railings, table tops. Lintels higher than CUT_BODY leave doorways open; steps
 * (and ramps) lower than CUT_STEP stay walkable. Floor faces there are split
 * down to CUT_MIN. ---- */
#define CUT_STEP   4.0f
#define CUT_BODY   17.0f
#define CUT_BAND   2.0f
#define CUT_MIN    1.0f
typedef struct { float v[9], y0, y1, lo0, hi0, lo2, hi2; } cut_wall;
static uint64_t *g_em_k;                     /* edge midpoints made: (a, b) -> vertex */
static int *g_em_v;
static size_t g_em_cap, g_em_n;
static int g_cs_capv;                        /* g_cs.p's room, in vertices */

static int cs_add_vertex(float x, float y, float z) {
    if (g_cs.nv >= g_cs_capv) {
        const int c = g_cs_capv ? g_cs_capv * 2 : 1024;
        float *q = (float *)realloc(g_cs.p, sizeof(float) * 3 * (size_t)c);
        if (!q) return -1;
        g_cs.p = q; g_cs_capv = c;
    }
    float *d = g_cs.p + 3 * (size_t)g_cs.nv;
    d[0] = x; d[1] = y; d[2] = z;
    return g_cs.nv++;
}

static int cs_midpoint(int a, int b) {
    const uint64_t key = a < b ? (uint64_t)(uint32_t)a << 32 | (uint32_t)b : (uint64_t)(uint32_t)b << 32 | (uint32_t)a;
    if ((g_em_n + 1) * 2 > g_em_cap) {
        const size_t c = g_em_cap ? g_em_cap * 2 : 4096;
        uint64_t *k = (uint64_t *)malloc(sizeof *k * c);
        int *v = (int *)malloc(sizeof *v * c);
        if (!k || !v) { free(k); free(v); return -1; }
        for (size_t i = 0; i < c; i++) k[i] = ~0ull;
        for (size_t i = 0; i < g_em_cap; i++) {
            if (g_em_k[i] == ~0ull) continue;
            size_t h = (size_t)((g_em_k[i] * 0x9E3779B97F4A7C15ull) >> 20) & (c - 1);
            while (k[h] != ~0ull) h = (h + 1) & (c - 1);
            k[h] = g_em_k[i]; v[h] = g_em_v[i];
        }
        free(g_em_k); free(g_em_v);
        g_em_k = k; g_em_v = v; g_em_cap = c;
    }
    size_t h = (size_t)((key * 0x9E3779B97F4A7C15ull) >> 20) & (g_em_cap - 1);
    while (g_em_k[h] != ~0ull && g_em_k[h] != key) h = (h + 1) & (g_em_cap - 1);
    if (g_em_k[h] == key) return g_em_v[h];
    const float *A = g_cs.p + 3 * (size_t)a, *B = g_cs.p + 3 * (size_t)b;
    const int m = cs_add_vertex((A[0] + B[0]) * 0.5f, (A[1] + B[1]) * 0.5f, (A[2] + B[2]) * 0.5f);
    if (m < 0) return -1;
    g_em_k[h] = key; g_em_v[h] = m; g_em_n++;
    return m;
}

static float seg_dist2(float px, float pz, float ax, float az, float bx, float bz) {
    const float dx = bx - ax, dz = bz - az, L = dx * dx + dz * dz;
    float t = L > 0 ? ((px - ax) * dx + (pz - az) * dz) / L : 0;
    t = t < 0 ? 0 : t > 1 ? 1 : t;
    const float ex = px - ax - t * dx, ez = pz - az - t * dz;
    return ex * ex + ez * ez;
}

/* the part of polygon s (n points, x y z) on one side of height y: dir +1 keeps
 * above, -1 below; its point count */
static int cut_clip1(const float (*s)[3], int n, float (*d)[3], float y, float dir) {
    int m = 0;
    for (int i = 0; i < n; i++) {
        const float *a = s[i], *b = s[(i + 1) % n];
        const float da = (a[1] - y) * dir, db = (b[1] - y) * dir;
        if (da >= 0) { memcpy(d[m++], a, sizeof(float) * 3); }
        if ((da >= 0) != (db >= 0)) {
            const float u = da / (da - db);
            d[m][0] = a[0] + (b[0] - a[0]) * u; d[m][1] = y; d[m][2] = a[2] + (b[2] - a[2]) * u; m++;
        }
    }
    return m;
}

/* the floor point (x, y, z) cut by w: a part of w between y + CUT_STEP and
 * y + CUT_BODY over it, or within CUT_BAND of it in x/z */
static int cut_hit(const cut_wall *w, float x, float y, float z) {
    const float ya = y + CUT_STEP, yb = y + CUT_BODY;
    if (w->y1 < ya || w->y0 > yb) return 0;
    if (x < w->lo0 - CUT_BAND || x > w->hi0 + CUT_BAND || z < w->lo2 - CUT_BAND || z > w->hi2 + CUT_BAND) return 0;
    float s[3][3], a[8][3], b[8][3];
    for (int k = 0; k < 3; k++) { s[k][0] = w->v[3 * k]; s[k][1] = w->v[3 * k + 1]; s[k][2] = w->v[3 * k + 2]; }
    int n = cut_clip1((const float (*)[3])s, 3, a, ya, 1.0f);
    n = n ? cut_clip1((const float (*)[3])a, n, b, yb, -1.0f) : 0;
    if (!n) return 0;
    float area = 0;
    for (int i = 0; i < n; i++) { const float *p0 = b[i], *p1 = b[(i + 1) % n]; area += p0[0] * p1[2] - p1[0] * p0[2]; }
    if (fabsf(area) > 1e-3f) {                                     /* over its x/z footprint */
        int pos = 0, neg = 0;
        for (int i = 0; i < n; i++) {
            const float *p0 = b[i], *p1 = b[(i + 1) % n];
            const float c = (p1[0] - p0[0]) * (z - p0[2]) - (p1[2] - p0[2]) * (x - p0[0]);
            pos += c > 0; neg += c < 0;
        }
        if (!pos || !neg) return 1;
    }
    float d = 1e30f;
    for (int i = 0; i < n; i++) { const float *p0 = b[i], *p1 = b[(i + 1) % n]; d = fminf(d, seg_dist2(x, z, p0[0], p0[2], p1[0], p1[2])); }
    return d < CUT_BAND * CUT_BAND;
}

/* Cuts g_cs's floor faces along its walls; the floor faces dropped. */
static int cs_cut_floors(const float *mn, const float *mx, int *nwalls_out) {
    int nw = 0, dropped = 0;
    cut_wall *W = (cut_wall *)malloc(sizeof *W * (size_t)(g_cs.nf ? g_cs.nf : 1));
    if (!W) return 0;
    for (int f = 0; f < g_cs.nf; f++) {
        const int *tr = g_cs.f + 3 * (size_t)f;
        const float *v[3] = { g_cs.p + 3 * (size_t)tr[0], g_cs.p + 3 * (size_t)tr[1], g_cs.p + 3 * (size_t)tr[2] };
        double n[3];
        cs_normal(v, n);
        const double l = sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
        if (!(l > 0) || n[1] / l > 0.7) continue;                    /* floors are what is cut */
        const float y0 = fminf(v[0][1], fminf(v[1][1], v[2][1])), y1 = fmaxf(v[0][1], fmaxf(v[1][1], v[2][1]));
        cut_wall *w = &W[nw++];
        w->y0 = y0; w->y1 = y1;
        w->lo0 = w->lo2 = 1e30f; w->hi0 = w->hi2 = -1e30f;
        for (int k = 0; k < 3; k++) {
            w->v[3 * k] = v[k][0]; w->v[3 * k + 1] = v[k][1]; w->v[3 * k + 2] = v[k][2];
            w->lo0 = fminf(w->lo0, v[k][0]); w->hi0 = fmaxf(w->hi0, v[k][0]);
            w->lo2 = fminf(w->lo2, v[k][2]); w->hi2 = fmaxf(w->hi2, v[k][2]);
        }
    }
    *nwalls_out = nw;
    if (!nw) { free(W); return 0; }
    /* the walls by grid cell (their bands) */
    const float ex = mx[0] - mn[0] + 2 * CUT_BAND, ez = mx[2] - mn[2] + 2 * CUT_BAND;
    const float gc = fmaxf(4.0f, fmaxf(ex, ez) / 1024.0f);
    const float ox = mn[0] - CUT_BAND, oz = mn[2] - CUT_BAND;
    const int gx = (int)(ex / gc) + 1, gz = (int)(ez / gc) + 1;
    int *cnt = (int *)calloc((size_t)gx * gz + 1, sizeof(int)), *cells = NULL, *stamp = (int *)calloc((size_t)nw, sizeof(int));
    long total = 0;
    for (int pass = 0; cnt && stamp && pass < 2; pass++) {
        for (int i = 0; i < nw; i++) {
            const int x0 = (int)((W[i].lo0 - CUT_BAND - ox) / gc), x1 = (int)((W[i].hi0 + CUT_BAND - ox) / gc);
            const int z0 = (int)((W[i].lo2 - CUT_BAND - oz) / gc), z1 = (int)((W[i].hi2 + CUT_BAND - oz) / gc);
            for (int z = z0 < 0 ? 0 : z0; z <= z1 && z < gz; z++)
                for (int x = x0 < 0 ? 0 : x0; x <= x1 && x < gx; x++) {
                    if (!pass) { cnt[(size_t)z * gx + x]++; total++; }
                    else cells[--cnt[(size_t)z * gx + x]] = i;
                }
        }
        if (!pass) {
            cells = (int *)malloc(sizeof(int) * (size_t)(total ? total : 1));
            if (!cells) break;
            for (size_t c = 1; c < (size_t)gx * gz; c++) cnt[c] += cnt[c - 1];
            cnt[(size_t)gx * gz] = (int)total;
        }
    }
    if (!cells) { free(W); free(cnt); free(stamp); free(cells); return 0; }
    g_cs_capv = (int)(g_cs.nv > 0 ? g_cs.nv : 0);
    {   /* g_cs.p was sized for the triangles' corners; its room is at least nv */
        float *q = (float *)realloc(g_cs.p, sizeof(float) * 3 * (size_t)(g_cs.nv + 1024));
        if (q) { g_cs.p = q; g_cs_capv = g_cs.nv + 1024; }
    }
    int capo = g_cs.nf + 1024, no = 0, capst = 1024, nst = 0, cand_n = 0, cand_cap = 256, gen = 0;
    int *out = (int *)malloc(sizeof(int) * 3 * (size_t)capo);
    int *st = (int *)malloc(sizeof(int) * 3 * (size_t)capst);
    int *cand = (int *)malloc(sizeof(int) * (size_t)cand_cap);
    int fail = !out || !st || !cand;
    for (int f = 0; !fail && f < g_cs.nf; f++) {
        const int *tr = g_cs.f + 3 * (size_t)f;
        {
            const float *v[3] = { g_cs.p + 3 * (size_t)tr[0], g_cs.p + 3 * (size_t)tr[1], g_cs.p + 3 * (size_t)tr[2] };
            double n[3];
            cs_normal(v, n);
            const double l = sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
            if (!(l > 0 && n[1] / l > 0.7)) {                       /* not a floor: as it is */
                if (no == capo) { capo *= 2; int *q = (int *)realloc(out, sizeof(int) * 3 * (size_t)capo); if (!q) { fail = 1; break; } out = q; }
                memcpy(out + 3 * (size_t)no++, tr, sizeof(int) * 3);
                continue;
            }
        }
        nst = 0;
        memcpy(st, tr, sizeof(int) * 3); nst = 1;
        while (nst && !fail) {
            nst--;
            const int a = st[3 * nst], b = st[3 * nst + 1], c = st[3 * nst + 2];
            const float *A = g_cs.p + 3 * (size_t)a, *B = g_cs.p + 3 * (size_t)b, *C = g_cs.p + 3 * (size_t)c;
            const float lo0 = fminf(A[0], fminf(B[0], C[0])), hi0 = fmaxf(A[0], fmaxf(B[0], C[0]));
            const float lo2 = fminf(A[2], fminf(B[2], C[2])), hi2 = fmaxf(A[2], fmaxf(B[2], C[2]));
            const float lo1 = fminf(A[1], fminf(B[1], C[1])), hi1 = fmaxf(A[1], fmaxf(B[1], C[1]));
            /* the walls whose bands may reach it */
            gen++; cand_n = 0;
            const int x0 = (int)((lo0 - ox) / gc), x1 = (int)((hi0 - ox) / gc), z0 = (int)((lo2 - oz) / gc), z1 = (int)((hi2 - oz) / gc);
            for (int z = z0 < 0 ? 0 : z0; z <= z1 && z < gz; z++)
                for (int x = x0 < 0 ? 0 : x0; x <= x1 && x < gx; x++) {
                    const size_t cc = (size_t)z * gx + x;
                    for (int r = cnt[cc]; r < cnt[cc + 1]; r++) {
                        const int i = cells[r];
                        if (stamp[i] == gen) continue;
                        stamp[i] = gen;
                        const cut_wall *w = &W[i];
                        if (w->y1 < lo1 + CUT_STEP || w->y0 > hi1 + CUT_BODY) continue;
                        if (hi0 < w->lo0 - CUT_BAND || lo0 > w->hi0 + CUT_BAND || hi2 < w->lo2 - CUT_BAND || lo2 > w->hi2 + CUT_BAND) continue;
                        if (cand_n == cand_cap) { cand_cap *= 2; int *q = (int *)realloc(cand, sizeof(int) * (size_t)cand_cap); if (!q) { fail = 1; break; } cand = q; }
                        cand[cand_n++] = i;
                    }
                }
            if (fail) break;
            const float e0 = (A[0] - B[0]) * (A[0] - B[0]) + (A[2] - B[2]) * (A[2] - B[2]);
            const float e1 = (B[0] - C[0]) * (B[0] - C[0]) + (B[2] - C[2]) * (B[2] - C[2]);
            const float e2 = (C[0] - A[0]) * (C[0] - A[0]) + (C[2] - A[2]) * (C[2] - A[2]);
            const float emax = fmaxf(e0, fmaxf(e1, e2));
            int keep = 1;
            if (cand_n && emax <= 100.0f) {                              /* cut at its corners, edge middles and middle: dropped */
                float S[7][3];
                for (int c = 0; c < 3; c++) {
                    S[0][c] = A[c]; S[1][c] = B[c]; S[2][c] = C[c];
                    S[3][c] = (A[c] + B[c]) * 0.5f; S[4][c] = (B[c] + C[c]) * 0.5f; S[5][c] = (C[c] + A[c]) * 0.5f;
                    S[6][c] = (A[c] + B[c] + C[c]) / 3;
                }
                int hits = 0;
                for (int q = 0; q < 7; q++) {
                    for (int k = 0; k < cand_n; k++) if (cut_hit(&W[cand[k]], S[q][0], S[q][1], S[q][2])) { hits++; break; }
                    if (hits <= q) break;
                }
                if (hits == 7) { dropped++; continue; }
            }
            if (cand_n) {
                if (emax > CUT_MIN * CUT_MIN) {                          /* split in four */
                    const int ab = cs_midpoint(a, b), bc = cs_midpoint(b, c), ca = cs_midpoint(c, a);
                    if (ab < 0 || bc < 0 || ca < 0) { fail = 1; break; }
                    if (nst + 4 > capst) { capst *= 2; int *q = (int *)realloc(st, sizeof(int) * 3 * (size_t)capst); if (!q) { fail = 1; break; } st = q; }
                    const int sub[12] = { a, ab, ca, ab, b, bc, ca, bc, c, ab, bc, ca };
                    memcpy(st + 3 * (size_t)nst, sub, sizeof sub); nst += 4;
                    continue;
                }
                const float *P[3] = { g_cs.p + 3 * (size_t)a, g_cs.p + 3 * (size_t)b, g_cs.p + 3 * (size_t)c };
                const float cx = (P[0][0] + P[1][0] + P[2][0]) / 3, cy = (P[0][1] + P[1][1] + P[2][1]) / 3, cz = (P[0][2] + P[1][2] + P[2][2]) / 3;
                for (int k = 0; k < cand_n && keep; k++) if (cut_hit(&W[cand[k]], cx, cy, cz)) keep = 0;
            }
            if (!keep) { dropped++; continue; }
            if (no == capo) { capo *= 2; int *q = (int *)realloc(out, sizeof(int) * 3 * (size_t)capo); if (!q) { fail = 1; break; } out = q; }
            out[3 * (size_t)no] = a; out[3 * (size_t)no + 1] = b; out[3 * (size_t)no + 2] = c; no++;
        }
    }
    if (!fail) { free(g_cs.f); g_cs.f = out; g_cs.nf = no; out = NULL; }
    else dropped = 0;
    free(out); free(st); free(cand); free(W); free(cnt); free(cells); free(stamp);
    free(g_em_k); free(g_em_v); g_em_k = NULL; g_em_v = NULL; g_em_cap = g_em_n = 0;
    return dropped;
}

/* g_cs's floor faces by x/z cell: is there floor at (x, z) at height y (within tol)? */
typedef struct { float ox, oz, gc; int gx, gz; int *cnt, *cells; } fl_grid;
static void fl_grid_free(fl_grid *g) { free(g->cnt); free(g->cells); }
static int fl_grid_build(fl_grid *g, const float *mn, const float *mx) {
    memset(g, 0, sizeof *g);
    const float ex = mx[0] - mn[0] + 2, ez = mx[2] - mn[2] + 2;
    g->gc = fmaxf(2.0f, fmaxf(ex, ez) / 1024.0f);
    g->ox = mn[0] - 1; g->oz = mn[2] - 1;
    g->gx = (int)(ex / g->gc) + 1; g->gz = (int)(ez / g->gc) + 1;
    g->cnt = (int *)calloc((size_t)g->gx * g->gz + 1, sizeof(int));
    long total = 0;
    for (int pass = 0; g->cnt && pass < 2; pass++) {
        for (int f = 0; f < g_cs.nf; f++) {
            const int *tr = g_cs.f + 3 * (size_t)f;
            const float *v[3] = { g_cs.p + 3 * (size_t)tr[0], g_cs.p + 3 * (size_t)tr[1], g_cs.p + 3 * (size_t)tr[2] };
            double n[3];
            cs_normal(v, n);
            const double l = sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
            if (!(l > 0 && n[1] / l > 0.7)) continue;
            const float lo0 = fminf(v[0][0], fminf(v[1][0], v[2][0])), hi0 = fmaxf(v[0][0], fmaxf(v[1][0], v[2][0]));
            const float lo2 = fminf(v[0][2], fminf(v[1][2], v[2][2])), hi2 = fmaxf(v[0][2], fmaxf(v[1][2], v[2][2]));
            const int x0 = (int)((lo0 - g->ox) / g->gc), x1 = (int)((hi0 - g->ox) / g->gc), z0 = (int)((lo2 - g->oz) / g->gc), z1 = (int)((hi2 - g->oz) / g->gc);
            for (int z = z0 < 0 ? 0 : z0; z <= z1 && z < g->gz; z++)
                for (int x = x0 < 0 ? 0 : x0; x <= x1 && x < g->gx; x++) {
                    if (!pass) { g->cnt[(size_t)z * g->gx + x]++; total++; }
                    else g->cells[--g->cnt[(size_t)z * g->gx + x]] = f;
                }
        }
        if (!pass) {
            g->cells = (int *)malloc(sizeof(int) * (size_t)(total ? total : 1));
            if (!g->cells) break;
            for (size_t c = 1; c < (size_t)g->gx * g->gz; c++) g->cnt[c] += g->cnt[c - 1];
            g->cnt[(size_t)g->gx * g->gz] = (int)total;
        }
    }
    if (!g->cnt || !g->cells) { fl_grid_free(g); return 0; }
    return 1;
}
static int fl_grid_at(const fl_grid *g, float x, float z, float y, float tol) {
    const int cx = (int)((x - g->ox) / g->gc), cz = (int)((z - g->oz) / g->gc);
    if (cx < 0 || cz < 0 || cx >= g->gx || cz >= g->gz) return 0;
    const size_t c = (size_t)cz * g->gx + cx;
    for (int r = g->cnt[c]; r < g->cnt[c + 1]; r++) {
        const int *tr = g_cs.f + 3 * (size_t)g->cells[r];
        const float *A = g_cs.p + 3 * (size_t)tr[0], *B = g_cs.p + 3 * (size_t)tr[1], *C = g_cs.p + 3 * (size_t)tr[2];
        const float d1 = (x - B[0]) * (A[2] - B[2]) - (A[0] - B[0]) * (z - B[2]);
        const float d2 = (x - C[0]) * (B[2] - C[2]) - (B[0] - C[0]) * (z - C[2]);
        const float d3 = (x - A[0]) * (C[2] - A[2]) - (C[0] - A[0]) * (z - A[2]);
        if ((d1 < 0 || d2 < 0 || d3 < 0) && (d1 > 0 || d2 > 0 || d3 > 0)) continue;
        const float ux = B[0] - A[0], uy = B[1] - A[1], uz = B[2] - A[2], wx = C[0] - A[0], wy = C[1] - A[1], wz = C[2] - A[2];
        const float nx = uy * wz - uz * wy, ny = uz * wx - ux * wz, nz = ux * wy - uy * wx;
        if (fabsf(ny) < 1e-9f) continue;
        const float hy = A[1] - (nx * (x - A[0]) + nz * (z - A[2])) / ny;
        if (fabsf(hy - y) <= tol) return 1;
    }
    return 0;
}

static int col_u64_cmp(const void *x, const void *y) {
    const uint64_t a = *(const uint64_t *)x, b = *(const uint64_t *)y;
    return a < b ? -1 : a > b;
}

static uint32_t build_collision(const newlist *lists, int nlists, const char *name) {
    long nt = 0, nsee = 0;
    for (int i = 0; i < nlists; i++) if (lists[i].see_through) nsee += lists[i].nt; else nt += lists[i].nt;
    if (nt <= 0) return 0;
    const unsigned ckey = col_key(lists, nlists);
    {
        const double t0 = now_ms();
        const uint32_t cb = col_cache_load(ckey, name);
        if (cb) {
            fprintf(stderr, "models: %s: collision from the cache (key %08X, %.1f ms) at 0x%08X\n", name, ckey, now_ms() - t0, cb);
            return cb;
        }
    }
    float mn[3] = { 1e30f, 1e30f, 1e30f }, mx[3] = { -1e30f, -1e30f, -1e30f };
    for (int i = 0; i < nlists; i++)
        for (int t = 0; t < (lists[i].see_through ? 0 : lists[i].nt * 3); t++) {
            const float *p = lists[i].v + NLV * lists[i].tri[t] + NL_POS;
            for (int k = 0; k < 3; k++) { if (p[k] < mn[k]) mn[k] = p[k]; if (p[k] > mx[k]) mx[k] = p[k]; }
        }
    const float diag = sqrtf((mx[0] - mn[0]) * (mx[0] - mn[0]) + (mx[1] - mn[1]) * (mx[1] - mn[1]) + (mx[2] - mn[2]) * (mx[2] - mn[2]));
    uint32_t cap = 1024;
    while (cap < (uint32_t)(nt * 3 * 2)) cap <<= 1;
    col_cell *tab = (col_cell *)malloc(sizeof *tab * cap);
    memset(&g_cs, 0, sizeof g_cs);
    g_cs.p = (float *)malloc(sizeof(float) * 3 * (size_t)nt * 3);
    g_cs.f = (int *)malloc(sizeof(int) * 3 * (size_t)nt);
    if (!tab || !g_cs.p || !g_cs.f) { free(tab); cs_free(); return 0; }
    /* welding: a point two parts share becomes one vertex, so the mesh merges across them */
    const float cell = diag * 1e-6f;
    memset(tab, 0xFF, sizeof *tab * cap);
    g_col_big = 0;
    for (int i = 0; i < nlists; i++)
        for (int t = 0; t < (lists[i].see_through ? 0 : lists[i].nt); t++) {
            int id[3];
            for (int k = 0; k < 3; k++) {
                const float *p = lists[i].v + NLV * lists[i].tri[3 * t + k] + NL_POS;
                const int64_t qx = (int64_t)floorf((p[0] - mn[0]) / cell), qy = (int64_t)floorf((p[1] - mn[1]) / cell), qz = (int64_t)floorf((p[2] - mn[2]) / cell);
                const uint64_t key = (uint64_t)qx * 73856093ull ^ (uint64_t)qy * 19349663ull ^ (uint64_t)qz * 83492791ull ^ ((uint64_t)qx << 42) ^ ((uint64_t)qz << 21) ^ (uint64_t)qy;
                uint32_t h = (uint32_t)((key * 0x9E3779B97F4A7C15ull) >> 40) & (cap - 1);
                while (tab[h].id >= 0 && tab[h].key != key) h = (h + 1) & (cap - 1);
                if (tab[h].id < 0) {
                    tab[h].key = key; tab[h].id = g_cs.nv;
                    memcpy(g_cs.p + 3 * (size_t)g_cs.nv, p, sizeof(float) * 3);
                    g_cs.nv++;
                }
                id[k] = tab[h].id;
            }
            if (id[0] == id[1] || id[1] == id[2] || id[0] == id[2]) continue;
            {   /* non-floor faces spanning more than a quarter of the map are backgrounds:
                 * listed in every leaf they overflow the tree's 16-bit references. Floors
                 * stay, however big (Feldspar's wood floor has 300-unit triangles; left
                 * out, its holes stopped the player like ledges) */
                float lo[3], hi[3];
                for (int k = 0; k < 3; k++) { lo[k] = 1e30f; hi[k] = -1e30f; }
                for (int q = 0; q < 3; q++) for (int k = 0; k < 3; k++) {
                    const float c = g_cs.p[3 * (size_t)id[q] + k];
                    if (c < lo[k]) lo[k] = c;
                    if (c > hi[k]) hi[k] = c;
                }
                const float *A = g_cs.p + 3 * (size_t)id[0], *B = g_cs.p + 3 * (size_t)id[1], *C = g_cs.p + 3 * (size_t)id[2];
                const float u[3] = { B[0] - A[0], B[1] - A[1], B[2] - A[2] }, w[3] = { C[0] - A[0], C[1] - A[1], C[2] - A[2] };
                const float nx = u[1] * w[2] - u[2] * w[1], ny = u[2] * w[0] - u[0] * w[2], nz = u[0] * w[1] - u[1] * w[0];
                const float l = sqrtf(nx * nx + ny * ny + nz * nz);
                const int floor = l > 0 && ny / l > 0.7f;
                if (!floor && (hi[0] - lo[0] > (mx[0] - mn[0]) * 0.25f || hi[2] - lo[2] > (mx[2] - mn[2]) * 0.25f)) { g_col_big++; continue; }
            }
            memcpy(g_cs.f + 3 * (size_t)g_cs.nf, id, sizeof id);
            g_cs.nf++;
        }
    free(tab);
    /* Floors without headroom: an upward face with another surface less than 14
     * above its middle (a character is ~17 tall) is not stood on, e.g. the top of
     * a slab just under a ceiling (Feldspar: 10 under it). The game sets the
     * player on the highest floor under the spawn point, so such a face put the
     * player in the ceiling. */
    int noroom = 0;
    {
        const float ex = mx[0] - mn[0], ez = mx[2] - mn[2];
        const float gc = fmaxf(8.0f, fmaxf(ex, ez) / 1024.0f);
        const int gx = (int)(ex / gc) + 1, gz = (int)(ez / gc) + 1;
        int *cnt = (int *)calloc((size_t)gx * gz + 1, sizeof(int));
        uint8_t *drop = (uint8_t *)calloc((size_t)g_cs.nf + 1, 1);
        int *cells = NULL;
        long total = 0;
        for (int pass = 0; cnt && drop && pass < 2; pass++) {
            for (int f = 0; f < g_cs.nf; f++) {
                const int *tr = g_cs.f + 3 * (size_t)f;
                float lo0 = 1e30f, hi0 = -1e30f, lo2 = 1e30f, hi2 = -1e30f;
                for (int k = 0; k < 3; k++) {
                    const float *q = g_cs.p + 3 * (size_t)tr[k];
                    lo0 = fminf(lo0, q[0]); hi0 = fmaxf(hi0, q[0]); lo2 = fminf(lo2, q[2]); hi2 = fmaxf(hi2, q[2]);
                }
                const int x0 = (int)((lo0 - mn[0]) / gc), x1 = (int)((hi0 - mn[0]) / gc), z0 = (int)((lo2 - mn[2]) / gc), z1 = (int)((hi2 - mn[2]) / gc);
                for (int z = z0; z <= z1 && z < gz; z++)
                    for (int x = x0; x <= x1 && x < gx; x++) {
                        if (!pass) { cnt[(size_t)z * gx + x]++; total++; }
                        else cells[--cnt[(size_t)z * gx + x]] = f;
                    }
            }
            if (!pass) {                                          /* counts to the end of each cell's run */
                cells = (int *)malloc(sizeof(int) * (size_t)(total ? total : 1));
                if (!cells) break;
                for (size_t c = 1; c < (size_t)gx * gz; c++) cnt[c] += cnt[c - 1];
                cnt[(size_t)gx * gz] = (int)total;
            }
        }
        /* after the fill, cnt[c] is where cell c's run starts and cnt[c + 1] where it ends */
        for (int f = 0; cells && f < g_cs.nf; f++) {
            const int *tr = g_cs.f + 3 * (size_t)f;
            const float *v[3] = { g_cs.p + 3 * (size_t)tr[0], g_cs.p + 3 * (size_t)tr[1], g_cs.p + 3 * (size_t)tr[2] };
            double n[3];
            cs_normal(v, n);
            const double l = sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
            if (!(l > 0 && n[1] / l > 0.7)) continue;
            const float cx = (v[0][0] + v[1][0] + v[2][0]) / 3, cy = (v[0][1] + v[1][1] + v[2][1]) / 3, cz = (v[0][2] + v[1][2] + v[2][2]) / 3;
            const int x = (int)((cx - mn[0]) / gc), z = (int)((cz - mn[2]) / gc);
            if (x < 0 || x >= gx || z < 0 || z >= gz) continue;
            const size_t c = (size_t)z * gx + x;
            for (int r = cnt[c]; r < cnt[c + 1]; r++) {
                const int g = cells[r];
                if (g == f) continue;
                const int *tg = g_cs.f + 3 * (size_t)g;
                const float *w[3] = { g_cs.p + 3 * (size_t)tg[0], g_cs.p + 3 * (size_t)tg[1], g_cs.p + 3 * (size_t)tg[2] };
                double m[3];
                cs_normal(w, m);
                const double ml = sqrt(m[0] * m[0] + m[1] * m[1] + m[2] * m[2]);
                if (!(ml > 0 && fabs(m[1]) / ml > 0.3)) continue;
                const double d1 = (cx - w[1][0]) * (w[0][2] - w[1][2]) - (w[0][0] - w[1][0]) * (cz - w[1][2]);
                const double d2 = (cx - w[2][0]) * (w[1][2] - w[2][2]) - (w[1][0] - w[2][0]) * (cz - w[2][2]);
                const double d3 = (cx - w[0][0]) * (w[2][2] - w[0][2]) - (w[2][0] - w[0][0]) * (cz - w[0][2]);
                if ((d1 < 0 || d2 < 0 || d3 < 0) && (d1 > 0 || d2 > 0 || d3 > 0)) continue;
                const double h = w[0][1] - (m[0] * (cx - w[0][0]) + m[2] * (cz - w[0][2])) / m[1] - cy;
                if (h > 0.5 && h < 14.0) { drop[f] = 1; break; }
            }
        }
        int m = 0;
        for (int f = 0; cells && f < g_cs.nf; f++) {
            if (drop[f]) { noroom++; continue; }
            if (m != f) memcpy(g_cs.f + 3 * (size_t)m, g_cs.f + 3 * (size_t)f, sizeof(int) * 3);
            m++;
        }
        if (cells) g_cs.nf = m;
        free(cnt); free(drop); free(cells);
    }
    fprintf(stderr, "models: %s: collision: %d floors without headroom left out\n", name, noroom);
    /* Steps as ramps: a riser (a steep face lower than 8) with floor just behind
     * its top edge at its top and floor just in front of its bottom edge at its
     * bottom has its bottom edge moved out over the floor below (1.5 x its
     * height, the lower side), so the step is a slope (about 34 degrees, a floor
     * to the game) walked up smoothly; as risers the game lifted the player onto
     * each step in one frame. The floor is looked up as surfaces, not shared
     * vertices (stairs are often separate pieces, curved ones cut differently
     * from their treads), and which side is lower comes from it, not from the
     * winding. Risers from 4 to 8 are ramps when another riser facing the same
     * way is the next step up or down (a flight, not a planter or a stage edge). */
    int ramps = 0;
    {
        float *push = (float *)calloc((size_t)g_cs.nv * 3 + 3, sizeof(float));
        int *npush = (int *)calloc((size_t)g_cs.nv + 1, sizeof(int));
        float *rs = NULL;                                               /* risers 4..8: face, x, z, y0, y1, lower side x, z */
        int nrs = 0, caprs = 0;
        fl_grid fg;
        const int have_fg = fl_grid_build(&fg, mn, mx);
        for (int f = 0; have_fg && push && npush && f < g_cs.nf; f++) {
            const int *tr = g_cs.f + 3 * (size_t)f;
            const float *v[3] = { g_cs.p + 3 * (size_t)tr[0], g_cs.p + 3 * (size_t)tr[1], g_cs.p + 3 * (size_t)tr[2] };
            double n[3];
            cs_normal(v, n);
            const double l = sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]), hl = sqrt(n[0] * n[0] + n[2] * n[2]);
            if (l <= 0 || hl < 0.7 * l) continue;                     /* only steep faces */
            const float y0 = fminf(v[0][1], fminf(v[1][1], v[2][1])), y1 = fmaxf(v[0][1], fmaxf(v[1][1], v[2][1]));
            const float h = y1 - y0;
            if (h >= 8.0f || h < 0.05f) continue;
            float tm[2] = { 0, 0 }, bm[2] = { 0, 0 };
            int nt = 0, nb = 0, mid = 0;
            for (int k = 0; k < 3; k++) {
                if (v[k][1] <= y0 + h * 0.25f) { bm[0] += v[k][0]; bm[1] += v[k][2]; nb++; }
                else if (v[k][1] >= y1 - h * 0.25f) { tm[0] += v[k][0]; tm[1] += v[k][2]; nt++; }
                else mid = 1;
            }
            if (mid || !nt || !nb) continue;
            tm[0] /= nt; tm[1] /= nt; bm[0] /= nb; bm[1] /= nb;
            const float nx = (float)(n[0] / hl), nz = (float)(n[2] / hl);
            float side = 0;                                              /* toward the lower floor */
            for (int s = 1; s >= -1 && !side; s -= 2)
                if (fl_grid_at(&fg, tm[0] - s * nx * 0.4f, tm[1] - s * nz * 0.4f, y1, 0.35f) &&
                    fl_grid_at(&fg, bm[0] + s * nx * 0.4f, bm[1] + s * nz * 0.4f, y0, 0.35f)) side = (float)s;
            if (!side) continue;
            const float dx = side * nx, dz = side * nz;
            if (h >= 4.0f) {                                             /* a flight: a riser one step up or down */
                if (nrs == caprs) { caprs = caprs ? caprs * 2 : 1024; float *q = (float *)realloc(rs, sizeof(float) * 7 * (size_t)caprs); if (!q) continue; rs = q; }
                float *r = rs + 7 * (size_t)nrs++;
                r[0] = (float)f; r[1] = (v[0][0] + v[1][0] + v[2][0]) / 3; r[2] = (v[0][2] + v[1][2] + v[2][2]) / 3;
                r[3] = y0; r[4] = y1; r[5] = dx; r[6] = dz;
                continue;
            }
            for (int k = 0; k < 3; k++) {
                if (v[k][1] > y0 + h * 0.25f) continue;                /* its bottom edge */
                push[3 * (size_t)tr[k] + 0] += dx * 1.5f * h;
                push[3 * (size_t)tr[k] + 2] += dz * 1.5f * h;
                npush[tr[k]]++;
            }
            ramps++;
        }
        if (have_fg) fl_grid_free(&fg);
        for (int i = 0; push && npush && i < nrs; i++) {                 /* the taller risers: in a flight? */
            const float *r = rs + 7 * (size_t)i, h = r[4] - r[3];
            int flight = 0;
            for (int j = 0; j < nrs && !flight; j++) {
                const float *o = rs + 7 * (size_t)j;
                if (j == i || r[5] * o[5] + r[6] * o[6] < 0.9f) continue;
                const int up = fabsf(o[3] - r[4]) < 0.5f * h, down = fabsf(o[4] - r[3]) < 0.5f * h;
                if (!up && !down) continue;
                const float dx = o[1] - r[1], dz = o[2] - r[2];
                const float along = -(dx * r[5] + dz * r[6]), across = fabsf(dx * r[6] - dz * r[5]);
                if (across < 3.0f * h && (up ? along > 0.2f * h && along < 3.0f * h : along < -0.2f * h && along > -3.0f * h)) flight = 1;
            }
            if (!flight) continue;
            const int *tr = g_cs.f + 3 * (size_t)(int)r[0];
            for (int k = 0; k < 3; k++) {
                if (g_cs.p[3 * (size_t)tr[k] + 1] > r[3] + h * 0.25f) continue;
                push[3 * (size_t)tr[k] + 0] += r[5] * 1.5f * h;
                push[3 * (size_t)tr[k] + 2] += r[6] * 1.5f * h;
                npush[tr[k]]++;
            }
            ramps++;
        }
        free(rs);
        for (int v = 0; push && npush && v < g_cs.nv; v++)
            if (npush[v]) { g_cs.p[3 * (size_t)v] += push[3 * (size_t)v] / npush[v]; g_cs.p[3 * (size_t)v + 2] += push[3 * (size_t)v + 2] / npush[v]; }
        free(push); free(npush);
    }
    fprintf(stderr, "models: %s: collision: %d low risers made ramps\n", name, ramps);
    {
        int nwalls = 0;
        const int nf0 = g_cs.nf;
        const int cut = cs_cut_floors(mn, mx, &nwalls);
        fprintf(stderr, "models: %s: collision: floor cut by %d faces standing on it: %d faces -> %d (%d floor pieces dropped), %d vertices\n",
                name, nwalls, nf0, g_cs.nf, cut, g_cs.nv);
    }
    g_cs.q = (double *)calloc((size_t)g_cs.nv * 10, sizeof(double));
    g_cs.alive = (uint8_t *)malloc((size_t)g_cs.nv + 1);
    g_cs.ver = (uint16_t *)calloc((size_t)g_cs.nv + 1, sizeof(uint16_t));
    g_cs.vf = (col_vf *)calloc((size_t)g_cs.nv + 1, sizeof(col_vf));
    g_cs.dead = (uint8_t *)calloc((size_t)g_cs.nf + 1, 1);
    cs_side *sides = (cs_side *)malloc(sizeof(cs_side) * 3 * (size_t)(g_cs.nf ? g_cs.nf : 1));
    if (!g_cs.q || !g_cs.alive || !g_cs.ver || !g_cs.vf || !g_cs.dead || !sides) { free(sides); cs_free(); return 0; }
    memset(g_cs.alive, 1, (size_t)g_cs.nv + 1);
    g_cs.live = g_cs.nf;
    g_cs.span_x = (mx[0] - mn[0]) / 16.0f;
    g_cs.span_z = (mx[2] - mn[2]) / 16.0f;
    for (int f = 0; f < g_cs.nf; f++) {                           /* each face's plane, weighted by its area */
        const int *t = g_cs.f + 3 * (size_t)f;
        const float *v[3] = { g_cs.p + 3 * (size_t)t[0], g_cs.p + 3 * (size_t)t[1], g_cs.p + 3 * (size_t)t[2] };
        double n[3];
        cs_normal(v, n);
        const double l = sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
        for (int k = 0; k < 3; k++) {
            if (l > 0) cs_plane(t[k], n[0] / l, n[1] / l, n[2] / l, -(n[0] * v[0][0] + n[1] * v[0][1] + n[2] * v[0][2]) / l, l * 0.5);
            cs_vf_add(t[k], f);
            const int a = t[k], b = t[(k + 1) % 3];
            sides[3 * (size_t)f + k].key = a < b ? (uint64_t)a << 32 | (uint32_t)b : (uint64_t)b << 32 | (uint32_t)a;
            sides[3 * (size_t)f + k].f = f;
        }
    }
    qsort(sides, 3 * (size_t)g_cs.nf, sizeof *sides, cs_side_cmp);
    int open = 0;
    for (size_t i = 0; i < 3 * (size_t)g_cs.nf; ) {               /* open edges: a plane across them, standing on the face */
        size_t j = i + 1;
        while (j < 3 * (size_t)g_cs.nf && sides[j].key == sides[i].key) j++;
        if (j - i == 1) {
            const int a = (int)(sides[i].key >> 32), b = (int)(uint32_t)sides[i].key;
            const int *t = g_cs.f + 3 * (size_t)sides[i].f;
            const float *v[3] = { g_cs.p + 3 * (size_t)t[0], g_cs.p + 3 * (size_t)t[1], g_cs.p + 3 * (size_t)t[2] };
            double n[3];
            cs_normal(v, n);
            const float *pa = g_cs.p + 3 * (size_t)a, *pb = g_cs.p + 3 * (size_t)b;
            const double e[3] = { pb[0] - pa[0], pb[1] - pa[1], pb[2] - pa[2] };
            double s[3] = { e[1] * n[2] - e[2] * n[1], e[2] * n[0] - e[0] * n[2], e[0] * n[1] - e[1] * n[0] };
            const double sl = sqrt(s[0] * s[0] + s[1] * s[1] + s[2] * s[2]);
            if (sl > 0) {
                for (int k = 0; k < 3; k++) s[k] /= sl;
                const double d = -(s[0] * pa[0] + s[1] * pa[1] + s[2] * pa[2]), w = 10.0 * (e[0] * e[0] + e[1] * e[1] + e[2] * e[2]);
                cs_plane(a, s[0], s[1], s[2], d, w);
                cs_plane(b, s[0], s[1], s[2], d, w);
            }
            open++;
        }
        i = j;
    }
    free(sides);
    for (int f = 0; f < g_cs.nf; f++)
        for (int k = 0; k < 3; k++) cs_push(g_cs.f[3 * (size_t)f + k], g_cs.f[3 * (size_t)f + (k + 1) % 3]);
    fprintf(stderr, "models: %s: collision source: %ld triangles -> %d faces, %d vertices welded, %d open edges, %d background faces out, %ld see-through triangles left out\n",
            name, nt, g_cs.nf, g_cs.nv, open, g_col_big, nsee);
    int ok = 0, target = 28000;
    for (int round = 0; round < 24 && !ok; round++) {
        col_free();
        const int before = g_cs.live;
        cs_decimate(target);
        if (!cs_compact()) break;
        /* walls lower than a step (trims, risers, ledge edges; a character is ~17 units
         * tall) are left out: drawn detail, not walls (Clad 6's own walls are all tall) */
        int low = 0, m = 0;
        for (int f = 0; f < g_ncf; f++) {
            const int *t = g_cf + 3 * f;
            const float *A = g_cv + 3 * t[0], *B = g_cv + 3 * t[1], *C = g_cv + 3 * t[2];
            const float u[3] = { B[0] - A[0], B[1] - A[1], B[2] - A[2] }, w[3] = { C[0] - A[0], C[1] - A[1], C[2] - A[2] };
            const float nx = u[1] * w[2] - u[2] * w[1], ny = u[2] * w[0] - u[0] * w[2], nz = u[0] * w[1] - u[1] * w[0];
            const float l = sqrtf(nx * nx + ny * ny + nz * nz);
            const float y0 = fminf(A[1], fminf(B[1], C[1])), y1 = fmaxf(A[1], fmaxf(B[1], C[1]));
            if (!(l > 0 && ny / l > 0.7f) && y1 - y0 < 4.0f) { low++; continue; }
            if (m != f) memcpy(g_cf + 3 * m, t, sizeof(int) * 3);
            m++;
        }
        g_ncf = m;
        fprintf(stderr, "models: %s: collision round %d: %d faces, %d vertices (target %d), %d walls lower than 4 left out\n", name, round, g_ncf, g_ncv, target, low);
        if (g_ncv > 65000 || g_ncf > 65000) {
            if (g_cs.live >= before && round) break;                /* nothing left to merge */
            target = (int)(g_ncf * 0.85f);
            continue;
        }
        g_col_over = 0;
        int *all = (int *)malloc(sizeof(int) * (size_t)(g_ncf ? g_ncf : 1));
        if (!all) break;
        for (int i = 0; i < g_ncf; i++) all[i] = i;
        float a0 = 1e30f, a1 = -1e30f, b0 = 1e30f, b1 = -1e30f;
        for (int v = 0; v < g_ncv; v++) {
            const float za = g_cv[3 * v + 2], xb = g_cv[3 * v];
            if (za < a0) a0 = za; if (za > a1) a1 = za;
            if (xb < b0) b0 = xb; if (xb > b1) b1 = xb;
        }
        g_col_minq = ((a1 - a0) > (b1 - b0) ? (a1 - a0) : (b1 - b0)) / 128.0f;
        for (g_col_maxdepth = 7; g_col_maxdepth >= 4; g_col_maxdepth--) {     /* shallower first: fewer copies of big faces */
            free(g_cn); free(g_cl); free(g_cr); g_cn = NULL; g_cl = NULL; g_cr = NULL;
            g_ncn = g_ncl = g_ncr = 0; g_capcn = g_capcl = g_capcr = 0; g_col_over = 0;
            col_build(all, g_ncf, a0, b0, a1, b1, 0, 1);
            fprintf(stderr, "models: %s: collision tree depth %d: %d nodes, %d leaves, %d refs%s\n", name, g_col_maxdepth, g_ncn, g_ncl, g_ncr, g_col_over ? " -- over a 16-bit limit" : "");
            if (!g_col_over) break;
        }
        free(all);
        if (g_col_over && g_cs.live >= before && round) break;   /* nothing left to merge */
        target = (int)(g_ncf * 0.85f);                            /* (when it did not fit) */
        if (g_col_over) continue;
        ok = 1;
        /* the file, laid out as Clad 6's (absolute pointers) */
        const uint32_t o_nodes = 0x10, o_leaves = o_nodes + (uint32_t)g_ncn * 28u, o_refs = o_leaves + (uint32_t)g_ncl * 4u;
        const uint32_t o_qhdr = (o_refs + (uint32_t)g_ncr * 2u + 3u) & ~3u, o_qua = o_qhdr + 32u, o_verts = o_qua + 8u;
        const uint32_t o_faces = o_verts + (uint32_t)g_ncv * 12u, o_pre = o_faces + (uint32_t)g_ncf * 16u, o_obj = o_pre + 8u;
        const uint32_t total = o_obj + 4u * 12u;          /* object: 12 words, the last the quadtree list */
        const uint32_t base = pool_alloc(total);
        if (!base) { ok = 0; break; }
        psp_write32(base + 0, 0x0052554Eu);                       /* "NUR\0" */
        psp_write32(base + 4, total - 16u);
        psp_write32(base + 8, o_obj);
        psp_write32(base + 12, 0);
        for (int i = 0; i < g_ncn; i++) memcpy(psp_mem_ptr(base + o_nodes + (uint32_t)i * 28u, 28), g_cn + i * 28, 28);
        for (int i = 0; i < g_ncl * 2; i++) psp_write16(base + o_leaves + (uint32_t)i * 2u, g_cl[i]);
        for (int i = 0; i < g_ncr; i++) psp_write16(base + o_refs + (uint32_t)i * 2u, g_cr[i]);
        psp_write32(base + o_qhdr + 0, (uint32_t)g_ncn);
        psp_write32(base + o_qhdr + 4, (uint32_t)g_ncl);
        psp_write32(base + o_qhdr + 8, base + o_nodes);
        psp_write32(base + o_qhdr + 12, base + o_leaves);
        psp_write32(base + o_qhdr + 16, (uint32_t)g_ncr);
        psp_write32(base + o_qhdr + 20, base + o_refs);
        psp_write_f32(base + o_qhdr + 24, a1 - a0);
        psp_write_f32(base + o_qhdr + 28, b1 - b0);
        psp_write32(base + o_qua + 0, 0x00617571u);               /* "qua" */
        psp_write32(base + o_qua + 4, base + o_qhdr);
        for (int v = 0; v < g_ncv; v++) for (int k = 0; k < 3; k++) psp_write_f32(base + o_verts + (uint32_t)v * 12u + (uint32_t)k * 4u, g_cv[3 * v + k]);
        int floors = 0;
        for (int f = 0; f < g_ncf; f++) {
            const int *t = g_cf + 3 * f;
            const float *A = g_cv + 3 * t[0], *B = g_cv + 3 * t[1], *C = g_cv + 3 * t[2];
            const float u[3] = { B[0] - A[0], B[1] - A[1], B[2] - A[2] }, w[3] = { C[0] - A[0], C[1] - A[1], C[2] - A[2] };
            const float nx = u[1] * w[2] - u[2] * w[1], ny = u[2] * w[0] - u[0] * w[2], nz = u[0] * w[1] - u[1] * w[0];
            const float l = sqrtf(nx * nx + ny * ny + nz * nz);
            const int floor = l > 0 && ny / l > 0.7f;                 /* 0xFFFF floor, 0xFFFC wall / ceiling (Clad 6) */
            floors += floor;
            const uint32_t fo = base + o_faces + (uint32_t)f * 16u;
            psp_write16(fo + 0, (uint16_t)t[0]); psp_write16(fo + 2, (uint16_t)t[1]); psp_write16(fo + 4, (uint16_t)t[2]); psp_write16(fo + 6, 0);
            psp_write32(fo + 8, floor ? 0xFFFFu : 0xFFFCu);
            psp_write32(fo + 12, 0xFFFFFFFFu);
        }
        psp_write32(base + o_pre + 0, 0);
        psp_write32(base + o_pre + 4, base + o_qua);
        float vmn[3] = { 1e30f, 1e30f, 1e30f }, vmx[3] = { -1e30f, -1e30f, -1e30f };
        for (int v = 0; v < g_ncv; v++) for (int k = 0; k < 3; k++) { const float c = g_cv[3 * v + k]; if (c < vmn[k]) vmn[k] = c; if (c > vmx[k]) vmx[k] = c; }
        psp_write32(base + o_obj + 0, (uint32_t)g_ncv);
        psp_write32(base + o_obj + 4, base + o_verts);
        psp_write32(base + o_obj + 8, (uint32_t)g_ncf);
        psp_write32(base + o_obj + 12, base + o_faces);
        for (int k = 0; k < 3; k++) { psp_write_f32(base + o_obj + 16 + (uint32_t)k * 4u, vmn[k]); psp_write_f32(base + o_obj + 28 + (uint32_t)k * 4u, vmx[k]); }
        psp_write32(base + o_obj + 40, 1);                /* one quadtree in the list ... */
        psp_write32(base + o_obj + 44, base + o_pre);     /* ... {0, ptr 'qua'} (Clad 6: file+0xCE24) */
        g_rev_collision_obj = base + o_obj;          /* the game is handed the object, not the file */
        if (g_data_dir[0]) {                         /* a copy in dumps (pointers are guest addresses from `base`) */
            char path[800];
            snprintf(path, sizeof path, "%s/dumps/revised_collision_%08X.unr", g_data_dir, base);
            FILE *cf = fopen(path, "wb");
            if (cf) { fwrite(psp_mem_ptr(base, total), 1, total, cf); fclose(cf); }
            fprintf(stderr, "models: %s: collision saved to %s\n", name, cf ? path : "(could not write)");
        }
        col_cache_save(ckey, name, base, total);
        fprintf(stderr, "models: %s: collision built: %ld triangles -> %d faces (%d floors), %d vertices (from %d welded faces), %d nodes, %d leaves, %d face refs (depth %d), %d background faces left out, %u bytes at 0x%08X\n",
                name, nt, g_ncf, floors, g_ncv, g_cs.nf, g_ncn, g_ncl, g_ncr, g_col_maxdepth, g_col_big, total, base);
        col_free();
        cs_free();
        return base;
    }
    fprintf(stderr, "models: %s: collision NOT built (did not fit the format's 16-bit limits)\n", name);
    col_free();
    cs_free();
    return 0;
}

/* The game builds a field's collision object from its collision.unr: a
 * pack map's own (built as it imported) goes in instead of the package's. */
/* The renderer clips (GL, D3D11): the game's CPU near-plane clip is skipped for
 * every model (modelx_set_gpu_clips). */
static int g_gpu_clips;
void modelx_set_gpu_clips(int on) {
    g_gpu_clips = on != 0;
    fprintf(stderr, "models: the game's CPU near-plane clip %s\n", on ? "skipped (the renderer clips)" : "used");
}

/* 0x08D8CA6C(mesh, ...): draws one vertex list of a model. With the render
 * state's bit 0x02000000 (*(*(0x08FA970C + 24) + 68)) it sends strips that
 * reach the camera through the game's CPU near-plane clip (0x08D8C300), which
 * rebuilds them from the list's 16-bit positions in emulated VFPU code (slow;
 * beside a pack map drawn at full precision their edges no longer met).
 * With a renderer that clips, lists are drawn whole. */
#define REV_RENDER_STATE 0x08FA970Cu
static void hook_list_draw(void (*original)(void)) {
    /* the list's descriptor (instances have copies) and its vertex data at +0x14:
     * a pack map's data is what psp_gpu_pos_override_add was given */
    const uint32_t vl = ok_ptr(psp_cpu.r[4], 8) ? psp_read32(psp_cpu.r[4] + 4) : 0;
    const uint32_t data = ok_ptr(vl, 0x18) ? psp_read32(vl + 0x14) : 0;
    const int rev = data && psp_gpu_pos_override_has(data);
    const uint32_t rs = g_gpu_clips ? psp_read32(REV_RENDER_STATE + 24) : 0;
    const uint32_t fl = ok_ptr(rs, 72) ? psp_read32(rs + 68) : 0;
    g_ld_calls++; g_ld_rev += rev; g_ld_unclip += (fl & 0x02000000u) != 0;
    if ((fl & 0x02000000u) && now_ms() - g_ld_t > 10000.0) {
        g_ld_t = now_ms();
        fprintf(stderr, "models: lists drawn %llu (of a pack map %llu), the CPU clip skipped for %llu\n",
                (unsigned long long)g_ld_calls, (unsigned long long)g_ld_rev, (unsigned long long)g_ld_unclip);
    }
    if (fl & 0x02000000u) {
        psp_write32(rs + 68, fl & ~0x02000000u);
        original();
        psp_write32(rs + 68, psp_read32(rs + 68) | 0x02000000u);
        return;
    }
    original();
}

/* 0x08D8BA7C(..., ..., leaf): the view test of one leaf of a model's tree
 * (0x08D92D80 draws the leaf). Low half nonzero: outside, not drawn; zero:
 * inside, drawn directly (0x08D8A3F8); otherwise it crosses the view's edges and
 * goes through the CPU clip (0x08D8BCD8), which rebuilds the strips from their
 * 16-bit positions in emulated VFPU code: on a big pack map that was most of
 * the frame (30 fps) and its strips no longer met the full-precision ones
 * (seams). With a renderer that clips, crossing leaves count as inside. The
 * list being drawn is at 0x08EE2620 (its vertex data at +0x14). */
#define CUR_VLIST 0x08EE2620u
static uint64_t g_lt_cross, g_lt_rev;
static double g_lt_t;
static void hook_leaf_test(void (*original)(void)) {
    original();
    const uint32_t v = psp_cpu.r[2];
    if (!g_gpu_clips || !v || (v & 0xFFFFu)) return;
    psp_cpu.r[2] = 0;
    g_lt_cross++;
    const uint32_t vl = psp_read32(CUR_VLIST);
    const uint32_t data = ok_ptr(vl, 0x18) ? psp_read32(vl + 0x14) : 0;
    if (data && psp_gpu_pos_override_has(data)) g_lt_rev++;
    if (now_ms() - g_lt_t > 10000.0) {
        g_lt_t = now_ms();
        fprintf(stderr, "models: %llu model leaves crossing the view drawn without the CPU clip (%llu of a pack map)\n",
                (unsigned long long)g_lt_cross, (unsigned long long)g_lt_rev);
    }
}

static void hook_collision_new(void (*original)(void)) {
    const uint32_t ob = psp_cpu.r[5];
    if (g_npack && g_rev_collision) {
        fprintf(stderr, "models: collision: the pack map's own (object 0x%08X) instead of the package's (0x%08X)\n", g_rev_collision_obj, ob);
        psp_cpu.r[5] = g_rev_collision_obj;
        g_rev_collision = 0;
    } else
        fprintf(stderr, "models: collision: object 0x%08X (%u vertices, %u faces)\n", ob, ob ? psp_read32(ob) : 0, ob ? psp_read32(ob + 8) : 0);
    original();
}

/* The model at `obj` rebuilt from `path`; the new object, or 0. */
/* A pack map's own material for glTF material `gm`: a copy of the game's
 * material `tmpl` (its colours, texture function, UV scale and texture), with the
 * drawing set from the glTF alpha mode (OPAQUE: no blending or alpha test, depth
 * written; MASK: alpha test at the cutoff; BLEND: blended, depth not written).
 * Own blocks, so nothing of the package's (its lights' additive blending, their
 * scrolling animations, which find materials by number) reaches the map.
 * A material block: flags, commands up to RET, the texture number, 0x20 bytes. */
/* A BLEND material whose texture's pixels are (nearly) all fully opaque or fully
 * clear is a cut-out (foliage, lattices): drawn blended without depth its parts
 * showed through each other; drawn as MASK they sort by depth. Real
 * translucency (glass) keeps BLEND. */
static int cutout_texture(const glb *g, const js *gm) {
    const int ti = js_int(js_get(js_get(js_get(gm, "pbrMetallicRoughness"), "baseColorTexture"), "index"), -1);
    const int src = ti >= 0 ? js_int(js_get(js_at(js_get(g->root, "textures"), ti), "source"), -1) : -1;
    size_t n = 0;
    const uint8_t *png = src >= 0 ? glb_image_bytes(g, src, &n) : NULL;
    int w = 0, h = 0;
    uint8_t *rgba = png ? png_decode(png, n, &w, &h) : NULL;
    if (!rgba) return 0;
    long part = 0, clear = 0;
    const long np = (long)w * h;
    for (long i = 0; i < np; i++) { const uint8_t a = rgba[4 * i + 3]; part += a > 24 && a < 232; clear += a <= 24; }
    free(rgba);
    return np > 0 && clear > 0 && part * 20 < np;                /* under 5% partly clear */
}

static uint32_t own_material(uint32_t tmpl, const js *gm, const glb *g) {
    if (!ok_ptr(tmpl, 0x200)) return 0;
    uint32_t end = 0;
    for (uint32_t k = 0x0C; k + 4 < 0x200 && !end; k += 4)
        if (psp_read32(tmpl + k) == 0x0B000000u) {
            const uint32_t tx = psp_read32(tmpl + k + 4);
            if (tx < MAXTEX || tx == 0xFFFFFFFFu) end = k;
        }
    if (!end) return 0;
    const uint32_t size = end + 8 + 0x20;
    const uint32_t m = pool_alloc(size);
    if (!m) return 0;
    for (uint32_t k = 0; k < size; k += 4) psp_write32(m + k, ok_ptr(tmpl + k, 4) ? psp_read32(tmpl + k) : 0);
    const char *am = js_str(js_get(gm, "alphaMode"));
    int mode = am && !strcmp(am, "MASK") ? 1 : am && !strcmp(am, "BLEND") ? 2 : 0;
    if (mode == 2 && cutout_texture(g, gm)) {
        mode = 1;
        fprintf(stderr, "models: material %s: BLEND with a cut-out texture, drawn as MASK\n", js_str(js_get(gm, "name")) ? js_str(js_get(gm, "name")) : "?");
    }
    float cut = 0.5f;
    if (mode == 1) { const js *c = js_get(gm, "alphaCutoff"); if (c) cut = (float)js_num(c, 0.5); }
    const uint32_t aref = mode == 1 ? (uint32_t)(cut * 255.0f + 0.5f) : 0;
    for (uint32_t k = 0x0C; k < end; k += 4) {
        const uint32_t cmd = psp_read32(m + k) >> 24;
        if (cmd == 0x21) psp_write32(m + k, 0x21000000u | (mode == 2));                  /* blending */
        else if (cmd == 0x22) psp_write32(m + k, 0x22000000u | (mode != 0));             /* alpha test */
        else if (cmd == 0xDB) psp_write32(m + k, 0xDBFF0006u | (aref << 8));             /* passes above aref */
        else if (cmd == 0xDF) psp_write32(m + k, 0xDF000032u);                           /* src alpha, 1 - src alpha */
        else if (cmd == 0xE7) psp_write32(m + k, 0xE7000000u | (mode == 2));             /* depth not written: blended */
    }
    const uint32_t fl = psp_read32(m);                                                    /* flags: 4 = blended */
    psp_write32(m, mode == 2 ? fl | 4u : fl & ~4u);
    return m;
}

static uint32_t import_model(const char *path, uint32_t obj, const rec *r) {
    const char *name = r->name;
    glb g;
    const double tg = now_ms();
    if (glb_get(path, &g) != 0) { fprintf(stderr, "models: %s: not a GLB file I can read\n", path); return 0; }
    if (g_queue_rev) fprintf(stderr, "models: %s: GLB ready in %.1f ms (read ahead: near 0)\n", path, now_ms() - tg);
    const int nmat = (int)psp_read32(obj + 0x10), nvl = (int)psp_read32(obj + 0x18), nnode = (int)psp_read32(obj + 0x28);
    const uint32_t mats = psp_read32(obj + 0x14), vls = psp_read32(obj + 0x1C), nodesp = psp_read32(obj + 0x30);
    const int nsub = (int)psp_read32(obj + 0x38);
    const uint32_t subs = psp_read32(obj + 0x3C);
    uint32_t newobj = 0;
    newlist *lists = NULL;
    int nlists = 0;
    static int imatrix[MAXN], parent[MAXN], mat_sub[1024], mat_node[1024];
    int *game_of = NULL, *gparent = NULL, *named = NULL, *gmat_of = NULL;
    char *moved = NULL;
    float (*gw)[16] = NULL;                   /* glTF nodes' rest worlds */
    static float bindw[MAXN][16];                /* the game's nodes' bind worlds */
    int nmoved = 0, nforeign = 0;
    if (nnode <= 0 || nnode > MAXN || nsub <= 0 || nsub > 16 || nvl <= 0 || nmat <= 0) goto out;

    /* the game's nodes: palette index, parent; templates for rigid / skinned lists */
    for (int i = 0; i < nnode; i++) {
        imatrix[i] = (int16_t)psp_read16(nodesp + (uint32_t)i * 0x90 + 4);
        parent[i] = (int16_t)psp_read16(nodesp + (uint32_t)i * 0x90 + 6);
    }
    uint32_t tmpl_rigid = 0, tmpl_skin = 0, tmpl_rigid_t = 0, tmpl_skin_t = 0;
    for (int i = 0; i < nvl; i++) {
        const uint32_t t = psp_read32(vls + (uint32_t)i * 8), v = psp_read32(vls + (uint32_t)i * 8 + 4);
        if (psp_read32(v + 0x1C)) { if (!tmpl_skin) { tmpl_skin = v; tmpl_skin_t = t; } }
        else if (!tmpl_rigid) { tmpl_rigid = v; tmpl_rigid_t = t; }
    }
    if (!tmpl_rigid) { tmpl_rigid = tmpl_skin; tmpl_rigid_t = tmpl_skin_t; }
    if (!tmpl_skin) { tmpl_skin = tmpl_rigid; tmpl_skin_t = tmpl_rigid_t; }
    /* The game's rigid lists carry no normals (maps: vertex type 0x11A): then a
     * vertex's normal is not kept, so vertices that differ only by it (a GLB's
     * flat shading) are one, and triangles share them -- long strips, fewer
     * vertices. */
    const int rigid_no_nrm = tmpl_rigid && !(psp_read32(tmpl_rigid + 4) & 0x60u);
    /* where each material was used: its sub-object, the node its meshsets name */
    int skin_node = 0;
    for (int i = 0; i < 1024; i++) { mat_sub[i] = -1; mat_node[i] = -1; }
    for (int s = 0; s < nsub; s++) {
        const uint32_t so = subs + (uint32_t)s * 0x14, msl = psp_read32(so + 8);
        const int nms = (int)psp_read32(so + 4);
        for (int m = 0; m < nms && m < 4096; m++) {
            const uint32_t ms = msl + (uint32_t)m * 0x24;
            const int im = (int)psp_read32(ms + 24), in = (int)psp_read32(ms + 16), iv = (int)psp_read32(ms + 28);
            if (im >= 0 && im < 1024 && mat_sub[im] < 0) { mat_sub[im] = s; mat_node[im] = in; }
            if (iv >= 0 && iv < nvl && psp_read32(psp_read32(vls + (uint32_t)iv * 8 + 4) + 0x1C)) skin_node = in;
        }
    }

    /* The game material of each meshset, in the order EXTRACT MODELS writes them
     * as meshes: a GLB from before materials carried their number (extras) has
     * one mesh per meshset, and that order is how its materials are known. */
    static int ms_mat[8192], ms_num[8192], ms_vl[8192], ms_sub[8192];
    static uint32_t ms_addr[8192];
    int nms_all = 0;
    for (int s = 0; s < nsub; s++) {
        const uint32_t so = subs + (uint32_t)s * 0x14, msl = psp_read32(so + 8);
        const int nms = (int)psp_read32(so + 4);
        for (int m = 0; m < nms && m < 4096 && nms_all < 8192; m++) {
            const int iv = (int)psp_read32(msl + (uint32_t)m * 0x24 + 28);
            if (iv < 0 || iv >= nvl) continue;
            ms_num[nms_all] = (int)psp_read32(msl + (uint32_t)m * 0x24 + 32);
            ms_vl[nms_all] = iv;
            ms_sub[nms_all] = s;
            ms_addr[nms_all] = msl + (uint32_t)m * 0x24;
            ms_mat[nms_all++] = (int)psp_read32(msl + (uint32_t)m * 0x24 + 24);
        }
    }
    const js *gmeshes = js_get(g.root, "meshes");
    const int by_order = gmeshes && gmeshes->n == nms_all;

    /* glTF nodes -> game nodes; parents */
    const js *gn = js_get(g.root, "nodes");
    const int ngn = gn ? gn->n : 0;
    game_of = (int *)malloc(sizeof(int) * (size_t)(ngn + 1));
    gparent = (int *)malloc(sizeof(int) * (size_t)(ngn + 1));
    named = (int *)malloc(sizeof(int) * (size_t)(ngn + 1));
    moved = (char *)calloc((size_t)ngn + 1, 1);
    for (int i = 0; i < ngn; i++) {
        const char *nm = js_str(js_get(js_at(gn, i), "name"));
        int k = -1;
        named[i] = nm && sscanf(nm, "node%d", &k) == 1;
        if (!named[i] || k < 0 || k >= nnode) k = -1;
        game_of[i] = k; gparent[i] = -1;
    }
    for (int i = 0; i < ngn; i++) {
        const js *ch = js_get(js_at(gn, i), "children");
        for (int c = 0; ch && c < ch->n; c++) { const int k = js_int(js_at(ch, c), -1); if (k >= 0 && k < ngn) gparent[k] = i; }
    }
    const js *joints = js_get(js_at(js_get(g.root, "skins"), 0), "joints");
    const js *gmats = js_get(g.root, "materials");

    /* The skeleton. A named node should sit where the game's node of that number does;
     * when it doesn't (a GLB from another model), it is matched to the game's nearest
     * node (bones: the nearest with a matrix) and what hangs on it is re-posed onto it. */
    gw = (float (*)[16])malloc(sizeof *gw * (size_t)(ngn + 1));
    {
        for (int i = 0; i < nnode; i++) {
            float inv[16];
            for (int k = 0; k < 16; k++) inv[k] = rf(nodesp + (uint32_t)i * 0x90 + 0x30 + (uint32_t)k * 4);
            if (mat_inv(inv, bindw[i]) != 0) memcpy(bindw[i], IDENT, sizeof IDENT);
        }
        char *done = (char *)calloc((size_t)ngn + 1, 1);
        for (int pass = 0, left = ngn; left && pass <= ngn; pass++)        /* rest worlds, parents first */
            for (int i = 0; i < ngn; i++) {
                if (done[i] || (gparent[i] >= 0 && !done[gparent[i]])) continue;
                float l[16];
                node_matrix(js_at(gn, i), l);
                if (gparent[i] >= 0) mat_mul(gw[gparent[i]], l, gw[i]); else memcpy(gw[i], l, sizeof l);
                done[i] = 1; left--;
            }
        for (int i = 0; i < ngn; i++) if (!done[i]) memcpy(gw[i], IDENT, sizeof IDENT);
        free(done);
        float ext = 0;
        for (int i = 0; i < nnode; i++)
            for (int k = 0; k < 3; k++) if (fabsf(bindw[i][12 + k]) > ext) ext = fabsf(bindw[i][12 + k]);
        const float tol = ext * 0.002f + 0.001f;
        char *is_joint = (char *)calloc((size_t)ngn + 1, 1);
        for (int j = 0; joints && j < joints->n; j++) { const int k = js_int(js_at(joints, j), -1); if (k >= 0 && k < ngn) is_joint[k] = 1; }
        for (int i = 0; i < ngn; i++) {
            if (!named[i]) continue;
            const int k = game_of[i];
            if (k >= 0) {
                float d = 0;
                for (int c = 0; c < 3; c++) d += (gw[i][12 + c] - bindw[k][12 + c]) * (gw[i][12 + c] - bindw[k][12 + c]);
                if (d <= tol * tol) continue;
            }
            int best = -1;
            float bd = 0;
            for (int n = 0; n < nnode; n++) {
                if (is_joint[i] && imatrix[n] < 0) continue;
                float d = 0;
                for (int c = 0; c < 3; c++) d += (gw[i][12 + c] - bindw[n][12 + c]) * (gw[i][12 + c] - bindw[n][12 + c]);
                if (best < 0 || d < bd) { best = n; bd = d; }
            }
            game_of[i] = best >= 0 ? best : 0;
            moved[i] = 1; nmoved++;
        }
        free(is_joint);
        if (nmoved) fprintf(stderr, "models: %s: %d nodes are another model's; matched to this one's by position\n", name, nmoved);
    }

    /* Materials. A GLB material is the game material it names (extras) when that one
     * uses its image; else a game material using the texture of the image's name. An
     * image this model doesn't have (another model's) takes over one of its texture
     * slots, matched by name ending (_body, _face...), else the next free one. */
    static char tnames[MAXTEX][48];
    int ntex = model_textures(r, tnames, MAXTEX);
    /* A GLB EXTRACT MODELS wrote names each material's game material
     * (extras.psp_material) and each image after the game texture it was: its
     * images are this model's own even when the texture list found for it
     * lacks them (a quest's objects: the model's list not read yet when it is
     * set up). They keep their material and replace their texture by name;
     * only other GLBs' images take over free texture slots. */
    int extracted = 0;
    {
        const js *gm0 = js_get(g.root, "materials");
        for (int m = 0; gm0 && m < gm0->n && !extracted; m++)
            extracted = js_get(js_get(js_at(gm0, m), "extras"), "psp_material") != NULL;
    }
    {   /* A package with many models (a quest's objects) may not name a model's
         * texture list after it: the list found then is another model's, and
         * this GLB's own images would look foreign. The package's list that
         * holds the most of the GLB's image names wins (the same package first). */
        const js *imgs = js_get(g.root, "images");
        const int nimg = imgs ? imgs->n : 0;
        int have = 0;
        for (int q = 0; q < nimg; q++) {
            const char *qn = js_str(js_get(js_at(imgs, q), "name"));
            for (int k = 0; qn && k < ntex; k++) if (!strcmp(qn, tnames[k])) { have++; break; }
        }
        if (nimg && have < nimg) {
            static char cand[MAXTEX][48];
            int best = have, best_i = -1;
            for (int pass = 0; pass < 2 && best < nimg; pass++)
                for (int i = g_nrec - 1; i >= 0 && best < nimg; i--) {
                    if (g_rec[i].tag != TAG_UNT || (pass == 0) != (g_rec[i].pkg == r->pkg)) continue;
                    const uint32_t d = rec_data(&g_rec[i]);
                    if (!d) continue;
                    const int nc = texture_names(d, cand, MAXTEX);
                    int m = 0;
                    for (int q = 0; q < nimg; q++) {
                        const char *qn = js_str(js_get(js_at(imgs, q), "name"));
                        for (int k = 0; qn && k < nc; k++) if (!strcmp(qn, cand[k])) { m++; break; }
                    }
                    if (m > best) { best = m; best_i = i; }
                }
            if (best_i >= 0) {
                ntex = texture_names(rec_data(&g_rec[best_i]), tnames, MAXTEX);
                fprintf(stderr, "models: %s: textures from %s (%d of its %d images; the first list found had %d)\n",
                        name, g_rec[best_i].name, best, nimg, have);
            }
        }
    }
    const int ngm = gmats ? gmats->n : 0;
    gmat_of = (int *)malloc(sizeof(int) * (size_t)(ngm + 1));
    {
        static int slot_img[MAXTEX], slot_alpha[MAXTEX];
        for (int t = 0; t < MAXTEX; t++) { slot_img[t] = -1; slot_alpha[t] = -1; }
        for (int k = 0; k < nmat; k++) {                         /* the slots the game's materials draw with */
            matinfo mk;
            material_of(psp_read32(mats + (uint32_t)k * 8 + 4), &mk);
            if (mk.tex >= 0 && mk.tex < MAXTEX && slot_alpha[mk.tex] < 0) slot_alpha[mk.tex] = mk.alpha;
        }
        const js *texs = js_get(g.root, "textures"), *imgs = js_get(g.root, "images");
        for (int m = 0; m < ngm; m++) {
            const js *gm = js_at(gmats, m);
            const int ti = js_int(js_get(js_get(js_get(gm, "pbrMetallicRoughness"), "baseColorTexture"), "index"), -1);
            const int src = ti >= 0 ? js_int(js_get(js_at(texs, ti), "source"), -1) : -1;
            const char *in = src >= 0 ? js_str(js_get(js_at(imgs, src), "name")) : NULL;
            const char *am = js_str(js_get(gm, "alphaMode"));
            const int want_alpha = am && !strcmp(am, "MASK") ? 1 : am && !strcmp(am, "BLEND") ? 2 : 0;
            int t = -1;
            if (src >= 0 && ntex > 0) {
                for (int k = 0; k < ntex && t < 0; k++) if (in && !strcmp(in, tnames[k])) t = k;
                for (int k = 0; k < ntex && t < 0; k++) if (slot_img[k] == src) t = k;
                if (t < 0 && in && (own_image(in, name) || extracted)) t = -2;   /* ours, the list not read yet */
                if (t == -1) {                                              /* another model's image: a free slot */
                    const char *e1 = in ? strrchr(in, '_') : NULL;
                    for (int k = 0; k < ntex && t < 0 && e1; k++) {
                        const char *e2 = strrchr(tnames[k], '_');
                        if (slot_img[k] < 0 && slot_alpha[k] >= 0 && e2 && !strcmp(e1, e2)) t = k;
                    }
                    /* a free slot some game material draws with (a slot no material uses
                     * left the part with material 0, untextured: Feldspar's missing
                     * textures), the same alpha use first */
                    for (int pass = 0; pass < 2 && t < 0; pass++)
                        for (int k = 0; k < ntex && t < 0; k++) {
                            if (slot_img[k] >= 0 || slot_alpha[k] < 0 || (pass == 0 && slot_alpha[k] != want_alpha)) continue;
                            int mine = 0;                                 /* not one this GLB uses by name */
                            for (int q = 0; imgs && q < imgs->n; q++) {
                                const char *qn = js_str(js_get(js_at(imgs, q), "name"));
                                mine |= qn && !strcmp(qn, tnames[k]);
                            }
                            if (!mine) t = k;
                        }
                    if (t >= 0) {
                        size_t n = 0;
                        const uint8_t *png = glb_image_bytes(&g, src, &n);
                        if (png) { queue_image(tnames[t], png, n); nforeign++; }
                    } else t = 0;
                }
                if (t >= 0 && slot_img[t] < 0) slot_img[t] = src;
            }
            const int named_mat = js_int(js_get(js_get(gm, "extras"), "psp_material"), -1);
            int pick = named_mat >= 0 && named_mat < nmat ? named_mat : -1;
            matinfo mi;
            if (pick >= 0) {
                material_of(psp_read32(mats + (uint32_t)pick * 8 + 4), &mi);
                const int mt = mi.tex < 0 && ntex == 1 ? 0 : mi.tex;
                if (src >= 0 && t != -2 && mt != t) pick = -1;
            }
            for (int pass = 0; pass < 2 && pick < 0 && t != -2 && (src >= 0 || pass == 0); pass++)   /* same alpha use first */
                for (int k = 0; k < nmat && pick < 0; k++) {
                    material_of(psp_read32(mats + (uint32_t)k * 8 + 4), &mi);
                    const int mt = mi.tex < 0 && ntex == 1 ? 0 : mi.tex;
                    if (src >= 0 ? mt == t && (pass || mi.alpha == want_alpha) : mi.tex < 0) pick = k;
                }
            gmat_of[m] = pick >= 0 ? pick : named_mat >= 0 && named_mat < nmat ? named_mat : 0;
            if (g_queue_rev) {                                          /* (28zd) how a pack model's materials map */
                matinfo mp;
                material_of(psp_read32(mats + (uint32_t)gmat_of[m] * 8 + 4), &mp);
                fprintf(stderr, "models: %s material %d (%s, alpha %d): image %d %s -> slot %d (%s) -> game material %d%s (its slot %d, alpha %d)\n",
                        name, m, js_str(js_get(gm, "name")) ? js_str(js_get(gm, "name")) : "?", want_alpha, src, in ? in : "-", t,
                        t >= 0 && t < ntex ? tnames[t] : t == -2 ? "own" : "-", gmat_of[m], pick < 0 ? " (FALLBACK)" : "", mp.tex, mp.alpha);
            }
        }
        if (nforeign) fprintf(stderr, "models: %s: %d images are another model's; they replace this one's textures\n", name, nforeign);
    }
    uint32_t own_mats = 0;                                            /* a pack map's own materials (numbers nmat + glTF's) */
    if (g_queue_rev == 2 && ngm > 0 && nmat + ngm < 1024) {
        own_mats = pool_alloc((uint32_t)(nmat + ngm) * 8u);
        for (int k = 0; own_mats && k < nmat * 2; k++) psp_write32(own_mats + (uint32_t)k * 4u, psp_read32(mats + (uint32_t)k * 4u));
        int nown = 0;
        for (int m = 0; own_mats && m < ngm; m++) {
            const uint32_t te = mats + (uint32_t)gmat_of[m] * 8u;
            const uint32_t om = own_material(psp_read32(te + 4), js_at(gmats, m), &g);
            psp_write32(own_mats + (uint32_t)(nmat + m) * 8u, psp_read32(te));
            psp_write32(own_mats + (uint32_t)(nmat + m) * 8u + 4u, om ? om : psp_read32(te + 4));
            nown += om != 0;
        }
        fprintf(stderr, "models: %s: %d own materials (of %d), numbered from %d after the package's\n", name, nown, ngm, nmat);
    }

    for (int ni = 0; ni < ngn; ni++) {
        const js *nd = js_at(gn, ni);
        const js *mesh = js_at(js_get(g.root, "meshes"), js_int(js_get(nd, "mesh"), -1));
        if (!mesh) continue;
        const int skinned_node = js_get(nd, "skin") != NULL && joints;
        /* a rigid mesh: the game node it hangs under (through un-named nodes), and its transform to it */
        float M[16];
        memcpy(M, IDENT, sizeof M);
        int rnode = 0;
        for (int p = ni; p >= 0; p = gparent[p]) {
            if (game_of[p] >= 0) {
                rnode = game_of[p];
                if (moved[p]) {                                       /* game node <- model space <- its node */
                    float inv[16];
                    if (mat_inv(bindw[rnode], inv) == 0) { mat_mul(gw[p], M, M); mat_mul(inv, M, M); }
                }
                break;
            }
            float l[16];
            node_matrix(js_at(gn, p), l);
            mat_mul(l, M, M);
        }
        const js *prims = js_get(mesh, "primitives");
        for (int pi = 0; prims && pi < prims->n; pi++) {
            const js *pr = js_at(prims, pi), *at = js_get(pr, "attributes");
            if (js_int(js_get(pr, "mode"), 4) != 4) continue;                 /* triangles only */
            int np = 0, c = 0, ncn = 0, nuv = 0, ncl = 0, nj = 0, nw = 0, ni2 = 0, cc = 0, colc = 0, jc = 0, wc = 0;
            float *pos = glb_floats(&g, js_int(js_get(at, "POSITION"), -1), &np, &c);
            if (!pos || c != 3) { free(pos); continue; }
            float *nrm = js_get(at, "NORMAL") ? glb_floats(&g, js_int(js_get(at, "NORMAL"), -1), &ncn, &cc) : NULL;
            float *uv = js_get(at, "TEXCOORD_0") ? glb_floats(&g, js_int(js_get(at, "TEXCOORD_0"), -1), &nuv, &cc) : NULL;
            float *col = js_get(at, "COLOR_0") ? glb_floats(&g, js_int(js_get(at, "COLOR_0"), -1), &ncl, &colc) : NULL;
            uint32_t *jn = skinned_node && js_get(at, "JOINTS_0") ? glb_uints(&g, js_int(js_get(at, "JOINTS_0"), -1), &nj, &jc) : NULL;
            float *wt = jn && js_get(at, "WEIGHTS_0") ? glb_floats(&g, js_int(js_get(at, "WEIGHTS_0"), -1), &nw, &wc) : NULL;
            uint32_t *idx = js_get(pr, "indices") ? glb_uints(&g, js_int(js_get(pr, "indices"), -1), &ni2, &cc) : NULL;
            if (nrm && ncn != np) { free(nrm); nrm = NULL; }
            if (uv && nuv != np) { free(uv); uv = NULL; }
            if (col && (ncl != np || colc < 3)) { free(col); col = NULL; }
            if (!idx) { ni2 = np; idx = (uint32_t *)malloc(sizeof(uint32_t) * (size_t)np); for (int i = 0; i < np; i++) idx[i] = (uint32_t)i; }
            const int skinned = jn && wt && nj == np && nw == np && jc == 4 && wc == 4;
            /* Up to 8 bones a vertex: JOINTS_0 / WEIGHTS_0 and, when there, JOINTS_1 /
             * WEIGHTS_1, merged into NL_BONES per vertex (unused: weight 0). */
            int nwk = 4;                                              /* influences a vertex has in jn / wt */
            if (skinned) {
                int nj1 = 0, nw1 = 0, jc1 = 0, wc1 = 0;
                uint32_t *jn1 = js_get(at, "JOINTS_1") ? glb_uints(&g, js_int(js_get(at, "JOINTS_1"), -1), &nj1, &jc1) : NULL;
                float *wt1 = jn1 && js_get(at, "WEIGHTS_1") ? glb_floats(&g, js_int(js_get(at, "WEIGHTS_1"), -1), &nw1, &wc1) : NULL;
                const int has1 = jn1 && wt1 && nj1 == np && nw1 == np && jc1 == 4 && wc1 == 4;
                uint32_t *j8 = (uint32_t *)calloc((size_t)np * NL_BONES, sizeof(uint32_t));
                float *w8 = (float *)calloc((size_t)np * NL_BONES, sizeof(float));
                if (j8 && w8) {
                    for (int i = 0; i < np; i++)
                        for (int k = 0; k < 4; k++) {
                            j8[i * NL_BONES + k] = jn[i * 4 + k]; w8[i * NL_BONES + k] = wt[i * 4 + k];
                            if (has1) { j8[i * NL_BONES + 4 + k] = jn1[i * 4 + k]; w8[i * NL_BONES + 4 + k] = wt1[i * 4 + k]; }
                        }
                    free(jn); free(wt);
                    jn = j8; wt = w8;
                    nwk = NL_BONES;
                } else { free(j8); free(w8); }
                free(jn1); free(wt1);
            }
            /* the game material */
            const int gmi = js_int(js_get(pr, "material"), -1), meshi = js_int(js_get(nd, "mesh"), -1);
            int imat = gmi >= 0 && gmi < ngm ? gmat_of[gmi] : 0;
            if (by_order && meshi >= 0 && meshi < nms_all && ms_mat[meshi] >= 0 && ms_mat[meshi] < nmat && !nmoved && !nforeign &&
                !js_get(js_get(js_at(gmats, gmi), "extras"), "psp_material"))
                imat = ms_mat[meshi];                                 /* an untagged GLB: its meshset's */
            matinfo mi;
            material_of(psp_read32(mats + (uint32_t)imat * 8 + 4), &mi);
            /* each triangle into a list with room for its bones */
            int cur = -1;
            int *seen_list = (int *)malloc(sizeof(int) * (size_t)(np + 1)), *seen_at = (int *)malloc(sizeof(int) * (size_t)(np + 1));
            for (int i = 0; i < np; i++) seen_list[i] = -1;
            for (int t = 0; t + 2 < ni2; t += 3) {
                const uint32_t tv[3] = { idx[t], idx[t + 1], idx[t + 2] };
                if (tv[0] >= (uint32_t)np || tv[1] >= (uint32_t)np || tv[2] >= (uint32_t)np) continue;
                int tb[3 * NL_BONES], ntb = 0;                               /* the triangle's palette indices */
                for (int q = 0; skinned && q < 3; q++)
                    for (int k = 0; k < nwk; k++) {
                        if (wt[tv[q] * (uint32_t)nwk + (uint32_t)k] <= 0.0f) continue;
                        const int pal = joint_palette(joints, jn[tv[q] * (uint32_t)nwk + (uint32_t)k], game_of, ngn, imatrix, parent);
                        int seen = 0;
                        for (int z = 0; z < ntb; z++) seen |= tb[z] == pal;
                        if (!seen && ntb < 3 * NL_BONES) tb[ntb++] = pal;
                    }
                int fits = cur >= 0;
                if (fits) {
                    int need = lists[cur].nb;
                    for (int z = 0; z < ntb; z++) { int in = 0; for (int y = 0; y < lists[cur].nb; y++) in |= lists[cur].bones[y] == tb[z]; need += !in; }
                    /* the GE's 8 bones a list, as the game's lists; and at most 3000 triangles:
                     * a list is one joined strip (up to ~6 entries a triangle), and its count
                     * must stay well inside 16 bits (Feldspar's 20000-triangle lists overran
                     * the game's buffers: its heap corrupted on the first frame drawn) */
                    fits = need <= NL_BONES && lists[cur].nt < 3000;
                }
                if (!fits) {
                    newlist *nl2 = (newlist *)realloc(lists, sizeof *lists * (size_t)(nlists + 1));
                    if (!nl2) break;
                    lists = nl2;
                    memset(&lists[nlists], 0, sizeof lists[nlists]);
                    lists[nlists].material = imat;
                    lists[nlists].gmat = gmi >= 0 && gmi < ngm ? gmi : -1;
                    lists[nlists].skinned = skinned;
                    lists[nlists].node = skinned ? skin_node : rnode;
                    lists[nlists].has_col = col != NULL;
                    lists[nlists].has_nrm = nrm != NULL && (skinned || !rigid_no_nrm);
                    lists[nlists].mesh = js_int(js_get(nd, "mesh"), -1);
                    {
                        const char *am = gmi >= 0 && gmi < ngm ? js_str(js_get(js_at(gmats, gmi), "alphaMode")) : NULL;
                        lists[nlists].see_through = am && !strcmp(am, "BLEND");
                    }
                    cur = nlists++;
                }
                newlist *l = &lists[cur];
                for (int z = 0; z < ntb; z++) {
                    int in = 0;
                    for (int y = 0; y < l->nb; y++) in |= l->bones[y] == tb[z];
                    if (!in && l->nb < NL_BONES) l->bones[l->nb++] = tb[z];
                }
                if (skinned && !l->nb) l->bones[l->nb++] = 0;
                uint32_t out[3];
                for (int q = 0; q < 3; q++) {
                    const uint32_t v = tv[q];
                    if (seen_list && seen_at && seen_list[v] == cur) { out[q] = (uint32_t)seen_at[v]; continue; }
                    float f[NLV] = { 0 };
                    if (skinned) {
                        float s = 0;
                        for (int k = 0; k < nwk; k++) {
                            const float wv = wt[v * (uint32_t)nwk + (uint32_t)k];
                            if (wv <= 0) continue;
                            const int pal = joint_palette(joints, jn[v * (uint32_t)nwk + (uint32_t)k], game_of, ngn, imatrix, parent);
                            for (int y = 0; y < l->nb; y++) if (l->bones[y] == pal) { f[NL_W + y] += wv; s += wv; }
                        }
                        if (s > 0) for (int y = 0; y < NL_BONES; y++) f[NL_W + y] /= s;
                        else f[NL_W] = 1;
                    }
                    const float u = uv ? uv[v * 2] : 0, vv = uv ? uv[v * 2 + 1] : 0;
                    f[NL_UV] = (u - mi.uvs[2]) / (mi.uvs[0] != 0 ? mi.uvs[0] : 1);
                    f[NL_UV + 1] = (vv - mi.uvs[3]) / (mi.uvs[1] != 0 ? mi.uvs[1] : 1);
                    for (int k = 0; k < 4; k++) f[NL_COL + k] = col ? (k < colc ? col[v * (uint32_t)colc + (uint32_t)k] : 1.0f) : 1.0f;
                    const float *P = pos + v * 3, *N = nrm ? nrm + v * 3 : NULL;
                    float RP[3], RN[3];
                    if (skinned && nmoved) {          /* from its bones' rest to the matched game bones' bind */
                        float sw = 0;
                        for (int k = 0; k < 3; k++) RP[k] = RN[k] = 0;
                        for (int k = 0; k < nwk; k++) {
                            const float wv = wt[v * (uint32_t)nwk + (uint32_t)k];
                            const int jnode = js_int(js_at(joints, (int)jn[v * (uint32_t)nwk + (uint32_t)k]), -1);
                            if (wv <= 0 || jnode < 0 || jnode >= ngn) continue;
                            float R[16], inv[16];
                            if (!moved[jnode] || mat_inv(gw[jnode], inv) != 0) memcpy(R, IDENT, sizeof R);
                            else mat_mul(bindw[game_of[jnode]], inv, R);
                            for (int c = 0; c < 3; c++) {
                                RP[c] += wv * (R[c] * P[0] + R[4 + c] * P[1] + R[8 + c] * P[2] + R[12 + c]);
                                if (N) RN[c] += wv * (R[c] * N[0] + R[4 + c] * N[1] + R[8 + c] * N[2]);
                            }
                            sw += wv;
                        }
                        if (sw > 0) {
                            const float nl2 = sqrtf(RN[0] * RN[0] + RN[1] * RN[1] + RN[2] * RN[2]);
                            for (int c = 0; c < 3; c++) { RP[c] /= sw; if (nl2 > 0) RN[c] /= nl2; }
                            P = RP;
                            if (N && nl2 > 0) N = RN;
                        }
                    }
                    for (int k = 0; k < 3; k++) {
                        f[NL_POS + k] = skinned ? P[k] : M[k] * P[0] + M[4 + k] * P[1] + M[8 + k] * P[2] + M[12 + k];
                        f[NL_NRM + k] = N && (skinned || !rigid_no_nrm)
                                        ? (skinned ? N[k] : M[k] * N[0] + M[4 + k] * N[1] + M[8 + k] * N[2]) : (k == 1 ? 1.0f : 0.0f);
                    }
                    out[q] = (uint32_t)nl_vertex(l, f);
                    if (seen_list && seen_at) { seen_list[v] = cur; seen_at[v] = (int)out[q]; }
                }
                nl_triangle(l, out[0], out[1], out[2]);
            }
            free(pos); free(nrm); free(uv); free(col); free(jn); free(wt); free(idx); free(seen_list); free(seen_at);
        }
    }
    if (!nlists) { fprintf(stderr, "models: %s: no triangles in %s\n", name, path); goto out; }

    /* Fewer lists than the game's model (a map from elsewhere: a pack's
     * Feldspar, 88 for Clad 6's 251): the game's own tables still name lists
     * by number up to its count, so the rest are filled with a speck each (a
     * triangle of 0.01 at the first list's node). Not for skinned models. */
    {
        int any_skin = 0;
        for (int i = 0; i < nlists; i++) any_skin |= lists[i].skinned;
        if (!any_skin && nlists < nvl) {
            newlist *nl2 = (newlist *)realloc(lists, sizeof *lists * (size_t)nvl);
            if (nl2) {
                const int had = nlists;
                lists = nl2;
                for (; nlists < nvl; nlists++) {
                    newlist *l = &lists[nlists];
                    memset(l, 0, sizeof *l);
                    l->material = lists[0].material;
                    l->node = lists[0].node;
                    l->mesh = -1;
                    uint32_t t[3];
                    for (int q = 0; q < 3; q++) {
                        float f[NLV] = { 0 };
                        for (int k = 0; k < 4; k++) f[NL_COL + k] = 1.0f;
                        f[NL_NRM + 1] = 1.0f;
                        f[NL_POS] = q == 1 ? 0.01f : 0.0f;
                        f[NL_POS + 2] = q == 2 ? 0.01f : 0.0f;
                        t[q] = (uint32_t)nl_vertex(l, f);
                    }
                    nl_triangle(l, t[0], t[1], t[2]);
                }
                fprintf(stderr, "models: %s: %d lists padded to the game's %d\n", name, had, nvl);
            }
        }
    }
    if (g_queue_rev) {                                                    /* pack maps: their own collision */
        const double tc = now_ms();
        g_rev_collision = build_collision(lists, nlists, name);
        fprintf(stderr, "models: %s: collision step %.1f ms\n", name, now_ms() - tc);
    }
    g_nl_runs = 0;
    for (int i = 0; i < nlists; i++) nl_build(&lists[i]);
    if (g_nl_runs > 2000) fprintf(stderr, "models: %s: %ld strip runs\n", name, g_nl_runs);

    /* the game structures */
    {
        /* The game's own layout when each mesh became one list of a GLB with one
         * mesh per meshset (a round trip, or an edit that kept the meshes): each
         * list at its old number, in its old sub-object and place, with the old
         * nodes -- the object as the game built it, but for the geometry. */
        int same = by_order && !nmoved && !nforeign && nlists == nms_all && nlists == nvl;
        int *list_of = (int *)malloc(sizeof(int) * (size_t)(nms_all + 1));
        for (int k = 0; list_of && k < nms_all; k++) list_of[k] = -1;
        if (!list_of) same = 0;
        for (int i = 0; same && i < nlists; i++) {
            const int k = lists[i].mesh;
            if (k < 0 || k >= nms_all || list_of[k] >= 0 || ms_vl[k] < 0 || ms_vl[k] >= nvl) same = 0;
            else list_of[k] = i;
        }
        if (same) {                                                    /* the old list numbers: each once */
            char *used = (char *)calloc((size_t)nvl + 1, 1);
            for (int k = 0; used && k < nms_all && same; k++) { if (used[ms_vl[k]]) same = 0; used[ms_vl[k]] = 1; }
            free(used);
        }
        const uint32_t vlist = pool_alloc((uint32_t)nlists * 8), sublist = pool_alloc((uint32_t)nsub * 0x14), o2 = pool_alloc(0x60);
        /* Meshset numbers (+32): the game's own for a GLB with one mesh per meshset,
         * else new ones. One primitive entry per number. */
        const int keep_num = by_order && !nmoved && !nforeign;
        const int nprim0 = (int)psp_read32(obj + 0x20);
        int nnum = nlists > nprim0 ? nlists : nprim0;
        for (int i = 0; keep_num && i < nms_all; i++) if (ms_num[i] + 1 > nnum) nnum = ms_num[i] + 1;
        const uint32_t plist = pool_alloc((uint32_t)nnum * 8);
        if (!vlist || !sublist || !o2 || !plist) { fprintf(stderr, "models: host RAM for mod models is full\n"); goto out; }
        int count[16] = { 0 };
        /* the model's position scale: the game's (all its lists share one), or
         * larger when the new geometry reaches further */
        float pscale = 0;
        for (int i = 0; i < nvl; i++) {
            const uint32_t v0 = psp_read32(vls + (uint32_t)i * 8 + 4);
            if (((psp_read32(v0 + 4) >> 7) & 3u) == 2u) { const float t = psp_read_f32(v0 + 0x2C); if (t > pscale) pscale = t; }
        }
        for (int i = 0; i < nlists; i++)
            for (int q = 0; q < lists[i].nv; q++)
                for (int k = 0; k < 3; k++) { const float a = fabsf(lists[i].v[NLV * q + NL_POS + k]) * 1.0001f; if (a > pscale) pscale = a; }
        if (pscale <= 0) pscale = 1.0f;
        int *vidx = (int *)malloc(sizeof(int) * (size_t)(nlists + 1)), *sub_of = (int *)malloc(sizeof(int) * (size_t)(nlists + 1));
        if (!vidx || !sub_of) { free(vidx); free(sub_of); free(list_of); goto out; }
        for (int i = 0; i < nlists; i++) {
            const int k = lists[i].mesh;
            vidx[i] = same ? ms_vl[k] : i;
            sub_of[i] = same ? ms_sub[k] : lists[i].material < 1024 && mat_sub[lists[i].material] >= 0 ? mat_sub[lists[i].material] : 0;
            if (sub_of[i] < 0 || sub_of[i] >= 16) sub_of[i] = 0;
            const uint32_t tmpl = same ? psp_read32(vls + (uint32_t)vidx[i] * 8 + 4) : lists[i].skinned ? tmpl_skin : tmpl_rigid;
            const uint32_t v = write_vtxlist(&lists[i], tmpl, pscale);
            if (!v) { fprintf(stderr, "models: host RAM for mod models is full\n"); free(vidx); free(sub_of); free(list_of); goto out; }
            drawlog_add(name, vidx[i], same, v, same ? tmpl : 0);
            psp_write32(vlist + (uint32_t)vidx[i] * 8, same ? psp_read32(vls + (uint32_t)vidx[i] * 8) : lists[i].skinned ? tmpl_skin_t : tmpl_rigid_t);
            psp_write32(vlist + (uint32_t)vidx[i] * 8 + 4, v);
            count[sub_of[i]]++;
        }
        for (int s = 0; s < nsub; s++) {                              /* the sub-objects: the game's, with new meshsets */
            const uint32_t so = subs + (uint32_t)s * 0x14, nso = sublist + (uint32_t)s * 0x14;
            for (uint32_t k = 0; k < 0x14; k += 4) psp_write32(nso + k, psp_read32(so + k));
            const uint32_t msl = count[s] ? pool_alloc((uint32_t)count[s] * 0x24) : 0;
            if (count[s] && !msl) goto out;
            psp_write32(nso + 4, (uint32_t)count[s]);
            psp_write32(nso + 8, msl);
            int m = 0;
            for (int j = 0; j < nlists; j++) {
                const int i = same ? list_of[j] : j;                  /* (same: the old meshset order) */
                if (sub_of[i] != s) continue;
                const uint32_t ms = msl + (uint32_t)m++ * 0x24;
                float mn[3] = { 1e30f, 1e30f, 1e30f }, mx[3] = { -1e30f, -1e30f, -1e30f };
                for (int q = 0; q < lists[i].nv; q++)
                    for (int k = 0; k < 3; k++) { const float x = lists[i].v[NLV * q + NL_POS + k]; if (x < mn[k]) mn[k] = x; if (x > mx[k]) mx[k] = x; }
                float r = 0;
                for (int k = 0; k < 3; k++) { psp_write_f32(ms + (uint32_t)k * 4, (mn[k] + mx[k]) / 2); r += (mx[k] - mn[k]) * (mx[k] - mn[k]); }
                psp_write_f32(ms + 12, sqrtf(r) / 2);
                const int im = lists[i].material;
                const int mnode = lists[i].skinned && im < 1024 && mat_node[im] >= 0 ? mat_node[im] : lists[i].node;
                psp_write32(ms + 16, same ? psp_read32(ms_addr[lists[i].mesh] + 16) : (uint32_t)mnode);
                psp_write32(ms + 20, same ? psp_read32(ms_addr[lists[i].mesh] + 20)
                                          : lists[i].skinned ? 0xFFFFFFFFu : (uint32_t)mnode);   /* rigid: the node it moves with */
                psp_write32(ms + 24, own_mats && lists[i].gmat >= 0 ? (uint32_t)(nmat + lists[i].gmat) : (uint32_t)im);
                psp_write32(ms + 28, (uint32_t)vidx[i]);
                const int mi2 = lists[i].mesh;
                psp_write32(ms + 32, (uint32_t)(keep_num && mi2 >= 0 && mi2 < nms_all ? ms_num[mi2] : i));
            }
        }
        for (uint32_t k = 0; k < 0x60; k += 4) psp_write32(o2 + k, psp_read32(obj + k));   /* the game's header: materials, nodes, bounds */
        if (own_mats) { psp_write32(o2 + 0x10, (uint32_t)(nmat + ngm)); psp_write32(o2 + 0x14, own_mats); }
        psp_write32(o2 + 0x18, (uint32_t)nlists);
        psp_write32(o2 + 0x1C, vlist);
        for (int i = 0; i < nnum * 2; i++) psp_write32(plist + (uint32_t)i * 4, 0);
        psp_write32(o2 + 0x20, (uint32_t)nnum);
        psp_write32(o2 + 0x24, plist);
        psp_write32(o2 + 0x3C, sublist);
        newobj = o2;
        free(vidx); free(sub_of); free(list_of);
    }

    /* images named after textures: replacements */
    {
        const js *imgs = js_get(g.root, "images");
        int nrep = 0;
        for (int i = 0; imgs && i < imgs->n; i++) {
            const char *nm = js_str(js_get(js_at(imgs, i), "name"));
            const size_t l = nm ? strlen(nm) : 0;
            if (l < 5 || l >= 32 || strcmp(nm + l - 4, ".uvr")) continue;
            int ours = 0;                                             /* another model's: placed above */
            for (int k = 0; k < ntex; k++) ours |= !strcmp(nm, tnames[k]);
            if (!ours && ntex && !own_image(nm, name) && !extracted) continue;
            size_t n = 0;
            const uint8_t *png = glb_image_bytes(&g, i, &n);
            if (png) { queue_image(nm, png, n); nrep++; }
        }
        (void)nrep;
    }
    {
        long ov = 0, nv2 = 0;                                         /* vertices drawn: the game's, ours */
        for (int i = 0; i < nvl; i++) ov += (long)psp_read32(psp_read32(vls + (uint32_t)i * 8 + 4) + 0x20);
        for (int i = 0; i < nlists; i++) nv2 += lists[i].ns;
        fprintf(stderr, "models: %s from %s (%d vertex lists, %ld vertices, the game's %d / %ld; %u KB of host RAM in use)\n",
                name, path, nlists, nv2, nvl, ov, (g_pool - PSP_HOST_RAM_BASE) / 1024u);
    }
out:
    for (int i = 0; i < nlists; i++) { free(lists[i].v); free(lists[i].strip); free(lists[i].tri); }
    free(lists);
    free(game_of); free(gparent); free(named); free(moved); free(gw); free(gmat_of);
    /* g stays read (glb_get) */
    return newobj;
}

/* The model resource's setup (resource, data, chunks): after it, the object at +0x10. */
/* (28w) A map's collision (an "UNR" file named *collision*) saved to
 * dumps/collision_<data address>.unr once loaded, to decode its format. */
static void save_collision(void) {
    static uint32_t saved[32];
    static int nsaved;
    if (!g_data_dir[0]) return;
    for (int i = 0; i < g_nrec; i++) {
        if (g_rec[i].tag != 0x00524E55u || !strstr(g_rec[i].name, "collision")) continue;
        const uint32_t data = psp_read32(g_rec[i].res + 0x0C), size = g_rec[i].size;
        int seen = 0;
        for (int k = 0; k < nsaved; k++) seen |= saved[k] == data;
        const void *src = data && size && size < 0x01000000u ? psp_mem_ptr(data, size) : NULL;
        if (seen || !src || nsaved >= 32) continue;
        saved[nsaved++] = data;
        char path[800];
        snprintf(path, sizeof path, "%s/dumps/collision_%08X.unr", g_data_dir, data);
        FILE *f = fopen(path, "wb");
        if (f) { fwrite(src, 1, size, f); fclose(f); }
        fprintf(stderr, "models: %s (%u bytes at 0x%08X) saved to %s\n", g_rec[i].name, size, data, f ? path : "(could not write)");
    }
}

static void hook_model_setup(void (*original)(void)) {
    const uint32_t res = psp_cpu.r[4], ra = psp_cpu.r[31];
    original();
    save_collision();
    if ((!g_load_on && !g_npack) || !g_data_dir[0]) return;
    const uint32_t obj = psp_read32(res + 0x10);
    if (!ok_ptr(obj, 0x48) || obj >= PSP_HOST_RAM_BASE) return;
    const rec *r = NULL;
    for (int i = g_nrec - 1; i >= 0 && !r; i--) if (g_rec[i].res == res && g_rec[i].tag == TAG_UNJ) r = &g_rec[i];
    if (!r) {                                  /* diagnostics (26g): a model with no recorded file */
        static int nlog;
        if (nlog < 300) {
            nlog++;
            const rec *any = NULL;
            for (int i = g_nrec - 1; i >= 0 && !any; i--) if (g_rec[i].res == res) any = &g_rec[i];
            fprintf(stderr, "models: model with no file: res 0x%08X obj 0x%08X, %u vertex lists, %u nodes (from 0x%08X)%s%s\n",
                    res, obj, psp_read32(obj + 0x18), psp_read32(obj + 0x20), ra,
                    any ? ", recorded as " : "", any ? any->name : "");
        }
        return;
    }
    char stem[48];
    snprintf(stem, sizeof stem, "%s", r->name);
    char *dot = strrchr(stem, '.');
    if (dot) *dot = 0;
    char path[800];
    int rev = 0;
    for (int k = 0; k < g_npack && !rev; k++) {   /* content packs: their own models first */
        snprintf(path, sizeof path, "%s/%s/%s/%s.glb", g_data_dir, g_pack[k], group_of(stem), stem);
        rev = file_exists(path);
    }
    if (!rev) {
        if (!g_load_on) return;
        /* LOAD MODELS leaves maps alone: one name serves many maps (a map
         * extracted in one mission replaced them all); content packs' own
         * maps still load above. EXTRACT MODELS still writes maps. */
        if (!strcmp(group_of(stem), "map")) return;
        snprintf(path, sizeof path, "%s/Data/%s/%s.glb", g_data_dir, group_of(stem), stem);
        if (!file_exists(path)) return;
    }
    const double t0 = now_ms();
    g_queue_rev = rev ? (strcmp(group_of(stem), "map") ? 1 : 2) : 0;   /* 2: a pack map */
    if (g_queue_rev == 2) fpos_clear();
    const uint32_t o2 = import_model(path, obj, r);
    g_queue_rev = 0;
    fprintf(stderr, "models: %s took %.1f ms\n", r->name, now_ms() - t0);
    if (o2) {
        psp_write32(res + 0x10, o2); g_loaded++;
        if (g_nswap < 512) { g_swap[g_nswap].mine = o2; g_swap[g_nswap].orig = obj; g_nswap++; }
        if (rev && g_nrev_obj < 16) g_rev_obj[g_nrev_obj++] = o2;
        if (rev) {   /* (28v) the files of its package: where the map's collision comes from */
            int n = 0;
            for (int i = 0; i < g_nrec; i++) {
                if (g_rec[i].pkg != r->pkg) continue;
                const uint32_t t = g_rec[i].tag;
                fprintf(stderr, "models: %s's package 0x%08X: file %s, type %c%c%c%c, resource 0x%08X (data 0x%08X)\n",
                        r->name, r->pkg, g_rec[i].name, (int)(t & 0xFF) ? (int)(t & 0xFF) : '.', (int)(t >> 8 & 0xFF) ? (int)(t >> 8 & 0xFF) : '.',
                        (int)(t >> 16 & 0xFF) ? (int)(t >> 16 & 0xFF) : '.', (int)(t >> 24) ? (int)(t >> 24) : '.', g_rec[i].res, rec_data(&g_rec[i]));
                n++;
            }
            fprintf(stderr, "models: %s's package: %d files\n", r->name, n);
        }
        if (rev && getenv("PSP2I_PACK_TRACE")) {   /* debug (28j): which game code reads a pack model's vertices (the renderer reads
                      * them directly, so only game code shows): read watches, stacks in game_log.txt */
            const uint32_t vlist = psp_read32(o2 + 0x1C);
            const int nl = (int)psp_read32(o2 + 0x18);
            const int pick[4] = { 0, nl > 10 ? 10 : nl - 1, nl > 50 ? 50 : nl - 1, nl > 100 ? 100 : nl - 1 };
            psp_mem_watch_read(0);
            for (int k = 0; k < 4; k++) {
                const uint32_t vl = psp_read32(vlist + (uint32_t)pick[k] * 8u + 4u), d = psp_read32(vl + 0x14);
                psp_mem_watch_read(d + 8u);
                fprintf(stderr, "models: %s: read watch on list %d's vertices at 0x%08X (%u of them)\n",
                        r->name, pick[k], d + 8u, psp_read32(vl + 0x20));
            }
        }
        const char *dump = getenv("PSP2I_MODELX_DUMP");       /* dev: the model as loaded, back to GLB */
        if (dump && *dump) {
            char out[800];
            snprintf(out, sizeof out, "%s/%s.glb", dump, stem);
            export_model(r, o2, out);
        }
    }
    else g_load_failed++;
}

void modelx_start(const char *base_dir, int load) {
    snprintf(g_data_dir, sizeof g_data_dir, "%s", base_dir);
    g_load_on = load;
    if (load) read_ahead("Data");
    psp_hook_set(0x08D59624u, hook_model_setup);
    psp_hook_set(0x08ACE4FCu, hook_collision_new);   /* pack maps' own collision */
    psp_hook_set(0x08D8CA6Cu, hook_list_draw);       /* models' lists drawn without the CPU clip (hooks.txt) */
    psp_hook_set(0x08D8BA7Cu, hook_leaf_test);       /* models' tree leaves: no CPU clip either (hooks.txt) */
}

int modelx_pack_owns(uint32_t obj) {
    for (int i = 0; i < g_nrev_obj; i++) if (g_rev_obj[i] == obj) return 1;
    return 0;
}

int modelx_pack(const char *dir, int on) {
    if (!dir || !dir[0] || strlen(dir) >= sizeof g_pack[0] || strstr(dir, "..")) return -1;
    int k = 0;
    while (k < g_npack && strcmp(g_pack[k], dir)) k++;
    if (on) {
        if (k < g_npack) return 0;
        if (g_npack >= MAX_PACKS) return -1;
        snprintf(g_pack[g_npack++], sizeof g_pack[0], "%s", dir);
        fprintf(stderr, "models: content pack %s on: its models replace the game's (read ahead now)\n", dir);
        read_ahead(dir);                          /* parsed on the worker before a map asks: no long load */
        return 0;
    }
    if (k == g_npack) return 0;
    for (; k + 1 < g_npack; k++) memcpy(g_pack[k], g_pack[k + 1], sizeof g_pack[0]);
    g_npack--;
    g_nrev_obj = 0;
    int n = 0;                                   /* its textures: gone */
    for (int i = 0; i < g_nrep; ) {
        if (!g_rep[i].rev) { i++; continue; }
        free(g_rep[i].rgba);
        g_rep[i] = g_rep[--g_nrep];
        n++;
    }
    if (n) g_rep_gen++;
    fprintf(stderr, "models: content pack %s off: %d pack textures dropped\n", dir, n);
    return 0;
}
