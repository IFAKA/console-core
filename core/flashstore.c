/* flashstore.c - save slots and blobs on raw flash. See flashstore.h for the design. */
#include <string.h>
#include "flashstore.h"
#include "rdelta.c"                                /* the codec is built into this file: a game links flashstore.c alone */

#define MAGIC    0x56485346u                       /* a data sector */
#define SB_MAGIC 0x42534856u                       /* a superblock */
#define RG_MAGIC 0x47524857u                       /* a region sector */
#define SX_MAGIC 0x58534856u                       /* the superblock's extension: the regions' epochs */
#define RP_MAGIC 0x50524857u                       /* a region part: one sector that owns a range of columns */
#define SX_OFF   128u                              /* where it sits in the superblock page (after sb_t, which stays as it was) */

typedef struct { uint32_t magic, seq, epoch; uint16_t obj, idx, len, pad; uint32_t crc; } hdr_t;
typedef struct { uint32_t magic, seq, epoch[FS_NOBJ], crc; } sb_t;
/* A region sector: key (world, rx, rz); ver ties the parts of one write together; part counts from 0; next is the sector of the next part + 1 (0: none);
 * the last part says so (last, nparts) and a version counts only when every part up to it is there. A region is a chain of any number of sectors. */
typedef struct { uint32_t magic, seq, epoch, ver; int16_t rx, rz; uint8_t world, last; uint16_t part, nparts, next, len, pad2; uint32_t crc; } rhdr_t;
/* A region part (the new way to keep a region): the changes of the columns lo..hi-1 (xz of rdelta.h), one sector, written whole or not at all.
 * A region is a set of parts; a part written later takes over the columns it names from the older ones (the older part keeps the rest). A
 * save of a few changes writes the one part that holds them, not the region. An old whole-region chain (above) is read as a part of all 1024 columns. */
typedef struct { uint32_t magic, seq, epoch; int16_t rx, rz; uint8_t world, pad; uint16_t lo, hi, len, pad2, pad3; uint32_t crc; } rphdr_t;
typedef struct { uint32_t magic, repoch[SVC_SLOTS], crc; } sbx_t;
_Static_assert(sizeof(hdr_t) <= FS_PAGE && sizeof(sb_t) <= SX_OFF && SX_OFF + sizeof(sbx_t) <= FS_PAGE && sizeof(rhdr_t) <= FS_PAGE && sizeof(rphdr_t) <= FS_PAGE, "a header is one page");

typedef struct { int16_t rx, rz; uint8_t world, pad; uint16_t first, nparts; } reg_t;   /* a region: its first piece's sector + 1 (the rest follow by pn), how many pieces; (while a scan runs: an old chain's) */

enum { BLANK, LIVE, STALE, CLEAN };                /* a sector: erased (first pages looked at), the newest of its piece, to be erased before use, or erased and read whole (the pool) */

static struct { bool on, fin; uint16_t pc, sec; int skip; rd_dec_t d; } rdr;      /* the reader: the piece (a part or an old chain) and its sector + 1, columns below skip are not given */
static struct {
    bool on;
    int w, rx, rz;
    uint32_t ver;
    uint16_t first, cur, part;                         /* the first sector + 1, the sector + 1 being filled (reserved), parts done */
    bool pmode;                                        /* writing one region part (fs_part_*), not a whole chain */
    int lo;
    rd_enc_t e;
} wtr;
static bool     ready;
static uint32_t nsec, gseq, cursor, sb_cur, sb_seq;
static uint32_t epoch[FS_NOBJ];
static uint16_t map[FS_NOBJ][FS_MAXIDX];           /* the sector holding each piece, + 1 (0: none) */
static uint32_t osize[FS_NOBJ];                    /* bytes in each object */
static uint8_t  st[FS_MAXSEC];
static reg_t    regs[FS_REGKEYS];                  /* the region index */
/* A region's pieces, by the columns each one answers for: a part, or an old chain that is read as one piece of all columns. For the sector s
 * of a piece (a part's, or the chain's first): the next piece's sector + 1 (0: the last), the columns it answers for [plo, phi). regs[].first is the first piece. */
static uint16_t pn[FS_MAXSEC], plo[FS_MAXSEC], phi[FS_MAXSEC];
static int      nregs;
static uint32_t repoch[SVC_SLOTS];                 /* a world's regions are dead below this epoch */
static fs_stats_t stats;
static int      erasing = -1;                      /* the sector being erased a slice a frame (fs_prepare): STALE, never handed out, until it is done (0 or 1: the spare superblock) */
static bool     sb_spare_clean;                    /* the superblock that is not current is wholly erased (the next sb_write needs no erase) */

static struct { int obj, idx; uint16_t len; bool dirty; _Alignas(4) uint8_t d[FS_DATA]; } cache = {.obj = -1};   /* the sector being written */
static uint8_t tmp[FS_DATA];                       /* the slot being saved */
static int     slot_w = -1, slot_r = -1;
static size_t  tmp_n, rd;

/* ---- the paged program queue (fs_async) ----
 * A sector's program is 15 data pages and a header page, ~6-10 ms on the board inside one frame. With fs_async on, a store stages the whole
 * sector image (data and header) here and returns; svc_flash_tick programs at most FS_TICK_PAGES pages a call, the data first and the header
 * page last, which is the commit as before, so a cut at any page leaves the old state. One sector is staged at a time: the next write, an
 * erase or a superblock write finishes it first (a stall as before, which the callers avoid by asking svc_flash_busy). Reads of the staged
 * sector see the stage (hws). */
#define FS_TICK_PAGES 2
static struct { bool on; uint32_t s; uint8_t page; _Alignas(4) uint8_t buf[FS_SECTOR]; } pq;   /* page: the next data page 1..15, then 0 for the header; 16: header done */
static bool async_on;

static const uint8_t *hws(uint32_t s) { return pq.on && pq.s == s ? pq.buf : fs_hw_sector(s); }

