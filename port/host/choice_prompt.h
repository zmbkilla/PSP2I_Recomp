
#ifndef PSP2I_CHOICE_PROMPT_H
#define PSP2I_CHOICE_PROMPT_H

#include <stdint.h>

#include "menu.h"

#define CP_BODY_MAX 16

typedef struct {
    int         open;
    int         sel;
    const char *title;
    const char *item[2];
    const char *note[2];
    const char *body[CP_BODY_MAX];
    int         nbody;
    uint32_t    prev;
} choice_prompt;

void cp_open(choice_prompt *p, const char *title, const char *a, const char *note_a,
             const char *b, const char *note_b);

int  cp_update(choice_prompt *p, uint32_t held, uint32_t latched);

int  cp_key(choice_prompt *p, int ch);

void cp_set_body(choice_prompt *p, const char *const *lines, int n);

void cp_draw(const choice_prompt *p, menu_image *img);

#endif
