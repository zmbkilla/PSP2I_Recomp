
#ifndef PSP2I_LIFETIME_H
#define PSP2I_LIFETIME_H

#include <stdint.h>

void lifetime_init(const char *exe_dir);

void lifetime_alloc(uint32_t ptr, uint32_t size, uint32_t caller);

void lifetime_effect(uint32_t res);
void lifetime_finish(void);

#endif