/* n pages (at most) of the staged sector to the flash; the header page is the last one. true: the sector is whole. */
static bool pq_step(int n)
{
    while (pq.on && n > 0) {
        if (pq.page >= 1 && pq.page < FS_SECTOR / FS_PAGE) {
            int k = FS_SECTOR / FS_PAGE - pq.page;
            if (k > n) k = n;
            fs_hw_program(pq.s, (uint32_t)pq.page * FS_PAGE, pq.buf + pq.page * FS_PAGE, (uint32_t)k * FS_PAGE);
            pq.page = (uint8_t)(pq.page + k); n -= k;
        } else {
            fs_hw_program(pq.s, 0, pq.buf, FS_PAGE);
            pq.on = false; n--;
        }
    }
    return !pq.on;
}
static void pq_drain(void) { if (pq.on) stats.stall_pages += (uint32_t)(pq.page >= 1 && pq.page < FS_SECTOR / FS_PAGE ? FS_SECTOR / FS_PAGE - pq.page + 1 : 1); while (pq.on) pq_step(FS_SECTOR / FS_PAGE); }
void fs_async(bool on) { if (!on) pq_drain(); async_on = on; }
bool svc_flash_busy(void) { return pq.on; }
void svc_flash_drain(void) { pq_drain(); }

/* A sector written: the data (FS_DATA bytes) and the header page; the header is the commit. */
static void hw_write(uint32_t s, const uint8_t *d, const uint8_t *page)
{
    if (!async_on) { fs_hw_program(s, FS_PAGE, d, FS_DATA); fs_hw_program(s, 0, page, FS_PAGE); return; }
    pq_drain();
    memcpy(pq.buf + FS_PAGE, d, FS_DATA);
    memcpy(pq.buf, page, FS_PAGE);
    pq.s = s; pq.page = 1; pq.on = true;
}

static uint32_t crc32(const void *p, size_t n)
{
    const uint8_t *b = p;
    uint32_t c = 0xFFFFFFFFu;
    while (n--) {
        c ^= *b++;
        for (int k = 0; k < 8; k++) c = c >> 1 ^ (0xEDB88320u & (0u - (c & 1u)));
    }
    return ~c;
}

static bool all_ff(const uint8_t *p, size_t n) { while (n--) if (*p++ != 0xFF) return false; return true; }

static const hdr_t *hdr_at(uint32_t s) { return (const hdr_t *)hws(s); }
static bool hdr_ok(const hdr_t *h) { return h->magic == MAGIC && h->crc == crc32(h, offsetof(hdr_t, crc)) && h->obj < FS_NOBJ && h->idx < FS_MAXIDX && h->len <= FS_DATA; }

/* ---------- regions: the index is rebuilt from the headers at start-up ---------- */

static const rhdr_t *rh_at(uint32_t s) { return (const rhdr_t *)hws(s); }
static bool rh_ok(const rhdr_t *h)
{
    return h->magic == RG_MAGIC && h->crc == crc32(h, offsetof(rhdr_t, crc)) && h->world < SVC_SLOTS && h->epoch == repoch[h->world] &&
           (h->last ? h->nparts == h->part + 1 : h->nparts == 0) && h->len <= FS_DATA;
}
static bool rh_key(const rhdr_t *h, const reg_t *r) { return h->world == r->world && h->rx == r->rx && h->rz == r->rz; }
static int reg_find(int w, int rx, int rz)
{
    for (int i = 0; i < nregs; i++) if (regs[i].world == w && regs[i].rx == rx && regs[i].rz == rz) return i;
    return -1;
}

static const rphdr_t *rp_at(uint32_t s) { return (const rphdr_t *)hws(s); }
static bool rp_ok(const rphdr_t *h)
{
    return h->magic == RP_MAGIC && h->crc == crc32(h, offsetof(rphdr_t, crc)) && h->world < SVC_SLOTS && h->epoch == repoch[h->world] &&
           h->lo < h->hi && h->hi <= RD_MAXXZ && h->len <= FS_DATA;
}
static bool is_part(uint16_t sec1) { return ((const rphdr_t *)hws((uint32_t)sec1 - 1))->magic == RP_MAGIC; }   /* a piece's first sector: a part, else an old chain */
static uint16_t sec_next(uint16_t sec1) { return is_part(sec1) ? 0 : rh_at((uint32_t)sec1 - 1)->next; }
static int sec_len(uint16_t sec1) { return is_part(sec1) ? rp_at((uint32_t)sec1 - 1)->len : rh_at((uint32_t)sec1 - 1)->len; }
static uint32_t piece_seq(uint16_t sec1) { return is_part(sec1) ? rp_at((uint32_t)sec1 - 1)->seq : rh_at((uint32_t)sec1 - 1)->ver; }

/* Start-up: the index of the regions from the headers. An old chain (a version whose parts are all there; the newest wins; newest first: a version
 * that a cut left without a part is skipped, the one before it is still whole, its sectors are erased only after the newer one is complete) is a
 * piece of all columns; a part is a piece of its own columns. Pieces are laid over each other newest last: what a newer piece names is taken from
 * it, an older piece answers for the rest, one with nothing left is stale. The scratch is the sector cache (nothing is cached yet). */
