/*
 * svc_mem.h - save slots kept in RAM, for the headless test and the QEMU
 * estimate (deterministic, nothing touches the disk). Included by one host.
 * The clock is fixed so runs repeat exactly.
 */
#ifndef SVC_MEM_H
#define SVC_MEM_H

#ifdef SVC_FLASHSIM                                /* the board's flash store instead (core/flashstore.c), see svc_flashsim.h */
#include "svc_flashsim.h"
#else
#include <string.h>
#include "services.h"

#ifndef SVC_MEM_CAP                               /* the Pico build keeps one flash sector's worth per slot */
#define SVC_MEM_CAP (64 * 1024)
#endif
#ifndef SVC_BLOB_CAP                               /* the QEMU build keeps these tiny: it takes no photos */
#define SVC_BLOB_CAP (256 * 1024)
#endif

static uint8_t  svc_mem[SVC_SLOTS][SVC_MEM_CAP];
static size_t   svc_len[SVC_SLOTS];
static uint8_t  svc_tmp[SVC_MEM_CAP];
static size_t   svc_tmp_n, svc_rd;
static int      svc_slot = -1, svc_rslot = -1;
static bool     svc_refuse;                        /* a test sets it: every write is refused, as a full slot or a flash fault does */
static size_t   svc_written;                       /* bytes written to storage (tests measure saves) */

static uint32_t svc_day = 9000;                   /* a test may move it on: "the next day" */
static uint32_t svc_min = 17 * 60;                 /* the time of day: 17:00 */
uint32_t svc_today(void) { return svc_day; }
const char *svc_zone(void) { return ""; }
int svc_calm(void) { return 0; }
int svc_pad_ps(void) { return 0; }
uint32_t svc_born(void) { return 0; }
uint32_t svc_minutes(void) { return svc_day * 1440u + svc_min; }

bool svc_save_open(int slot)
{
    if (slot < 0 || slot >= SVC_SLOTS) return false;
    svc_slot = slot; svc_tmp_n = 0;
    return true;
}

bool svc_save_write(const void *p, size_t n)
{
    if (svc_slot < 0 || svc_tmp_n + n > SVC_MEM_CAP) { svc_slot = -1; return false; }
    memcpy(svc_tmp + svc_tmp_n, p, n);
    svc_tmp_n += n;
    svc_written += n;
    return true;
}

bool svc_save_close(void)
{
    if (svc_slot < 0 || svc_refuse) return false;
    memcpy(svc_mem[svc_slot], svc_tmp, svc_tmp_n);
    svc_len[svc_slot] = svc_tmp_n;
    svc_slot = -1;
    return true;
}

size_t svc_load_open(int slot)
{
    if (slot < 0 || slot >= SVC_SLOTS) return 0;
    svc_rslot = slot; svc_rd = 0;
    return svc_len[slot];
}

bool svc_load_read(void *p, size_t n)
{
    if (svc_rslot < 0 || svc_rd + n > svc_len[svc_rslot]) return false;
    memcpy(p, svc_mem[svc_rslot] + svc_rd, n);
    svc_rd += n;
    return true;
}

void svc_erase(int slot) { if (slot >= 0 && slot < SVC_SLOTS) svc_len[slot] = 0; }

static uint8_t svc_blob_mem[SVC_BLOBS][SVC_BLOB_CAP];
static size_t  svc_blob_len[SVC_BLOBS];

size_t svc_blob_size(int b) { return b >= 0 && b < SVC_BLOBS ? svc_blob_len[b] : 0; }

bool svc_blob_read(int b, size_t off, void *p, size_t n)
{
    if (b < 0 || b >= SVC_BLOBS || off > svc_blob_len[b] || n > svc_blob_len[b] - off) return false;
    memcpy(p, svc_blob_mem[b] + off, n);
    return true;
}

bool svc_blob_write(int b, size_t off, const void *p, size_t n)
{
    if (b < 0 || b >= SVC_BLOBS || off > svc_blob_len[b] || off + n > SVC_BLOB_CAP || svc_refuse) return false;
    memcpy(svc_blob_mem[b] + off, p, n);
    svc_written += n;
    if (off + n > svc_blob_len[b]) svc_blob_len[b] = off + n;
    return true;
}

bool svc_blob_sync(int b) { return b >= 0 && b < SVC_BLOBS; }

void svc_blob_erase(int b) { if (b >= 0 && b < SVC_BLOBS) svc_blob_len[b] = 0; }

/* Regions (services.h) in RAM: a table of keys and one pool of changes (a write takes new room at the end; when the end is
 * reached the live lists are packed to the front first). */
