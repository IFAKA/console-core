/*
 * hal_flash.c - developer test of the board's save storage (core/flashstore.c) on a simulated NOR flash.
 *
 * 1. Random blob writes, reads, syncs, erases and slot saves against a plain RAM model; every so often
 *    the board "powers off" and on (the store is read again from flash): everything synced must be there.
 * 2. Power cuts at every kind of moment: one write and its sync, one slot save, one erase; the power goes
 *    after a random number of page programs / erases (half-done ones included), the store starts again
 *    and checks: it opens, a slot is the old save or the new one (never a mix), a blob is whole as it was
 *    (an erase: all of it or none), and each sector of a blob being written is as it was or as it would
 *    have been; every other object is exactly as it was.
 * 3. Wear: a world's worth of small writes in a loop; the erases are spread over the sectors.
 * 4. Regions (core/rdelta.c codec, fs_region_*): the codec round-trips (and bytes a change are measured on
 *    a scatter and a house); random region writes against a model, among the blobs and slots; power cuts at
 *    random page programs and erases inside a region write (the flash has no blank sector, so every
 *    allocation erases first: a cut in the middle of that is a cut in compaction) and inside a world's
 *    regions erase: each region reads back as its old list or its new one, never mixed or lost; wear at 360
 *    region writes an hour.
 *
 * 5. The pool (fs_prepare, svc_flash_tick, once a frame): with the store full of stale sectors (no blank one), a play of frames with a
 *    save of 5 sectors every 150 frames: after the warm-up no write waits for an erase (inline erases 0), for an erase done at once and
 *    for one in 8 slices; power cuts in the middle of the slices (a half-erased sector): everything is as it was, and the pool fills again
 *    (the NOR model aborts on a program over a sector that is not erased, and on an erase begun while another is in slices).
 *
 * usage: build/flash [rounds=400] [seed=1]            one seed, one process
 *        build/flash --seed S [--rounds R]            the same
 *        build/flash --seeds N [--rounds R]           seeds 1..N, one process per core at a time; the default of `make check` is 8
 * exits 1 on a failure
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/wait.h>
#include "platform.h"
#include "services.h"
#include "svc_flashsim.h"
#include "rdelta.h"

#define CAP (200 * 1024)
static uint8_t  blob[SVC_BLOBS][CAP];
static size_t   bsize[SVC_BLOBS];
static uint8_t  slot[SVC_SLOTS][FS_DATA];
static size_t   ssize[SVC_SLOTS];
static uint32_t rng = 1;
static int      fails;

static uint32_t rnd(void) { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return rng; }
static void fail(const char *what, int a, int b) { if (fails++ < 12) printf("FAIL: %s (%d, %d)\n", what, a, b); }

static void fill(uint8_t *p, size_t n) { for (size_t i = 0; i < n; i++) p[i] = (uint8_t)(rnd() >> 11); }

static bool equal_blob(int b, const uint8_t *m, size_t n)
{
    static uint8_t t[CAP];
    if (svc_blob_size(b) != n) return false;
    if (n && !svc_blob_read(b, 0, t, n)) return false;
    return !n || memcmp(t, m, n) == 0;
}

static bool equal_slot(int s, const uint8_t *m, size_t n)
{
    uint8_t t[FS_DATA];
    if (svc_load_open(s) != n) return false;
    return !n || (svc_load_read(t, n) && memcmp(t, m, n) == 0);
}

static void check_all(const char *when, int round)
{
    for (int b = 0; b < SVC_BLOBS; b++) if (!equal_blob(b, blob[b], bsize[b])) fail(when, round, b);
    for (int s = 0; s < SVC_SLOTS; s++) if (!equal_slot(s, slot[s], ssize[s])) fail(when, round, 100 + s);
}

static void m_write(int b, size_t off, const uint8_t *p, size_t n)
{
    memcpy(blob[b] + off, p, n);
    if (off + n > bsize[b]) bsize[b] = off + n;
}

static void random_ops(int round)
{
    for (int k = 0; k < 6; k++) {
        int b = (int)(rnd() % SVC_BLOBS), op = (int)(rnd() % 10);
        if (op < 5 && bsize[b] < CAP - 12000) {                       /* append or rewrite */
            size_t off = rnd() % 3 == 0 ? bsize[b] : rnd() % (bsize[b] + 1), n = 1 + rnd() % 9000;
            if (off + n > CAP) n = CAP - off;
            uint8_t p[9000];
            fill(p, n);
            if (!svc_blob_write(b, off, p, n)) { fail("write", round, b); continue; }
            m_write(b, off, p, n);
        } else if (op < 6) {
            if (!svc_blob_sync(b)) fail("sync", round, b);
        } else if (op < 7) {
            svc_blob_erase(b); bsize[b] = 0;
        } else if (op < 9) {                                          /* read back, partly */
            if (!bsize[b]) continue;
            size_t off = rnd() % bsize[b], n = 1 + rnd() % (bsize[b] - off);
            static uint8_t t[CAP];
            if (!svc_blob_read(b, off, t, n) || memcmp(t, blob[b] + off, n)) fail("read", round, b);
        } else {
            int s = (int)(rnd() % SVC_SLOTS);
            if (rnd() % 4 == 0) { svc_erase(s); ssize[s] = 0; continue; }
            size_t n = 1 + rnd() % 1500;
            fill(slot[s], n);
            if (!svc_save_open(s) || !svc_save_write(slot[s], n / 2) || !svc_save_write(slot[s] + n / 2, n - n / 2) || !svc_save_close()) fail("slot", round, s);
            ssize[s] = n;
        }
    }
}