static void reg_scan(void)
{
    uint32_t *lim = (uint32_t *)(void *)cache.d, *best = lim + FS_REGKEYS;
    _Static_assert(2 * FS_REGKEYS * 4 <= FS_DATA && FS_MAXSEC * 2 <= FS_DATA, "the scan's scratch is the sector cache");
    nregs = 0;
    for (uint32_t s = 2; s < nsec; s++) {                      /* the keys */
        const rhdr_t *h = rh_at(s);
        if (rh_ok(h)) {
            if (h->seq > gseq) gseq = h->seq;
            if (h->ver > gseq) gseq = h->ver;
            if (reg_find(h->world, h->rx, h->rz) < 0 && nregs < FS_REGKEYS) {
                regs[nregs] = (reg_t){h->rx, h->rz, h->world, 0, 0, 0};
                lim[nregs++] = 0xFFFFFFFFu;
            }
            continue;
        }
        const rphdr_t *q = rp_at(s);
        if (!rp_ok(q)) continue;
        if (q->seq > gseq) gseq = q->seq;
        int i = reg_find(q->world, q->rx, q->rz);
        if (i < 0 && nregs < FS_REGKEYS) {
            regs[nregs] = (reg_t){q->rx, q->rz, q->world, 0, 0, 0};
            lim[nregs] = 0xFFFFFFFFu;
            i = nregs++;
        }
        if (i >= 0) plo[s] = (uint16_t)(i + 1);                 /* (a mark until the pieces are laid) */
    }
    for (bool more = true; more;) {
        more = false;
        for (int i = 0; i < nregs; i++) if (lim[i]) best[i] = 0;
        for (uint32_t s = 2; s < nsec; s++) {
            const rhdr_t *h = rh_at(s);
            if (!rh_ok(h)) continue;
            int i = reg_find(h->world, h->rx, h->rz);
            if (i >= 0 && lim[i] && h->ver < lim[i] && h->ver > best[i]) best[i] = h->ver;
        }
        for (int i = 0; i < nregs; i++) {
            if (!lim[i]) continue;
            if (!best[i]) { lim[i] = 0; regs[i].nparts = 0; continue; }          /* no chain whole */
            int got = 0, np = 0;
            uint16_t first = 0;
            for (uint32_t s = 2; s < nsec; s++) {
                const rhdr_t *h = rh_at(s);
                if (!rh_ok(h) || h->ver != best[i] || !rh_key(h, &regs[i])) continue;
                got++;
                if (h->part == 0) first = (uint16_t)(s + 1);
                if (h->last) np = h->nparts;
            }
            bool whole = np && got == np && first;
            for (int p = 0, cur = first; whole && p < np; p++) {            /* the chain must run through every part, in order */
                const rhdr_t *h = rh_at((uint32_t)cur - 1);
                if (!rh_ok(h) || h->ver != best[i] || !rh_key(h, &regs[i]) || h->part != p) whole = false;
                else cur = h->next;
                if (whole && p == np - 1 && cur) whole = false;
                if (whole && p < np - 1 && (cur < 3 || (uint32_t)cur > nsec)) whole = false;
            }
            if (whole) { regs[i].first = first; regs[i].nparts = (uint16_t)np; lim[i] = 0; }
            else { lim[i] = best[i]; more = true; }                              /* a part is missing: the one before */
        }
    }
    uint16_t *L = (uint16_t *)(void *)cache.d;                  /* the sectors + 1 of one region's pieces */
    for (int i = 0; i < nregs; i++) {
        int m = 0;
        if (regs[i].nparts) L[m++] = regs[i].first;
        for (uint32_t s = 2; s < nsec; s++) if (plo[s] == i + 1 && rp_at(s)->magic == RP_MAGIC && rp_at(s)->world == regs[i].world && rp_at(s)->rx == regs[i].rx && rp_at(s)->rz == regs[i].rz) { L[m++] = (uint16_t)(s + 1); plo[s] = 0; }
        for (int a = 1; a < m; a++) {                           /* newest first */
            uint16_t t = L[a];
            int b = a;
            for (; b > 0 && piece_seq(L[b - 1]) < piece_seq(t); b--) L[b] = L[b - 1];
            L[b] = t;
        }
        uint8_t cov[RD_MAXXZ];
        memset(cov, 0, sizeof cov);
        int keep = 0;
        for (int k = 0; k < m; k++) {
            uint16_t sec = L[k];
            int a = 0, b = RD_MAXXZ, ea = -1, eb = 0;
            if (is_part(sec)) { a = rp_at((uint32_t)sec - 1)->lo; b = rp_at((uint32_t)sec - 1)->hi; }
            for (int c = a; c < b; c++) if (!cov[c]) { if (ea < 0) ea = c; eb = c + 1; cov[c] = 1; }
            if (ea < 0) continue;                               /* every column is named by a newer piece */
            plo[sec - 1] = (uint16_t)ea; phi[sec - 1] = (uint16_t)eb;
            L[keep++] = sec;
        }
        for (int a = 1; a < keep; a++) {                        /* by columns */
            uint16_t t = L[a];
            int b = a;
            for (; b > 0 && plo[L[b - 1] - 1] > plo[t - 1]; b--) L[b] = L[b - 1];
            L[b] = t;
        }
        for (int k = 0; k < keep; k++) {
            pn[L[k] - 1] = k + 1 < keep ? L[k + 1] : 0;
            for (uint16_t cur = L[k]; cur; cur = sec_next(cur)) st[cur - 1] = LIVE;
        }
        regs[i].first = keep ? L[0] : 0;
        regs[i].nparts = (uint16_t)keep;
    }
    int k = 0;                                                  /* drop keys with nothing to answer for */
    for (int i = 0; i < nregs; i++) if (regs[i].nparts) regs[k++] = regs[i];
    for (int i = k; i < nregs; i++) memset(&regs[i], 0, sizeof regs[i]);
    nregs = k;
}