#ifndef SVC_REG_KEYS
#define SVC_REG_KEYS 512
#endif
#ifndef SVC_REG_POOL
#ifdef __arm__
#define SVC_REG_POOL 4096                           /* the Pico model keeps few: its guest has no room for more */
#else
#define SVC_REG_POOL (1 << 18)
#endif
#endif
static struct { int8_t w; int16_t rx, rz; uint32_t at; int32_t n; } svc_reg[SVC_REG_KEYS];   /* w -1: unused */
static svc_change_t svc_reg_pool[SVC_REG_POOL];
static uint32_t     svc_reg_end;
static bool         svc_reg_init;
static void svc_reg_ensure(void) { if (!svc_reg_init) { for (int i = 0; i < SVC_REG_KEYS; i++) svc_reg[i].w = -1; svc_reg_init = true; } }
static int svc_reg_find(int w, int rx, int rz)
{
    svc_reg_ensure();
    for (int i = 0; i < SVC_REG_KEYS; i++) if (svc_reg[i].w == w && svc_reg[i].rx == rx && svc_reg[i].rz == rz) return i;
    return -1;
}
/* One reader (the key and how far) and one writer (a list being built at the pool's end). The old list stays until commit. */
static struct { int i; int32_t pos; bool on; } svc_rrd;
static struct { bool on; int i, w, rx, rz; uint32_t at; int32_t n; } svc_wr;
int svc_region_read(int w, int rx, int rz, svc_change_t *out, int cap)
{
    int i = svc_reg_find(w, rx, rz);
    if (i < 0) return SVC_REGION_NONE;
    if (svc_reg[i].n > cap) return SVC_REGION_FULL;
    memcpy(out, svc_reg_pool + svc_reg[i].at, (size_t)svc_reg[i].n * sizeof *out);
    return svc_reg[i].n;
}
bool svc_region_open(int w, int rx, int rz)
{
    svc_rrd.on = false;
    int i = svc_reg_find(w, rx, rz);
    if (i < 0) return false;
    svc_rrd.i = i; svc_rrd.pos = 0; svc_rrd.on = true;
    return true;
}
int svc_region_next(svc_change_t *out, int cap)
{
    if (!svc_rrd.on) return 0;
    int k = svc_reg[svc_rrd.i].n - svc_rrd.pos;
    if (k <= 0) { svc_rrd.on = false; return 0; }
    if (k > cap) k = cap;
    memcpy(out, svc_reg_pool + svc_reg[svc_rrd.i].at + svc_rrd.pos, (size_t)k * sizeof *out);
    svc_rrd.pos += k;
    return k;
}
void svc_region_abort(void) { svc_wr.on = false; }
bool svc_region_begin(int w, int rx, int rz)
{
    if (svc_wr.on || w < 0 || w >= SVC_SLOTS || svc_refuse) return false;
    svc_reg_ensure();
    int i = svc_reg_find(w, rx, rz);
    if (i < 0) for (int k = 0; k < SVC_REG_KEYS; k++) if (svc_reg[k].w < 0) { i = k; break; }
    if (i < 0) return false;
    svc_wr.on = true; svc_wr.i = i; svc_wr.w = w; svc_wr.rx = rx; svc_wr.rz = rz; svc_wr.at = svc_reg_end; svc_wr.n = 0;
    return true;
}
bool svc_region_put(const svc_change_t *c, int n)
{
    if (!svc_wr.on) return false;
    for (int k = 0; k < n; k++) {
        const svc_change_t *p = k ? &c[k - 1] : svc_wr.n ? &svc_reg_pool[svc_wr.at + svc_wr.n - 1] : 0;
        if (p && (c[k].xz < p->xz || (c[k].xz == p->xz && c[k].y <= p->y))) { svc_wr.on = false; return false; }
    }
    if (svc_wr.at + (uint32_t)svc_wr.n + (uint32_t)n > SVC_REG_POOL) {          /* pack the live lists, the list being built after them */
        uint32_t e = 0;
        bool mv[SVC_REG_KEYS] = {0};
        for (;;) {                                                      /* in the order they lie in the pool (moving down never overwrites one still to move) */
            int b = -1;
            for (int k = 0; k < SVC_REG_KEYS; k++) if (svc_reg[k].w >= 0 && !mv[k] && (b < 0 || svc_reg[k].at < svc_reg[b].at)) b = k;
            if (b < 0) break;
            mv[b] = true;
            memmove(svc_reg_pool + e, svc_reg_pool + svc_reg[b].at, (size_t)svc_reg[b].n * sizeof svc_reg_pool[0]);
            svc_reg[b].at = e; e += (uint32_t)svc_reg[b].n;
        }
        memmove(svc_reg_pool + e, svc_reg_pool + svc_wr.at, (size_t)svc_wr.n * sizeof svc_reg_pool[0]);
        svc_wr.at = e;
        svc_reg_end = e + (uint32_t)svc_wr.n;
        if (svc_wr.at + (uint32_t)svc_wr.n + (uint32_t)n > SVC_REG_POOL) { svc_wr.on = false; return false; }
    }
    memcpy(svc_reg_pool + svc_wr.at + svc_wr.n, c, (size_t)n * sizeof *c);
    svc_wr.n += n;
    svc_reg_end = svc_wr.at + (uint32_t)svc_wr.n;
    return true;
}
bool svc_region_commit(void)
{
    if (!svc_wr.on) return false;
    svc_wr.on = false;
    int i = svc_wr.i;
    svc_reg[i].w = (int8_t)svc_wr.w; svc_reg[i].rx = (int16_t)svc_wr.rx; svc_reg[i].rz = (int16_t)svc_wr.rz;
    svc_reg[i].at = svc_wr.at; svc_reg[i].n = svc_wr.n;
    svc_written += (size_t)svc_wr.n * sizeof(svc_change_t);
    return true;
}
bool svc_region_write(int w, int rx, int rz, const svc_change_t *c, int n)
{
    if (n < 0 || !svc_region_begin(w, rx, rz)) return false;
    if (!svc_region_put(c, n)) return false;
    return svc_region_commit();
}
int svc_region_list(int w, int16_t *rxz, int cap)
{
    svc_reg_ensure();
    int n = 0;
    for (int i = 0; i < SVC_REG_KEYS; i++) if (svc_reg[i].w == w) { if (n < cap) { rxz[2 * n] = svc_reg[i].rx; rxz[2 * n + 1] = svc_reg[i].rz; } n++; }
    return n;
}
void svc_region_erase(int w) { svc_reg_ensure(); for (int i = 0; i < SVC_REG_KEYS; i++) if (svc_reg[i].w == w) svc_reg[i].w = -1; }

#include "svc_regpart.h"
#endif /* SVC_FLASHSIM */
#endif /* SVC_MEM_H */
