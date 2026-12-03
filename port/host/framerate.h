/* PSP2i frame rate (30 = the game's own, 60 and 120 = through its frame-rate
 * API; 120 also doubles the emulated display's refresh). See framerate.c. */
#ifndef PSP2I_FRAMERATE_H
#define PSP2I_FRAMERATE_H

void framerate_init(int fps);

/* Change the target (30, 60 or 120) at run time. Takes effect at the game's
 * next frame, through its own setFrameRate. */
void framerate_set(int fps);
int  framerate_target(void);

/* The frame rate in the game's timing state (what it is actually pacing and
 * stepping for), or 0 before the game first sets one. */
int  framerate_game_fps(void);

/* Frames so far that missed their vblank at 120 Hz and did not wait for the
 * next one. */
unsigned long long framerate_late_frames(void);

/* File requests the port served at the game's check for them (file loading). */
unsigned long long framerate_served_at_check(void);

/* DLC files the DLC loader got done without waiting a frame per stage. */
unsigned long long framerate_dlc_files_quick(void);

/* Where framerate.c logs (fast loading); NULL = nowhere. */
void framerate_set_log(void (*fn)(const char *fmt, ...));

/* 30, 60 or 120: the nearest supported target for an fps value (anything
 * else is 30). */
int  framerate_normalize(int fps);

/* The engine menu's TESTS page (both off by default; see framerate.c):
 * ticks = the game's 1/60 s tick field paced as at 30 at 60 too (above 60
 * it always is),
 * logic = frame-counted functions (LOGIC_30HZ) run on 30 Hz frames only. */
void framerate_set_tests(int ticks, int logic);

/* GRAPHICS > FPS FIXES: the frame-timing reads in port/fps30.txt at their
 * 30 fps values while the game runs above 30 (on by default). */
void framerate_set_fps_fixes(int on);
int  framerate_fps_fixes(void);
#endif /* PSP2I_FRAMERATE_H */
