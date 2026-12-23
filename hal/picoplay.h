/*
 * picoplay.h - what the Pico 2 binary under QEMU (hal_picoplay.c) and the Mac window (picoplay_view.c) say to
 * each other, over two FIFOs. Both sides are little-endian ARM / Mac, so structs go over the pipe as they are.
 *
 * Host to guest, once a frame:  one input_t.
 * Guest to host: first a PP_HELLO; then each frame some PP_PART (a rect_t, then its rows of RGB565 pixels,
 * h rows of w pixels) as the game drew them in strips, and one PP_END (the frame's instruction counts, the
 * dirty rects, the audio samples that follow). A closed input FIFO ends the guest.
 */
#ifndef PICOPLAY_H
#define PICOPLAY_H

#include <stdint.h>
#include "platform.h"
#include "game.h"

enum { PP_HELLO = 0x4c4b3031, PP_PART = 1, PP_END = 2 };

typedef struct { uint32_t tag, init_insns, mhz; } pp_hello_t;   /* mhz: the clock the game was built for (LK_MHZ, 0 = unknown): the window models that one */
typedef struct { uint32_t tag; rect_t r; } pp_part_t;
typedef struct {
    uint32_t tag;
    uint32_t update_insns;      /* game_update */
    uint32_t draw_insns;        /* game_plan, game_draw of every strip, game_drawn (sending the pixels is not counted) */
    uint32_t audio_insns;       /* game_audio */
    uint32_t nsamples;          /* int16 samples follow this record */
    int32_t  ndirty;
    rect_t   dirty[MAX_DIRTY];
    uint32_t wants_text;        /* game_wants_text() */
    uint32_t screen;            /* LIGHTKEEP's screen (menus.h SC_*), for the log: which screens are slow */
    uint32_t gov;               /* the frame governor's level (render.h gov_lvl) */
    uint32_t job_insns;         /* game_job (not in draw_insns): the board runs it on core 1 while the frame draws */
} pp_end_t;

#endif
