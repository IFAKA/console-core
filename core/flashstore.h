/*
 * flashstore.h - the services of include/services.h (save slots and blobs) on raw NOR flash, for a host
 * that has no file system: the Pico 2's flash. A host provides the four fs_hw_* functions below and
 * links core/flashstore.c; the svc_* functions come from there.
 *
 * Why not littlefs: a blob is written in place in small pieces (a 144-byte photo record, a 12-byte
 * header at offset 0 of a 190 KB file). littlefs rewrites the file from the write on (a CTZ list is
 * immutable): seconds and a lot of wear for one photo. Here the unit is one 4 KB sector, rewritten whole
 * into another sector, so a small write costs one erase and one program (~50 ms on the RP2350).
 *
 * Layout: a sector is a 256-byte header page (magic, a number that only grows, the object, which piece
 * of it, how many bytes, a checksum) and 3,840 bytes of data. The header is programmed after the data:
 * a cut leaves a sector that is not valid, never half of one. The newest valid sector of each piece
 * wins at start-up; older ones are stale and are erased only when their place is needed again (rotating
 * through all free sectors: the wear spreads over the whole store). An object is a blob (SVC_BLOBS) or a
 * slot (SVC_SLOTS, one sector: a save is replaced whole or not at all). Erasing an object adds one to
 * its epoch, kept in two superblock sectors that take turns; sectors of an older epoch are dead.
 *
 * What a write promises (services.h): each sector lands whole or not at all, and pieces reach flash in
 * the order they were written (one sector is kept in RAM until another is touched or svc_blob_sync):
 * a header written last is the commit point. A write that spans two sectors is not all-or-nothing.
 *
 * Regions (a third kind of object, for a world's changes to its generated terrain): the key is (world slot
 * 0..SVC_SLOTS-1, rx, rz), a region is 32 x 32 columns, its content is a sorted list of rc_change_t
 * (core/rdelta.h: about 3-4 bytes a change). fs_region_write replaces the whole list of a region: it
 * takes as many sectors as it needs (a chain: each names the next, all with one version number), and the new version counts only when
 * the last part (the one that says so) is programmed; until then the old version is whole and is what a read (or a start-up after a
 * power cut) finds. The old version's sectors are freed after. Sectors rotate through the same free pool
 * as the other objects (wear spreads over the whole store). The index (key -> its sectors) is built from
 * the headers at start-up (a scan of the headers: no log to replay) and costs fs_region_ram() bytes of RAM.
 * fs_regions_erase drops a world's regions at once: one more epoch in the superblock (a field added after
 * the old superblock's bytes; an image from before regions reads as epoch 0). Old images read the same;
 * region sectors are ignored by an older reader (it sees them as stale).
 * (core/rdelta.c is #included by flashstore.c: no extra file to link.)
 * Do not write a region between svc_save_open and svc_save_close (they share one RAM sector).
 */
#ifndef FLASHSTORE_H
#define FLASHSTORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "services.h"

#define FS_SECTOR  4096u
#define FS_PAGE    256u
#define FS_DATA    (FS_SECTOR - FS_PAGE)
#define FS_NOBJ    (SVC_BLOBS + SVC_SLOTS)
#define FS_MAXIDX  72                              /* sectors of one blob: 276 KB (the game's biggest is ~256 KB) */
#define FS_REGKEYS 384                             /* regions a store may index (RAM: fs_region_ram) */
#define FS_MAXSEC  1024                            /* sectors a store may have (4 MB) */

/* Provided by the host. Sector numbers are the store's own, 0 .. fs_hw_sectors() - 1. */
uint32_t       fs_hw_sectors(void);
const uint8_t *fs_hw_sector(uint32_t s);           /* the sector's bytes as they are now (memory-mapped) */
void           fs_hw_erase(uint32_t s);            /* all 0xFF */
void           fs_hw_program(uint32_t s, uint32_t off, const uint8_t *src, uint32_t len);   /* off, len: multiples of FS_PAGE; src in RAM */

/* Read the store again from flash (done by the first svc_* call; a test calls it to "power on"). */
void   fs_init(void);
/* Bytes of RAM the store keeps (all of it, regions' index included). */
size_t fs_ram(void);
size_t fs_region_ram(void);                        /* the region index alone */
uint32_t fs_free_sectors(void);                    /* sectors a write may take: blank + stale (erased on use, ~45 ms each) */

