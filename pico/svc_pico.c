/*
 * svc_pico.c - what the Pico 2 gives core/flashstore.c (the last 3 MB of its flash) and the game's clock.
 *
 * Flash erase and program stop the chip reading its own flash, so both run through flash_safe_execute: the
 * other core is parked in RAM and interrupts are off while it lasts. An erase takes ~45 ms (the spec allows
 * more): the sound ring is topped up first (hal_before_flash) so it does not run dry.
 */
#include <string.h>
#include <stdio.h>
#include "pico/stdlib.h"
#include "pico/flash.h"
#include "hardware/flash.h"
#include "hardware/structs/qmi.h"
#include "hardware/structs/pads_qspi.h"
#include "hardware/structs/timer.h"
#include "hardware/xip_cache.h"
#include "pico/bootrom.h"
#include "hardware/i2c.h"
#include "flashstore.h"
#include "pins.h"
#include "hal_pico.h"

#ifndef FS_BYTES                        /* a LINK build takes less: from the same start, so older saves load, and nothing above it is touched */
#define FS_BYTES   (3u * 1024 * 1024)
#endif
#define FS_OFFSET  (PICO_FLASH_SIZE_BYTES - 3u * 1024 * 1024)

extern char __flash_binary_end;

static void erase_recover(void);

void svc_pico_init(void)
{
    erase_recover();                    /* a reset in the middle of a sliced erase leaves the chip suspended: finish it before any other write */
    if ((uintptr_t)&__flash_binary_end - XIP_BASE > FS_OFFSET - FS_SECTOR) panic("the program grew into the save area (3 MB at the end of flash)");
    fs_async(true);                     /* a sector is programmed 2 pages a frame (flashstore.h): a page is ~0.4 ms, a whole sector in a frame was 6-10 ms */
}

uint32_t       fs_hw_sectors(void) { return FS_BYTES / FS_SECTOR; }
const uint8_t *fs_hw_sector(uint32_t s) { return (const uint8_t *)(XIP_BASE + FS_OFFSET + s * FS_SECTOR); }

typedef struct { uint32_t off, len; const uint8_t *src; } flash_job_t;

static void erase_cb(void *p) { const flash_job_t *j = p; flash_range_erase(j->off, j->len); }
static void program_cb(void *p) { const flash_job_t *j = p; flash_range_program(j->off, j->src, j->len); }

void fs_hw_erase(uint32_t s)
{
    flash_job_t j = {FS_OFFSET + s * FS_SECTOR, FS_SECTOR, NULL};
    hal_before_flash();
    if (flash_safe_execute(erase_cb, &j, 2000) != PICO_OK) panic("flash erase");
}

void fs_hw_program(uint32_t s, uint32_t off, const uint8_t *src, uint32_t len)
{
    flash_job_t j = {FS_OFFSET + s * FS_SECTOR + off, len, src};
    if (len > 2 * FS_PAGE) hal_before_flash();          /* (a short program, the tick's pages, is under 1.5 ms: the sound ring needs no top-up) */
    if (flash_safe_execute(program_cb, &j, 2000) != PICO_OK) panic("flash program");
}


/* ---------- a sector erase in slices (core/flashstore.c fs_prepare) ----------
 * An erase takes ~45 ms (the spec allows 400) and the chip cannot be read while it runs: done in one piece it is a stalled
 * frame. Here a slice runs the erase for at most the time the frame has left, then Erase Suspend (0x75) lets the chip read
 * again; the next slice sends Resume (0x7A). Winbond W25Q32 timing: tSUS (suspend to ready) 20 us max, and a Resume must be
 * 20 us old before the next Suspend. SUS (status register 2, bit 7) says whether the erase is suspended or ended.
 * Modelled on pico-sdk hardware_flash (flash_do_cmd): the same ROM calls and the same state save; all of it runs from RAM.
 * While a sector is suspended other sectors can be read and programmed, but no other erase starts (flashstore.c finishes first). */
