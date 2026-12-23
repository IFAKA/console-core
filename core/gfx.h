/* gfx.h - tiny drawing helpers that also count the work they do. */
#ifndef GFX_H
#define GFX_H

#include <stdbool.h>
#include "platform.h"

/* Work counters, reset by the runner every frame. These are the same on the
 * Mac and on the board, so they can be calibrated against real hardware. */
typedef struct {
    uint32_t px;     /* pixels written (counts overdraw) */
    uint32_t cubes;  /* iso cubes drawn */
    uint32_t steps;  /* voxel ray-march steps (first-person games) */
} gfx_stats_t;

extern gfx_stats_t g_gfx;

rect_t rect_clip(rect_t a, rect_t b);
bool   rect_empty(rect_t r);
bool   rect_intersects(rect_t a, rect_t b);
rect_t rect_union(rect_t a, rect_t b);

/* All drawing is clipped to the screen AND to the given clip rect. */
void gfx_fill(uint16_t *fb, rect_t r, uint16_t color);
void gfx_vspan(uint16_t *fb, int x, int y0, int y1, uint16_t color, rect_t clip);
void gfx_pixel(uint16_t *fb, int x, int y, uint16_t color, rect_t clip);

#endif /* GFX_H */
