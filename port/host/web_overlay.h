
#ifndef PSP2I_WEB_OVERLAY_H
#define PSP2I_WEB_OVERLAY_H

#ifdef __cplusplus
extern "C" {
#endif

int  web_overlay_show(void *parent, const char *url);

void web_overlay_resize(void);

enum { WEB_POST_CLOSE = 1, WEB_POST_RESIZE = 2 };
void web_overlay_post(int what);

#ifdef __cplusplus
}
#endif

#endif
