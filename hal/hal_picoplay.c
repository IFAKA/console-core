/*
 * hal_picoplay.c - the Pico 2 side of `make pico-play`: the game built for the Cortex-M33 (as hal_qemu.c does),
 * run under QEMU, but driven by a Mac window instead of a fixed script (hal/picoplay_view.c; protocol in
 * picoplay.h). Each frame it reads one input over a FIFO, runs game_update and the strip drawing, and sends back
 * the instruction counts, every strip drawn and the frame's sound. The window paces itself by those counts, so
 * the player feels the speed the Pico 2 would run at.
 *
 * The FIFOs are named by the window: its directory arrives as the semihosting command line argument
 * (qemu -semihosting-config arg=DIR), and the files in it are "in" (to us) and "out" (from us).
 * Instructions are counted exactly as in hal_qemu.c (SysTick on the icount clock); the time spent sending is
 * measured and taken out, so the counts are the game's own. Saves stay in RAM for the session.
 */
#include <stdint.h>
#include <string.h>
#include "platform.h"
#include "game.h"
#include "gfx.h"
#include "picoplay.h"

#ifdef PP_DEV_ENV
void dev_toggle(void);                                 /* games/lightkeep/dev.h */
#endif
extern uint8_t gov_lvl, gov_far;
extern int scr;                                        /* LIGHTKEEP's screen (menus.h): named in the window's log */
#define SVC_BLOB_CAP 1024                   /* no photos here */
#define SVC_MEM_CAP 3840                    /* the board's one flash sector per slot */
#define SVC_REG_POOL 32768                  /* the changes of a world (regions, services.h): 128 KB of the model's RAM */
/* Blobs here are svc_mem.h's, 1 KB (no photos); the edit logs (save.c ELB) have real room always (a flash blob on the board: at 1 KB a save was refused
   after ~170 placed blocks and "continue" came back at the older save); with PP_PHOTOS slot 1's photo blobs have it too (RAM has no room for all 24). */
#define svc_blob_read  svc_blob_read_tiny
#define svc_blob_write svc_blob_write_tiny
#define svc_blob_size  svc_blob_size_tiny
#define svc_blob_erase svc_blob_erase_tiny
#define svc_blob_sync  svc_blob_sync_tiny
#include "svc_mem.h"
extern _Bool world_progressive;                   /* (world.h) a new world's window grows over frames: the eyes adjust */
#undef svc_blob_read
#undef svc_blob_write
#undef svc_blob_size
#undef svc_blob_erase
#undef svc_blob_sync
/* slot 1: THB 2 (86x70x2 = 12 KB), PHB 9, TGB 13 (SMALLS x 3,844 B), SHB 0 (photo.c's shells: MAX_PHOTOS places of 3,840 B;
   the model has 2 MB of RAM, the board keeps them in flash). Counters: pp_blob_fail = writes refused. */
#ifndef PP_TGB_CAP
#define PP_TGB_CAP (16 * 3844)
#endif
#ifndef PP_SHB_CAP
#define PP_SHB_CAP (64 * 3840)
#endif
#ifdef PP_PHOTOS
static uint8_t pp_thb[12040], pp_phb[4096], pp_tgb[PP_TGB_CAP], pp_shb[PP_SHB_CAP];
#endif
#define PP_ELB0 (4 * SVC_SLOTS)                        /* save.c ELB: two logs a slot */
#define PP_ELB_CAP (24 * 1024)
static uint8_t pp_elb[2 * SVC_SLOTS][PP_ELB_CAP];
static size_t pp_len[SVC_BLOBS];
uint32_t pp_blob_fail, pp_blob_writes, pp_blob_bytes, pp_fail_b;
static uint8_t *pp_mem(int b, size_t *cap)
{
    if (b >= PP_ELB0 && b < PP_ELB0 + 2 * SVC_SLOTS) { *cap = PP_ELB_CAP; return pp_elb[b - PP_ELB0]; }
#ifdef PP_PHOTOS
    switch (b) { case 2: *cap = sizeof pp_thb; return pp_thb;
                 case 9: *cap = sizeof pp_phb; return pp_phb; case 13: *cap = sizeof pp_tgb; return pp_tgb;
                 case 0: *cap = sizeof pp_shb; return pp_shb; default: break; }
#endif
    *cap = 0; return 0;
}
size_t svc_blob_size(int b) { size_t c; return pp_mem(b, &c) ? pp_len[b] : svc_blob_size_tiny(b); }
bool svc_blob_read(int b, size_t off, void *p, size_t n)
{
    size_t cap; uint8_t *m = pp_mem(b, &cap);
    if (!m) return svc_blob_read_tiny(b, off, p, n);
    if (off > pp_len[b] || n > pp_len[b] - off) return false;
    memcpy(p, m + off, n); return true;
}
bool svc_blob_write(int b, size_t off, const void *p, size_t n)
{
    size_t cap; uint8_t *m = pp_mem(b, &cap);
    if (!m) return svc_blob_write_tiny(b, off, p, n);
    if (off > pp_len[b] || off + n > cap) { pp_blob_fail++; pp_fail_b = (uint32_t)b * 100000u + (uint32_t)n; return false; }
    memcpy(m + off, p, n); pp_blob_writes++; pp_blob_bytes += (uint32_t)n;
    if (off + n > pp_len[b]) pp_len[b] = off + n;
    return true;
}
bool svc_blob_sync(int b) { return b >= 0 && b < SVC_BLOBS; }
void svc_blob_erase(int b) { size_t c; if (pp_mem(b, &c)) pp_len[b] = 0; else svc_blob_erase_tiny(b); }