/* --async: the paged program queue (flashstore.h) is on: a tick programs at most 2 pages, so no tick writes more than 512 B. */
static bool   use_async;
static size_t tick_max, tick_n, tick_bytes;
static void tick(void)
{
    size_t w = svc_written;
    svc_flash_tick(1500);
    size_t d = svc_written - w;
    if (d > tick_max) tick_max = d;
    tick_bytes += d; tick_n++;
}
static void settle(void) { while (svc_flash_busy()) tick(); }        /* the staged sector's pages go out, a tick at a time (a power cut may land in any of them) */
static void sync_all(void) { for (int b = 0; b < SVC_BLOBS; b++) svc_blob_sync(b); settle(); }

/* The sector idx of blob m (size n) as bytes: NULL past its end. */
static const uint8_t *sector_of(const uint8_t *m, size_t n, int idx, size_t *len)
{
    if ((size_t)idx * FS_DATA >= n) { *len = 0; return NULL; }
    *len = n - (size_t)idx * FS_DATA < FS_DATA ? n - (size_t)idx * FS_DATA : FS_DATA;
    return m + (size_t)idx * FS_DATA;
}

static void cut_round(int round)
{
    check_all("before a cut", round);
    int kind = (int)(rnd() % 3), b = (int)(rnd() % SVC_BLOBS), s = (int)(rnd() % SVC_SLOTS);
    static uint8_t newb[CAP], olds[FS_DATA];
    size_t newsize = bsize[b], newslot = 0, oldslot = ssize[s];
    memcpy(newb, blob[b], bsize[b]);
    memcpy(olds, slot[s], FS_DATA);
    uint8_t p[9000], q[1500];
    size_t off = 0, n = 0;
    if (kind == 0 && bsize[b] < CAP - 10000) {
        off = rnd() % 2 ? bsize[b] : rnd() % (bsize[b] + 1); n = 1 + rnd() % 9000; fill(p, n);
        memcpy(newb + off, p, n);
        if (off + n > newsize) newsize = off + n;
    } else if (kind == 1) { newslot = 1 + rnd() % 1500; fill(q, newslot); }
    fsim_cut_after((long)(rnd() % 40));
    if (kind == 0) { svc_blob_write(b, off, p, n); svc_blob_sync(b); }
    else if (kind == 1) { svc_save_open(s); svc_save_write(q, newslot); svc_save_close(); }
    else { svc_blob_erase(b); svc_erase(s); newsize = 0; }
    settle();
    bool cut = fsim_dead;
    fsim_reboot();                                                    /* the power comes back */

    for (int o = 0; o < SVC_BLOBS; o++) {
        if (o != b) { if (!equal_blob(o, blob[o], bsize[o])) fail("another blob changed by a cut", round, o); continue; }
        size_t sz = svc_blob_size(b);
        if (kind == 2) {                                              /* an erase: all of it, or none */
            if (sz && !equal_blob(b, blob[b], bsize[b])) fail("a blob half erased", round, b);
            if (!cut && sz) fail("an erase lost", round, b);
            bsize[b] = sz;
            continue;
        }
        if (!cut && !equal_blob(b, newb, newsize)) fail("an uncut write is not whole", round, b);
        if (cut) {                                                    /* each sector as it was or as it would be */
            static uint8_t t[CAP];
            if (sz > newsize && sz > bsize[b]) fail("a blob grew from nothing", round, b);
            for (int i = 0; (size_t)i * FS_DATA < sz; i++) {
                size_t l0, l1, l = sz - (size_t)i * FS_DATA < FS_DATA ? sz - (size_t)i * FS_DATA : FS_DATA;
                const uint8_t *a = sector_of(blob[b], bsize[b], i, &l0), *c = sector_of(newb, newsize, i, &l1);
                if (!svc_blob_read(b, (size_t)i * FS_DATA, t, l)) { fail("a blob does not read after a cut", round, b); break; }
                bool ok = (a && l0 == l && !memcmp(a, t, l)) || (c && l1 == l && !memcmp(c, t, l));
                if (!ok) { fail("a sector is neither as it was nor as it would be", round, i); break; }
            }
        }
        if (sz) svc_blob_read(b, 0, blob[b], sz);                     /* from here on the model is what the store kept */
        bsize[b] = sz;
    }
    for (int o = 0; o < SVC_SLOTS; o++) {
        if (o != s) { if (!equal_slot(o, slot[o], ssize[o])) fail("another slot changed by a cut", round, o); continue; }
        if (kind == 2) { uint8_t t[FS_DATA]; size_t z = svc_load_open(s); if (z && !(z == oldslot && svc_load_read(t, z) && !memcmp(t, olds, z))) fail("a slot half erased", round, s); ssize[s] = z; continue; }
        if (kind == 1) {
            uint8_t t[FS_DATA];
            size_t z = svc_load_open(s);
            bool was = z == oldslot && (z == 0 || (svc_load_read(t, z) && !memcmp(t, olds, z)));
            svc_load_open(s);
            bool is = z == newslot && svc_load_read(t, z) && !memcmp(t, q, z);
            if (!was && !is) fail("a slot is neither the old save nor the new", round, s);
            if (!cut && !is) fail("an uncut save is not there", round, s);
            memset(slot[s], 0, FS_DATA);
            if (z && svc_load_open(s) == z) svc_load_read(slot[s], z);
            ssize[s] = z;
        }
    }
    check_all("after a cut", round);
}


/* ---------- 4: regions ---------- */

#define NREG   24                                                    /* regions of each world the test uses */
#define RMAX   4096                                                  /* changes a test list has (16 KB: 5 sectors) */
typedef struct { bool has; int n; rc_change_t c[RMAX]; } rl_t;
static rl_t rmodel[SVC_SLOTS][NREG];
static int  rfull, rcuts, rcut_full, rparts, rpart_cut;                                                   /* region writes the store refused for room */