#define Q_CS_ON()   hw_set_bits(&qmi_hw->direct_csr, QMI_DIRECT_CSR_ASSERT_CS0N_BITS)
#define Q_CS_OFF()  hw_clear_bits(&qmi_hw->direct_csr, QMI_DIRECT_CSR_ASSERT_CS0N_BITS)

static void __no_inline_not_in_flash_func(q_xfer)(const uint8_t *tx, uint8_t *rx, size_t n)   /* direct mode is on */
{
    size_t tx_left = n, rx_left = n;
    Q_CS_ON();
    while (tx_left || rx_left) {
        uint32_t f = qmi_hw->direct_csr;
        if (!(f & QMI_DIRECT_CSR_TXFULL_BITS) && tx_left) { qmi_hw->direct_tx = *tx++; tx_left--; }
        if (!(f & QMI_DIRECT_CSR_RXEMPTY_BITS) && rx_left) { *rx++ = (uint8_t)qmi_hw->direct_rx; rx_left--; }
    }
    Q_CS_OFF();
}

static uint8_t __no_inline_not_in_flash_func(q_reg)(uint8_t cmd)      /* a status register: 0x05 (BUSY = bit 0), 0x35 (SUS = bit 7) */
{
    uint8_t tx[2] = {cmd, 0}, rx[2];
    q_xfer(tx, rx, 2);
    return rx[1];
}

static void __no_inline_not_in_flash_func(q_cmd)(uint8_t cmd) { uint8_t rx; q_xfer(&cmd, &rx, 1); }

/* A copy of the fast-read (XIP) setup the boot ROM leaves in boot RAM, taken once before the first slice: pico-sdk flash.c
   flash_init_boot2_copyout, 64 words from BOOTRAM_BASE. Called as a function it sets the QMI back to the quad read it had. */
static uint32_t xip_setup[64];
static bool xip_setup_ok;
static void xip_setup_copy(void)
{
    if (xip_setup_ok) return;
    const volatile uint32_t *from = (const volatile uint32_t *)BOOTRAM_BASE;
    for (int i = 0; i < 64; i++) xip_setup[i] = from[i];
    __compiler_memory_barrier();
    xip_setup_ok = true;
}

enum { ER_START, ER_RESUME, ER_RECOVER };
#define ER_SUS   0x80
#define ER_TSUS  25u                        /* us: a Resume this old may be suspended again */

