/*
 * strip_check.h - for test hosts of a game that draws in strips (GAME_STRIPS).
 * On the board a strip is a 16-row buffer: a row drawn outside it is a write
 * into someone else's RAM. Each strip is drawn alone into a whole screen of a
 * marker colour: nothing outside its rows may change, and inside them it must
 * equal ref, the full redraw just made. Included by one host file.
 */
#ifndef STRIP_CHECK_H
#define STRIP_CHECK_H

#ifdef GAME_STRIPS
#include <string.h>
#include "game.h"

/* Returns the number of strips that wrote outside their rows or drew something else. */
static int strip_check(const uint16_t *ref, uint32_t frame)
{
    static uint16_t canvas[SCREEN_W * SCREEN_H];
    uint16_t mark = (uint16_t)((frame * 2654435761u) >> 16);   /* changes, so no picture can match it by luck twice */
    int bad = 0;
    for (int s = 0; s < SCREEN_H; s += STRIP_H) {
        for (int i = 0; i < SCREEN_W * SCREEN_H; i++) canvas[i] = mark;
        game_draw(canvas, (rect_t){0, (int16_t)s, SCREEN_W, STRIP_H});
        bool ok = memcmp(&canvas[s * SCREEN_W], &ref[s * SCREEN_W], (size_t)SCREEN_W * STRIP_H * 2) == 0;
        for (int i = 0; ok && i < SCREEN_W * SCREEN_H; i++)
            if ((i < s * SCREEN_W || i >= (s + STRIP_H) * SCREEN_W) && canvas[i] != mark) ok = false;
        bad += !ok;
    }
    return bad;
}
#else
static int strip_check(const uint16_t *ref, uint32_t frame) { (void)ref; (void)frame; return 0; }
#endif

#endif /* STRIP_CHECK_H */