static int  rkx(int r) { return r % 6 - 3; }
static int  rkz(int r) { return r / 6 - 2; }
static int  ckey(const void *a, const void *b) { uint32_t x = ((const rc_change_t *)a)->xz << 8 | ((const rc_change_t *)a)->y, y = ((const rc_change_t *)b)->xz << 8 | ((const rc_change_t *)b)->y; return x < y ? -1 : x > y; }

/* A random list: scattered blocks, vertical runs and walls, sorted, each place once. */
static int gen_list(rc_change_t *o, int want)
{
    int n = 0;
    while (n < want && n < RMAX - 130) {
        int xz = (int)(rnd() % 1024), y = (int)(rnd() % 128), b = 1 + (int)(rnd() % 40), run = rnd() % 3 == 0 ? 1 + (int)(rnd() % 12) : 1;
        for (int k = 0; k < run && y + k < 128; k++) o[n++] = (rc_change_t){(uint16_t)xz, (uint8_t)(y + k), (uint8_t)b};
    }
    qsort(o, (size_t)n, sizeof o[0], ckey);
    int m = 0;
    for (int i = 0; i < n; i++) if (!m || ckey(&o[m - 1], &o[i])) o[m++] = o[i];
    return m;
}

/* A house: walls of w x d, h high, a door, a flat roof. */
static int gen_house(rc_change_t *o, int x0, int z0, int y0, int w, int d, int h, int blk, int roof)
{
    int n = 0;
    for (int z = z0; z < z0 + d; z++)
        for (int x = x0; x < x0 + w; x++) {
            bool edge = x == x0 || x == x0 + w - 1 || z == z0 || z == z0 + d - 1;
            for (int y = y0; y < y0 + h; y++) if (edge && !(x == x0 + w / 2 && z == z0 && y < y0 + 2)) o[n++] = (rc_change_t){(uint16_t)(z * 32 + x), (uint8_t)y, (uint8_t)blk};
            o[n++] = (rc_change_t){(uint16_t)(z * 32 + x), (uint8_t)(y0 + h), (uint8_t)roof};
        }
    qsort(o, (size_t)n, sizeof o[0], ckey);
    return n;
}

static int enc_all(const rc_change_t *c, int n, int *parts)
{
    static uint8_t b[FS_DATA];
    int at = 0, tot = 0, used;
    *parts = 0;
    do { int k = rd_encode(c + at, n - at, b, FS_DATA, &used); if (k < 0 || (k == 0 && at < n)) return -1; at += k; tot += used; (*parts)++; } while (at < n);
    return tot;
}

static void codec_checks(void)
{
    static rc_change_t a[RMAX], d[RMAX];
    static uint8_t b[FS_DATA];
    int bad = 0;
    for (int t = 0; t < 300; t++) {                                  /* round trip, in parts of a sector (and of 40 bytes, to cut inside columns) */
        int n = gen_list(a, t % 5 == 0 ? 0 : (int)(rnd() % (t % 7 == 0 ? RMAX : 600))), cap = t % 3 == 0 ? 40 : FS_DATA, at = 0, m = 0;
        do {
            int used, k = rd_encode(a + at, n - at, b, cap, &used);
            if (k < 0 || (k == 0 && at < n)) { bad++; break; }
            int q = rd_decode(b, used, d + m, RMAX - m);
            if (q != k) { bad++; break; }
            at += k; m += q;
            if (!n) break;
        } while (at < n);
        if (m != n || (n && memcmp(a, d, (size_t)n * sizeof a[0]))) bad++;
    }
    for (int t = 0; t < 2000; t++) {                                 /* bytes that are not a stream never overrun */
        int len = 1 + (int)(rnd() % 64);
        for (int i = 0; i < len; i++) b[i] = (uint8_t)rnd();
        int q = rd_decode(b, len, d, 50);
        if (q > 50) bad++;
    }
    rc_change_t u[3] = {{5, 1, 1}, {5, 1, 2}, {6, 0, 1}};           /* a repeat, an unsorted pair, a y of 128 */
    int used;
    if (rd_encode(u, 3, b, FS_DATA, &used) != -1) bad++;
    u[1] = (rc_change_t){4, 9, 1};
    if (rd_encode(u, 2, b, FS_DATA, &used) != -1) bad++;
    u[1] = (rc_change_t){7, 128, 1};
    if (rd_encode(u, 2, b, FS_DATA, &used) != -1) bad++;
    rc_change_t x[4] = {{1, 1, 1}, {2, 2, 2}, {3, 3, 3}, {4, 4, 4}}, y[2] = {{2, 2, 9}, {5, 5, 5}}, mm[8];
    if (rd_merge(x, 4, y, 2, mm, 8) != 5 || mm[1].block != 9 || mm[4].xz != 5 || rd_merge(x, 4, y, 2, mm, 4) != -2) bad++;
    if (bad) fail("codec", bad, 0);

    int parts;                                                       /* bytes a change */
    int n = gen_list(a, 1000), t = enc_all(a, n, &parts);
    printf("codec: round trip ok; scatter 1,000 random blocks (some in runs, %d changes): %d bytes, %.2f B a change, %d sector%s\n", n, t, (double)t / n, parts, parts > 1 ? "s" : "");
    int tot_n = 0, tot_b = 0;
    for (int k = 0; k < 200; k++) {                                  /* the same count of single blocks, all different columns */
        int q = 0;
        for (int xz = 0; xz < 1000; xz += 1 + (int)(rnd() % 2)) a[q++] = (rc_change_t){(uint16_t)xz, (uint8_t)(rnd() % 128), (uint8_t)(1 + rnd() % 40)};
        tot_n += q; tot_b += enc_all(a, q, &parts);
    }
    printf("codec: one random block in each of ~660 columns (worst case for a column record): %.2f B a change\n", (double)tot_b / tot_n);
    n = gen_house(a, 3, 4, 40, 8, 6, 4, 7, 9);
    t = enc_all(a, n, &parts);
    printf("codec: a house 8 x 6, walls 4 high with a door, roof (%d changes): %d bytes, %.2f B a change, %d sector\n", n, t, (double)t / n, parts);
    n = 0;
    for (int h = 0; h < 5; h++) n += gen_house(a + n, 1 + h * 6, 2, 40, 5, 5, 3, 7, 9);   /* five small houses in a row */
    qsort(a, (size_t)n, sizeof a[0], ckey);
    t = enc_all(a, n, &parts);
    printf("codec: a village of five 5 x 5 houses (%d changes): %.2f B a change, %d sector\n", n, (double)t / n, parts);
}

