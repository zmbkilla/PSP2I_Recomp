/* The two-choice prompt (choice_prompt.h). */
#include "choice_prompt.h"

#include <string.h>

void cp_open(choice_prompt *p, const char *title, const char *a, const char *note_a,
             const char *b, const char *note_b) {
    memset(p, 0, sizeof *p);
    p->title = title;
    p->item[0] = a; p->note[0] = note_a;
    p->item[1] = b; p->note[1] = note_b;
    p->prev = ~0u;                     /* buttons already held answer nothing */
    p->open = 1;
}

void cp_set_body(choice_prompt *p, const char *const *lines, int n) {
    if (n > CP_BODY_MAX) n = CP_BODY_MAX;
    for (int i = 0; i < n; i++) p->body[i] = lines[i];
    p->nbody = n < 0 ? 0 : n;
}

static int done(choice_prompt *p, int r) { p->open = 0; return r; }

int cp_update(choice_prompt *p, uint32_t held, uint32_t latched) {
    if (!p->open) return 0;
    if (p->prev == ~0u) p->prev = held;
    const uint32_t press = (held & ~p->prev) | latched;
    p->prev = held;
    if (press & (MI_UP | MI_DOWN)) p->sel ^= 1;
    if (press & MI_BACK) return done(p, -1);
    if (press & MI_CONFIRM) return done(p, p->sel + 1);
    return 0;
}

int cp_key(choice_prompt *p, int ch) {
    if (!p->open) return 0;
    if (ch == 3 || ch == 4) { p->sel ^= 1; return 0; }
    if (ch == '\r') return done(p, p->sel + 1);
    if (ch == 27) return done(p, -1);
    return 0;
}

static void fill(menu_image *img, int x, int y, int w, int h, uint32_t argb) {
    for (int j = y; j < y + h; j++) {
        if (j < 0 || j >= img->h) continue;
        for (int i = x; i < x + w; i++)
            if (i >= 0 && i < img->w) img->px[j * img->w + i] = argb;
    }
}

#define YELLOW 0xFFD040u
#define WHITE  0xFFFFFFu
#define GREY   0x909090u

void cp_draw(const choice_prompt *p, menu_image *img) {
    if (!p->open) return;
    const int lh = p->nbody ? p->nbody * 10 + 4 : 0;          /* the body's height */
    const int bw = 6 * 50, bh = 76 + lh, x = (img->w - bw) / 2, y = (img->h - bh) / 2;
    fill(img, x - 1, y - 1, bw + 2, bh + 2, 0xFF6080A0u);
    fill(img, x, y, bw, bh, 0xF0101820u);
    menu_text(img, x + 8, y + 7, p->title, YELLOW);
    for (int i = 0; i < p->nbody; i++) menu_text(img, x + 14, y + 21 + i * 10, p->body[i], WHITE);
    for (int i = 0; i < 2; i++) {
        const int sel = p->sel == i, ry = y + 24 + lh + i * 13;
        if (sel) fill(img, x + 6, ry - 2, bw - 12, 12, 0xFF283C54u);
        menu_text(img, x + 12, ry, sel ? ">" : " ", YELLOW);
        menu_text(img, x + 24, ry, p->item[i], sel ? YELLOW : WHITE);
    }
    if (p->note[p->sel]) menu_text(img, x + 8, y + 52 + lh, p->note[p->sel], GREY);
    menu_text(img, x + 8, y + 64 + lh, "CIRCLE / ENTER: ACCEPT   CROSS / ESC: BACK", GREY);
}
