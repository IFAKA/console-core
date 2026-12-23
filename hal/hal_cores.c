/*
 * hal_cores.c - developer test: the Pico's way of drawing a frame, on the Mac, with two threads for the
 * board's two cores (GAME_CORES = 2). Each frame it does what pico/hal_pico.c does: game_update, game_plan,
 * game_serial_rect, the parts (core/strips.h), each core drawing its parts into a strip buffer of its own,
 * the pixels of a part packed and "sent" to a simulated panel through the part's window, game_drawn.
 * The panel must equal a full redraw after every frame, however the parts are shared out (the board's
 * split at a random place, alternate parts, the other way round), and every strip buffer's neighbours
 * must stay as they were (a row drawn outside its strip is a write into another buffer on the board).
 *
 * build/cores --writes: which variables does game_draw write? (the data segment compared before and after
 * one strip; a variable written there is shared by the cores; transient writes escape this).
 * Core 1 makes the frame's new world columns (game_job) while core 0 plans (a thread started at once after game_update, game.h),
 * then draws its parts: the panel must still equal a full redraw, so the job writes nothing the plan or the drawing reads
 * (a game's own trap, LK_JOB_TRAP in LIGHTKEEP, stops a run that reads it). CORES_JOB_FIRST=1: the job runs alone, before the plan.
 *
 * usage: build/cores [frames=600] [seed=1]     exits 1 on a difference
 */
#define _POSIX_C_SOURCE 200809L
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "hal.h"
#include "game.h"
#include "gfx.h"
#include "strips.h"
#include "testinput.h"
#include "svc_mem.h"
#ifdef __APPLE__
#include <mach-o/dyld.h>
#include <mach-o/getsect.h>
#include <mach-o/ldsyms.h>
#endif

static __thread int this_core;
int game_core(void) { return this_core; }

uint32_t hal_time_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)(ts.tv_sec * 1000000u + ts.tv_nsec / 1000u);
}
void hal_present_rect(const uint16_t *fb, rect_t r) { (void)fb; (void)r; }
void hal_audio(const int16_t *s, int n) { (void)s; (void)n; }

#define GUARD 4096                                      /* pixels either side of a strip buffer */
#define CANARY 0xBEEF
static uint16_t buffer[2][GUARD + SCREEN_W * STRIP_H + GUARD];   /* one strip buffer a core */
static uint16_t panel[SCREEN_W * SCREEN_H];             /* the simulated LCD */
static uint16_t ref[SCREEN_W * SCREEN_H];
static uint16_t canvas[SCREEN_W * SCREEN_H];            /* --writes only */
static part_t   parts[STRIPS_MAX_PARTS];
static int      nparts;

/* The panel takes a window's pixels one after the other. */
static void send(rect_t r, const uint16_t *src)
{
    if (r.x < 0 || r.y < 0 || r.x + r.w > SCREEN_W || r.y + r.h > SCREEN_H || r.w <= 0 || r.h <= 0) { fprintf(stderr, "window outside the screen\n"); exit(1); }
    for (int y = 0; y < r.h; y++) memcpy(&panel[(r.y + y) * SCREEN_W + r.x], src + y * r.w, (size_t)r.w * 2);
}

/* CORES_STRESS=1: short random pauses in both threads (before the job, between parts) so the cores' overlap varies */
static int frame_no;
static int stress;                              /* the longest pause in microseconds */
static void jitter(uint32_t *r)
{
    if (!stress) return;
    *r = *r * 1664525u + 1013904223u;
    uint32_t v = *r >> 12;
    if (v % 3 == 0) { struct timespec ts = {0, (long)(v / 3 % (uint32_t)stress) * 1000}; nanosleep(&ts, NULL); }
    else if (v % 3 == 1) sched_yield();
}
static pthread_t job_thread;                   /* the job, started with the plan (nonzero while it may run) */
static void *job_main(void *arg)
{
    (void)arg;
    this_core = 1;
    uint32_t jr = (uint32_t)hal_time_us() + (uint32_t)frame_no * 2654435761u;
    jitter(&jr);
    game_job();
    return NULL;
}
static pthread_mutex_t lcd_lock = PTHREAD_MUTEX_INITIALIZER;   /* (the board's DMA takes one job at a time) */
static pthread_mutex_t take_lock = PTHREAD_MUTEX_INITIALIZER;
static uint8_t taken[STRIPS_MAX_PARTS];
static int     shared, shared_c1;                       /* this frame's parts are taken as the cores get free (the board's way: strips_take) */