static bool same_list(const rc_change_t *a, int na, const rc_change_t *b, int nb) { return na == nb && (!na || !memcmp(a, b, (size_t)na * sizeof a[0])); }

/* What the store holds of (w, r) as a list; -1 if none. */
static int rread(int w, int r, rc_change_t *o) { int n = fs_region_read(w, rkx(r), rkz(r), o, RMAX); return n; }

static void check_regions(const char *when, int round)
{
    static rc_change_t t[RMAX];
    for (int w = 0; w < SVC_SLOTS; w++) {
        int cnt = 0;
        for (int r = 0; r < NREG; r++) {
            int n = rread(w, r, t);
            if (rmodel[w][r].has) { cnt++; if (n < 0 || !same_list(t, n, rmodel[w][r].c, rmodel[w][r].n)) fail(when, round, w * 100 + r); }
            else if (n != FS_REGION_NONE) fail("a region from nowhere", round, w * 100 + r);
        }
        fs_region_t keys[NREG + 1];
        if (fs_region_list(w, keys, NREG + 1) != cnt) fail("the region list", round, w);
    }
}

static void rmodel_set(int w, int r, const rc_change_t *c, int n) { rmodel[w][r].has = true; rmodel[w][r].n = n; memcpy(rmodel[w][r].c, c, (size_t)n * sizeof c[0]); }

static int want_size(void) { uint32_t k = rnd() % 20; return k < 10 ? (int)(rnd() % 300) : k < 16 ? (int)(rnd() % 1500) : (int)(rnd() % 4000); }


/* A part save the way a game does it: the piece that holds a random column (and sometimes the small one after it) is merged with a few
 * random changes and written as ONE part (it ends early at a column that does not fit). *nw gets the list the region must be after it. */
static int part_save(int w, int r, rc_change_t *nw)
{
    static rc_change_t seg[RMAX + 64];
    rl_t *m = &rmodel[w][r];
    if (m->has && m->n > RMAX - 200) return -1;
    int lo, hi, bytes, xz = (int)(rnd() % 1024), kx = rkx(r), kz = rkz(r);
    if (!fs_region_span(w, kx, kz, xz, &lo, &hi, &bytes)) fail("a span", w, r);
    if (xz < lo || xz >= hi) fail("a span does not hold its column", w, r);
    if (rnd() % 2 && hi < 1024) { int lo2, hi2, b2; fs_region_span(w, kx, kz, hi, &lo2, &hi2, &b2); if (lo2 == hi && b2 < 1200) hi = hi2; }
    int ns = 0, n = 0;
    for (int i = 0; i < (m->has ? m->n : 0); i++) if (m->c[i].xz >= lo && m->c[i].xz < hi) seg[ns++] = m->c[i];
    int adds = (int)(rnd() % 40), dels = (int)(rnd() % 4);
    for (int k = 0; k < adds && ns < RMAX; k++) seg[ns++] = (rc_change_t){(uint16_t)(lo + (int)(rnd() % (unsigned)(hi - lo))), (uint8_t)(rnd() % 128), (uint8_t)(1 + rnd() % 40)};
    qsort(seg, (size_t)ns, sizeof seg[0], ckey);
    int q = 0;
    for (int i = 0; i < ns; i++) {
        if (q && !ckey(&seg[q - 1], &seg[i])) seg[q - 1] = seg[i]; else seg[q++] = seg[i];
    }
    ns = q;
    for (int k = 0; k < dels && ns; k++) { int d = (int)(rnd() % (unsigned)ns); memmove(seg + d, seg + d + 1, (size_t)(ns - d - 1) * sizeof seg[0]); ns--; }
    if (!fs_part_begin(w, kx, kz, lo)) return -1;
    int hw = hi, at = 0;
    while (at < ns) {
        int e = at;
        while (e < ns && seg[e].xz == seg[at].xz) e++;
        int got = fs_part_put(seg + at, e - at);
        if (got < 0) fail("a part put", w, r);
        if (got == 0) { hw = seg[at].xz; break; }
        at = e;
    }
    ns = 0;
    for (int i = 0; i < (m->has ? m->n : 0); i++) if (m->c[i].xz < lo || m->c[i].xz >= hw) nw[n++] = m->c[i];
    /* (the segment's changes below hw, in order with the ones kept) */
    static rc_change_t keep[RMAX + 64];
    int nk = 0;
    for (int i = 0; i < at; i++) keep[nk++] = seg[i];
    for (int i = 0; i < n; i++) keep[nk++] = nw[i];
    qsort(keep, (size_t)nk, sizeof keep[0], ckey);
    memcpy(nw, keep, (size_t)nk * sizeof keep[0]);
    n = nk;
    if (!fs_part_commit(hw)) return -1;
    rparts++; rpart_cut += hw < hi;
    return n;
}

