/* A two-choice prompt in the game window (the debug Normal / Revised ad hoc
 * choice), drawn like the join prompt (join_prompt.h). Logic and drawing
 * only, no platform dependencies.
 *
 * Up / Down pick a row; Circle or Enter accepts; Cross or Esc backs out. */
#ifndef PSP2I_CHOICE_PROMPT_H
#define PSP2I_CHOICE_PROMPT_H

#include <stdint.h>

#include "menu.h"

#define CP_BODY_MAX 16

typedef struct {
    int         open;
    int         sel;                  /* 0 or 1 */
    const char *title;
    const char *item[2];
    const char *note[2];              /* one line under the items for the selected one */
    const char *body[CP_BODY_MAX];    /* lines between the title and the items (cp_set_body) */
    int         nbody;
    uint32_t    prev;
} choice_prompt;

void cp_open(choice_prompt *p, const char *title, const char *a, const char *note_a,
             const char *b, const char *note_b);

/* One input sample (MI_* held, and pressed-and-released since the last
 * call). Returns 0 while open, 1 or 2 for the chosen row, -1 backed out;
 * it closes itself on an answer. */
int  cp_update(choice_prompt *p, uint32_t held, uint32_t latched);

/* A key: 3 up, 4 down, '\r' accept, 27 back out. Returns as cp_update. */
int  cp_key(choice_prompt *p, int ch);

/* Lines shown between the title and the items, after cp_open (the strings
 * are kept, not copied). */
void cp_set_body(choice_prompt *p, const char *const *lines, int n);

void cp_draw(const choice_prompt *p, menu_image *img);

#endif /* PSP2I_CHOICE_PROMPT_H */
