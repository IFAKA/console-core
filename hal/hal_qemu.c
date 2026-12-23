/*
 * hal_qemu.c - CPU cost ESTIMATE on an emulated Cortex-M33 (the Pico 2's core).
 *
 * The same game code is built for the M33 with its FPU and run under QEMU
 * (mps2-an505 board, -icount shift=0 so guest time advances per instruction).
 * Input is the same seeded random sequence as hal_headless, so the work
 * counters can be compared with `make test-fp`.
 *
 * What is measured: instructions per frame (exact for this build).
 * What is assumed:  cycles per instruction (CPI_LO10..CPI_HI10). Instructions
 *                   are not cycles; real cost depends on pipeline stalls, flash
 *                   cache misses and divides. Treat the ms/fps as +-30-50 %.
 * Not CPU work:     the LCD transfer (DMA on the board). It is computed from
 *                   the dirty rects with the same formula as budget_bus_us.
 *
 * Bare metal, no libc: vector table, startup and semihosting output are here.
 */
#include <stdint.h>
#include <string.h>
#include "platform.h"
#include "game.h"
#include "gfx.h"
#include "testinput.h"
#define SVC_BLOB_CAP 1024                   /* no photos in the CPU estimate */
#include "svc_mem.h"

bool svc_flash_busy(void) { return false; }
void svc_flash_drain(void) { }
int svc_flash_ready(void) { return 99; }   /* (this host does not link core/runner.c, which holds the weak default: no erased-sector pool, a write never waits) */

#ifndef FRAMES
#define FRAMES 600
#endif
#ifndef SEED
#define SEED 1
#endif

/* Assumed Cortex-M33 cycles per instruction x10, code in SRAM or XIP cache. */
#ifdef LK_GEM5
#define CPI_LO10 10
#define CPI_HI10 10
#define CPI_MID10 10
#else
#define CPI_LO10 12
#define CPI_HI10 18
#define CPI_MID10 15
#endif

#if !defined(GAME_STRIPS) || defined(LK_WATER_BENCH)
static uint16_t fb[SCREEN_W * SCREEN_H];   /* drawing in strips: the full-screen water bench only */
#endif

#ifdef GAME_STRIPS
/* As on the board: each dirty rect a strip at a time, through one strip buffer (the LCD keeps the picture). */
static uint16_t strip[SCREEN_W * STRIP_H];

static void render(dirty_t *d)
{
    game_plan(d);
    game_job();
    for (int i = 0; i < d->n; i++)
        for (int s = d->r[i].y / STRIP_H * STRIP_H; s < d->r[i].y + d->r[i].h; s += STRIP_H) {
            rect_t part = d->r[i];
            if (part.y < s) { part.h = (int16_t)(part.h - (s - part.y)); part.y = (int16_t)s; }
            if (part.y + part.h > s + STRIP_H) part.h = (int16_t)(s + STRIP_H - part.y);
            if (part.w > 0 && part.h > 0) game_draw((uint16_t *)((uintptr_t)strip - (uintptr_t)s * SCREEN_W * 2), part);
        }
    game_drawn();
}
#else
static void render(dirty_t *d) { game_render(fb, d); }
#endif
static int16_t  snd[AUDIO_PER_FRAME];

/* ---------- libc bits the games need ---------- */

void *memset(void *d, int c, size_t n) { uint8_t *p = d; while (n--) *p++ = (uint8_t)c; return d; }
void *memcpy(void *d, const void *s, size_t n) { uint8_t *p = d; const uint8_t *q = s; while (n--) *p++ = *q++; return d; }
void *memmove(void *d, const void *s, size_t n)
{
    uint8_t *p = d; const uint8_t *q = s;
    if (p < q) while (n--) *p++ = *q++;
    else { p += n; q += n; while (n--) *--p = *--q; }
    return d;
}
int memcmp(const void *a, const void *b, size_t n)
{
    const uint8_t *p = a, *q = b;
    for (; n; n--, p++, q++) if (*p != *q) return *p - *q;
    return 0;
}
size_t strlen(const char *s) { size_t n = 0; while (s[n]) n++; return n; }
int strncmp(const char *a, const char *b, size_t n)
{
    for (; n; n--, a++, b++) { if (*a != *b) return (unsigned char)*a - (unsigned char)*b; if (!*a) break; }
    return 0;
}
char *strchr(const char *s, int c)
{
    for (;; s++) { if (*s == (char)c) return (char *)s; if (!*s) return 0; }
}
int strcmp(const char *a, const char *b)
{
    while (*a && *a == *b) { a++; b++; }
    return (uint8_t)*a - (uint8_t)*b;
}