static void region_ops(int round)
{
    static rc_change_t c[RMAX];
    for (int k = 0; k < 4; k++) {
        int w = (int)(rnd() % SVC_SLOTS), r = (int)(rnd() % NREG), op = (int)(rnd() % 16);
        if (op < 9) {
            static rc_change_t nw[RMAX + 64];
            int n = part_save(w, r, nw);
            if (n >= 0) rmodel_set(w, r, nw, n); else rfull++;
        } else if (op < 12) {
            int n = gen_list(c, want_size());
            if (fs_region_write(w, rkx(r), rkz(r), c, n)) rmodel_set(w, r, c, n); else rfull++;
        } else if (op < 13) {                                        /* a world's regions all go */
            fs_regions_erase(w);
            memset(rmodel[w], 0, sizeof rmodel[w]);
        } else if (op < 14) {                                        /* refused: unsorted, then too many (the old stays) */
            int n = gen_list(c, 50);
            if (n > 2) { rc_change_t tmp = c[0]; c[0] = c[1]; c[1] = tmp; if (fs_region_write(w, rkx(r), rkz(r), c, n)) fail("an unsorted list was taken", round, w); }
        } else {
            int w2 = (int)(rnd() % SVC_SLOTS);                       /* the blobs and slots among them */
            if (w2 != w) random_ops(round);
        }
    }
}

static void region_cut_round(int round)
{
    static rc_change_t c[RMAX], t[RMAX], was[NREG][RMAX];
    static int wasn[NREG];
    check_regions("before a region cut", round);
    int w = (int)(rnd() % SVC_SLOTS), r = (int)(rnd() % NREG), erase = rnd() % 8 == 0;
    int n = erase ? 0 : gen_list(c, want_size());
    if (!erase && rnd() % 6 == 0) n = 0;                             /* an empty list is a version too */
    bool hadr = rmodel[w][r].has;
    for (int q = 0; q < NREG; q++) { wasn[q] = rmodel[w][q].has ? rmodel[w][q].n : -1; if (rmodel[w][q].has) memcpy(was[q], rmodel[w][q].c, (size_t)rmodel[w][q].n * sizeof(rc_change_t)); }
    fs_stats_t st0 = fs_stats();
    fsim_cut_after((long)(rnd() % (erase ? 4 : 40)));
    bool ok = true;
    bool part = !erase && rnd() % 2;
    if (erase) fs_regions_erase(w);
    else if (part) { int pn = part_save(w, r, c); ok = pn >= 0; if (ok) n = pn; }
    else ok = fs_region_write(w, rkx(r), rkz(r), c, n);
    settle();
    bool cut = fsim_dead;
    fsim_reboot();
    if (st0.blank == 0) rcut_full++;
    if (cut) rcuts++;
    for (int q = 0; q < SVC_SLOTS; q++) {
        if (q != w) continue;
        if (erase) {                                                 /* all of the world's regions as they were, or none */
            int gone = 0, kept = 0;
            for (int x = 0; x < NREG; x++) {
                int m = rread(w, x, t);
                if (m == FS_REGION_NONE) { gone += wasn[x] >= 0; continue; }
                if (wasn[x] < 0 || !same_list(t, m, was[x], wasn[x])) fail("a region changed by an erase cut", round, x); else kept++;
            }
            if (gone && kept) fail("a world's regions half erased", round, w);
            if (!cut && kept) fail("a regions erase lost", round, w);
            for (int x = 0; x < NREG; x++) rmodel[w][x].has = false;
            for (int x = 0; x < NREG; x++) if (wasn[x] >= 0 && kept) rmodel_set(w, x, was[x], wasn[x]);
            continue;
        }
        for (int x = 0; x < NREG; x++) {
            int m = rread(w, x, t);
            if (x != r) { if (wasn[x] < 0 ? m != FS_REGION_NONE : (m < 0 || !same_list(t, m, was[x], wasn[x]))) fail("another region changed by a cut", round, x); continue; }
            bool isold = hadr ? (m >= 0 && same_list(t, m, was[x], wasn[x])) : m == FS_REGION_NONE;
            bool isnew = ok && m >= 0 && same_list(t, m, c, n);
            if (!isold && !isnew) fail("a region is neither the old list nor the new", round, x);
            if (!cut && ok && !isnew) fail("an uncut region write is not there", round, x);
            rmodel[w][x].has = m >= 0;
            if (m >= 0) { rmodel[w][x].n = m; memcpy(rmodel[w][x].c, t, (size_t)m * sizeof t[0]); }
        }
    }
    check_regions("after a region cut", round);
    check_all("blobs after a region cut", round);
}

