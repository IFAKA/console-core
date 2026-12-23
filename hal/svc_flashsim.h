/*
 * svc_flashsim.h - the board's save storage (core/flashstore.c) on a flash simulated in RAM, for the
 * test hosts. Used instead of svc_mem.h: compile with -DSVC_MEM_H -include hal/svc_flashsim.h and add
 * core/flashstore.c. The flash behaves like NOR: erase sets bytes to 0xFF, a program may only clear
 * bits, and programming a page that is not erased aborts (the store must never do that).
 * A test may cut the power: fsim_cut_after(n) lets n more page programs / sector erases happen, the one
 * after it half done, then ignores every one until fsim_reboot().
 */
#ifndef SVC_FLASHSIM_H
#define SVC_FLASHSIM_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "flashstore.h"

#ifndef FSIM_SECTORS
#define FSIM_SECTORS 768                           /* 3 MB, what the board keeps for saves */
#endif

static uint8_t  fsim[FSIM_SECTORS][FS_SECTOR];
static bool     fsim_blank_done;
static long     fsim_budget = -1;                  /* page programs and erases left before the power goes; -1: no cut planned */
static bool     fsim_dead;
static uint32_t fsim_rng = 12345;
static uint32_t fsim_erases[FSIM_SECTORS];         /* erases of each sector (wear) */
static uint32_t fsim_slice;                        /* a test sets it: fs_hw_erase_step takes this many steps (calls) to finish a sector, as the board's slices do; 0: at once */
static long     fsim_step_sec = -1;                /* the sector in progress (half erased: garbage until the last step) */
static uint32_t fsim_step_n;
static uint32_t fsim_step_calls;                   /* steps made, all sectors (a test counts what the tick did) */
static uint32_t fsim_erase_calls;                  /* whole-sector erases made inside a call (fs_hw_erase: not the slices); a test reads it per frame */
static size_t   svc_written;                       /* bytes programmed (tests measure saves) */
static uint32_t svc_day = 9000;                    /* a test may move it on: "the next day" */

static uint32_t svc_min = 17 * 60;                 /* the time of day: 17:00 */

uint32_t svc_today(void) { return svc_day; }
const char *svc_zone(void) { return ""; }
int svc_calm(void) { return 0; }
int svc_pad_ps(void) { return 0; }
uint32_t svc_born(void) { return 0; }
uint32_t svc_minutes(void) { return svc_day * 1440u + svc_min; }

static uint32_t fsim_rand(void) { fsim_rng ^= fsim_rng << 13; fsim_rng ^= fsim_rng >> 17; fsim_rng ^= fsim_rng << 5; return fsim_rng; }

__attribute__((unused)) static void fsim_cut_after(long n) { fsim_budget = n; fsim_dead = false; }
__attribute__((unused)) static void fsim_reboot(void) { fsim_budget = -1; fsim_dead = false; fsim_step_sec = -1; fs_init(); }

uint32_t fs_hw_sectors(void) { return FSIM_SECTORS; }

const uint8_t *fs_hw_sector(uint32_t s)
{
    if (!fsim_blank_done) { memset(fsim, 0xFF, sizeof fsim); fsim_blank_done = true; }
    return fsim[s];
}

/* 1: this operation happens; 0: not; -1: it is the one the power goes during. */
static int fsim_op(void)
{
    if (fsim_dead) return 0;
    if (fsim_budget < 0) return 1;
    if (fsim_budget-- > 0) return 1;
    fsim_dead = true;
    return -1;
}

void fs_hw_erase(uint32_t s)
{
    fsim_erase_calls++;
    fs_hw_sector(0);
    if (fsim_step_sec >= 0) { fprintf(stderr, "flash: erase of sector %u while sector %ld is in slices (a suspended chip ignores it)\n", s, fsim_step_sec); abort(); }
    int r = fsim_op();
    if (r != 0) fsim_erases[s]++;
    if (r == 1) memset(fsim[s], 0xFF, FS_SECTOR);
    else if (r < 0) for (uint32_t i = 0; i < FS_SECTOR; i++) if (fsim_rand() & 1) fsim[s][i] = (uint8_t)fsim_rand();   /* half erased */
}

/* One slice of a sector's erase (see flashstore.h). With fsim_slice N the sector is garbage from the first step until the Nth. */
bool fs_hw_erase_step(uint32_t s, uint32_t budget_us)
{
    (void)budget_us;
    fs_hw_sector(0);
    if (fsim_step_sec >= 0 && (uint32_t)fsim_step_sec != s) { fprintf(stderr, "flash: erase of sector %u started while sector %ld is in slices\n", s, fsim_step_sec); abort(); }
    if (fsim_step_sec < 0) fsim_step_n = 0;
    fsim_step_calls++;
    int r = fsim_op();
    if (r != 0 && fsim_step_n == 0) fsim_erases[s]++;
    if (r == 0) { fsim_step_sec = -1; return true; }   /* the power is gone: nothing happens; "done" so the caller goes on (its state dies with the reboot) */
    if (r < 0) { for (uint32_t i = 0; i < FS_SECTOR; i++) if (fsim_rand() & 1) fsim[s][i] = (uint8_t)fsim_rand(); fsim_step_sec = -1; return true; }
    if (++fsim_step_n >= (fsim_slice ? fsim_slice : 1)) { memset(fsim[s], 0xFF, FS_SECTOR); fsim_step_sec = -1; return true; }
    if (fsim_step_n == 1) for (uint32_t i = 0; i < FS_SECTOR; i++) if (fsim_rand() & 1) fsim[s][i] = (uint8_t)fsim_rand();   /* half erased from the start */
    fsim_step_sec = (long)s;
    return false;
}

void fs_hw_program(uint32_t s, uint32_t off, const uint8_t *src, uint32_t len)
{
    fs_hw_sector(0);
    if (off % FS_PAGE || len % FS_PAGE || off + len > FS_SECTOR) { fprintf(stderr, "flash: program not page aligned\n"); abort(); }
    for (uint32_t p = off; p < off + len; p += FS_PAGE) {
        int r = fsim_op();
        if (!r) return;
        for (uint32_t i = 0; i < FS_PAGE; i++)
            if (fsim[s][p + i] != 0xFF && r > 0) { fprintf(stderr, "flash: programming sector %u page %u that is not erased\n", s, p / FS_PAGE); abort(); }
        if (r < 0) {                               /* cut during the page: some of its bytes */
            for (uint32_t i = 0; i < FS_PAGE; i++) if (fsim_rand() & 1) fsim[s][p + i] &= src[p - off + i];
            return;
        }
        for (uint32_t i = 0; i < FS_PAGE; i++) fsim[s][p + i] &= src[p - off + i];
        svc_written += FS_PAGE;
    }
}

#endif /* SVC_FLASHSIM_H */
