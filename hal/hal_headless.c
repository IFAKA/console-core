/*
 * hal_headless.c - test host. Runs thousands of frames with seeded random
 * input and checks that the simulated LCD (updated ONLY through presented
 * dirty rects) equals a from-scratch full render every single frame.
 *
 * usage: build/headless [frames=3000] [seed=1] [dump.ppm]
 *        build/headless --ram-check     (run by make after linking)
 */
#define _POSIX_C_SOURCE 199309L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "hal.h"
#include "runner.h"
#include "game.h"
#include "gfx.h"
#include "testinput.h"
#include "svc_mem.h"
#include "strip_check.h"

static uint16_t lcd[SCREEN_W * SCREEN_H];
static uint16_t ref[SCREEN_W * SCREEN_H];

uint32_t hal_time_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)(ts.tv_sec * 1000000u + ts.tv_nsec / 1000u);
}

void hal_present_rect(const uint16_t *fb, rect_t r)
{
    for (int y = r.y; y < r.y + r.h; y++)
        memcpy(&lcd[y * SCREEN_W + r.x], &fb[y * SCREEN_W + r.x], (size_t)r.w * 2);
}

void hal_audio(const int16_t *s, int n) { (void)s; (void)n; }

/* Every frame's screen folded into one number: two builds that show the same pictures print the same. */
static uint64_t lcd_hash = 1469598103934665603ull;
static uint64_t fold_lcd(uint64_t h)
{
    const uint32_t *w = (const uint32_t *)lcd;
    for (size_t i = 0; i < sizeof lcd / 4; i++) h = (h ^ w[i]) * 1099511628211ull;
    return h;
}

static void dump_ppm(const char *path)
{
    FILE *f = fopen(path, "wb");
    if (!f) { perror(path); return; }
    fprintf(f, "P6\n%d %d\n255\n", SCREEN_W, SCREEN_H);
    for (int i = 0; i < SCREEN_W * SCREEN_H; i++) {
        uint16_t c = lcd[i];
        unsigned char rgb[3] = {
            (unsigned char)(((c >> 11) & 31) * 255 / 31),
            (unsigned char)(((c >> 5) & 63) * 255 / 63),
            (unsigned char)((c & 31) * 255 / 31) };
        fwrite(rgb, 1, 3, f);
    }
    fclose(f);
}

int main(int argc, char **argv)
{
    if (argc > 1 && !strcmp(argv[1], "--ram-check")) return runner_ram_check();
    int frames = argc > 1 ? atoi(argv[1]) : 3000;
    testinput_t ti;
    testinput_init(&ti, argc > 2 ? (uint32_t)atoi(argv[2]) : 1);
    const char *dump = argc > 3 ? argv[3] : NULL;

    runner_init();
    int mismatches = 0, first_bad = -1, strips_bad = 0;
    for (int f = 0; f < frames; f++) {
        /* sparse random presses so frames differ: ~60% of frames without D-pad/A/B */
        runner_step(testinput_next(&ti));

        lcd_hash = fold_lcd(lcd_hash);
        game_render_full(ref);
        if (f % 5 == 0) strips_bad += strip_check(ref, (uint32_t)f);   /* each strip alone: its own rows, the same pixels */
        if (memcmp(ref, lcd, sizeof lcd) != 0) {
            mismatches++;
            if (first_bad < 0) {
                first_bad = f;
                int n = 0, fx = -1, fy = -1;
                for (int i = 0; i < SCREEN_W * SCREEN_H; i++) if (ref[i] != lcd[i]) { if (fx < 0) { fx = i % SCREEN_W; fy = i / SCREEN_W; } n++; }
                printf("first mismatch: frame %d, %d px, first at %d,%d (full %04x, dirty %04x)\n", f, n, fx, fy, ref[fy * SCREEN_W + fx], lcd[fy * SCREEN_W + fx]);
            }
        }
    }
    printf("selftest: %d frames, seed %s, mismatches: %d%s\n", frames,
           argc > 2 ? argv[2] : "1", mismatches,
           mismatches ? "  <-- FAIL" : "  (PASS: dirty-rect output == full render)");
    if (first_bad >= 0) printf("first mismatching frame: %d\n", first_bad);
    printf("screen fingerprint (every frame): %016llx\n", (unsigned long long)lcd_hash);
#ifdef GAME_STRIPS
    printf("strips drawn alone (every 5th frame): %d wrong%s\n", strips_bad, strips_bad ? "  <-- FAIL" : "  (PASS: only their own rows, the same pixels)");
    if (strips_bad && !mismatches) mismatches = strips_bad;
#endif
    runner_report(stdout);
    if (dump) dump_ppm(dump);
    return mismatches ? 1 : 0;
}