int *__errno(void) { static int e; return &e; }         /* newlib's libm (sqrtf, atan2f ...) sets it */

/* ---------- semihosting output ---------- */

static int semi(int op, const void *arg)
{
    register int r0 __asm("r0") = op;
    register const void *r1 __asm("r1") = arg;
    __asm volatile("bkpt 0xAB" : "+r"(r0) : "r"(r1) : "memory");
    return r0;
}

static void out(const char *s) { semi(0x04, s); }                    /* SYS_WRITE0 */
static void quit(int ok) { semi(0x18, (const void *)(ok ? 0x20026 : 0x20023)); for (;;) {} }

static void out_u(uint64_t v)                                        /* 1,234,567 */
{
    char b[32]; int i = 31, n = 0;
    b[i] = 0;
    do { if (n && n % 3 == 0) b[--i] = ','; b[--i] = (char)('0' + v % 10); v /= 10; n++; } while (v);
    out(&b[i]);
}

static void out_d1(uint32_t x10)                                     /* 12.3 */
{
    char b[16]; int i = 15;
    b[i] = 0;
    b[--i] = (char)('0' + x10 % 10);
    b[--i] = '.';
    x10 /= 10;
    do { b[--i] = (char)('0' + x10 % 10); x10 /= 10; } while (x10);
    out(&b[i]);
}

/* ---------- instruction clock: SysTick on the icount virtual clock ---------- */

#define SYST_CSR (*(volatile uint32_t *)0xE000E010)
#define SYST_RVR (*(volatile uint32_t *)0xE000E014)
#define SYST_CVR (*(volatile uint32_t *)0xE000E018)

#ifdef LK_GEM5
/* arcsim-gem5's Pico 2 model (see HISTORY.md): the DWT cycle counter counts the model's core
   clock cycles, flash cache misses and RAM bank waits included, so the unit is cycles and the
   assumed cycles per instruction is 1.0. CLK_NOW counts down like SysTick so the code below
   is shared. */
#define DWT_CTRL   (*(volatile uint32_t *)0xE0001000)
#define DWT_CYCCNT (*(volatile uint32_t *)0xE0001004)
#define DEMCR      (*(volatile uint32_t *)0xE000EDFC)
#define CLK_NOW()  (0u - DWT_CYCCNT)
#define CLK_MASK   0xFFFFFFFFu
#define U_UNIT     "cycles"
static uint32_t ticks_since(uint32_t t0) { return (t0 - CLK_NOW()) & CLK_MASK; }
static uint32_t insns(uint32_t ticks) { return ticks; }
static void calibrate(void) {}
#else
#define CLK_NOW()  SYST_CVR
#define CLK_MASK   0xFFFFFFu
#define U_UNIT     "instructions"
static uint64_t insn_per_tick_x1000;

static uint32_t ticks_since(uint32_t t0) { return (t0 - SYST_CVR) & 0xFFFFFF; }   /* counts down */
static uint32_t insns(uint32_t ticks) { return (uint32_t)(ticks * insn_per_tick_x1000 / 1000); }

/* Calibrate with a loop of exactly 2 instructions per iteration. */
static void calibrate(void)
{
    uint32_t n = 1000000, t0 = SYST_CVR;
    __asm volatile("1: subs %0, %0, #1\n\tbne 1b" : "+r"(n) : : "cc");
    insn_per_tick_x1000 = 2000000000ull / ticks_since(t0);
}
#endif

/* ---------- the run ---------- */

static uint32_t bus_us(rect_t r)                                     /* = budget_bus_us */
{
    if (r.w <= 0 || r.h <= 0) return 0;
    return (uint32_t)((uint64_t)r.w * (uint64_t)r.h * 16u * 1000000ull / SPI_HZ) + SPI_RECT_OVERHEAD_US;
}

