/* A web page over the game window (PSP2i's "open website"), through the
 * webview library: WebView2 on Windows. See web_overlay.cpp. */
#ifndef PSP2I_WEB_OVERLAY_H
#define PSP2I_WEB_OVERLAY_H

#ifdef __cplusplus
extern "C" {
#endif

/* Show `url` filling `parent` (an HWND on Windows) until the player closes it
 * (Esc, the page's "Back to the game" bar, Cross / Start / Guide on a
 * controller) or web_overlay_post(WEB_POST_CLOSE) is called. Blocks; the
 * parent window's messages keep being handled meanwhile. Returns 1 if the
 * player closed it, 0 if it was closed from elsewhere, -1 when no web engine
 * is available (the page was opened in the default browser instead, if
 * possible). */
int  web_overlay_show(void *parent, const char *url);

/* Fit the open page to its parent again (call on the parent's WM_SIZE). */
void web_overlay_resize(void);

/* From another thread (the window's own, main.c): close the page and / or
 * fit it again on its thread's next frame tick -- the game thread is inside
 * the page's own message loop then. */
enum { WEB_POST_CLOSE = 1, WEB_POST_RESIZE = 2 };
void web_overlay_post(int what);

#ifdef __cplusplus
}
#endif

#endif /* PSP2I_WEB_OVERLAY_H */
