#include <string.h>
#include "runner.h"
#include "game.h"
#include "gfx.h"
#include "budget.h"
#include "../hal/hal.h"
#include "audio_ch.h"
__attribute__((weak)) const uint8_t game_audio_channels = 1;      /* a stereo game defines 2 (game.h) */

static uint16_t prev_held, prev_act;

#ifdef GAME_STRIPS
/* No framebuffer: each dirty rect is drawn a strip at a time and sent (the LCD keeps the picture).
 * The board overlaps STRIP_BUFS strips (cores and DMA); one is enough here. */
static uint16_t strip[SCREEN_W * STRIP_H];

/* The strip's rows addressed as the screen's: only rows y0 .. y0 + STRIP_H - 1 exist. */
static uint16_t *strip_as_screen(int y0) { return (uint16_t *)((uintptr_t)strip - (uintptr_t)y0 * SCREEN_W * 2); }

static void present(rect_t r)
{
    for (int s = r.y / STRIP_H * STRIP_H; s < r.y + r.h; s += STRIP_H) {
        rect_t part = rect_clip(r, (rect_t){0, (int16_t)s, SCREEN_W, STRIP_H});
        if (rect_empty(part)) continue;
        uint16_t *fb = strip_as_screen(s);
        game_draw(fb, part);
        hal_present_rect(fb, part);
    }
}

static void render(dirty_t *d)
{
    game_plan(d);
    game_job();
    for (int i = 0; i < d->n; i++) {
        rect_t r = rect_clip(d->r[i], (rect_t){0, 0, SCREEN_W, SCREEN_H});
        if (!rect_empty(r)) present(r);
    }
    game_drawn();
}
#define VIDEO_BYTES (STRIP_BUFS * STRIP_BYTES)
#else
static uint16_t fb[SCREEN_W * SCREEN_H];

static void render(dirty_t *d)
{
    game_render(fb, d);
    for (int i = 0; i < d->n; i++) {
        rect_t r = rect_clip(d->r[i], (rect_t){0, 0, SCREEN_W, SCREEN_H});
        if (!rect_empty(r)) hal_present_rect(fb, r);
    }
}
#define VIDEO_BYTES FB_BYTES
#endif

void runner_init(void)
{
    prev_held = 0;
    prev_act = 0;
    game_init();
}

/* Sound: a mono game goes to hal_audio as it always did; a stereo game (game_audio_channels == 2) goes to hal_audio_stereo, whose
 * default for a host with one speaker is the two ears added and halved. */
__attribute__((weak)) void game_audio_stereo(int16_t *lr, int n)       /* (a mono game is never asked; this keeps the link whole) */
{
    int16_t m[AUDIO_MAX_PER_FRAME];
    game_audio(m, n);
    stereo_from_mono(lr, m, n);
}
__attribute__((weak)) void hal_audio_stereo(const int16_t *lr, int n)
{
    int16_t m[AUDIO_MAX_PER_FRAME];
    stereo_downmix(m, lr, n);
    hal_audio(m, n);
}
static void sound_make(int16_t *snd, int n)
{
    if (game_audio_channels == 2) game_audio_stereo(snd, n); else game_audio(snd, n);
}
static void sound_out(const int16_t *snd, int n)
{
    if (game_audio_channels == 2) hal_audio_stereo(snd, n); else hal_audio(snd, n);
}

/* The save store's pool of erased sectors is topped up once a frame, after the frame (core/flashstore.c; a host without it: nothing). */
__attribute__((weak)) void svc_flash_tick(uint32_t budget_us) { (void)budget_us; }
__attribute__((weak)) bool svc_flash_busy(void) { return false; }
__attribute__((weak)) void svc_flash_drain(void) { }
__attribute__((weak)) int svc_flash_ready(void) { return 99; }   /* a host without the erased-sector pool never makes a write wait */

void runner_step(input_t in)
{
    in.pressed = (uint16_t)(in.held & ~prev_held);
    prev_held = in.held;
    in.act_pressed |= (uint16_t)(in.act & ~prev_act);
    prev_act = in.act;

    g_gfx.px = 0;
    g_gfx.cubes = 0;
    g_gfx.steps = 0;

    uint32_t t0 = hal_time_us();
    dirty_t d;
    d.n = 0;
    game_update(&in);
    render(&d);
    int16_t snd[AUDIO_MAX_PER_FRAME * 2];
    int nsnd = hal_audio_want();
    sound_make(snd, nsnd);
    uint32_t host_us = hal_time_us() - t0;

    uint32_t bus_us = 0;
    for (int i = 0; i < d.n; i++) {
        rect_t r = rect_clip(d.r[i], (rect_t){0, 0, SCREEN_W, SCREEN_H});
        if (!rect_empty(r)) bus_us += budget_bus_us(r);
    }

    budget_record(g_gfx.px, g_gfx.steps, (uint32_t)d.n, bus_us, host_us);
    sound_out(snd, nsnd);
    svc_flash_tick(1500);
}

void runner_sim(input_t in)
{
    in.pressed = (uint16_t)(in.held & ~prev_held);
    prev_held = in.held;
    in.act_pressed |= (uint16_t)(in.act & ~prev_act);
    prev_act = in.act;
    game_update(&in);
    int16_t snd[AUDIO_MAX_PER_FRAME * 2];
    int nsnd = hal_audio_want();
    sound_make(snd, nsnd);
    sound_out(snd, nsnd);
    svc_flash_tick(1500);
}

/* A host that can tell how many samples its sound device is short of overrides this (SDL does). */
__attribute__((weak)) int hal_audio_want(void) { return AUDIO_PER_FRAME; }

void runner_suspend(void) { game_suspend(); }

/* The network service's RAM counts too (svc_net_bsd.c answers with the board's figure; a host without the service: 0). */
__attribute__((weak)) size_t svc_net_ram(void) { return 0; }
size_t runner_ram(void) { return game_state_bytes() + VIDEO_BYTES + svc_net_ram(); }

int runner_ram_check(void)
{
    size_t ram = runner_ram();
    int over = ram > RAM_BUDGET_BYTES;
    printf("%s RAM: %zu B of %d B (%zu B %s)%s\n", game_name(), ram, RAM_BUDGET_BYTES,
           over ? ram - RAM_BUDGET_BYTES : RAM_BUDGET_BYTES - ram, over ? "over" : "free",
           over ? "  <-- FAIL: over the RAM budget" : "");
    return over;
}

void runner_report(FILE *out)
{
    budget_report(out, game_name(), runner_ram());
}