static uint32_t ms_x10(uint32_t n_insns, uint32_t cpi10) { return (uint32_t)((uint64_t)n_insns * cpi10 / (CPU_MHZ * 1000u)); }
static uint32_t fps_x10(uint32_t frame_ms_x10)
{
    if (frame_ms_x10 < 10000 / TARGET_FPS) return TARGET_FPS * 10;  /* frames are paced to the target */
    return 100000 / frame_ms_x10;
}
static uint32_t max_u(uint32_t a, uint32_t b) { return a > b ? a : b; }

static void out_fps_line(const char *label, uint32_t cpu_lo, uint32_t cpu_hi, uint32_t bus, int mode)
{
    /* mode 0: draw then send; 1: DMA sends finished bands of the framebuffer while
     * the CPU draws the bands below (top-to-bottom renderers, no extra RAM);
     * 2: same, two cores draw alternate bands */
    uint32_t lo = mode == 0 ? cpu_lo + bus : max_u(mode == 2 ? cpu_lo / 2 : cpu_lo, bus);
    uint32_t hi = mode == 0 ? cpu_hi + bus : max_u(mode == 2 ? cpu_hi / 2 : cpu_hi, bus);
    out(label); out_d1(fps_x10(hi)); out(" - "); out_d1(fps_x10(lo)); out(" fps\n");
}

#ifdef LK_WATER_BENCH
#include "lightkeep.h"
#ifndef WATER_FRAMES
#define WATER_FRAMES 900
#endif
/* make cpu-lk-water: what flowing water costs per frame (world_tick alone)
 * while a flood runs: a 31x31 stone floor high up with nine sources on it and
 * a torch in the way, the water pouring off its edges to the ground. */
static void water_bench(void)
{
    int cx = ffloor(P.x), cz = ffloor(P.z), fy = BUILD_TOP - 6;
    for (int dz = -15; dz <= 15; dz++)
        for (int dx = -15; dx <= 15; dx++) set_block(cx + dx, fy - 1, cz + dz, STONE);
    set_block(cx + 3, fy, cz + 3, TORCH);
    for (int k = 0; k < 9; k++) set_block(cx + (k % 3 - 1) * 10, fy, cz + (k / 3 - 1) * 10, WATER);
    int e0 = nedits;
    uint32_t worst = 0, last = 0, wh = 0;
    uint64_t sum = 0;
    for (uint32_t f = 1; f <= WATER_FRAMES; f++) {
        uint32_t t0 = CLK_NOW();
        world_tick(f);
        uint32_t n = insns(ticks_since(t0));
        sum += n;
        if (n > worst) worst = n;
        uint32_t h = 0;                                     /* the water's state, after the timing */
        for (int i = 0; i < nedits; i++)
            if (edits[i].b > WFLOW || edits[i].b == WATER) h = h * 31 + (uint32_t)(edit_x(&edits[i]) * 7 + edits[i].y * 13 + edit_z(&edits[i])) * edits[i].b;
        if (h != wh) last = f;
        wh = h;
    }
    out("\n=== flowing water on the Pico 2's core (QEMU Cortex-M33), world_tick only ===\n");
    out("  edits the flood used    : "); out_u((uint32_t)(nedits - e0)); out(" (the water last changed at frame "); out_u(last); out(")\n");
    int wet = 0;
    for (int i = 0; i < nedits; i++) wet += edits[i].b == WATER || edits[i].b > WFLOW;
    out("  edits holding water     : "); out_u((uint32_t)wet); out("\n");
    out("  " U_UNIT " / frame    : avg "); out_u(sum / WATER_FRAMES); out(", worst "); out_u(worst); out("\n");
    out("  at "); out_u(CPU_MHZ); out(" MHz, "); out_d1(CPI_LO10); out("-"); out_d1(CPI_HI10); out(" cycles each: worst ");
    out_d1(ms_x10(worst, CPI_LO10)); out("-"); out_d1(ms_x10(worst, CPI_HI10)); out(" ms of the ");
    out_d1(10000 / TARGET_FPS); out(" ms frame\n\n");
    /* drawing it: stand on the platform looking over the water, low water vs drawn full */
    P.x = (float)cx + 0.5f; P.y = (float)fy; P.z = (float)cz - 14.5f; P.yaw = 1.5708f; P.pitch = -0.5f;
    uint32_t draw[2], steps[2];
    static uint8_t keep[sizeof wcol];
    memcpy(keep, wcol, sizeof wcol);
    for (int k = 0; k < 2; k++) {
        if (k) memset(wcol, 0, sizeof wcol);           /* no column has flowing water: all full */
        g_gfx.steps = 0;
        uint32_t t0 = CLK_NOW();
        game_render_full(fb);
        draw[k] = insns(ticks_since(t0));
        steps[k] = g_gfx.steps;
    }
    memcpy(wcol, keep, sizeof wcol);
    out("  drawing the flood       : "); out_u(draw[0]); out(" " U_UNIT ", "); out_u(draw[1]);
    out(" with the water drawn full\n");
    out("  ray steps               : "); out_u(steps[0]); out(", "); out_u(steps[1]); out("\n\n");
    quit(1);
}
#endif

