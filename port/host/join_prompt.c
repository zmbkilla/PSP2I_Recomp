/* The ad hoc prompt (join_prompt.h). */
#include "join_prompt.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define P_START    0x0008u
#define P_TRIANGLE 0x1000u
#define P_SQUARE   0x8000u

static const char OSK[2][JP_OSK_ROWS][JP_OSK_COLS + 1] = {
    { "1234567890", "abcdefghij", "klmnopqrst", "uvwxyz-_.@" },
    { "!#$%&*+=?~", "ABCDEFGHIJ", "KLMNOPQRST", "UVWXYZ()/:" },   /* Shift */
};

static int shown(const join_prompt *p, int row) {
    switch (p->mode) {
    case JP_HOST:     return row != JP_ADDR;
    case JP_PASSWORD: return row != JP_ADDR && row != JP_PORT;
    default:          return row != JP_PASS;
    }
}

static int first_field(const join_prompt *p) {
    for (int r = JP_ADDR; r <= JP_PASS; r++) if (shown(p, r)) return r;
    return JP_OK;
}

void jp_open(join_prompt *p, int host, const char *addr, int port) {
    memset(p, 0, sizeof *p);
    p->mode = host ? JP_HOST : JP_JOIN;
    snprintf(p->text[JP_ADDR], sizeof p->text[JP_ADDR], "%s", addr ? addr : "");
    if (port > 0) snprintf(p->text[JP_PORT], sizeof p->text[JP_PORT], "%d", port);
    p->sel = host || p->text[JP_ADDR][0] ? JP_OK : JP_ADDR;
    p->prev = ~0u;                      /* buttons already held answer nothing */
    p->prev_psp = ~0u;
    p->open = 1;
}

void jp_open_password(join_prompt *p, int wrong) {
    memset(p, 0, sizeof *p);
    p->mode = JP_PASSWORD;
    p->wrong = wrong;
    p->sel = JP_PASS;
    p->prev = ~0u;
    p->prev_psp = ~0u;
    p->open = 1;
}

const char *jp_addr(const join_prompt *p) { return p->text[JP_ADDR]; }
const char *jp_pass(const join_prompt *p) { return p->text[JP_PASS]; }

int jp_port(const join_prompt *p) {
    const int v = atoi(p->text[JP_PORT]);
    return v > 0 && v < 65536 ? v : 0;
}

static void move(join_prompt *p, int step) {
    do p->sel = (p->sel + step + JP_ROWS) % JP_ROWS; while (!shown(p, p->sel));
}

static int answer(join_prompt *p) {
    if (shown(p, JP_PORT) && !jp_port(p)) { p->sel = JP_PORT; return 0; }
    if (shown(p, JP_ADDR) && !p->text[JP_ADDR][0]) { p->sel = JP_ADDR; return 0; }
    if (p->mode == JP_PASSWORD && !p->text[JP_PASS][0]) { p->sel = JP_PASS; return 0; }
    p->open = 0;
    return 1;
}

static int cancel(join_prompt *p) {
    p->open = 0;
    return -1;
}

static int is_field(int row) { return row == JP_ADDR || row == JP_PORT || row == JP_PASS; }

static void type(join_prompt *p, char c) {
    if (!is_field(p->sel)) return;
    char *t = p->text[p->sel];
    const size_t n = strlen(t);
    const size_t cap = p->sel == JP_PORT ? 5 : p->sel == JP_PASS ? JP_PASS_MAX : sizeof p->text[0] - 1;
    if (n >= cap || (p->sel == JP_PORT && (c < '0' || c > '9'))) return;
    t[n] = c;
    t[n + 1] = '\0';
}

static void backspace(join_prompt *p) {
    if (!is_field(p->sel)) return;
    char *t = p->text[p->sel];
    const size_t n = strlen(t);
    if (n) t[n - 1] = '\0';
}

