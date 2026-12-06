#ifndef PSP2I_GAMELOG_H
#define PSP2I_GAMELOG_H

void gamelog_init(const char *exe_dir);
void gamelog_note(const char *fmt, ...);

#endif
