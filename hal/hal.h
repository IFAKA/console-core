/*
 * hal.h - what a host (Mac window, headless test, or the real Pico) provides.
 * The game core never includes anything else about the outside world.
 */
#ifndef HAL_H
#define HAL_H

#include "platform.h"

uint32_t hal_time_us(void);

/* Send one rectangle of the framebuffer to the LCD. On the board this is a
 * window-addressed SPI transfer; on the Mac it updates a simulated LCD that
 * only changes where rectangles were sent. */
void hal_present_rect(const uint16_t *fb, rect_t r);

/* Play one frame of sound samples (AUDIO_PER_FRAME, mono). */
void hal_audio(const int16_t *s, int n);
/* The same for a stereo game: n frames, interleaved L R. Optional: runner.c has a weak default that adds the ears and calls hal_audio. */
void hal_audio_stereo(const int16_t *lr, int n);

#endif /* HAL_H */
