
#ifndef PSP2I_AUDIO_SDL_H
#define PSP2I_AUDIO_SDL_H

#include <stdbool.h>
#include <stdint.h>

int  audio_init(int want_device);
void audio_shutdown(void);
void audio_set_master(float v);

void audio_set_attenuation(int on, int effects_db, int voice_db, int music_db);

int  audio_plugin_queued(void);
void audio_plugin_put(const int16_t *pcm, uint32_t frames);
void audio_set_tap(void (*fn)(int ch, const int16_t *pcm, uint32_t frames));

#endif