static void *worker(void *arg)
{
    int core = (int)(intptr_t)arg;
    this_core = core;
    uint16_t *base = buffer[core] + GUARD;
    uint32_t jr = (uint32_t)core * 7919u + (uint32_t)hal_time_us() + (uint32_t)frame_no * 2654435761u;
    jitter(&jr);
    if (core == 1 && job_thread) pthread_join(job_thread, NULL);                       /* as on the board: core 1 finishes the world's new columns, which began while core 0 planned, before its parts */
    for (int k = 0, i; k < nparts; k++) {
        if (shared) {
            pthread_mutex_lock(&take_lock);
            i = strips_take(parts, nparts, taken, core);
            if (i >= 0 && core) shared_c1++;
            pthread_mutex_unlock(&take_lock);
            if (i < 0) break;
        } else {
            i = k;
            if (parts[i].core != core) continue;
        }
        jitter(&jr);
        memset(base, 0x5A, SCREEN_W * STRIP_H * 2);      /* what an earlier strip left there: not this one's pixels */
        game_draw(strips_screen(base, parts[i].r.y / STRIP_H * STRIP_H), parts[i].r);
        const uint16_t *px = strips_pack(base, parts[i].r);
        pthread_mutex_lock(&lcd_lock);
        send(parts[i].r, px);
        pthread_mutex_unlock(&lcd_lock);
    }
    return NULL;
}

#ifdef __APPLE__
static int writes(int frames, uint32_t seed)
{
    unsigned long size;
    uint8_t *seg = getsegmentdata(&_mh_execute_header, "__DATA", &size);
    uint8_t *copy = malloc(size), *hit = calloc(size, 1), *jhit = calloc(size, 1);
    if (getenv("CORES_JOBWRITES")) hit = jhit;
    testinput_t ti;
    testinput_init(&ti, seed);
    game_init();
    uint16_t prev = 0;
    for (int f = 0; f < frames; f++) {
        input_t in = testinput_next(&ti);
        in.pressed = (uint16_t)(in.held & ~prev); prev = in.held;
        game_update(&in);
        if (getenv("CORES_JOBWRITES")) { memcpy(copy, seg, size); game_job(); for (unsigned long i = 0; i < size; i++) if (copy[i] != seg[i]) jhit[i] = 1; }
        else game_job();
        game_render_full(ref);
        if (getenv("CORES_JOBWRITES")) continue;
        for (int s = 0; s < SCREEN_H / STRIP_H; s++) {
            memcpy(copy, seg, size);
            game_draw(canvas, (rect_t){0, (int16_t)(s * STRIP_H), SCREEN_W, STRIP_H});
            for (unsigned long i = 0; i < size; i++) if (copy[i] != seg[i]) hit[i] = 1;
        }
    }
    uintptr_t base = (uintptr_t)seg - (uintptr_t)_dyld_get_image_vmaddr_slide(0);
    for (unsigned long i = 0; i < size; i++) {
        if (!hit[i]) continue;
        uintptr_t a = (uintptr_t)seg + i;
        if ((a >= (uintptr_t)canvas && a < (uintptr_t)canvas + sizeof canvas) || (a >= (uintptr_t)ref && a < (uintptr_t)ref + sizeof ref)) continue;
        unsigned long j = i;
        while (j < size && hit[j]) j++;
        printf("written by %s: %#lx (+%lu)\n", getenv("CORES_JOBWRITES") ? "game_job" : "game_draw", (unsigned long)(base + i), j - i);
        i = j;
    }
    return 0;
}
#endif

