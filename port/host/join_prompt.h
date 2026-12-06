
#ifndef PSP2I_JOIN_PROMPT_H
#define PSP2I_JOIN_PROMPT_H

#include <stdint.h>

#include "menu.h"

enum { JP_ADDR, JP_PORT, JP_PASS, JP_OK, JP_CANCEL, JP_ROWS };
enum { JP_JOIN, JP_HOST, JP_PASSWORD };
#define JP_OSK_COLS 10
#define JP_OSK_ROWS 4
#define JP_PASS_MAX 31

typedef struct {
    int      open;
    int      mode;
    int      wrong;
    int      sel;
    char     text[3][64];
    int      osk, osk_x, osk_y, osk_shift;
    uint32_t prev, prev_psp;
} join_prompt;

void jp_open(join_prompt *p, int host, const char *addr, int port);
void jp_open_password(join_prompt *p, int wrong);

int  jp_update(join_prompt *p, uint32_t held, uint32_t latched, uint32_t psp);

int  jp_key(join_prompt *p, int ch);

const char *jp_addr(const join_prompt *p);
int  jp_port(const join_prompt *p);
const char *jp_pass(const join_prompt *p);

void jp_draw(const join_prompt *p, menu_image *img);

#endif
