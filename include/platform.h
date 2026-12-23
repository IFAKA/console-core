/*
 * platform.h - the contract every game and every host must respect.
 * These numbers ARE the platform. See SPEC.md.
 */
#ifndef PLATFORM_H
#define PLATFORM_H

#include <stdint.h>
#include <stddef.h>

/* Screen: generic 2.4" SPI LCD (ST7789 or ILI9341), landscape, RGB565. */
#define SCREEN_W            320
#define SCREEN_H            240
#define FB_BYTES            (SCREEN_W * SCREEN_H * 2)

/* A game that draws in strips (GAME_STRIPS, see game.h) needs no framebuffer:
 * strips of STRIP_H full-width rows. The board keeps STRIP_BUFS of them: two
 * cores draw while DMA sends the third. STRIP_H is a multiple of 4 (a ray grid row). */
#ifndef STRIP_H                     /* e.g. -DSTRIP_H=32: fewer, bigger strips (more RAM) */
#define STRIP_H             16
#endif
#define STRIP_BUFS          3
#define STRIP_BYTES         (SCREEN_W * STRIP_H * 2)

/* Timing contract. */
#define TARGET_FPS          30
#define FRAME_BUDGET_US     (1000000 / TARGET_FPS)

/* Reference CPU: Raspberry Pi Pico 2 at stock clock, no overclock. */
#ifndef CPU_MHZ                     /* estimate an overclock, e.g. -DCPU_MHZ=300 (not guaranteed) */
#define CPU_MHZ             150
#endif

/* Display link: conservative SPI clock that common modules tolerate. */
#ifndef SPI_HZ                      /* override to test faster panels, e.g. -DSPI_HZ=62500000u */
#define SPI_HZ              40000000u
#endif
/* Cost of addressing a window (column/row/memory-write commands), per rect.
 * Deliberately pessimistic. */
#define SPI_RECT_OVERHEAD_US 20

/* RAM the game may use in total (framebuffer included). The Pico 2 has 520 KB;
 * the rest is left for the SDK, stacks and the host driver. */
#define RAM_BUDGET_BYTES    (400 * 1024)

/* Input: up to 12 buttons and 2 analog sticks. The first 8 buttons are the
 * minimum build; a game that only uses them runs on any build. X, Y, L, R and
 * the sticks exist on the "sticks" build (two thumbsticks, or a Bluetooth
 * gamepad on a Pico 2 W). Without sticks the axes read 0. */
enum {
    BTN_UP     = 1 << 0,
    BTN_DOWN   = 1 << 1,
    BTN_LEFT   = 1 << 2,
    BTN_RIGHT  = 1 << 3,
    BTN_A      = 1 << 4,
    BTN_B      = 1 << 5,
    BTN_START  = 1 << 6,
    BTN_SELECT = 1 << 7,
    BTN_X      = 1 << 8,
    BTN_Y      = 1 << 9,
    BTN_L      = 1 << 10,
    BTN_R      = 1 << 11,
    BTN_SNEAK  = 1 << 12,       /* keyboard shift: held like B in play, but never closes a menu */
    BTN_KEY_L  = 1 << 13,       /* keyboard Q and R: L and R in menus, where the mouse buttons are */
    BTN_KEY_R  = 1 << 14,       /* awkward; nothing in play (L and R are the mouse buttons there) */
    BTN_WHEEL  = 1 << 15        /* with X / Y: they came from the mouse wheel, not a key or the pad */
};

/* Mouse buttons (input_t.mbtn). */
enum { MB_LEFT = 1, MB_RIGHT = 2, MB_MIDDLE = 4, MB_BACK = 8, MB_FWD = 16 };

/* Keyboard keys (input_t.key): the USB HID usage number (what a keyboard sends and what SDL calls a scancode), so every host maps
 * a key the same way. Codes 0..101 are the HID usages; the eight modifier keys (HID 224..231) are moved down to 102..109. */
