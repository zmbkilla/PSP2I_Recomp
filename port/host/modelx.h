#ifndef PSP2I_MODELX_H
#define PSP2I_MODELX_H
#include <stddef.h>

void modelx_init(void);
int  modelx_extract(const char *base_dir, char *summary, size_t cap);
#include <stdint.h>

void modelx_set_gpu_clips(int on);
void modelx_start(const char *base_dir, int load);
void modelx_set_load(int on);
void modelx_vblank(void);

int  modelx_pack(const char *dir, int on);
int  modelx_pack_owns(uint32_t obj);
const uint8_t *modelx_texture(uint32_t addr, int *w, int *h);

void modelx_prim(uint32_t vaddr, uint32_t count, uint32_t vt, uint32_t iaddr, uint32_t tex);
unsigned modelx_texture_gen(void);
uint32_t modelx_texture_find(const char *name);
int modelx_texture_read(const char *name, void *rgba, uint32_t cap, uint32_t *w, uint32_t *h);
int modelx_texture_set(const char *name, const void *rgba, uint32_t w, uint32_t h);
#endif