/* Wear: three worlds that were played, then the hot regions rewritten 360 times an hour. */
static void region_wear(void)
{
    static rc_change_t c[RMAX];
    memset(fsim, 0xFF, sizeof fsim); memset(fsim_erases, 0, sizeof fsim_erases); fsim_reboot();
    memset(rmodel, 0, sizeof rmodel);
    for (int b = 0; b < SVC_BLOBS; b++) bsize[b] = 0;
    for (int s = 0; s < SVC_SLOTS; s++) ssize[s] = 0;
    uint8_t pic[3840];
    for (int s = 0; s < 3; s++) { svc_save_open(s); fill(pic, 1200); svc_save_write(pic, 1200); svc_save_close(); }
    for (int k = 0; k < 50; k++) { fill(pic, sizeof pic); svc_blob_write(5, (size_t)k * FS_DATA, pic, sizeof pic); }      /* an album of ~190 KB */
    svc_blob_sync(5);
    int live_regions = 0;
    for (int w = 0; w < 3; w++) for (int r = 0; r < NREG; r++) { int n = gen_list(c, 100 + (int)(rnd() % 1400)); if (fs_region_write(w, rkx(r), rkz(r), c, n)) { rmodel_set(w, r, c, n); live_regions++; } }
    fs_stats_t a = fs_stats();
    uint32_t free0 = fs_free_sectors();
    uint32_t e0[FSIM_SECTORS];
    memcpy(e0, fsim_erases, sizeof e0);
    const int hours = 24, per = 360;
    long writes0 = a.writes + 0, sw = 0;
    (void)writes0;
    for (int h = 0; h < hours; h++)
        for (int k = 0; k < per; k++) {
            int w = 0, r = rnd() % 10 < 8 ? (int)(rnd() % 6) : (int)(rnd() % NREG);       /* the player's hot corner */
            int n = gen_list(c, 100 + (int)(rnd() % 1400));
            if (!fs_region_write(w, rkx(r), rkz(r), c, n)) { fail("wear: a region write", h, k); return; }
            rmodel_set(w, r, c, n);
            sw++;
        }
    check_regions("after the wear run", 0);
    uint32_t mx = 0, tot = 0, cnt = 0;
    for (uint32_t i = 2; i < FSIM_SECTORS; i++) { uint32_t e = fsim_erases[i] - e0[i]; if (e > mx) mx = e; tot += e; cnt++; }
    double mean = (double)tot / cnt / hours, peak = (double)mx / hours;
    printf("regions: %d regions of 3 worlds + a 190 KB album live, %u free sectors (blank or stale; a write erases one first, ~45 ms)\n", live_regions, free0);
    printf("wear: %d region writes in %d hours (%d an hour): %u erases, %.1f an hour over %u sectors; per sector an hour: mean %.3f, most %.2f; 100,000 cycles last %.0f hours at the most-erased\n",
           (int)sw, hours, per, tot, (double)tot / hours, cnt, mean, peak, 100000.0 / peak);
    if (peak > 4 * mean + 1) fail("region wear: uneven", (int)mx, (int)mean);
}

static void run_regions(int rounds)
{
    codec_checks();
    memset(fsim, 0xFF, sizeof fsim); memset(fsim_erases, 0, sizeof fsim_erases); fsim_reboot();
    memset(rmodel, 0, sizeof rmodel);
    for (int b = 0; b < SVC_BLOBS; b++) bsize[b] = 0;
    for (int s = 0; s < SVC_SLOTS; s++) ssize[s] = 0;
    for (int r = 0; r < rounds; r++) {                               /* against the model, power off and on now and then */
        region_ops(r);
        if (r % 5 == 0) { sync_all(); fsim_reboot(); check_regions("regions after power off and on", r); check_all("blobs after power off and on", r); }
        else check_regions("regions while running", r);
        if (fails > 12) return;
    }
    sync_all();
    fs_stats_t a = fs_stats();
    printf("regions: %d rounds against the model (%d writes refused for room; %d one-sector part saves, %d of them cut short by a full sector), index %zu B of RAM (%d keys of %zu B; the whole store %zu B), %u live / %u stale / %u blank sectors\n",
           rounds, rfull, rparts, rpart_cut, fs_region_ram(), FS_REGKEYS, fs_region_ram() / FS_REGKEYS, fs_ram(), a.live, a.stale, a.blank);
    for (int r = 0; r < rounds && fails <= 12; r++) {                /* power cuts */
        region_ops(r);
        sync_all();
        region_cut_round(r);
    }
    printf("regions: %d power cuts in region writes and regions erases (%d cut mid-way; %d with no blank sector, so each allocation erased first), 0 mixed or lost\n", rounds, rcuts, rcut_full);
    region_wear();
}


/* 5: the pool. A save of about 5 sectors: a slot, and a blob of 4 sectors. */
static void pool_save(int round)
{
    uint8_t p[4 * FS_DATA], q[1500];
    fill(q, sizeof q); memcpy(slot[1], q, sizeof q); ssize[1] = sizeof q;
    if (!svc_save_open(1) || !svc_save_write(q, sizeof q) || !svc_save_close()) fail("pool: slot", round, 1);
    fill(p, sizeof p);
    if (!svc_blob_write(5, 0, p, sizeof p)) fail("pool: blob", round, 5);
    m_write(5, 0, p, sizeof p);
    sync_all();
}

static void pool_drain(void)                                         /* saves without ticks until no erased sector is left: the store as a board has it */
{
    for (int i = 0; i < 400 && fs_stats().blank > 0; i++) pool_save(i);
}

static int pool_warm(void)                                          /* ticks until the pool is full: how many frames it took */
{
    int f = 0;
    while (fs_stats().clean < FS_POOL && f < 5000) { tick(); f++; }
    if (svc_flash_ready() != (int)fs_stats().clean) { fprintf(stderr, "FAIL: svc_flash_ready %d, the pool has %u\n", svc_flash_ready(), fs_stats().clean); exit(1); }   /* the contract's count is the pool */
    return f;
}