int jp_update(join_prompt *p, uint32_t held, uint32_t latched, uint32_t psp) {
    if (!p->open) return 0;
    if (p->prev == ~0u) { p->prev = held; p->prev_psp = psp; }
    uint32_t press = (held & ~p->prev) | latched;
    const uint32_t ppress = psp & ~p->prev_psp;
    p->prev = held;
    p->prev_psp = psp;
    /* Start counts as CONFIRM in the menu inputs, and the keyboard's Enter is
     * Start (key_start=ENTER): here Start only closes the on-screen
     * keyboard; Enter answers through jp_key ('\r'). */
    if (psp & P_START) press &= ~MI_CONFIRM;

    if (p->osk) {
        if (press & MI_UP)    p->osk_y = (p->osk_y + JP_OSK_ROWS - 1) % JP_OSK_ROWS;
        if (press & MI_DOWN)  p->osk_y = (p->osk_y + 1) % JP_OSK_ROWS;
        if (press & MI_LEFT)  p->osk_x = (p->osk_x + JP_OSK_COLS - 1) % JP_OSK_COLS;
        if (press & MI_RIGHT) p->osk_x = (p->osk_x + 1) % JP_OSK_COLS;
        if (ppress & P_SQUARE) backspace(p);
        if (ppress & P_TRIANGLE) p->osk_shift = !p->osk_shift;
        if ((ppress & P_START) || (press & MI_BACK)) { p->osk = 0; return 0; }
        if (press & MI_CONFIRM) type(p, OSK[p->osk_shift][p->osk_y][p->osk_x]);
        return 0;
    }

    if (press & MI_UP)   move(p, -1);
    if (press & MI_DOWN) move(p, 1);
    if ((press & (MI_LEFT | MI_RIGHT)) && p->sel >= JP_OK) p->sel = p->sel == JP_OK ? JP_CANCEL : JP_OK;
    if (press & MI_BACK) return cancel(p);
    if (press & MI_CONFIRM) {
        if (is_field(p->sel)) { p->osk = 1; p->osk_shift = 0; }
        else if (p->sel == JP_OK) return answer(p);
        else return cancel(p);
    }
    return 0;
}

int jp_key(join_prompt *p, int ch) {
    if (!p->open) return 0;
    if (ch == '\r') return p->sel == JP_CANCEL ? cancel(p) : answer(p);
    if (ch == 27) { if (p->osk) { p->osk = 0; return 0; } return cancel(p); }
    if (ch == '\t' || ch == 4) { move(p, 1); return 0; }
    if (ch == 3) { move(p, -1); return 0; }
    if (ch == '\b') { backspace(p); return 0; }
    if (ch > ' ' && ch < 127) type(p, (char)ch);
    return 0;
}

static void fill(menu_image *img, int x, int y, int w, int h, uint32_t argb) {
    for (int j = y; j < y + h; j++) {
        if (j < 0 || j >= img->h) continue;
        for (int i = x; i < x + w; i++)
            if (i >= 0 && i < img->w) img->px[j * img->w + i] = argb;
    }
}

static void frame(menu_image *img, int x, int y, int w, int h, uint32_t argb) {
    fill(img, x, y, w, 1, argb);
    fill(img, x, y + h - 1, w, 1, argb);
    fill(img, x, y, 1, h, argb);
    fill(img, x + w - 1, y, 1, h, argb);
}

#define YELLOW 0xFFD040u
#define WHITE  0xFFFFFFu
#define GREY   0x909090u
#define RED    0xFF6060u

