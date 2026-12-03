#ifndef PSP2I_MODELX_H
#define PSP2I_MODELX_H
#include <stddef.h>
/* Model extraction (modelx.c): the package-loader hook that records file
 * names (at start), and the engine menu's EXTRACT MODELS: every loaded model
 * to <base_dir>/Data/<group>/<name>.glb, existing files kept. Returns the
 * number written; `summary` gets a short line for the menu. */
void modelx_init(void);
int  modelx_extract(const char *base_dir, char *summary, size_t cap);
#include <stdint.h>
/* LOAD MODELS: models in <base_dir>/Data replace the game's as they load
 * (when `load`); textures named after the game's replace those in the
 * renderer (modelx_texture for gl_ge_set_texture_source). */
/* 1: the renderer clips (GL, D3D11), so the game's CPU near-plane clip is skipped for every model. */
void modelx_set_gpu_clips(int on);
void modelx_start(const char *base_dir, int load);
void modelx_set_load(int on);
void modelx_vblank(void);
/* Revised (debug ad hoc mode) on / off: on, a model in Data/revised/<group>/
 * replaces the game's even with LOAD MODELS off; off drops the textures
 * those models brought. */
void modelx_set_revised(int on);
/* An object a Revised model became (the map builder skips those, 28p). */
int  modelx_is_revised_model(uint32_t obj);
const uint8_t *modelx_texture(uint32_t addr, int *w, int *h);
/* Diagnostics (psp_gpu_set_prim_hook): logs each distinct draw that reads a
 * list LOAD MODELS rebuilt, or the game's list it replaced. */
void modelx_prim(uint32_t vaddr, uint32_t count, uint32_t vt, uint32_t iaddr, uint32_t tex);
unsigned modelx_texture_gen(void);
#endif