static void run_pool(int rounds)
{
    static const uint32_t slices[] = {0, 8, 28};
    for (int b = 0; b < SVC_BLOBS; b++) { svc_blob_erase(b); bsize[b] = 0; }                  /* the blobs and slots start empty; the regions stay (they must survive) */
    for (int s = 0; s < SVC_SLOTS; s++) { svc_erase(s); ssize[s] = 0; }
    check_regions("pool: before", 0);
    for (int v = 0; v < 3; v++) {
        fsim_slice = 0;
        fsim_reboot();
        pool_drain();
        fsim_slice = slices[v];
        fsim_reboot();
        int warm = pool_warm();
        if (fs_stats().clean < FS_POOL) { fail("pool: never full", v, fs_stats().clean); return; }
        uint32_t ie = 0, bg = 0, saves = 0, minclean = FS_POOL;
        fs_stats_t b0 = fs_stats();
        int P = v == 2 ? 300 : 150;                                         /* frames between saves (an erase takes 28 frames here: 5 sectors take 140) */
        for (int f = 0; f < P * (rounds / 4 + 8) && fails <= 12; f++) {          /* play */
            if (f % P == P / 3 * 2) { pool_save(f); saves++; }
            if (f % P == P / 3) { uint8_t t[100]; fill(t, sizeof t); svc_blob_write(7, 0, t, sizeof t); m_write(7, 0, t, sizeof t); svc_blob_sync(7); }
            if (f % P == P / 3 + 1) { svc_blob_erase(7); bsize[7] = 0; }          /* a new epoch: the superblock is written (it too has its erase ahead of time) */
            if (f % P == P / 3 * 2 - 1) { uint32_t c = fs_stats().clean; if (c < minclean) minclean = c; }
            tick();
            if (f % 1000 == 999) { sync_all(); fsim_reboot(); check_all("pool: after power off and on", f); b0 = fs_stats(); }
        }
        fs_stats_t b1 = fs_stats();
        ie = b1.inline_erases - b0.inline_erases; bg = b1.bg_erases - b0.bg_erases;
        printf("pool: slice %u steps: warm-up %d frames; %u saves of 5 sectors; since the last restart %u erases ahead of time, %u inline (must be 0); the pool never under %u before a save\n",
               slices[v], warm, saves, bg, ie, minclean);
        if (ie) fail("pool: a write waited for an erase", (int)ie, v);
        if (minclean < 5) fail("pool: fewer than 5 erased sectors before a save", (int)minclean, v);
        check_all("pool: end", v); check_regions("pool: regions at the end", v);
    }
    /* power cuts inside a sliced erase */
    fsim_slice = 6;
    int cuts = 0;
    for (int r = 0; r < rounds && fails <= 12; r++) {
        fsim_reboot();
        pool_drain();
        pool_warm();
        pool_save(r);
        { uint8_t t[100]; fill(t, sizeof t); svc_blob_write(7, 0, t, sizeof t); svc_blob_sync(7); svc_blob_erase(7); bsize[7] = 0; }   /* the superblock is the spare's turn too */
        check_all("pool: before a cut", r);
        fs_stats_t c0 = fs_stats();
        fsim_cut_after((long)(rnd() % 40));
        for (int f = 0; f < 60; f++) tick();
        if (fsim_dead) cuts++;
        (void)c0;
        fsim_reboot();                                                /* the power comes back: a half-erased sector is stale */
        check_all("pool: after a cut in a sliced erase", r); check_regions("pool: regions after a cut", r);
        if (pool_warm() > 2000 || fs_stats().clean < FS_POOL) fail("pool: does not fill after a cut", r, (int)fs_stats().clean);
        pool_save(r);                                                  /* the NOR model aborts here on a sector that is not erased */
        check_all("pool: after the next save", r);
    }
    printf("pool: %d power cuts inside the slices of an erase (%d with the power gone mid-way, 6 steps a sector): all as it was, the pool filled again, the next save landed\n", rounds, cuts);
    fsim_slice = 0;
    fsim_reboot();
}

/* A cut at every page step of one staged sector: the 15 data pages and the header page, a tick at a time. The blob is the old bytes or the new ones, never a mix. */
static void page_cut_sweep(void)
{
    static uint8_t oldb[3000], newb[3000], t[3000];
    int kinds = 0, flips = 0, first_new = -1;
    for (int k = 0; k <= 20; k++) {
        for (int b = 0; b < SVC_BLOBS; b++) { svc_blob_erase(b); bsize[b] = 0; }
        settle();
        fill(oldb, sizeof oldb); fill(newb, sizeof newb);
        svc_blob_write(5, 0, oldb, sizeof oldb); svc_blob_sync(5); settle();
        fsim_cut_after(k);
        svc_blob_write(5, 0, newb, sizeof newb); svc_blob_sync(5);
        settle();
        fsim_reboot();
        size_t n = svc_blob_size(5);
        bool isnew = n == sizeof newb && svc_blob_read(5, 0, t, n) && !memcmp(t, newb, n);
        bool isold = n == sizeof oldb && svc_blob_read(5, 0, t, n) && !memcmp(t, oldb, n);
        if (!isnew && !isold) fail("page cut: neither the old nor the new blob", k, (int)n);
        if (flips && !isnew) fail("page cut: new before, old after (a cut later left less)", k, 0);
        if (isnew && !flips) { flips = 1; first_new = k; }
        kinds += isnew;
    }
    if (first_new < 16) fail("page cut: the new blob was there before its header page went out", first_new, 0);
    if (!flips) fail("page cut: the new blob never came", 0, 0);
    printf("page cuts: a cut after each of 0..20 page programs (the 15 data pages, then the header page = the 16th, behind one erase): old whole until the header page, new whole from it (first new at %d, %d of 21 new)\n", first_new, kinds);
    for (int b = 0; b < SVC_BLOBS; b++) { svc_blob_erase(b); bsize[b] = 0; }
}

