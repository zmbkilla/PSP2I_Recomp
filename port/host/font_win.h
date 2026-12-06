
#ifndef PSP2I_FONT_WIN_H
#define PSP2I_FONT_WIN_H

int         font_win_init(const char *fonts_dir, const char *pgf_dir);
int         font_win_count(void);
const char *font_win_name(int i);
const char *font_win_key(int i);
int         font_win_find(const char *key);

int         font_win_select(int i);

#endif