void jp_draw(const join_prompt *p, menu_image *img) {
    if (!p->open) return;
    int nf = 0;
    for (int f = JP_ADDR; f <= JP_PASS; f++) nf += shown(p, f);
    const int extra = p->mode == JP_PASSWORD ? 12 : 0;      /* the "wrong" / "needs a password" line */
    const int bw = 6 * 50, bh = 64 + 14 * nf + extra + (p->osk ? 40 : 0);
    const int x = (img->w - bw) / 2, y = (img->h - bh) / 2;
    fill(img, x - 1, y - 1, bw + 2, bh + 2, 0xFF6080A0u);
    fill(img, x, y, bw, bh, 0xF0101820u);
    menu_text(img, x + 8, y + 7, p->mode == JP_HOST ? "HOST A SESSION" : p->mode == JP_JOIN ? "JOIN A SESSION"
                                 : "ROOM PASSWORD", YELLOW);

    int ry = y + 22;
    if (p->mode == JP_PASSWORD) {
        menu_text(img, x + 8, ry, p->wrong ? "WRONG PASSWORD: TRY AGAIN" : "THIS ROOM NEEDS A PASSWORD",
                  p->wrong ? RED : GREY);
        ry += 12;
    }
    for (int f = JP_ADDR; f <= JP_PASS; f++) {
        if (!shown(p, f)) continue;
        const int sel = p->sel == f;
        menu_text(img, x + 8, ry, f == JP_ADDR ? "HOST ADDRESS" : f == JP_PORT ? "PORT"
                                  : p->mode == JP_HOST ? "PASSWORD (OPTIONAL)" : "PASSWORD", sel ? YELLOW : GREY);
        const int lab = p->mode == JP_HOST && f == JP_PASS ? 21 : 14;
        const int fx = x + 8 + 6 * lab, fw = f == JP_PORT ? 6 * 8 : bw - 6 * lab - 16;
        fill(img, fx - 2, ry - 2, fw, 12, sel ? 0xFF283C54u : 0xFF1C2430u);
        char shown_text[72];
        if (f == JP_PASS) {
            const size_t n = strlen(p->text[f]);
            size_t i = 0;
            for (; i < n && i < sizeof shown_text - 2; i++) shown_text[i] = '*';
            shown_text[i] = '\0';
            if (sel && !p->osk) strcat(shown_text, "_");
        } else {
            snprintf(shown_text, sizeof shown_text, "%s%s", p->text[f], sel && !p->osk ? "_" : "");
        }
        menu_text(img, fx, ry, shown_text, WHITE);
        ry += 14;
    }

    /* the buttons */
    const char *ok = p->mode == JP_HOST ? "HOST" : p->mode == JP_JOIN ? "JOIN" : "OK";
    const int b1 = x + 8 + 6 * 14, b2 = b1 + 6 * 10;
    menu_text(img, b1, ry + 2, ok, p->sel == JP_OK ? YELLOW : WHITE);
    menu_text(img, b2, ry + 2, "CANCEL", p->sel == JP_CANCEL ? YELLOW : WHITE);
    if (p->sel == JP_OK) frame(img, b1 - 3, ry - 1, 6 * (int)strlen(ok) + 5, 11, YELLOW);
    if (p->sel == JP_CANCEL) frame(img, b2 - 3, ry - 1, 6 * 6 + 5, 11, YELLOW);
    ry += 18;

    if (p->osk) {
        const int kx = x + 30;
        for (int r = 0; r < JP_OSK_ROWS; r++)
            for (int c = 0; c < JP_OSK_COLS; c++) {
                const int sel = r == p->osk_y && c == p->osk_x;
                const char ch[2] = { OSK[p->osk_shift][r][c], 0 };
                if (sel) frame(img, kx + c * 26 - 3, ry + r * 11 - 2, 13, 11, YELLOW);
                menu_text(img, kx + c * 26, ry + r * 11, ch, sel ? YELLOW : WHITE);
            }
        menu_text(img, x + 8, ry + JP_OSK_ROWS * 11 + 1,
                  p->osk_shift ? "TRIANGLE: SHIFT (ON)  SQUARE: DELETE  START: DONE"
                               : "TRIANGLE: SHIFT  SQUARE: DELETE  START: DONE", GREY);
    } else {
        menu_text(img, x + 8, ry, "CIRCLE / ENTER: ACCEPT   CROSS / ESC: BACK", GREY);
        menu_text(img, x + 8, ry + 10, "PAD: CIRCLE ON A FIELD OPENS A KEYBOARD", GREY);
    }
}
