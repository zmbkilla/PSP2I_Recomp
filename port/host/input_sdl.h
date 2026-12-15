
#ifndef PSP2I_INPUT_SDL_H
#define PSP2I_INPUT_SDL_H

#include <stdint.h>

int  input_sdl_init(void);
void input_sdl_shutdown(void);

int  input_sdl_poll(uint32_t *buttons, uint8_t *ax, uint8_t *ay);

#define INPUT_HOST_GUIDE  0x1u
#define INPUT_HOST_RSTICK 0x2u
uint32_t input_sdl_host_buttons(void);

void input_sdl_set_swap_circle_cross(int on);

void input_sdl_right_stick(uint8_t *x, uint8_t *y);

int  input_sdl_controller(char *name, uint32_t cap);

#endif
