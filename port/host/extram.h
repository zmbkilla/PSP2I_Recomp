#ifndef PSP2I_EXTRAM_H
#define PSP2I_EXTRAM_H

#include <stdint.h>

uint32_t extram_alloc(uint32_t size);
uint32_t extram_alloc_cpu(uint32_t size);
uint32_t extram_top(void);
void     extram_free(uint32_t addr);
uint32_t extram_used(void);

#endif