/* One slice. Returns true: the sector is erased. false: it is suspended (or the chip would not say). */
static bool __no_inline_not_in_flash_func(erase_slice)(uint32_t addr, uint32_t budget_us, int mode)
{
    rom_connect_internal_flash_fn connect = (rom_connect_internal_flash_fn)rom_func_lookup_inline(ROM_FUNC_CONNECT_INTERNAL_FLASH);
    rom_flash_exit_xip_fn exit_xip = (rom_flash_exit_xip_fn)rom_func_lookup_inline(ROM_FUNC_FLASH_EXIT_XIP);
    rom_flash_flush_cache_fn flush = (rom_flash_flush_cache_fn)rom_func_lookup_inline(ROM_FUNC_FLASH_FLUSH_CACHE);
    uint32_t pads[count_of(pads_qspi_hw->io)];
    xip_cache_clean_all();
    for (size_t i = 0; i < count_of(pads); i++) pads[i] = pads_qspi_hw->io[i];
    __compiler_memory_barrier();
    connect();
    exit_xip();
    hw_set_bits(&qmi_hw->direct_csr, QMI_DIRECT_CSR_EN_BITS);

    bool done = false;
    uint32_t t0 = timer_hw->timerawl, t_res = t0;
    if (mode == ER_RECOVER) {
        if (q_reg(0x35) & ER_SUS) mode = ER_RESUME; else done = true;        /* nothing was left suspended */
    }
    if (!done) {
        if (mode == ER_START) {
            while (q_reg(0x05) & 1) { }
            q_cmd(0x06);                                                      /* write enable */
            uint8_t tx[4] = {0x20, (uint8_t)(addr >> 16), (uint8_t)(addr >> 8), (uint8_t)addr}, rx[4];
            q_xfer(tx, rx, 4);                                                /* sector erase (4 KB) */
        } else {
            q_cmd(0x7A);                                                      /* erase resume */
        }
        t_res = timer_hw->timerawl;
        for (;;) {
            uint32_t now = timer_hw->timerawl;
            if (!(q_reg(0x05) & 1)) {
                if (!(q_reg(0x35) & ER_SUS)) { done = true; break; }          /* ended */
                if (now - t_res > 100) break;                                 /* still "suspended" long after a Resume: leave it to the next slice */
                continue;                                                     /* (BUSY not up yet just after the command) */
            }
            if (now - t0 >= budget_us && now - t_res >= ER_TSUS) break;       /* out of time: suspend it */
        }
        if (!done) {
            q_cmd(0x75);                                                      /* erase suspend */
            uint32_t ts = timer_hw->timerawl;
            while ((q_reg(0x05) & 1) && timer_hw->timerawl - ts < 2000) { }   /* ready within tSUS (20 us max) */
            if (!(q_reg(0x35) & ER_SUS)) done = true;                         /* it ended before the Suspend took hold */
        }
    }
    hw_clear_bits(&qmi_hw->direct_csr, QMI_DIRECT_CSR_EN_BITS);
    Q_CS_OFF();
    /* Only the erased sector's cache lines go stale, and only once its erase ends (nothing reads a sector mid-erase): emptying the
       whole 16 KB XIP cache after every slice made the next frame refill its data from flash (board run 3: 149 frames over 33.3 ms
       against 95, about 670 sliced frames). The start-up recovery does not know the sector, so it empties all. */
    if (mode == ER_RECOVER) flush();
    else if (done) xip_cache_invalidate_range(addr, FS_SECTOR);
    ((void (*)(void))((intptr_t)xip_setup + 1))();       /* the boot ROM's own fast-read setup again (as pico-sdk flash.c does); the ROM's
                                                            flash_enter_cmd_xip would leave the slow 03h serial read for all code after */
    for (size_t i = 0; i < count_of(pads); i++) pads_qspi_hw->io[i] = pads[i];
    return done;
}

typedef struct { uint32_t addr, budget; int mode; bool done; } slice_job_t;
static void slice_cb(void *p) { slice_job_t *j = p; j->done = erase_slice(j->addr, j->budget, j->mode); }

static int erase_cur = -1;                  /* the sector in slices (its erase started and not ended), or -1 */

/* 1: the sector is erased, 0: suspended, -1: the slice did not run (core 1 not yet ready for the lockout): the store tries next frame. */
static int slice_run(uint32_t addr, uint32_t budget, int mode)
{
    slice_job_t j = {addr, budget, mode, false};
    xip_setup_copy();
    if (budget > 2000) hal_before_flash();  /* a long one (a whole erase): top the sound ring up first */
    if (flash_safe_execute(slice_cb, &j, 2000) != PICO_OK) return -1;
    return j.done ? 1 : 0;
}

/* At start (svc_pico_init, before core 1 is launched): flash_safe_execute would refuse (PICO_ERROR_NOT_PERMITTED: core 1 is not yet a
   lockout victim) and slice_run would panic before USB is up. Only core 0 runs here, so masking its interrupts is the whole safe zone. */
static void erase_recover(void)
{
    xip_setup_copy();
    uint32_t irq = save_and_disable_interrupts();
    erase_slice(0, 1000000u, ER_RECOVER);
    restore_interrupts(irq);
    erase_cur = -1;
}

bool fs_hw_erase_step(uint32_t s, uint32_t budget_us)
{
    if (budget_us < 100) return false;                                          /* not worth a slice */
    int mode = erase_cur == (int)s ? ER_RESUME : ER_START;
    int r = slice_run(FS_OFFSET + s * FS_SECTOR, budget_us, mode);
    if (r < 0) return false;                                                    /* nothing sent: erase_cur stays as it was */
    erase_cur = r ? -1 : (int)s;
    return r == 1;
}