void fs_init(void)
{
    ready = true;
    pq.on = false;                                          /* (what was staged is gone with the power) */
    nsec = fs_hw_sectors();
    if (nsec > FS_MAXSEC) nsec = FS_MAXSEC;
    memset(map, 0, sizeof map); memset(osize, 0, sizeof osize); memset(st, 0, sizeof st); memset(epoch, 0, sizeof epoch);
    memset(&stats, 0, sizeof stats); memset(regs, 0, sizeof regs); memset(repoch, 0, sizeof repoch); memset(pn, 0, sizeof pn); memset(plo, 0, sizeof plo); memset(phi, 0, sizeof phi); nregs = 0;
    erasing = -1; sb_spare_clean = false;
    cache.obj = -1; cache.dirty = false; slot_w = slot_r = -1; wtr.on = rdr.on = false;
    gseq = 0; sb_seq = 0; sb_cur = 1; cursor = 2;
    for (uint32_t s = 0; s < 2 && s < nsec; s++) {            /* the superblock that is newest and whole */
        const sb_t *sb = (const sb_t *)hws(s);
        const sbx_t *sx = (const sbx_t *)((const uint8_t *)sb + SX_OFF);
        bool xok = (sx->magic == SX_MAGIC && sx->crc == crc32(sx, offsetof(sbx_t, crc))) || all_ff((const uint8_t *)sx, sizeof *sx);   /* (an image from before regions has none) */
        if (sb->magic == SB_MAGIC && sb->crc == crc32(sb, offsetof(sb_t, crc)) && xok && (sb->seq > sb_seq || !sb_seq)) {
            sb_seq = sb->seq; sb_cur = s;
            memcpy(epoch, sb->epoch, sizeof epoch);
            if (sx->magic == SX_MAGIC) memcpy(repoch, sx->repoch, sizeof repoch); else memset(repoch, 0, sizeof repoch);
        }
    }
    for (uint32_t s = 2; s < nsec; s++) {
        const hdr_t *h = hdr_at(s);
        if (hdr_ok(h) && h->epoch == epoch[h->obj]) {
            if (h->seq > gseq) gseq = h->seq;
            uint16_t cur = map[h->obj][h->idx];
            if (!cur) { map[h->obj][h->idx] = (uint16_t)(s + 1); st[s] = LIVE; }
            else if (h->seq > hdr_at((uint32_t)cur - 1)->seq) { st[cur - 1] = STALE; map[h->obj][h->idx] = (uint16_t)(s + 1); st[s] = LIVE; }
            else st[s] = STALE;
        } else {
            const uint8_t *p = hws(s);
            st[s] = all_ff(p, FS_PAGE * 2) ? BLANK : STALE;   /* (blank by its first pages: alloc checks the rest before use) */
        }
    }
    for (int o = 0; o < FS_NOBJ; o++)
        for (int i = 0; i < FS_MAXIDX; i++)
            if (map[o][i]) {
                uint32_t end = (uint32_t)i * FS_DATA + hdr_at((uint32_t)map[o][i] - 1)->len;
                if (end > osize[o]) osize[o] = end;
            }
    reg_scan();
}

static void ensure(void) { if (!ready) fs_init(); }

static void erase_done(void)
{
    if (erasing < 2) sb_spare_clean = true; else st[erasing] = CLEAN;
    erasing = -1; stats.bg_erases++; stats.erases++;
}

/* A sector erase in slices (fs_prepare) must be over before any other erase: a chip that is suspended ignores one. */
static void erase_finish(void)
{
    if (erasing < 0) return;
    while (!fs_hw_erase_step((uint32_t)erasing, 1000000u)) { }
    erase_done();
}

static void hw_erase(uint32_t s) { pq_drain(); erase_finish(); fs_hw_erase(s); }

static int alloc(void)
{
    for (int attempt = 0; attempt < 2; attempt++) {
        for (int pass = 0; pass < 2; pass++)               /* a blank sector first, else one to erase */
            for (uint32_t k = 0; k + 2 < nsec; k++) {
                uint32_t s = 2 + (cursor - 2 + k) % (nsec - 2);
                if ((int)s == erasing) continue;
                if (pass ? st[s] != STALE : (st[s] != BLANK && st[s] != CLEAN)) continue;
                /* A sector that looked blank by its first pages may hold bytes further in that this store never wrote: the RP2350's
                   E10 page (256 B of 0xEF at the flash's last page, from loading a uf2) or an older firmware's data. Programming over
                   them corrupts the piece, so a sector is erased unless all of it is 0xFF (4 KB read; the erase once; fs_prepare
                   does the look ahead of time and marks the sector CLEAN). */
                if (pass || (st[s] == BLANK && !all_ff(hws(s), FS_SECTOR))) { hw_erase(s); stats.erases++; stats.inline_erases++; }
                st[s] = BLANK;
                cursor = s + 1;
                return (int)s;
            }
        if (erasing < 0) break;
        erase_finish();                                    /* the only sector left is the one in slices: take it now */
    }
    return -1;
}

/* The pool: keep `want` sectors erased ahead of the saves, so alloc never erases in the middle of a frame. One slice of at most
   budget_us per call; at most one sector is in progress. Returns the sectors in the pool now. Call it once a frame. */
int fs_prepare(int want, uint32_t budget_us)
{
    ensure();
    int clean = 0, dirty = -1, verify = -1;
    if (pq.on) {                                           /* a staged sector: this tick's work is its pages, no erase starts before it is whole (a stale sector may hold what it replaces) */
        pq_step(FS_TICK_PAGES);
        for (uint32_t s = 2; s < nsec; s++) clean += st[s] == CLEAN;
        return clean;
    }
    for (uint32_t s = 2; s < nsec; s++) {
        if (st[s] == CLEAN) clean++;
        else if (st[s] == BLANK && verify < 0) verify = (int)s;
    }
    if (verify >= 0) {                                      /* one look at a whole sector a call (4 KB): clean, or it needs its erase */
        if (all_ff(hws((uint32_t)verify), FS_SECTOR)) { st[verify] = CLEAN; clean++; }
        else st[verify] = STALE;
    }
    if (erasing < 0 && clean < want) {
        for (uint32_t k = 0; k + 2 < nsec && dirty < 0; k++) {          /* the one alloc would erase next: from the cursor on */
            uint32_t s = 2 + (cursor - 2 + k) % (nsec - 2);
            if (st[s] == STALE) dirty = (int)s;
        }
        if (dirty >= 0) erasing = dirty;
    }
    if (erasing < 0 && !sb_spare_clean && sb_cur < 2) {      /* the pool is full: the superblock that the next sb_write takes (a new world, a deleted one) */
        uint32_t t = sb_cur ^ 1u;
        if (all_ff(hws(t), FS_SECTOR)) sb_spare_clean = true; else erasing = (int)t;
    }
    if (erasing >= 0 && budget_us > 0) {
        bool pooled = erasing >= 2;
        if (fs_hw_erase_step((uint32_t)erasing, budget_us)) { erase_done(); clean += pooled; }
    }
    return clean;
}

