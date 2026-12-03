/* The ad hoc prompt: hosting asks the port and an optional room password,
 * joining the host's address and port, and -- when the room has a password --
 * the password, in the game window like the settings menu (menu.h). Logic
 * and drawing only, no platform dependencies.
 *
 * Its rows: the fields shown for the mode (JP_HOST: PORT, PASSWORD; JP_JOIN:
 * HOST ADDRESS, PORT; JP_PASSWORD: PASSWORD), then the buttons (HOST, JOIN or
 * OK, then CANCEL). Up / Down move between rows, Left / Right along the
 * buttons. Circle on a field opens the on-screen keyboard (the D-pad picks a
 * key, Circle types it, Triangle is Shift, Square deletes, Start or Cross
 * closes it); Circle on a button presses it; Cross cancels. The keyboard
 * types into the selected field; Enter answers, Escape cancels, Tab moves.
 * The password shows as asterisks.
 *
 * main.c opens it when the ad hoc link asks (adhoc_link_prompt_wanted,
 * adhoc_link_password_wanted), feeds it the input once per vblank and typed
 * characters, draws it over the presented image, and hands the answer back
 * (adhoc_link_prompt_answer, adhoc_link_password_answer). */
#ifndef PSP2I_JOIN_PROMPT_H
#define PSP2I_JOIN_PROMPT_H

#include <stdint.h>

#include "menu.h"

enum { JP_ADDR, JP_PORT, JP_PASS, JP_OK, JP_CANCEL, JP_ROWS };
enum { JP_JOIN, JP_HOST, JP_PASSWORD };          /* the prompt's mode */
#define JP_OSK_COLS 10
#define JP_OSK_ROWS 4
#define JP_PASS_MAX 31

typedef struct {
    int      open;
    int      mode;         /* JP_JOIN, JP_HOST, JP_PASSWORD */
    int      wrong;        /* JP_PASSWORD: the last one was refused */
    int      sel;          /* JP_* row */
    char     text[3][64];  /* JP_ADDR, JP_PORT, JP_PASS */
    int      osk, osk_x, osk_y, osk_shift;
    uint32_t prev, prev_psp;
} join_prompt;

/* host: 1 = JP_HOST (port, password), 0 = JP_JOIN (address, port). */
void jp_open(join_prompt *p, int host, const char *addr, int port);
/* The room's password, for a joiner (wrong: the last one was refused). */
void jp_open_password(join_prompt *p, int wrong);

/* One input sample: menu inputs (MI_*) held and pressed-and-released since
 * the last call, and the PSP buttons held (Square, Triangle, Start for the
 * keyboard). Returns 0 while open, 1 answered (jp_addr / jp_port / jp_pass),
 * -1 cancelled; it closes itself either way. */
int  jp_update(join_prompt *p, uint32_t held, uint32_t latched, uint32_t psp);

/* A typed character into the selected field: printable ones are added;
 * '\b' deletes; '\t' or 4 moves to the next row, 3 to the previous; '\r'
 * answers, 27 cancels.
 * Returns as jp_update. */
int  jp_key(join_prompt *p, int ch);

const char *jp_addr(const join_prompt *p);
int  jp_port(const join_prompt *p);      /* 0 if not a port */
const char *jp_pass(const join_prompt *p);

void jp_draw(const join_prompt *p, menu_image *img);

#endif /* PSP2I_JOIN_PROMPT_H */
