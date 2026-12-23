/*
 * strips.h - how a host that draws in strips (GAME_STRIPS) turns a frame's dirty rectangles into work:
 * parts (a rectangle inside one strip of STRIP_H rows), which core draws each, and where the pixels of
 * a drawn part sit so that one DMA can send them. Shared by the Pico host (pico/hal_pico.c) and the
 * developer test that runs the same steps on the Mac (hal/hal_cores.c).
 */
#ifndef STRIPS_H
#define STRIPS_H

#include <stdint.h>
#include <string.h>
#include "platform.h"
#include "game.h"
#include "gfx.h"

typedef struct { rect_t r; uint8_t core; } part_t;

/* Each core's first part is cut into a thin head (to the next multiple of STRIP_HEAD_H rows: the drawing works in 8 x 8 cells, a cut inside a
 * cell changes pixels) and the rest: the panel's link starts sending when the first part is drawn, and a whole strip takes ~2.3 ms to draw
 * (board run 4), so the link idled that long at the start of every frame while a night frame is bound by the link (both cores wait for a free
 * buffer, 3.6 + 4.9 ms a frame). Same pixels, one more part per core. 0 turns it off. */
#ifndef STRIP_HEAD_H
#define STRIP_HEAD_H 8
#endif
#define STRIPS_MAX_PARTS (MAX_DIRTY * (SCREEN_H / STRIP_H + 1) + 2)

/* Cut out[i] in two at the next multiple of STRIP_HEAD_H below its end: the head stays at i, the rest goes to i + 1. */
static inline int strips_cut_head(part_t *out, int n, int i)
{
    if (STRIP_HEAD_H <= 0 || n >= STRIPS_MAX_PARTS || i < 0 || i >= n) return n;
    int y = out[i].r.y, cut = (y / STRIP_HEAD_H + 1) * STRIP_HEAD_H;
    if (cut >= y + out[i].r.h) return n;
    memmove(out + i + 1, out + i, (size_t)(n - i) * sizeof *out);
    out[i].r.h = (int16_t)(cut - y);
    out[i + 1].r.y = (int16_t)cut; out[i + 1].r.h = (int16_t)(out[i + 1].r.h - (cut - y));
    return n + 1;
}

/* The frame's rectangles cut at strip borders, in the order of the rectangles and, in each, top to bottom (every part is core 0's). */
static inline int strips_raw(const dirty_t *d, part_t *out)
{
    int n = 0;
    for (int i = 0; i < d->n; i++) {
        rect_t r = rect_clip(d->r[i], (rect_t){0, 0, SCREEN_W, SCREEN_H});
        if (rect_empty(r)) continue;
        for (int s = r.y / STRIP_H * STRIP_H; s < r.y + r.h && n < STRIPS_MAX_PARTS; s += STRIP_H) {
            rect_t p = rect_clip(r, (rect_t){0, (int16_t)s, SCREEN_W, STRIP_H});
            if (!rect_empty(p)) out[n++] = (part_t){p, 0};
        }
    }
    return n;
}

/* Which parts core 1 may draw: those that do not touch the serial rectangle (game_serial_rect: only core 0 draws there). */
static inline void strips_cores(rect_t serial, part_t *out, int from, int n)
{
    for (int i = from; i < n; i++) out[i].core = (uint8_t)(rect_empty(serial) || !rect_intersects(serial, out[i].r));
}

/* The parts of a frame, in the order of the rectangles and, in each, top to bottom. Parts from
 * split_q / 64 of the way on are core 1's, except those that touch the serial rectangle
 * (game_serial_rect: only core 0 draws there). split_q 64: everything is core 0's. Returns how many. */
static inline int strips_build(const dirty_t *d, rect_t serial, int split_q, part_t *out)
{
    int n = strips_raw(d, out);
    int first = n * split_q / 64;                      /* core 1's first part, before the heads are cut */
    if (first < n) n = strips_cut_head(out, n, first);
    if (first > 0) { int m = strips_cut_head(out, n, 0); first += m - n; n = m; }   /* core 0's first part (the cut moves core 1's start by one) */
    strips_cores(serial, out, first, n);
    return n;
}

/* The parts of a frame for cores that take the next part as they get free (strips_take), so no split is guessed from an earlier
 * frame: a frame whose core 1 first makes world columns (game_job) just gives core 0 more parts. Core 0 takes from the front, core 1
 * from the back, so each draws neighbouring strips in a run (taking turns from the front made both cores' drawing 15% dearer: board
 * run 7, draw 31.7 -> 36.5 ms a frame). The first and the last strips are cut into their thin head and the rest; the last head is put
 * at the very end, so the first thing each core draws is a head and the panel's link has two heads to send while full strips draw. */
static inline int strips_build_shared(const dirty_t *d, rect_t serial, part_t *out)
{
    int n = strips_raw(d, out);
    if (n > 1) {
        int m = strips_cut_head(out, n, n - 1);
        if (m > n) { part_t t = out[m - 2]; out[m - 2] = out[m - 1]; out[m - 1] = t; }   /* [.. head rest] to [.. rest head] */
        n = m;
    }
    if (n > 0) n = strips_cut_head(out, n, 0);
    strips_cores(serial, out, 0, n);
    return n;
}

/* The next part for this core (the caller holds a lock, taken[] is one flag a part): core 0 takes what only it may draw first (or it
 * would end alone), then the first part left from the front; core 1 the last it may draw, from the back. -1: none left. */
static inline int strips_take(const part_t *parts, int n, uint8_t *taken, int core)
{
    int got = -1;
    for (int k = 0; !core && k < n && got < 0; k++) if (!taken[k] && !parts[k].core) got = k;
    for (int k = 0; k < n && got < 0; k++) {
        int i = core ? n - 1 - k : k;
        if (!taken[i] && (!core || parts[i].core == 1)) got = i;
    }
    if (got >= 0) taken[got] = 1;
    return got;
}

/* The strip's rows addressed as the screen's (what game_draw takes): only the rows of the strip that
 * starts at screen row s exist. */
static inline uint16_t *strips_screen(uint16_t *base, int s) { return (uint16_t *)((uintptr_t)base - (uintptr_t)s * SCREEN_W * 2); }

/* The part has been drawn into the strip buffer base: a window of r.w x r.h pixels, one after the other,
 * as the panel takes them. A part as wide as the screen already is (its rows follow each other); a narrower
 * one is closed up in place first. Returns the first pixel. */
static inline const uint16_t *strips_pack(uint16_t *base, rect_t r)
{
    int s = r.y / STRIP_H * STRIP_H;
    if (r.w == SCREEN_W) return base + (r.y - s) * SCREEN_W;
    for (int k = 0; k < r.h; k++) memmove(base + k * r.w, base + (r.y - s + k) * SCREEN_W + r.x, (size_t)r.w * 2);
    return base;
}

#endif /* STRIPS_H */
