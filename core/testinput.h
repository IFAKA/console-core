/*
 * testinput.h - the seeded random input shared by the headless test and the
 * QEMU estimate, so their work counters can be compared frame for frame.
 *
 * Stream a drives the 8 original buttons exactly as before the sticks existed
 * (old games see the same frames). Stream b adds X/Y/L/R and stick positions
 * that are held for a while, like a thumb resting on a stick.
 * With TEST_MENU_BUTTONS (games with menus), stream c also taps START and
 * SELECT now and then; without it nothing changes for the older games.
 */
#ifndef TESTINPUT_H
#define TESTINPUT_H

#include "platform.h"

typedef struct { uint32_t a, b, c; int8_t lx, ly, rx, ry; } testinput_t;

static inline uint32_t ti_next(uint32_t *s)
{
    *s ^= *s << 13; *s ^= *s >> 17; *s ^= *s << 5;
    return *s;
}

static inline void testinput_init(testinput_t *t, uint32_t seed)
{
    t->a = seed ? seed : 1;
    t->b = t->a * 2654435761u | 1u;
    t->c = t->a * 40503u + 977u;
    t->lx = t->ly = t->rx = t->ry = 0;
}

static inline int8_t ti_axis(uint32_t *s)
{
    uint32_t r = ti_next(s);
    return r % 3 == 0 ? 0 : (int8_t)((int)(r >> 8) % 255 - 127);
}

/* Buttons down and stick positions for the next frame (pressed is left 0). */
static inline input_t testinput_next(testinput_t *t)
{
    input_t in = {0};
    if (ti_next(&t->a) % 10 < 4) in.held = (uint16_t)(1u << (ti_next(&t->a) % 6));
    if (ti_next(&t->b) % 10 < 2) in.held |= (uint16_t)(1u << (8 + ti_next(&t->b) % 4));
    if (ti_next(&t->b) % 20 == 0) {
        t->lx = ti_axis(&t->b); t->ly = ti_axis(&t->b);
        t->rx = ti_axis(&t->b); t->ry = ti_axis(&t->b);
    }
#ifdef TEST_MENU_BUTTONS
    uint32_t r = ti_next(&t->c) % 160;
    if (r == 0) in.held |= BTN_START;
    if (r == 1) in.held |= BTN_SELECT;
#endif
    in.lx = t->lx; in.ly = t->ly; in.rx = t->rx; in.ry = t->ry;
    return in;
}

#endif /* TESTINPUT_H */