static uint16_t strip[SCREEN_W * STRIP_H];  /* as on the board: one strip buffer, the LCD (the window) keeps the picture */
static int16_t  snd[AUDIO_PER_FRAME];

/* ---------- libc bits the games need (as in hal_qemu.c) ---------- */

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

int *__errno(void) { static int e; return &e; }

/* ---------- semihosting: the FIFOs ---------- */

static int semi(int op, const void *arg)
{
    register int r0 __asm("r0") = op;
    register const void *r1 __asm("r1") = arg;
    __asm volatile("bkpt 0xAB" : "+r"(r0) : "r"(r1) : "memory");
    return r0;
}

#ifdef LK_TAKELOG
void pp_note(const char *s) { semi(0x04, s); }                 /* (scenes.sh take scenes: photo.c's timing line) */
#endif
static void quit(int ok) { semi(0x18, (const void *)(ok ? 0x20026 : 0x20023)); for (;;) {} }

static int sys_open(const char *path, int mode)                     /* SYS_OPEN: mode 1 = "rb", 5 = "wb" */
{
    uint32_t a[3] = { (uint32_t)(uintptr_t)path, (uint32_t)mode, (uint32_t)strlen(path) };
    return semi(0x01, a);
}

static int rd_all(int fd, void *p, size_t n)                        /* 1 = got it all, 0 = the window closed */
{
    uint8_t *b = p;
    while (n) {
        uint32_t a[3] = { (uint32_t)fd, (uint32_t)(uintptr_t)b, (uint32_t)n };
        int left = semi(0x06, a);                                   /* SYS_READ returns the bytes NOT read */
        if (left < 0 || (size_t)left >= n) return 0;
        b += n - (size_t)left; n = (size_t)left;
    }
    return 1;
}

#ifdef PP_DEV_ENV
/* LK_DEV builds (make pico-play-dev): games/lightkeep/dev.c reads LK_DEV_SEED, _NIGHT and the rest through pp_dev_env. The window writes the
 * values it was started with to "env" in its directory ("NAME=value" lines); they are read once at start. */
static char dev_env_buf[512];
const char *pp_dev_env(const char *name)
{
    size_t n = strlen(name);
    for (char *l = dev_env_buf; *l; ) {
        char *e = strchr(l, '\n');
        if (!strncmp(l, name, n) && l[n] == '=') {
            static char v[64];                                      /* a copy: the buffer keeps its newlines for the next lookup */
            size_t k = 0;
            for (const char *c = l + n + 1; *c && *c != '\n' && k < sizeof v - 1; c++) v[k++] = *c;
            v[k] = 0;
            return v;
        }
        if (!e) break;
        l = e + 1;
    }
    return 0;
}
#endif

static int fd_in, fd_out;
static uint32_t io_ticks;                                           /* SysTick ticks spent sending (see below) */

#define SYST_CSR (*(volatile uint32_t *)0xE000E010)
#define SYST_RVR (*(volatile uint32_t *)0xE000E014)
#define SYST_CVR (*(volatile uint32_t *)0xE000E018)
static uint32_t ticks_since(uint32_t t0) { return (t0 - SYST_CVR) & 0xFFFFFF; }   /* counts down */

