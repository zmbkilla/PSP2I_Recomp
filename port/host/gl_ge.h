/* OpenGL GE backend and window blit (gl_ge.c): portable, needs a current
 * OpenGL 3.3 core context with the entry points loaded (gl_load). */
#ifndef PSP2I_GL_GE_H
#define PSP2I_GL_GE_H

#include <stdint.h>
#include <stdio.h>

/* Install the backend (psp_gpu_set_backend). 0 on success. */
int  gl_ge_init(void);
/* As d3d11_present: 1 = `out` holds the displayed frame from an asynchronous
 * copy, 2 = keep the last picture, 0 = read VRAM (it is current). */
int  gl_ge_present(uint32_t addr, uint32_t stride, int fmt, uint32_t *out, int w, int h);
/* Draw the composed frame (0xAARRGGBB, w x h) into the default framebuffer:
 * cleared to black (cw x ch), the frame in the rect x, y, vw, vh (top-left
 * origin). The platform swaps buffers afterwards. 0 on success. */
/* The displayed frame drawn into the window as gl_blit_frame does, but
 * straight from its render target (no readback); 0 when the CPU's copy is the
 * current one (then gl_ge_present + gl_blit_frame). */
int  gl_ge_present_direct(uint32_t addr, uint32_t stride, int fmt, int w, int h,
                          int x, int y, int vw, int vh, int cw, int ch);
/* Render scale: targets drawn at `rows` / 272 times the PSP's size (272 or
 * less: as the PSP). Set before the first draw. */
void gl_ge_set_render_rows(int rows);
/* With a render scale: the scaled display target into the window with
 * `layer` (0xAARRGGBB, w x h; alpha 0 = clear) over it; the platform swaps
 * afterwards. 0 when the CPU's copy is current (then gl_blit_frame). */
int  gl_ge_show_scaled(uint32_t addr, uint32_t stride, int fmt, const uint32_t *layer, int w, int h,
                       int x, int y, int vw, int vh, int cw, int ch);
/* Interpolation (menu 60 / 120 FPS, the game at 30): every target gets n
 * twins (gl_ge_set_interp(n): 0 off, 1 or 3), twin k drawn with the 3D
 * matrices k/(n+1) of the way from the previous frame's to this frame's.
 * gl_ge_show_twin(k): the next gl_ge_show_scaled shows twin k (1..n), 0 the
 * frame itself (works at any render scale while on). gl_ge_interp: n. */
void gl_ge_set_interp(int n);
int  gl_ge_interp(void);
void gl_ge_show_twin(int k);
void gl_ge_interp_stats(char *out, size_t cap);
/* A small 0xAARRGGBB image over the window, scaled to vw x vh at x, y. */
int  gl_draw_overlay(const uint32_t *px, int w, int h, int x, int y, int vw, int vh, int cw, int ch);
int  gl_blit_frame(const uint32_t *px, int w, int h, int x, int y, int vw, int vh, int cw, int ch);
void gl_ge_report(FILE *out);
/* Call before each swap: the GPU time of each shown frame, for the report. */
void gl_ge_frame_mark(void);
/* Texture replacement: fn(pixel address) -> RGBA (w x h) or NULL; gen() changes when the images do. */
void gl_ge_set_texture_source(const unsigned char *(*fn)(unsigned addr, int *w, int *h), unsigned (*gen)(void));
void gl_ge_state_counts(uint64_t *made, uint64_t *skipped);
void gl_ge_state_reset(void);           /* GL state was set outside gl_ge.c (its cache is stale) */
void gl_ge_vram_waits(uint64_t *n, uint64_t *us, char *top, size_t cap);

/* The platform layer (gl_wgl.c on Windows). */
int  gl_platform_init(void);            /* context on a hidden window; 0 on success */
int  gl_platform_attach(void *window);  /* render to this window from now on (HWND) */
void gl_platform_swap(void);
/* The next `frames` frames as shown in the window to <prefix>_N.ppm (F12). */
void gl_platform_shot(const char *prefix, int frames);
void gl_platform_release(void);         /* the context leaves this thread */
int  gl_platform_bind(void);             /* ... and is made current on this one */

#endif