void svc_flash_tick(uint32_t budget_us) { fs_prepare(FS_POOL, budget_us); }

/* Sectors a put takes without an erase now: the verified-erased ones (fs_prepare marks a blank sector CLEAN after one look at all 4 KB). */
int svc_flash_ready(void)
{
    ensure();
    if (pq.on) return 0;                                   /* (a staged sector: a store that can wait waits for its pages) */
    int clean = 0;
    for (uint32_t s = 2; s < nsec; s++) clean += st[s] == CLEAN;
    return clean;
}

/* A piece of an object into a new sector, then it is the newest. */
static bool put(int obj, int idx, const uint8_t *d, uint16_t len)
{
    int s = alloc();
    if (s < 0) return false;
    uint8_t page[FS_PAGE];                                 /* the data first, the header (what makes it valid) last */
    memset(page, 0xFF, sizeof page);
    hdr_t h = {MAGIC, ++gseq, epoch[obj], (uint16_t)obj, (uint16_t)idx, len, 0xFFFF, 0};
    h.crc = crc32(&h, offsetof(hdr_t, crc));
    memcpy(page, &h, sizeof h);
    hw_write((uint32_t)s, d, page);
    stats.writes++;
    uint16_t old = map[obj][idx];
    map[obj][idx] = (uint16_t)(s + 1);
    st[s] = LIVE;
    if (old) st[old - 1] = STALE;
    uint32_t end = (uint32_t)idx * FS_DATA + len;
    if (end > osize[obj]) osize[obj] = end;
    return true;
}

static bool cache_flush(void)
{
    if (!cache.dirty) return true;
    cache.dirty = false;                                   /* (a full flash loses it: nothing to retry) */
    return put(cache.obj, cache.idx, cache.d, cache.len);
}

static bool cache_load(int obj, int idx)
{
    if (cache.obj == obj && cache.idx == idx) return true;
    if (!cache_flush()) return false;
    cache.obj = obj; cache.idx = idx;
    uint16_t m = map[obj][idx];
    if (m) {
        cache.len = hdr_at((uint32_t)m - 1)->len;
        memcpy(cache.d, hws((uint32_t)m - 1) + FS_PAGE, FS_DATA);
    } else {
        cache.len = 0;
        memset(cache.d, 0xFF, FS_DATA);
    }
    return true;
}

/* The epochs (objects, and the regions of each world) to the other superblock: erased, then one page. */
static void sb_write(void)
{
    uint32_t t = sb_cur ^ 1u;
    pq_drain();
    erase_finish();
    if (!sb_spare_clean) { fs_hw_erase(t); stats.erases++; stats.inline_erases++; }
    sb_spare_clean = false;
    sb_t sb;
    memset(&sb, 0, sizeof sb);
    sb.magic = SB_MAGIC; sb.seq = ++sb_seq;
    memcpy(sb.epoch, epoch, sizeof epoch);
    sb.crc = crc32(&sb, offsetof(sb_t, crc));
    sbx_t sx;
    memset(&sx, 0, sizeof sx);
    sx.magic = SX_MAGIC;
    memcpy(sx.repoch, repoch, sizeof repoch);
    sx.crc = crc32(&sx, offsetof(sbx_t, crc));
    uint8_t page[FS_PAGE];
    memset(page, 0xFF, sizeof page);
    memcpy(page, &sb, sizeof sb);
    memcpy(page + SX_OFF, &sx, sizeof sx);
    fs_hw_program(t, 0, page, FS_PAGE);
    sb_cur = t;
}

/* Everything of an object is gone: one more epoch, written to the other superblock first. */
static void obj_erase(int obj)
{
    if (cache.obj == obj) { cache.obj = -1; cache.dirty = false; }
    bool any = osize[obj] != 0;
    for (int i = 0; i < FS_MAXIDX; i++) {
        if (map[obj][i]) { st[map[obj][i] - 1] = STALE; any = true; }
        map[obj][i] = 0;
    }
    osize[obj] = 0;
    if (!any) return;
    epoch[obj]++;
    sb_write();
}

/* ---------- services.h: blobs ---------- */

size_t svc_blob_size(int b) { ensure(); return b >= 0 && b < SVC_BLOBS ? osize[b] : 0; }

bool svc_blob_read(int b, size_t off, void *p, size_t n)
{
    ensure();
    if (b < 0 || b >= SVC_BLOBS || off > osize[b] || n > osize[b] - off) return false;
    uint8_t *o = p;
    while (n) {
        int idx = (int)(off / FS_DATA);
        size_t at = off % FS_DATA, k = FS_DATA - at < n ? FS_DATA - at : n;
        if (cache.obj == b && cache.idx == idx) memcpy(o, cache.d + at, k);
        else if (map[b][idx]) memcpy(o, hws((uint32_t)map[b][idx] - 1) + FS_PAGE + at, k);
        else return false;
        off += k; o += k; n -= k;
    }
    return true;
}

bool svc_blob_write(int b, size_t off, const void *p, size_t n)
{
    ensure();
    if (b < 0 || b >= SVC_BLOBS || off > osize[b] || off + n > (size_t)FS_MAXIDX * FS_DATA) return false;
    const uint8_t *s = p;
    while (n) {
        int idx = (int)(off / FS_DATA);
        size_t at = off % FS_DATA, k = FS_DATA - at < n ? FS_DATA - at : n;
        if (!cache_load(b, idx)) return false;
        memcpy(cache.d + at, s, k);
        if (at + k > cache.len) cache.len = (uint16_t)(at + k);
        cache.dirty = true;
        off += k; s += k; n -= k;
        if (off > osize[b]) osize[b] = off;
    }
    return true;
}

bool svc_blob_sync(int b) { ensure(); return b >= 0 && b < SVC_BLOBS && cache_flush(); }

void svc_blob_erase(int b) { ensure(); if (b >= 0 && b < SVC_BLOBS) obj_erase(b); }