enum {
    KEY_A = 4, KEY_B, KEY_C, KEY_D, KEY_E, KEY_F, KEY_G, KEY_H, KEY_I, KEY_J, KEY_K, KEY_L, KEY_M,
    KEY_N, KEY_O, KEY_P, KEY_Q, KEY_R, KEY_S, KEY_T, KEY_U, KEY_V, KEY_W, KEY_X, KEY_Y, KEY_Z,        /* 4..29 */
    KEY_1 = 30, KEY_2, KEY_3, KEY_4, KEY_5, KEY_6, KEY_7, KEY_8, KEY_9, KEY_0,                        /* 30..39 */
    KEY_ENTER = 40, KEY_ESC = 41, KEY_BACKSPACE = 42, KEY_TAB = 43, KEY_SPACE = 44,
    KEY_F1 = 58, KEY_F12 = 69,                                                                        /* F1..F12 = 58..69 */
    KEY_RIGHT = 79, KEY_LEFT = 80, KEY_DOWN = 81, KEY_UP = 82,
    KEY_LCTRL = 102, KEY_LSHIFT = 103, KEY_LALT = 104, KEY_LGUI = 105,
    KEY_RCTRL = 106, KEY_RSHIFT = 107, KEY_RALT = 108, KEY_RGUI = 109,
    KEY_COUNT = 128, KEY_BYTES = KEY_COUNT / 8
};

typedef struct {
    uint16_t held;              /* buttons down now */
    uint16_t pressed;           /* buttons that went down this frame */
    int8_t   lx, ly;            /* left stick, -127..127, +x right, +y up */
    int8_t   rx, ry;            /* right stick */
    int16_t  mx, my;            /* mouse motion this frame in raw counts (the device's own units, never scaled or curved: the game
                                   applies sensitivity), +x right, +y down (0 without a mouse). No count is lost: a frame whose sum
                                   does not fit int16 hands the rest to the next frame */
    uint8_t  kbm;               /* 1 = the keyboard / mouse was used last: show their keys, not the pad's */
    uint16_t act, act_pressed;  /* a game's own keyboard / mouse actions (HOTEL: games/hotel/keys.h HX_*), apart from the buttons so a menu never
                                   reads them. act is held; act_pressed is its edge (runner.c) plus any one-frame tap the host sets (the wheel) */
    int8_t   wheel;             /* mouse wheel notches this frame, +up (0 without a mouse). Apart from BTN_WHEEL's X / Y taps */
    uint8_t  mbtn;              /* mouse buttons held, MB_* (3 to 5 buttons). The SDL host also maps left / right to BTN_R / BTN_L as before */
    uint8_t  key[KEY_BYTES];    /* keyboard keys held: bit KEY_x of the 128-bit map (input_key_held). Edges are the game's own (compare with last frame).
                                   A host without a keyboard leaves it 0 */
    char     text;              /* a letter, digit or space typed this frame (A-Z uppercase), 0 = none. Only
                                   while game_wants_text(); a host without a keyboard never sets it */
} input_t;

/* Sound: 16-bit samples at AUDIO_HZ, pulled once per frame (PWM or an I2S DAC on the board, fed by DMA). Mono by default
 * (game_audio). A game that wants two ears says so with `const uint8_t game_audio_channels = 2;` and also gives
 * game_audio_stereo (interleaved L R, n sample frames = 2n int16): see game.h. A mono game sounds the same on every host. */
#define AUDIO_HZ            22050
#define AUDIO_PER_FRAME     (AUDIO_HZ / TARGET_FPS)
#define AUDIO_MAX_PER_FRAME (AUDIO_PER_FRAME * 3)
/* How many samples to make this frame (a host may keep its queue topped up to cover slow frames). */
int hal_audio_want(void);
/* A long stop is coming (a world's load): a host with a sound queue tops it up first. */
void hal_before_stall(void);

typedef struct { int16_t x, y, w, h; } rect_t;

static inline int  input_key_held(const input_t *in, int k) { return (in->key[k >> 3] >> (k & 7)) & 1; }
static inline void input_key_set(input_t *in, int k) { in->key[k >> 3] |= (uint8_t)(1u << (k & 7)); }
/* HID usage -> KEY_ code (-1 = a key the map does not carry). */
static inline int key_from_hid(int u) { return u >= 4 && u <= 101 ? u : u >= 224 && u <= 231 ? u - 122 : -1; }

#define RGB565(r, g, b) \
    ((uint16_t)((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | (((b) & 0xFF) >> 3)))

#endif /* PLATFORM_H */