int main(int argc, char **argv)
{
#ifdef __APPLE__
    if (argc > 1 && !strcmp(argv[1], "--writes")) return writes(argc > 2 ? atoi(argv[2]) : 300, argc > 3 ? (uint32_t)atoi(argv[3]) : 1);
#endif
    stress = getenv("CORES_STRESS") ? atoi(getenv("CORES_STRESS")) : 0;
    int frames = argc > 1 ? atoi(argv[1]) : 600;
    uint32_t seed = argc > 2 ? (uint32_t)atoi(argv[2]) : 1;
    testinput_t ti;
    testinput_init(&ti, seed);
    uint32_t rnd = seed * 2654435761u | 1u;
    for (int c = 0; c < 2; c++) for (int i = 0; i < GUARD; i++) buffer[c][i] = buffer[c][GUARD + SCREEN_W * STRIP_H + i] = CANARY;

    game_init();
    int bad = 0, first_bad = -1, strays = 0, core1_parts = 0, all_parts = 0;
    uint16_t prev = 0;
    for (int f = 0; f < frames; f++) {
        input_t in = testinput_next(&ti);
        in.pressed = (uint16_t)(in.held & ~prev);
        prev = in.held;
        game_update(&in);
        frame_no = f;
        job_thread = 0;
        if (!getenv("CORES_JOB_FIRST")) {   /* the board's way (game.h): core 1 makes the columns while core 0 plans */
            if (pthread_create(&job_thread, NULL, job_main, NULL)) { perror("pthread_create"); return 1; }
        }
        dirty_t d;
        d.n = 0;
        game_plan(&d);
        rect_t serial = game_serial_rect();
        int mode = f % 4, split_q = (int)(ti_next(&rnd) % 65);
        shared = mode == 3;                               /* the board's way: both take the next part when free */
        nparts = shared ? strips_build_shared(&d, serial, parts) : strips_build(&d, serial, split_q, parts);
        memset(taken, 0, sizeof taken);
        shared_c1 = 0;
        if (mode && !shared)                                       /* alternate parts, or the other way round: only the serial rectangle stays on core 0 */
            for (int i = 0; i < nparts; i++)
                parts[i].core = (uint8_t)((mode == 1 ? i & 1 : i < nparts / 2) && (rect_empty(serial) || !rect_intersects(serial, parts[i].r)));
        for (int i = 0; i < nparts; i++) { core1_parts += shared ? 0 : parts[i].core; all_parts++; }

        if (getenv("CORES_JOB_FIRST")) { this_core = 1; game_job(); this_core = 0; }
        pthread_t t;
        pthread_create(&t, NULL, worker, (void *)(intptr_t)1);
        worker((void *)(intptr_t)0);
        pthread_join(t, NULL);
        job_thread = 0;
        this_core = 0;
        core1_parts += shared_c1;
        game_drawn();

        game_render_full(ref);
        if (memcmp(ref, panel, sizeof panel) != 0) {
            bad++; if (first_bad < 0) first_bad = f;
            int x0 = SCREEN_W, y0 = SCREEN_H, x1 = -1, y1 = -1, n = 0;
            for (int i = 0; i < SCREEN_W * SCREEN_H; i++) if (ref[i] != panel[i]) {
                int x = i % SCREEN_W, y = i / SCREEN_W; n++;
                if (x < x0) x0 = x; if (x > x1) x1 = x; if (y < y0) y0 = y; if (y > y1) y1 = y;
            }
            if (getenv("CORES_DUMP")) {
                FILE *o = fopen(getenv("CORES_DUMP"), "wb");
                if (o) { fprintf(o, "P6\n%d %d\n255\n", SCREEN_W, SCREEN_H);
                    for (int i = 0; i < SCREEN_W * SCREEN_H; i++) { uint16_t p = getenv("CORES_REF") ? ref[i] : panel[i]; unsigned char c[3] = {(unsigned char)((p >> 11) << 3), (unsigned char)(((p >> 5) & 63) << 2), (unsigned char)((p & 31) << 3)}; fwrite(c, 1, 3, o); }
                    fclose(o); }
            }
            fprintf(stderr, "frame %d: %d pixels differ in x %d..%d y %d..%d (mode %d)\n", f, n, x0, x1, y0, y1, mode);
            for (int i = 0; i < nparts; i++) if (parts[i].r.x <= x1 && parts[i].r.x + parts[i].r.w > x0 && parts[i].r.y <= y1 && parts[i].r.y + parts[i].r.h > y0)
                fprintf(stderr, "  part %d core %d rect %d,%d %dx%d\n", i, parts[i].core, parts[i].r.x, parts[i].r.y, parts[i].r.w, parts[i].r.h);
        }
        for (int c = 0; c < 2; c++)
            for (int i = 0; i < GUARD; i++)
                if (buffer[c][i] != CANARY || buffer[c][GUARD + SCREEN_W * STRIP_H + i] != CANARY) { strays++; break; }
    }
    printf("cores: %d frames, seed %u: %d parts drawn, %d of them by core 1; screens that differ from a full redraw: %d%s; strip buffers written outside: %d%s\n",
           frames, seed, all_parts, core1_parts, bad, bad ? "  <-- FAIL" : "", strays, strays ? "  <-- FAIL" : "");
    if (first_bad >= 0) printf("first bad frame: %d\n", first_bad);
    if (!bad && !strays) printf("PASS: the board's frame (parts, two cores, packed windows) == a full redraw\n");
    return bad || strays ? 1 : 0;
}