/* The game's region service (services.h) is the region store itself. */
_Static_assert(sizeof(svc_change_t) == sizeof(rc_change_t) && sizeof(fs_region_t) == 2 * sizeof(int16_t), "same layouts");
int  svc_region_read(int w, int rx, int rz, svc_change_t *out, int cap) { return fs_region_read(w, rx, rz, out, cap); }
bool svc_region_write(int w, int rx, int rz, const svc_change_t *c, int n) { return fs_region_write(w, rx, rz, c, n); }
int  svc_region_list(int w, int16_t *rxz, int cap) { return fs_region_list(w, (fs_region_t *)rxz, cap); }
void svc_region_erase(int w) { fs_regions_erase(w); }
bool svc_region_open(int w, int rx, int rz) { return fs_region_open(w, rx, rz); }
int  svc_region_next(svc_change_t *out, int cap) { return fs_region_next(out, cap); }
bool svc_region_begin(int w, int rx, int rz) { return fs_region_begin(w, rx, rz); }
bool svc_region_put(const svc_change_t *c, int n) { return fs_region_put(c, n); }
bool svc_region_commit(void) { return fs_region_commit(); }
void svc_region_abort(void) { fs_region_abort(); }
bool svc_region_span(int w, int rx, int rz, int xz, int *lo, int *hi, int *bytes) { return fs_region_span(w, rx, rz, xz, lo, hi, bytes); }
bool svc_region_open_at(int w, int rx, int rz, int xz) { return fs_region_open_at(w, rx, rz, xz); }
bool svc_region_part_begin(int w, int rx, int rz, int lo) { return fs_part_begin(w, rx, rz, lo); }
int  svc_region_part_put(const svc_change_t *c, int n) { return fs_part_put(c, n); }
bool svc_region_part_commit(int hi) { return fs_part_commit(hi); }

/* ---------- services.h: save slots (one sector each, replaced whole) ---------- */

bool svc_save_open(int slot)
{
    ensure();
    if (slot < 0 || slot >= SVC_SLOTS || wtr.on) return false;
    slot_w = slot; tmp_n = 0;
    memset(tmp, 0xFF, sizeof tmp);
    return true;
}

bool svc_save_write(const void *p, size_t n)
{
    if (slot_w < 0 || tmp_n + n > FS_DATA) { slot_w = -1; return false; }
    memcpy(tmp + tmp_n, p, n);
    tmp_n += n;
    return true;
}

bool svc_save_close(void)
{
    if (slot_w < 0) return false;
    int o = SVC_BLOBS + slot_w;
    slot_w = -1;
    if (!put(o, 0, tmp, (uint16_t)tmp_n)) return false;
    osize[o] = tmp_n;                                      /* (put only ever grows it) */
    return true;
}

size_t svc_load_open(int slot)
{
    ensure();
    if (slot < 0 || slot >= SVC_SLOTS) return 0;
    slot_r = slot; rd = 0;
    return osize[SVC_BLOBS + slot];
}

bool svc_load_read(void *p, size_t n)
{
    if (slot_r < 0) return false;
    int o = SVC_BLOBS + slot_r;
    if (rd + n > osize[o] || !map[o][0]) return false;
    memcpy(p, hws((uint32_t)map[o][0] - 1) + FS_PAGE + rd, n);
    rd += n;
    return true;
}

void svc_erase(int slot) { ensure(); if (slot >= 0 && slot < SVC_SLOTS) obj_erase(SVC_BLOBS + slot); }

/* ---------- regions ---------- */

static bool reg_args(int w, int rx, int rz) { return w >= 0 && w < SVC_SLOTS && rx >= -32768 && rx < 32768 && rz >= -32768 && rz < 32768; }

/* A piece's sectors (a part: one; an old chain: all its parts) are stale: a newer piece answers for all its columns, or the region is gone. */
static void piece_free(uint16_t first)
{
    for (uint16_t cur = first, nx; cur; cur = nx) { nx = sec_next(cur); st[cur - 1] = STALE; }
}
static void region_free(int i)
{
    for (uint16_t p = regs[i].first, nx; p; p = nx) { nx = pn[p - 1]; piece_free(p); }
}

/* ---- reading a region a few changes at a time ---- */

static void rdr_sector(uint16_t sec)
{
    const uint8_t *p = hws((uint32_t)sec - 1);
    rdr.sec = sec;
    rd_dec_init(&rdr.d, p + FS_PAGE, is_part(sec) ? ((const rphdr_t *)p)->len : ((const rhdr_t *)p)->len);
}

static bool rdr_piece(uint16_t pc)                      /* the first piece that has columns at or after skip */
{
    while (pc && phi[pc - 1] <= rdr.skip) pc = pn[pc - 1];
    rdr.fin = false;
    if (!pc) { rdr.on = false; return false; }
    rdr.pc = pc;
    rdr_sector(pc);
    return true;
}

bool fs_region_open_at(int world, int rx, int rz, int xz)
{
    ensure();
    rdr.on = false;
    if (!reg_args(world, rx, rz)) return false;
    int i = reg_find(world, rx, rz);
    if (i < 0) return false;
    rdr.on = true;
    rdr.skip = xz < 0 ? 0 : xz;
    rdr_piece(regs[i].first);
    return true;                                       /* (a region with nothing from xz on reads as empty) */
}

bool fs_region_open(int world, int rx, int rz) { return fs_region_open_at(world, rx, rz, 0); }

