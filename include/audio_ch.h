/*
 * audio_ch.h - stereo support shared by the hosts and games (see game.h).
 * game_audio_channels is 1 unless the game defines `const uint8_t game_audio_channels = 2;` (the hosts, core/runner.c and
 * pico/hal_pico.c, each hold a weak 1 that the game's definition replaces).
 */
#ifndef AUDIO_CH_H
#define AUDIO_CH_H
#include <stdint.h>

extern const uint8_t game_audio_channels;

/* n mono samples -> n interleaved L R frames (both ears the same). */
static inline void stereo_from_mono(int16_t *lr, const int16_t *m, int n)
{
    for (int i = n - 1; i >= 0; i--) { lr[2 * i] = m[i]; lr[2 * i + 1] = m[i]; }   /* back to front: lr and m may be one buffer */
}
/* n L R frames -> n mono samples (the ears added and halved). */
static inline void stereo_downmix(int16_t *m, const int16_t *lr, int n)
{
    for (int i = 0; i < n; i++) m[i] = (int16_t)(((int)lr[2 * i] + (int)lr[2 * i + 1]) >> 1);
}
#endif