static void wr_all(const void *p, size_t n)
{
    const uint8_t *b = p;
    uint32_t t0 = SYST_CVR;
    while (n) {
        uint32_t a[3] = { (uint32_t)fd_out, (uint32_t)(uintptr_t)b, (uint32_t)n };
        int left = semi(0x05, a);                                   /* SYS_WRITE returns the bytes NOT written */
        if (left < 0 || (size_t)left >= n) quit(0);                 /* the window is gone */
        b += n - (size_t)left; n = (size_t)left;
    }
    io_ticks += ticks_since(t0);
}

/* ---------- instruction clock (as in hal_qemu.c) ---------- */

static uint64_t insn_per_tick_x1000;
static uint32_t last_upd_insns;
uint32_t svc_update_insns(void) { return last_upd_insns; }
bool svc_flash_busy(void) { return false; }
void svc_flash_drain(void) { }
int svc_flash_ready(void) { return 99; }   /* no erased-sector pool on this host (the weak default of core/runner.c) */
#ifdef GAME_CORES   /* a build that asks which core it is (PROF_FLAGS=-DGAME_CORES=2): an out-of-line call as the board's, always core 0, to measure what each call costs */
__attribute__((noinline)) int game_core(void) { return 0; }
#endif
static uint32_t last_draw_insns;
uint32_t svc_draw_insns(void) { return last_draw_insns; }            /* (the frame governor learns what a view really costs against its model) */
static uint32_t insns(uint32_t ticks) { return (uint32_t)(ticks * insn_per_tick_x1000 / 1000); }
static uint32_t upd_t0;
uint32_t svc_update_so_far(void) { return insns(ticks_since(upd_t0)); }   /* (the photo's recording slices to it) */

static void calibrate(void)                                         /* a loop of exactly 2 instructions per iteration */
{
    uint32_t n = 1000000, t0 = SYST_CVR;
    __asm volatile("1: subs %0, %0, #1\n\tbne 1b" : "+r"(n) : : "cc");
    insn_per_tick_x1000 = 2000000000ull / ticks_since(t0);
}

#ifdef LK_STATS
/* LK_STATS builds (./prof.sh --stats): when the window closes, the renderer's cell counts go to qemu's console as "STATS name=n ..." */
extern int render_stats(uint32_t *out, const char *const **names);
static void print_stats(void)
{
    static uint32_t v[64];
    const char *const *nm;
    int n = render_stats(v, &nm);
    semi(0x04, "STATS");
    for (int i = 0; i < n; i++) {
        char b[16], *e = b + sizeof b - 1;
        *e = 0;
        uint32_t x = v[i];
        do { *--e = (char)('0' + x % 10); x /= 10; } while (x);
        semi(0x04, " "); semi(0x04, nm[i]); semi(0x04, "="); semi(0x04, e);
    }
    semi(0x04, "\n");
}
#endif

/* ---------- the run ---------- */

static void send_part(rect_t r, int strip_y)
{
    pp_part_t h = { PP_PART, r };
    wr_all(&h, sizeof h);
    for (int y = r.y; y < r.y + r.h; y++) wr_all(&strip[(y - strip_y) * SCREEN_W + r.x], (size_t)r.w * 2);
}

/* As on the board: each dirty rect a strip at a time, through one strip buffer. */
static uint32_t job_ticks;                                          /* SysTick ticks game_job took this frame */

static void render(dirty_t *d)
{
    game_plan(d);
    uint32_t tj = SYST_CVR;
    game_job();
    job_ticks = ticks_since(tj);
    for (int i = 0; i < d->n; i++)
        for (int s = d->r[i].y / STRIP_H * STRIP_H; s < d->r[i].y + d->r[i].h; s += STRIP_H) {
            rect_t part = d->r[i];
            if (part.y < s) { part.h = (int16_t)(part.h - (s - part.y)); part.y = (int16_t)s; }
            if (part.y + part.h > s + STRIP_H) part.h = (int16_t)(s + STRIP_H - part.y);
            if (part.w > 0 && part.h > 0) {
                game_draw((uint16_t *)((uintptr_t)strip - (uintptr_t)s * SCREEN_W * 2), part);
                send_part(part, s);
            }
        }
    game_drawn();
}

