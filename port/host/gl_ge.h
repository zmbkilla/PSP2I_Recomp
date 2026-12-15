
#ifndef PSP2I_GL_GE_H
#define PSP2I_GL_GE_H

#include <stdint.h>
#include <stdio.h>

int  gl_ge_init(void);

int  gl_ge_present(uint32_t addr, uint32_t stride, int fmt, uint32_t *out, int w, int h);

int  gl_ge_present_direct(uint32_t addr, uint32_t stride, int fmt, int w, int h,
                          int x, int y, int vw, int vh, int cw, int ch);

void gl_ge_set_render_rows(int rows);
void gl_ge_set_ui_scale(float s);

int  gl_ge_show_scaled(uint32_t addr, uint32_t stride, int fmt, const uint32_t *layer, int w, int h,
                       int x, int y, int vw, int vh, int cw, int ch);

void gl_ge_set_interp(int n);
int  gl_ge_interp(void);
void gl_ge_show_twin(int k);
void gl_ge_interp_stats(char *out, size_t cap);
int  gl_draw_overlay(const uint32_t *px, int w, int h, int x, int y, int vw, int vh, int cw, int ch);
int  gl_blit_frame(const uint32_t *px, int w, int h, int x, int y, int vw, int vh, int cw, int ch);
void gl_ge_report(FILE *out);
void gl_ge_frame_mark(void);
void gl_ge_set_texture_source(const unsigned char *(*fn)(unsigned addr, int *w, int *h), unsigned (*gen)(void));
void gl_ge_state_counts(uint64_t *made, uint64_t *skipped);
void gl_ge_state_reset(void);
void gl_ge_vram_waits(uint64_t *n, uint64_t *us, char *top, size_t cap);

int  gl_platform_init(void);
int  gl_platform_attach(void *window);
void gl_platform_swap(void);
void gl_platform_shot(const char *prefix, int frames);
void gl_platform_release(void);
int  gl_platform_bind(void);

void gl_ge_counts(uint64_t *draws, uint64_t *uploads);

#endif