int fs_region_next(void *out, int cap)
{
    if (!rdr.on || cap < 1) return 0;
    rc_change_t *o = out;
    for (;;) {
        int k = rdr.fin ? 0 : rd_dec_next(&rdr.d, o, cap);
        if (k < 0) { rdr.on = false; return FS_REGION_BAD; }
        if (k > 0) {
            int lo = plo[rdr.pc - 1] > rdr.skip ? plo[rdr.pc - 1] : rdr.skip, hi = phi[rdr.pc - 1], m = 0;
            for (int i = 0; i < k; i++) {                /* only the columns this piece answers for */
                if (o[i].xz < lo) continue;
                if (o[i].xz >= hi) { rdr.fin = true; break; }
                o[m++] = o[i];
            }
            if (m) return m;
            continue;
        }
        uint16_t nx = rdr.fin || is_part(rdr.sec) ? 0 : rh_at((uint32_t)rdr.sec - 1)->next;
        if (nx) { rdr_sector(nx); continue; }
        if (!rdr_piece(pn[rdr.pc - 1])) return 0;
    }
}

int fs_region_read(int world, int rx, int rz, void *out, int cap)
{
    if (!fs_region_open(world, rx, rz)) return FS_REGION_NONE;
    rc_change_t *o = out;
    int n = 0;
    for (;;) {
        rc_change_t probe[8];
        int k = fs_region_next(n < cap ? o + n : probe, n < cap ? cap - n : 8);
        if (k < 0) return k;
        if (!k) return n;
        if (n >= cap) { rdr.on = false; return FS_REGION_FULL; }
        n += k;
    }
}

/* ---- writing one: a chain of sectors, written as the changes come ---- */

static bool wtr_flush(uint16_t next, bool last)         /* the part in tmp goes to its sector: data first, header last */
{
    uint32_t s = (uint32_t)wtr.cur - 1;
    uint8_t page[FS_PAGE];
    memset(page, 0xFF, sizeof page);
    rhdr_t h = {RG_MAGIC, ++gseq, repoch[wtr.w], wtr.ver, (int16_t)wtr.rx, (int16_t)wtr.rz, (uint8_t)wtr.w, (uint8_t)(last ? 1 : 0),
                wtr.part, (uint16_t)(last ? wtr.part + 1 : 0), next, (uint16_t)wtr.e.o, 0xFFFF, 0};
    h.crc = crc32(&h, offsetof(rhdr_t, crc));
    memcpy(page, &h, sizeof h);
    hw_write(s, tmp, page);
    stats.writes++;
    return true;
}

static void wtr_fresh(void) { memset(tmp, 0xFF, sizeof tmp); rd_enc_init(&wtr.e, tmp, FS_DATA); }

void fs_region_abort(void)
{
    if (!wtr.on) return;
    wtr.on = false;
    if (wtr.pmode) { st[wtr.cur - 1] = STALE; return; }
    for (int p = 0, cur = wtr.first; p <= wtr.part && cur; p++) {
        uint16_t nx = cur == wtr.cur ? 0 : rh_at((uint32_t)cur - 1)->next;
        st[cur - 1] = STALE;
        cur = nx;
    }
}

bool fs_region_begin(int world, int rx, int rz)
{
    ensure();
    if (wtr.on || slot_w >= 0 || !reg_args(world, rx, rz)) return false;      /* (tmp is the slot's) */
    if (reg_find(world, rx, rz) < 0 && nregs >= FS_REGKEYS) return false;
    int s = alloc();
    if (s < 0) return false;
    st[s] = LIVE;
    wtr.on = true; wtr.w = world; wtr.rx = rx; wtr.rz = rz; wtr.ver = ++gseq;
    wtr.first = wtr.cur = (uint16_t)(s + 1); wtr.part = 0; wtr.pmode = false;
    wtr_fresh();
    return true;
}

bool fs_region_put(const void *changes, int n)
{
    if (!wtr.on || wtr.pmode) return false;
    const rc_change_t *c = changes;
    while (n > 0) {
        int k = rd_enc_add(&wtr.e, c, n);
        if (k < 0) { fs_region_abort(); return false; }
        c += k; n -= k;
        if (!n) break;
        int s = alloc();                                   /* this part is full: it names the next one's sector */
        if (s < 0) { fs_region_abort(); return false; }    /* (the flash is full: the old version stays) */
        st[s] = LIVE;
        wtr_flush((uint16_t)(s + 1), false);
        wtr.cur = (uint16_t)(s + 1); wtr.part++;
        int last = wtr.e.last;
        wtr_fresh();
        wtr.e.last = last;
        if (!k) { /* (a fresh part that takes nothing cannot be) */ }
    }
    return true;
}

bool fs_region_commit(void)
{
    if (!wtr.on || wtr.pmode) return false;
    wtr_flush(0, true);                                    /* the last header is the commit */
    wtr.on = false;
    int ri = reg_find(wtr.w, wtr.rx, wtr.rz);
    if (ri < 0) { ri = nregs++; regs[ri] = (reg_t){(int16_t)wtr.rx, (int16_t)wtr.rz, (uint8_t)wtr.w, 0, 0, 0}; }
    else region_free(ri);                                  /* the new chain answers for every column: all older pieces are stale */
    regs[ri].first = wtr.first;
    regs[ri].nparts = 1;
    pn[wtr.first - 1] = 0; plo[wtr.first - 1] = 0; phi[wtr.first - 1] = RD_MAXXZ;
    return true;
}

/* ---- writing one part: one sector for the columns lo..hi-1, one atomic write ---- */

bool fs_region_span(int world, int rx, int rz, int xz, int *lo, int *hi, int *bytes)
{
    ensure();
    *lo = 0; *hi = RD_MAXXZ; *bytes = 0;
    int i = reg_args(world, rx, rz) ? reg_find(world, rx, rz) : -1;
    if (i < 0 || xz < 0 || xz >= RD_MAXXZ) return i >= 0 || reg_args(world, rx, rz);
    int prev = 0;
    for (uint16_t p = regs[i].first; p; p = pn[p - 1]) {
        if (xz < plo[p - 1]) { *lo = prev; *hi = plo[p - 1]; return true; }       /* a gap before this piece */
        if (xz < phi[p - 1]) {
            *lo = plo[p - 1]; *hi = phi[p - 1];
            for (uint16_t cur = p; cur; cur = sec_next(cur)) *bytes += sec_len(cur);
            return true;
        }
        prev = phi[p - 1];
    }
    *lo = prev;                                          /* a gap after the last piece */
    return true;
}

