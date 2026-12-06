
#ifndef PSP2I_PRESENT_H
#define PSP2I_PRESENT_H

#include <stdint.h>

#ifdef _WIN32
#include <windows.h>

int  present_init(HWND wnd);

int  present_frame(const uint32_t *px, int w, int h);
void present_resized(void);
int  present_active(void);
#endif

void present_fit(int cw, int ch, int fw, int fh, int *x, int *y, int *w, int *h);

#endif
