/* Object lifetimes by kind and frame rate (not in prod): finds objects that
 * live longer at 120 fps than at 60. See lifetime.c. */
#ifndef PSP2I_LIFETIME_H
#define PSP2I_LIFETIME_H

#include <stdint.h>

void lifetime_init(const char *exe_dir);
/* A block from the game's allocator 0x08D5D46C (called from its hook in
 * gamelog.c, after the original): ptr, size, the game code that asked. */
void lifetime_alloc(uint32_t ptr, uint32_t size, uint32_t caller);
/* The effect resource being played (0x08AE4FFC), 0 when it returns: blocks
 * made meanwhile are counted under it. */
void lifetime_effect(uint32_t res);
/* At exit: every waiting free counted, and logs/lifetimes.txt written. */
void lifetime_finish(void);

#endif /* PSP2I_LIFETIME_H */