/* ---------- the clock: a DS3231 module on the I2C bus, if there is one ---------- */

static bool    rtc_checked, rtc_here;
static uint32_t at_us, last, last_min;             /* menus ask every frame: the chip is read once a second */
static uint8_t bcd2(uint8_t b) { return (uint8_t)((b >> 4) * 10 + (b & 15)); }
static uint8_t to_bcd(int v) { return (uint8_t)((v / 10) << 4 | (v % 10)); }

static bool rtc_read(uint8_t r[7])
{
#ifdef BOARD_W
    (void)r; return false;                       /* Pico 2 W: the I2C pins are the radio's (pico/pins.h), so there is no clock chip */
#endif
    uint8_t reg = 0;
    return i2c_write_timeout_us(I2C_PORT, DS3231_ADDR, &reg, 1, true, 2000) == 1 &&
           i2c_read_timeout_us(I2C_PORT, DS3231_ADDR, r, 7, false, 2000) == 7;
}

/* Days since 2000-01-01 (0 when there is no clock, or it was never set). */
/* What the install page knew (the sector under the saves, written with the game): a bare board knows no more. */
typedef struct { char magic[4]; uint8_t calm, pad[3]; uint32_t born; char zone[48]; } facts_t;
static const facts_t *facts(void)
{
    const facts_t *f = (const facts_t *)(XIP_BASE + FS_OFFSET - FS_SECTOR);
    return memcmp(f->magic, "LKF1", 4) || f->zone[sizeof f->zone - 1] ? NULL : f;
}
const char *svc_zone(void) { return facts() ? facts()->zone : ""; }
int svc_calm(void) { return facts() && facts()->calm == 1; }
uint32_t svc_born(void) { return facts() ? facts()->born : 0; }
int svc_pad_ps(void) { return 0; }

uint32_t svc_today(void)
{
    static const uint16_t before[12] = {0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334};
    uint8_t r[7];
    if (rtc_checked && !rtc_here) return 0;
    if (rtc_checked && time_us_32() - at_us < 1000000u) return last;
    at_us = time_us_32();
    rtc_checked = true;
    rtc_here = rtc_read(r);
    if (!rtc_here) return 0;
    int y = bcd2(r[6]), m = bcd2(r[5] & 0x1F), d = bcd2(r[4]);
    if (m < 1 || m > 12 || d < 1) return last = 0;
    uint32_t days = (uint32_t)(365 * y + (y + 3) / 4) + before[m - 1] + (uint32_t)(d - 1);
    if (m > 2 && y % 4 == 0) days++;
    int h = r[2] & 0x40 ? bcd2(r[2] & 0x1F) % 12 + (r[2] & 0x20 ? 12 : 0) : bcd2(r[2] & 0x3F);   /* 12- or 24-hour mode */
    last_min = (uint32_t)(h * 60 + bcd2(r[1] & 0x7F));
    return last = days;
}

/* Minutes since 2000-01-01 (0 without a clock): the day above and the chip's time of day. */
uint32_t svc_minutes(void)
{
    uint32_t d = svc_today();
    return d ? d * 1440u + last_min : 0;
}

/* "date 2026-10-19 18:30" over USB: set the DS3231's day and time of day (24-hour). Returns true if it was one. */
bool svc_pico_set_date(int year, int month, int day, int hour, int minute)
{
    uint8_t w[8] = {0, 0, to_bcd(minute), to_bcd(hour), 1, to_bcd(day), to_bcd(month), to_bcd(year % 100)};
    if (year < 2000 || month < 1 || month > 12 || day < 1 || day > 31 || hour < 0 || hour > 23 || minute < 0 || minute > 59) return false;
    rtc_checked = true;
    rtc_here = i2c_write_timeout_us(I2C_PORT, DS3231_ADDR, w, 8, false, 5000) == 8;
    at_us = time_us_32() - 2000000u;               /* read it back at the next ask */
    return rtc_here;
}