#ifdef LK_AUTOSTART
#include "lightkeep.h"
/* A rainy night on soaked ground, looking down at the grass ahead (worms, frogs and their rims out; the rain drawn):
 * after the walk, the cost of a frame where the most small life is drawn. */
static void night_rain(void)
{
    climate_hold(200, 0); soil_hold = SOIL_MAX;
    P.pitch = -0.55f;
    uint32_t worst = 0, n_up = 0;
    uint64_t sum = 0;
    dirty_t d;
    enum { NF = 120 };
    for (int f = 0; f < NF; f++) {
        input_t in = {0};
        M.tod = LK_DAY_LEN * 85 / 100;
        d.n = 0;
        uint32_t t0 = SYST_CVR;
        game_update(&in);
        n_up = insns(ticks_since(t0));
        render(&d);
        game_audio(snd, AUDIO_PER_FRAME);
        uint32_t n = insns(ticks_since(t0));
        if (f < 4) continue;                            /* the view settling */
        sum += n;
        if (n > worst) worst = n;
    }
    out("\n  a rainy night, soaked   : avg "); out_u((uint32_t)(sum / (NF - 4))); out(", worst "); out_u(worst);
    out(" instructions (of it the update "); out_u(n_up); out("), "); out_d1(ms_x10((uint32_t)(sum / (NF - 4)), CPI_LO10)); out("-");
    out_d1(ms_x10((uint32_t)(sum / (NF - 4)), CPI_HI10)); out(" ms avg\n");
    climate_hold(-1, -1); soil_hold = SOIL_FREE;
}
#endif

