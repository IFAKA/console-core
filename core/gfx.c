#include "gfx.h"

gfx_stats_t g_gfx;

static const rect_t SCREEN = {0, 0, SCREEN_W, SCREEN_H};

bool rect_empty(rect_t r) { return r.w <= 0 || r.h <= 0; }

rect_t rect_clip(rect_t a, rect_t b)
{
    int x0 = a.x > b.x ? a.x : b.x;
    int y0 = a.y > b.y ? a.y : b.y;
    int x1 = (a.x + a.w) < (b.x + b.w) ? (a.x + a.w) : (b.x + b.w);
    int y1 = (a.y + a.h) < (b.y + b.h) ? (a.y + a.h) : (b.y + b.h);
    rect_t r = {(int16_t)x0, (int16_t)y0, (int16_t)(x1 - x0), (int16_t)(y1 - y0)};
    if (r.w < 0) r.w = 0;
    if (r.h < 0) r.h = 0;
    return r;
}

bool rect_intersects(rect_t a, rect_t b) { return !rect_empty(rect_clip(a, b)); }

rect_t rect_union(rect_t a, rect_t b)
{
    if (rect_empty(a)) return b;
    if (rect_empty(b)) return a;
    int x0 = a.x < b.x ? a.x : b.x;
    int y0 = a.y < b.y ? a.y : b.y;
    int x1 = (a.x + a.w) > (b.x + b.w) ? (a.x + a.w) : (b.x + b.w);
    int y1 = (a.y + a.h) > (b.y + b.h) ? (a.y + a.h) : (b.y + b.h);
    rect_t r = {(int16_t)x0, (int16_t)y0, (int16_t)(x1 - x0), (int16_t)(y1 - y0)};
    return r;
}

void gfx_fill(uint16_t *fb, rect_t r, uint16_t color)
{
    r = rect_clip(r, SCREEN);
    for (int y = r.y; y < r.y + r.h; y++) {
        uint16_t *row = fb + y * SCREEN_W + r.x;
        for (int x = 0; x < r.w; x++) row[x] = color;
    }
    g_gfx.px += (uint32_t)r.w * (uint32_t)r.h;
}

void gfx_vspan(uint16_t *fb, int x, int y0, int y1, uint16_t color, rect_t clip)
{
    clip = rect_clip(clip, SCREEN);
    if (x < clip.x || x >= clip.x + clip.w) return;
    if (y0 < clip.y) y0 = clip.y;
    if (y1 > clip.y + clip.h - 1) y1 = clip.y + clip.h - 1;
    for (int y = y0; y <= y1; y++) fb[y * SCREEN_W + x] = color;
    if (y1 >= y0) g_gfx.px += (uint32_t)(y1 - y0 + 1);
}

void gfx_pixel(uint16_t *fb, int x, int y, uint16_t color, rect_t clip)
{
    gfx_vspan(fb, x, y, y, color, clip);
}
