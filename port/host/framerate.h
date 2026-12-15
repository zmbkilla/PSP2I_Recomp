
#ifndef PSP2I_FRAMERATE_H
#define PSP2I_FRAMERATE_H

void framerate_init(int fps);

void framerate_set(int fps);
void framerate_reapply(void);
int  framerate_target(void);

int  framerate_game_fps(void);

unsigned long long framerate_late_frames(void);

unsigned long long framerate_served_at_check(void);

unsigned long long framerate_dlc_files_quick(void);

void framerate_set_log(void (*fn)(const char *fmt, ...));

int  framerate_normalize(int fps);

void framerate_set_tests(int ticks, int logic);

void framerate_set_fps_fixes(int on);
int  framerate_fps_fixes(void);
#endif