static void open_pipes(void)
{
    static char cmd[256], p_in[280], p_out[280];
    uint32_t a[2] = { (uint32_t)(uintptr_t)cmd, sizeof cmd };
    if (semi(0x15, a) != 0) quit(0);                                /* SYS_GET_CMDLINE: "kernel dir" */
    char *dir = cmd;
    for (char *c = cmd; *c; c++) if (*c == ' ') dir = c + 1;
    size_t n = strlen(dir);
    memcpy(p_in, dir, n); memcpy(p_in + n, "/in", 4);
    memcpy(p_out, dir, n); memcpy(p_out + n, "/out", 5);
    fd_in = sys_open(p_in, 1);                                      /* the window opens its ends in the same order */
    fd_out = sys_open(p_out, 5);
    if (fd_in < 0 || fd_out < 0) quit(0);
#ifdef PP_DEV_ENV
    memcpy(p_in + n, "/env", 5);
    int fe = sys_open(p_in, 1);
    if (fe >= 0) {
        uint32_t a[3] = { (uint32_t)fe, (uint32_t)(uintptr_t)dev_env_buf, sizeof dev_env_buf - 1 };
        int left = semi(0x06, a);                                   /* bytes NOT read */
        if (left >= 0 && (size_t)left <= sizeof dev_env_buf - 1) dev_env_buf[sizeof dev_env_buf - 1 - (size_t)left] = 0;
        semi(0x02, &fe);                                            /* SYS_CLOSE */
    }
#endif
}

__attribute__((noinline)) static void run(void)
{
    SYST_RVR = 0xFFFFFF;
    SYST_CVR = 0;
    SYST_CSR = 5;                               /* enable, processor clock, no interrupt */
    calibrate();
    open_pipes();

    uint32_t t_init = SYST_CVR;
    world_progressive = 1;
    game_init();
    #ifdef LK_MHZ
    pp_hello_t hello = { PP_HELLO, insns(ticks_since(t_init)), LK_MHZ };
#else
    pp_hello_t hello = { PP_HELLO, insns(ticks_since(t_init)), 0 };
#endif
    wr_all(&hello, sizeof hello);

    uint16_t prev = 0;
    for (;;) {
        input_t in;
        if (!rd_all(fd_in, &in, sizeof in)) {
#ifdef LK_STATS
            print_stats();
#endif
#ifdef PP_PHOTOS
            { char b[128]; const uint32_t v[4] = { pp_blob_writes, pp_blob_bytes, pp_blob_fail, pp_fail_b }; int n = 0;
              memcpy(b, "blob writes/bytes/refused/last-refused(blob*1e5+len):", 52); n = 52;
              for (int k = 0; k < 4; k++) { char t[12]; int m = 0; uint32_t x = v[k]; do { t[m++] = (char)('0' + x % 10); x /= 10; } while (x);
                                            b[n++] = ' '; while (m) b[n++] = t[--m]; }
              b[n++] = '\n'; b[n] = 0; semi(0x04, b); }
#endif
            quit(1);
        }
#ifdef PP_DEV_ENV
        if (in.kbm & 2) dev_toggle();                               /* the window sends F3 as bit 1 of kbm */
#endif
        in.kbm &= 1;
        in.pressed = (uint16_t)(in.held & ~prev);
        prev = in.held;

        dirty_t d;
        d.n = 0;
        io_ticks = 0;
        uint32_t t0 = SYST_CVR;
        upd_t0 = t0;
        game_update(&in);
        uint32_t t_up = ticks_since(t0);
        last_upd_insns = insns(t_up);
        render(&d);
        uint32_t t_dr = ticks_since(t0) - io_ticks - job_ticks;
        last_draw_insns = insns(t_dr - t_up);
        game_audio(snd, AUDIO_PER_FRAME);
        uint32_t t_au = ticks_since(t0) - io_ticks - job_ticks;

        pp_end_t e = { PP_END, insns(t_up), insns(t_dr - t_up), insns(t_au - t_dr), AUDIO_PER_FRAME, d.n, {{0}}, game_wants_text(), (uint32_t)scr, (uint32_t)gov_lvl | (uint32_t)gov_far << 8, insns(job_ticks) };
        for (int i = 0; i < d.n; i++) e.dirty[i] = d.r[i];
        wr_all(&e, sizeof e);
        wr_all(snd, sizeof snd);
    }
}

/* ---------- startup ---------- */

extern uint32_t __bss_start, __bss_end, _estack;

static void fault(void) { semi(0x04, "\nCPU fault in the emulated board\n"); quit(0); }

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