/* Regions. rx, rz: -32768..32767. changes: sorted rc_change_t (rdelta.h), n of them (0: a region with none). */
#define FS_REGION_NONE (-1)                        /* fs_region_read: not stored */
#define FS_REGION_FULL (-2)                        /* ... cap is smaller than the region's changes */
#define FS_REGION_BAD  (-3)                        /* ... the bytes do not decode (cannot happen with a good checksum) */
typedef struct { int16_t rx, rz; } fs_region_t;
int  fs_region_read(int world, int rx, int rz, void *out, int cap);                 /* the count, or a FS_REGION_* */
bool fs_region_write(int world, int rx, int rz, const void *changes, int n);        /* false: no room (flash or index full) or unsorted; the old version stays */
/* The same a few changes at a time, so a region of any size needs no RAM for its list: the size is the free flash
 * (a rewrite needs the room for the new version beside the old). One reader and one writer at a time; a reader
 * is valid until the writer commits. put takes sorted changes, each key after the last put; a failed put gives the write up. */
bool fs_region_open(int world, int rx, int rz);                                     /* false: none stored */
int  fs_region_next(void *out, int cap);                                            /* how many (0: the end), or FS_REGION_BAD */
bool fs_region_begin(int world, int rx, int rz);
bool fs_region_put(const void *changes, int n);
bool fs_region_commit(void);
void fs_region_abort(void);
int  fs_region_list(int world, fs_region_t *out, int cap);                          /* how many regions the world has; the first cap go to out */
/* Parts: a region is also a set of parts, each one sector for the columns lo..hi-1 (xz of rdelta.h, one column = 32 x 32 grid cell
 * index z * 32 + x). A part written later takes its columns from the older pieces (an old whole-list chain counts as one piece of all
 * 1024 columns), so a save of a few changes writes one sector, not the region. fs_region_span says which piece holds column xz (lo, hi:
 * its columns now; bytes: its size, 0 for a gap with no piece). fs_part_begin/put/commit write one: put takes one whole column (all its
 * changes, sorted, at most 128) per call: 1 taken, 0 does not fit (nothing taken: commit with hi = this column), -1 error (aborted).
 * commit(hi): the part answers for lo..hi-1; hi must be above its last column, and it must not cut an older piece in two (lo inside
 * it and hi inside it): then false (aborted). fs_region_open_at reads from column xz on. fs_region_write/commit still replace all. */
bool fs_region_span(int world, int rx, int rz, int xz, int *lo, int *hi, int *bytes);
bool fs_region_open_at(int world, int rx, int rz, int xz);
bool fs_part_begin(int world, int rx, int rz, int lo);
int  fs_part_put(const void *changes, int n);
bool fs_part_commit(int hi);
void fs_regions_erase(int world);                                                   /* all of a world's regions */
/* The pool of erased sectors. A save takes up to 5 sectors and each used to wait for an erase (a stale sector must be erased before
 * it is written: ~40 ms on the board, a 233 ms frame for 5). The host calls svc_flash_tick once a frame (after the frame is out),
 * with the microseconds it can spare: the store keeps FS_POOL sectors erased ahead, one sector in slices. fs_hw_erase_step runs
 * one slice of the sector's erase (the first call for a sector starts it, the next ones go on with it) and returns true when the
 * sector is wholly erased; a host that cannot slice erases at once. The store never calls fs_hw_erase while a sector is in progress
 * (it finishes it first); programs of other sectors may come in between. A power cut in the middle leaves a half-erased stale sector. */
#define FS_POOL 6
bool fs_hw_erase_step(uint32_t s, uint32_t budget_us);
int  fs_prepare(int want, uint32_t budget_us);     /* one slice of work; the sectors in the pool after it */
int  svc_flash_ready(void);                         /* include/services.h: the erased sectors a write takes now */
void svc_flash_tick(uint32_t budget_us);           /* fs_prepare(FS_POOL, ...); a host without the store has a no-op (runner.c) */
/* The paged program queue: with fs_async(true) a sector write (data pages, then the header page that commits it) is staged in RAM and
 * returns at once; svc_flash_tick programs at most FS_TICK_PAGES (2) pages a call, so no frame holds more than ~1 ms of flash work. One
 * sector is staged at a time: the next write, an erase or a superblock write finishes it first (a stall of the pages left), so a caller
 * that must not stall asks svc_flash_busy first. svc_flash_ready is 0 while a sector is staged. A power cut loses what is not yet
 * programmed, as one before the commit always did. fs_async(false) finishes the staged sector. Hosts without it: no-ops (runner.c). */
void fs_async(bool on);
bool svc_flash_busy(void);                         /* include/services.h */
void svc_flash_drain(void);
/* Numbers for a benchmark or a test. */
typedef struct { uint32_t sectors, live, stale, blank, writes, erases, clean, inline_erases, bg_erases, stall_pages; } fs_stats_t;   /* erases: all; inline_erases: ones a write waited for (the pool was empty); bg_erases: ones fs_prepare did; clean: pool now; stall_pages: pages a call programmed itself (a write, an erase or a superblock write that found a sector staged, a drain), not the tick */
fs_stats_t fs_stats(void);

#endif /* FLASHSTORE_H */