static int run_seed(int rounds, int seed)
{
    rng = (uint32_t)seed * 2654435761u | 1u;
    fsim_rng = rng;
    /* A flash as a real board has it: the RP2350's E10 page (0xEF over the last 256 B, from loading a uf2) and some sectors
       blank in their first pages with an older firmware's bytes further in. The store must erase them before use (the
       NOR model aborts on a program over them). Seen on the board 2026-12-20: the saved world did not load. */
    fs_hw_sector(0);
    memset(fsim[FSIM_SECTORS - 1] + FS_SECTOR - FS_PAGE, 0xEF, FS_PAGE);
    for (int k = 0; k < 24; k++) { uint32_t sct = 2 + rnd() % (FSIM_SECTORS - 3); fsim[sct][FS_PAGE * (2 + rnd() % 14) + rnd() % FS_PAGE] = (uint8_t)(rnd() & 0x7F); }
    fs_init();
    fs_async(use_async);

    for (int r = 0; r < rounds; r++) {                                /* 1: against the model */
        random_ops(r);
        if (r % 7 == 0) { sync_all(); fsim_reboot(); check_all("after power off and on", r); }
        else check_all("while running", r);
    }
    sync_all();
    fs_stats_t a = fs_stats();
    printf("model: %d rounds, %u writes, %u erases, %u live / %u stale / %u blank sectors of %u\n", rounds, a.writes, a.erases, a.live, a.stale, a.blank, a.sectors);

    int cuts = 0;
    for (int r = 0; r < rounds; r++) {                                /* 2: power cuts */
        random_ops(r);
        sync_all();
        cut_round(r);
        cuts++;
        if (fails > 12) break;
    }
    printf("cuts: %d power cuts survived\n", cuts - (fails ? 1 : 0));

    /* 3: wear. A small world: a header rewritten after every record, for a long time. */
    for (int b = 0; b < SVC_BLOBS; b++) { svc_blob_erase(b); bsize[b] = 0; }
    for (int s = 0; s < SVC_SLOTS; s++) { svc_erase(s); ssize[s] = 0; }
    memset(fsim, 0xFF, sizeof fsim); memset(fsim_erases, 0, sizeof fsim_erases); fsim_reboot();
    uint8_t rec[144], hdr[16];
    fs_stats_t w0 = fs_stats();
    fill(hdr, sizeof hdr);
    svc_blob_write(13, 0, hdr, sizeof hdr);
    for (int i = 0; i < 6000; i++) {
        fill(rec, sizeof rec); fill(hdr, sizeof hdr);
        if (!svc_blob_write(13, 16 + (size_t)(i % 999) * 144, rec, sizeof rec)) { fail("wear: record", i, 0); break; }
        svc_blob_write(13, 0, hdr, sizeof hdr);
        svc_blob_sync(13);
    }
    fs_stats_t w1 = fs_stats();
    uint32_t lo = ~0u, hi = 0;
    for (uint32_t i = 2; i < FSIM_SECTORS; i++) { if (fsim_erases[i] < lo) lo = fsim_erases[i]; if (fsim_erases[i] > hi) hi = fsim_erases[i]; }
    printf("wear: 6,000 photo-sized writes with their header: %u sector writes, %u erases over %u sectors; the most-erased sector %u times, the least %u\n",
           w1.writes - w0.writes, w1.erases - w0.erases, w1.sectors - 2, hi, lo);
    if (hi > lo * 2 + 8) fail("wear: uneven", (int)hi, (int)lo);
    run_regions(rounds);
    run_pool(rounds);
    if (use_async) {
        page_cut_sweep();
        printf("async: %zu ticks, at most %zu B programmed in a tick (band <= 512), %zu B in all\n", tick_n, tick_max, tick_bytes);
        if (tick_max > 512) fail("a tick programmed more than 512 B", (int)tick_max, 512);
    }
    printf("%s\n", fails ? "FAIL" : "PASS: the store matches its model, survives power cuts (blobs, slots, regions), and wears evenly");
    return fails ? 1 : 0;
}

/* One process per seed, as many at a time as there are cores; each one's lines come back in order. */
static int run_seeds(int rounds, int nseeds)
{
    int cores = (int)sysconf(_SC_NPROCESSORS_ONLN), failed = 0;
    if (cores < 1) cores = 1;
    for (int base = 1; base <= nseeds; base += cores) {
        int fd[64], pid[64], k = 0;
        for (int sd = base; sd < base + cores && sd <= nseeds; sd++, k++) {
            int p[2];
            if (pipe(p)) return 1;
            fflush(stdout);
            if ((pid[k] = fork()) == 0) {
                close(p[0]); dup2(p[1], 1); close(p[1]);
                int rc = run_seed(rounds, sd);
                fflush(stdout);
                _exit(rc);
            }
            close(p[1]); fd[k] = p[0];
        }
        for (int i = 0; i < k; i++) {
            char line[4096];
            FILE *f = fdopen(fd[i], "r");
            while (fgets(line, sizeof line, f)) printf("[seed %d] %s", base + i, line);
            fclose(f);
            int status = 0;
            waitpid(pid[i], &status, 0);
            if (!WIFEXITED(status) || WEXITSTATUS(status)) { failed++; printf("[seed %d] FAILED (status %d)\n", base + i, status); }
        }
    }
    printf("%s: %d seeds, %d failed\n", failed ? "FAIL" : "PASS", nseeds, failed);
    return failed ? 1 : 0;
}

int main(int argc, char **argv)
{
    int rounds = 400, seed = 1, seeds = 0;
    int pos = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--seed") && i + 1 < argc) seed = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--seeds") && i + 1 < argc) seeds = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--async")) use_async = true;
        else if (!strcmp(argv[i], "--rounds") && i + 1 < argc) rounds = atoi(argv[++i]);
        else if (pos == 0) { rounds = atoi(argv[i]); pos++; }
        else if (pos == 1) { seed = atoi(argv[i]); pos++; }
    }
    if (seeds > 0) return run_seeds(rounds, seeds);
    return run_seed(rounds, seed);
}