bool fs_part_begin(int world, int rx, int rz, int lo)
{
    ensure();
    if (wtr.on || slot_w >= 0 || !reg_args(world, rx, rz) || lo < 0 || lo >= RD_MAXXZ) return false;
    if (reg_find(world, rx, rz) < 0 && nregs >= FS_REGKEYS) return false;
    int s = alloc();
    if (s < 0) return false;
    st[s] = LIVE;
    wtr.on = true; wtr.pmode = true; wtr.w = world; wtr.rx = rx; wtr.rz = rz; wtr.lo = lo;
    wtr.first = wtr.cur = (uint16_t)(s + 1); wtr.part = 0;
    wtr_fresh();
    return true;
}

int fs_part_put(const void *changes, int n)
{
    if (!wtr.on || !wtr.pmode || n < 1) return -1;
    const rc_change_t *c = changes;
    if (c[0].xz < wtr.lo) { fs_region_abort(); return -1; }
    rd_enc_t snap = wtr.e;
    int k = rd_enc_add(&wtr.e, c, n);
    if (k < 0) { fs_region_abort(); return -1; }
    if (k < n) { wtr.e = snap; return 0; }                 /* the column does not fit: nothing of it is taken */
    return 1;
}

bool fs_part_commit(int hi)
{
    if (!wtr.on || !wtr.pmode) return false;
    int ri = reg_find(wtr.w, wtr.rx, wtr.rz);
    int lo = wtr.lo;
    if (hi <= lo || hi > RD_MAXXZ || (wtr.e.last >= 0 && (wtr.e.last >> 8) >= hi)) { fs_region_abort(); return false; }
    if (ri >= 0)
        for (uint16_t p = regs[ri].first; p; p = pn[p - 1])
            if (lo > plo[p - 1] && hi < phi[p - 1]) { fs_region_abort(); return false; }     /* it would cut a piece in two: not allowed */
    uint32_t s = (uint32_t)wtr.cur - 1;
    uint8_t page[FS_PAGE];
    memset(page, 0xFF, sizeof page);
    rphdr_t h = {RP_MAGIC, ++gseq, repoch[wtr.w], (int16_t)wtr.rx, (int16_t)wtr.rz, (uint8_t)wtr.w, 0xFF, (uint16_t)lo, (uint16_t)hi, (uint16_t)wtr.e.o, 0xFFFF, 0xFFFF, 0};
    h.crc = crc32(&h, offsetof(rphdr_t, crc));
    memcpy(page, &h, sizeof h);
    hw_write(s, tmp, page);                                /* the header is the commit */
    stats.writes++;
    wtr.on = false;
    if (ri < 0) { ri = nregs++; regs[ri] = (reg_t){(int16_t)wtr.rx, (int16_t)wtr.rz, (uint8_t)wtr.w, 0, 0, 0}; }
    uint16_t ns = wtr.cur, head = 0, *tail = &head;
    int cnt = 0;
    bool placed = false;
    for (uint16_t p = regs[ri].first, nx; p; p = nx) {     /* the new part takes its columns from the older pieces */
        nx = pn[p - 1];
        int a = plo[p - 1], b = phi[p - 1];
        if (a >= lo && b <= hi) { piece_free(p); continue; }
        if (a >= lo && a < hi) plo[p - 1] = (uint16_t)(a = hi);
        else if (b > lo && b <= hi) phi[p - 1] = (uint16_t)lo;
        if (!placed && a >= hi) { *tail = ns; tail = &pn[ns - 1]; placed = true; cnt++; }
        *tail = p; tail = &pn[p - 1]; cnt++;
    }
    if (!placed) { *tail = ns; tail = &pn[ns - 1]; cnt++; }
    *tail = 0;
    plo[ns - 1] = (uint16_t)lo; phi[ns - 1] = (uint16_t)hi;
    regs[ri].first = head;
    regs[ri].nparts = (uint16_t)cnt;
    return true;
}



bool fs_region_write(int world, int rx, int rz, const void *changes, int n)
{
    if (n < 0 || !fs_region_begin(world, rx, rz)) return false;
    if (!fs_region_put(changes, n)) return false;
    return fs_region_commit();
}

int fs_region_list(int world, fs_region_t *out, int cap)
{
    ensure();
    int n = 0;
    for (int i = 0; i < nregs; i++)
        if (regs[i].world == world) { if (out && n < cap) out[n] = (fs_region_t){regs[i].rx, regs[i].rz}; n++; }
    return n;
}

void fs_regions_erase(int world)
{
    ensure();
    if (world < 0 || world >= SVC_SLOTS) return;
    int k = 0;
    for (int i = 0; i < nregs; i++) {
        if (regs[i].world == world) region_free(i);
        else regs[k++] = regs[i];
    }
    if (k == nregs) return;
    for (int i = k; i < nregs; i++) memset(&regs[i], 0, sizeof regs[i]);
    nregs = k;
    repoch[world]++;
    sb_write();
}

size_t fs_ram(void) { return sizeof map + sizeof osize + sizeof st + sizeof cache + sizeof tmp + sizeof epoch + sizeof regs + sizeof pn + sizeof plo + sizeof phi + sizeof repoch + sizeof erasing + sizeof sb_spare_clean; }

size_t fs_region_ram(void) { return sizeof regs + sizeof pn + sizeof plo + sizeof phi; }

uint32_t fs_free_sectors(void)
{
    ensure();
    uint32_t n = 0;
    for (uint32_t s = 2; s < nsec; s++) n += st[s] != LIVE;
    return n;
}

fs_stats_t fs_stats(void)
{
    ensure();
    fs_stats_t r = stats;
    r.sectors = nsec;
    r.live = r.stale = r.blank = r.clean = 0;
    for (uint32_t s = 2; s < nsec; s++) { r.live += st[s] == LIVE; r.stale += st[s] == STALE; r.blank += st[s] == BLANK || st[s] == CLEAN; r.clean += st[s] == CLEAN; }
    return r;
}