__attribute__((noinline)) static void run(void)
{
#ifdef LK_GEM5
    DEMCR |= 1u << 24;                          /* TRCENA */
    DWT_CYCCNT = 0;
    DWT_CTRL |= 1u;                             /* CYCCNTENA */
#else
    SYST_RVR = 0xFFFFFF;
    SYST_CVR = 0;
    SYST_CSR = 5;                               /* enable, processor clock, no interrupt */
#endif
    calibrate();

    uint32_t t_init = CLK_NOW();
    game_init();
    uint32_t init_insns = insns(ticks_since(t_init));
#ifdef LK_WATER_BENCH
    water_bench();
#endif
    testinput_t ti;
    testinput_init(&ti, SEED);
    uint16_t prev = 0;
    uint32_t worst_up = 0, redrawn = 0, first_insns = 0, worst = 0, worst_steps = 0, bus = 0, worst_f = 0, over = 0;
    uint64_t sum = 0, sum_steps = 0, all_steps = 0;

    for (int f = 0; f < FRAMES; f++) {
        input_t in = testinput_next(&ti);
        in.pressed = (uint16_t)(in.held & ~prev);
        prev = in.held;

        dirty_t d;
        d.n = 0;
        g_gfx.px = g_gfx.cubes = g_gfx.steps = 0;
        uint32_t t0 = CLK_NOW();
        game_update(&in);
        uint32_t nu = insns(ticks_since(t0));
        render(&d);
        game_audio(snd, AUDIO_PER_FRAME);
        uint32_t n = insns(ticks_since(t0));

        all_steps += g_gfx.steps;
        if (f == 0) { first_insns = n; continue; }   /* boot frame: whole screen */
        if (d.n == 0) continue;
        uint32_t b = 0;
        for (int i = 0; i < d.n; i++) b += bus_us(d.r[i]);
        bus = max_u(bus, b);
        redrawn++;
        sum += n;
        sum_steps += g_gfx.steps;
        if (n > worst) { worst = n; worst_f = (uint32_t)f; worst_up = nu; }
        over += n > 12000000u;
        if (g_gfx.steps > worst_steps) worst_steps = g_gfx.steps;
    }

    uint32_t avg = redrawn ? (uint32_t)(sum / redrawn) : 0;
    uint32_t avg_steps = redrawn ? (uint32_t)(sum_steps / redrawn) : 0;
    uint32_t bus10 = bus / 100;

    out("\n=== CPU estimate (QEMU Cortex-M33): "); out(game_name());
    out(", "); out_u(FRAMES); out(" frames, seed "); out_u(SEED); out(" ===\n");

    out("\n[MEASURED - " U_UNIT ", exact for this build]\n");
    out("  redrawn frames          : "); out_u(redrawn); out(" of "); out_u(FRAMES - 1);
    out(" (the rest had nothing to redraw)\n");
    out("  " U_UNIT " / redrawn  : avg "); out_u(avg); out(", worst "); out_u(worst); out(" (frame "); out_u(worst_f); out(", of it the game's update "); out_u(worst_up); out("; frames over 12 M: "); out_u(over); out(")\n");
    if (avg_steps) {
        out("  ray-march steps / redrawn: avg "); out_u(avg_steps); out(", worst "); out_u(worst_steps); out("\n");
        out("  " U_UNIT " per step   : ~"); out_u(avg / avg_steps); out("\n");
        out("  steps / frame, all      : avg "); out_u(all_steps / FRAMES);
        out("  (compare with make test-fp, seed "); out_u(SEED); out(")\n");
    }
    out("  game_init (loading)     : "); out_u(init_insns); out(" " U_UNIT "\n");
    out("  boot frame (full screen): "); out_u(first_insns); out(" " U_UNIT "\n");

    out("\n[ESTIMATE - Pico 2 at "); out_u(CPU_MHZ); out(" MHz, assuming "); out_d1(CPI_LO10); out("-"); out_d1(CPI_HI10);
    out(" cycles per instruction]\n");
    uint32_t a_lo = ms_x10(avg, CPI_LO10), a_hi = ms_x10(avg, CPI_HI10);
    uint32_t w_lo = ms_x10(worst, CPI_LO10), w_hi = ms_x10(worst, CPI_HI10);
    out("  CPU per redrawn frame   : avg "); out_d1(a_lo); out("-"); out_d1(a_hi);
    out(" ms, worst "); out_d1(w_lo); out("-"); out_d1(w_hi); out(" ms (budget ");
    out_d1(10000 / TARGET_FPS); out(" ms)\n");
    out("  LCD transfer per redraw : "); out_d1(bus10); out(" ms (deterministic)\n");
    out("\n  fps while moving (avg frame, capped at the target):\n");
    out_fps_line("    draw, then send (1 framebuffer)           : ", a_lo, a_hi, bus10, 0);
    out_fps_line("    DMA sends finished bands while drawing    : ", a_lo, a_hi, bus10, 1);
    out_fps_line("    same, both cores draw                     : ", a_lo, a_hi, bus10, 2);
    out("  fps while moving (worst frame):\n");
    out_fps_line("    both cores + DMA                          : ", w_lo, w_hi, bus10, 2);
#ifdef LK_AUTOSTART
    night_rain();
#endif
    out("\n  Rough by design: only a real board gives the true number.\n\n");
    quit(1);
}

/* ---------- startup ---------- */

extern uint32_t __bss_start, __bss_end, _estack;

static void fault(void) { out("\nCPU fault in the emulated board\n"); quit(0); }

void reset(void)
{
    for (uint32_t *p = &__bss_start; p < &__bss_end; p++) *p = 0;
    *(volatile uint32_t *)0xE000ED88 |= 0xFu << 20;      /* CPACR: enable the FPU */
    __asm volatile("dsb\n\tisb");
    run();
}

__attribute__((section(".vectors"), used))
static const void *const vectors[16] = {
    &_estack, (const void *)reset,
    (const void *)fault, (const void *)fault, (const void *)fault, (const void *)fault,
    (const void *)fault, (const void *)fault, 0, 0, 0,
    (const void *)fault, (const void *)fault, 0, (const void *)fault, (const void *)fault,
};
