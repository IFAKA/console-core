/*
 * sdl_extra.h - what the SDL host adds to input_t for a mouse-and-keyboard game (SPEC.md, "Mouse and keyboard"):
 * the held-key map (HID usage numbers = SDL scancodes), the mouse buttons and the wheel notches of a frame.
 * Pure functions on plain arrays, so build/stereo-style host checks can run them without a window.
 */
#ifndef SDL_EXTRA_H
#define SDL_EXTRA_H
#include <SDL.h>
#include "platform.h"

static int sdl_wheel_acc;                                   /* notches since the last frame, from the event loop */
static inline void sdl_extra_wheel(int y) { sdl_wheel_acc += y; }

/* k = SDL_GetKeyboardState(); mouse = SDL_BUTTON mask (0 when the mouse is not captured). */
static inline void sdl_extra_fill(input_t *in, const Uint8 *k, uint32_t mouse)
{
    for (int sc = 4; sc <= 101; sc++) if (k[sc]) input_key_set(in, key_from_hid(sc));
    for (int sc = 224; sc <= 231; sc++) if (k[sc]) input_key_set(in, key_from_hid(sc));
    in->mbtn = (uint8_t)(((mouse & SDL_BUTTON(SDL_BUTTON_LEFT)) ? MB_LEFT : 0) | ((mouse & SDL_BUTTON(SDL_BUTTON_RIGHT)) ? MB_RIGHT : 0) |
                         ((mouse & SDL_BUTTON(SDL_BUTTON_MIDDLE)) ? MB_MIDDLE : 0) | ((mouse & SDL_BUTTON(SDL_BUTTON_X1)) ? MB_BACK : 0) |
                         ((mouse & SDL_BUTTON(SDL_BUTTON_X2)) ? MB_FWD : 0));
    int w = sdl_wheel_acc < -127 ? -127 : sdl_wheel_acc > 127 ? 127 : sdl_wheel_acc;
    in->wheel = (int8_t)w; sdl_wheel_acc -= w;
}
#endif
