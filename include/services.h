/*
 * services.h - what a host offers a game besides the screen, the buttons and
 * the speaker. All optional: a host without the feature returns 0 / false and
 * the game must still work (no saves, no daily seed).
 *
 * Storage is file-like so it maps onto littlefs on the board's free flash:
 * a slot is replaced only when svc_save_close() succeeds (power-loss safe).
 *
 * Blobs are for data that grows or changes in small pieces (the photo album):
 * random-access files, written in place. A game orders its writes so that a
 * header written last is the commit point; a half-done write is then ignored,
 * not trusted. On littlefs everything written before svc_blob_sync() lands
 * together or not at all.
 */
#ifndef SERVICES_H
#define SERVICES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define SVC_SLOTS 4
#define SVC_BLOBS (6 * SVC_SLOTS)                  /* up to six per slot, numbered by the game */

/* Days since 2000-01-01 from the host clock; 0 = no clock. */
uint32_t svc_today(void);
/* The host's time zone name ("Europe/Madrid"), "" = unknown. */
const char *svc_zone(void);
int svc_calm(void);                        /* 1: the player asked their system for less motion */
int svc_pad_ps(void);                      /* 1: a PlayStation pad is plugged in (its buttons carry other names) */
uint32_t svc_born(void);                   /* the day a clockless board was set up (days since 2000-01-01), 0 = unknown */
/* Minutes since 2000-01-01 00:00, local time; 0 = no clock. */
uint32_t svc_minutes(void);

/* Instructions (counted at the board's cost for update code: 4.4 cycles each) the last game_update took; 0 = the host does not
 * measure. Read in game_plan, so a frame's own update is known (the frame governor's budget). */
uint32_t svc_update_insns(void);
/* The same count for the game_update that is running now, up to this call (0 = the host does not measure). A long job that shares the update
 * (a photo's recording) stops slicing its work when this passes its room, so a slice that was dearer than guessed costs one slice, not a frame. */
uint32_t svc_update_so_far(void);
/* Instructions the last frame's drawing took (game_plan to the last strip, at the model's 1.5 cycles each, both cores' work added; the job's columns not in it);
 * 0 = the host does not measure. The frame governor learns from it how far its model is off for the view being drawn. */
uint32_t svc_draw_insns(void);
/* Both cores' time last frame waiting for a free strip buffer (the screen's link is the slower part: a core that waits is not drawing; sound work done in the wait
 * is left out), as update instructions at 4.4 cycles each; 0 = the host does not measure. The frame governor takes it off the budget with the plan's time. */
uint32_t svc_spi_wait_insns(void);

bool   svc_save_open(int slot);                    /* start replacing a slot */
bool   svc_save_write(const void *p, size_t n);
bool   svc_save_close(void);                       /* commit */
size_t svc_load_open(int slot);                    /* bytes stored, 0 = empty */
bool   svc_load_read(void *p, size_t n);
void   svc_erase(int slot);

size_t svc_blob_size(int blob);                    /* bytes stored, 0 = empty */
bool   svc_blob_read(int blob, size_t off, void *p, size_t n);        /* false if it runs past the end */
bool   svc_blob_write(int blob, size_t off, const void *p, size_t n); /* off <= size: overwrites or appends */
bool   svc_blob_sync(int blob);
void   svc_blob_erase(int blob);

/* How many erased sectors a write may take now without erasing one itself (a sector erase is ~40 ms on the board: a frame that
 * waits for it is a dropped frame). A host that never makes a write wait returns a large number. A write that can wait
 * (a periodic record, a setting, an autosave) asks first and goes on when it is >= what it needs, up to its own limit; one that
 * cannot (power-off, a save the player asked for) does not ask. The count grows by the store's own work, once a frame. */
int    svc_flash_ready(void);
/* A host that stages a sector write and programs it a few pages a frame (svc_flash_tick): busy while one is staged. A save step asks first
 * and comes back next frame instead of stalling the frame for the pages left; svc_flash_drain finishes it now (a quit). Others: false, no-op. */
bool   svc_flash_busy(void);
void   svc_flash_drain(void);

/* Regions: a world's changes to its generated terrain, one list per 32 x 32 columns (x >> 5, z >> 5). A list is
 * sorted by (xz, y) with xz = (z & 31) * 32 + (x & 31), at most one change a cell; block is the caller's byte.
 * A write replaces the region's list whole (a cut leaves the old list or the new one, never a mix); a world's
 * regions are dropped with svc_region_erase (a deleted world). Not between svc_save_open and svc_save_close. */
typedef struct { uint16_t xz; uint8_t y, block; } svc_change_t;
#define SVC_REGION_NONE (-1)                       /* svc_region_read: nothing stored */
#define SVC_REGION_FULL (-2)                       /* ... cap is smaller than the region's changes */
int    svc_region_read(int world, int rx, int rz, svc_change_t *out, int cap);   /* the count, or SVC_REGION_* */
bool   svc_region_write(int world, int rx, int rz, const svc_change_t *c, int n); /* false: no room (the old list stays) */
int    svc_region_list(int world, int16_t *rxz, int cap);                         /* regions stored; the first cap go to rxz as rx, rz pairs */
void   svc_region_erase(int world);
/* The same a few changes at a time (a region of any size, no RAM for its list; the limit is the free store, a rewrite needs the
 * room for the new list beside the old). One reader and one writer at a time, a reader is valid until the writer commits.
 * put takes sorted changes, each key after the last one put; a put that fails gives the write up (the old list stays). */
bool   svc_region_open(int world, int rx, int rz);                                 /* false: nothing stored */
int    svc_region_next(svc_change_t *out, int cap);                                /* how many (0: the end), < 0 bad */
bool   svc_region_begin(int world, int rx, int rz);
bool   svc_region_put(const svc_change_t *c, int n);
bool   svc_region_commit(void);
void   svc_region_abort(void);
/* Parts: a save of a few changes writes one flash sector, not the region. A region is a set of pieces, each answering for the columns
 * lo..hi-1 (xz as above); an older whole list is one piece of all 1024. span: the piece that holds column xz (its columns, its stored
 * size in bytes; 0 bytes: no piece there, a gap). part_begin starts a part at column lo; part_put takes the changes of ONE whole
 * column per call (sorted, same xz, up to 128): 1 taken, 0 it does not fit (nothing taken: end the part below this column), -1 error
 * (given up, the region stays). part_commit(hi): the part answers for lo..hi-1, hi above its last column; false: given up (a part may
 * not cut an older piece in two). A cut leaves the region as it was or with the part, never a mix. A host that keeps a region whole
 * reports one piece [0,1024) and takes the one part lo = 0, hi = 1024. open_at: like open, but may skip pieces below column xz
 * (the caller drops the changes below xz it is given). */
bool   svc_region_span(int world, int rx, int rz, int xz, int *lo, int *hi, int *bytes);
bool   svc_region_open_at(int world, int rx, int rz, int xz);
bool   svc_region_part_begin(int world, int rx, int rz, int lo);
int    svc_region_part_put(const svc_change_t *c, int n);
bool   svc_region_part_commit(int hi);

#endif /* SERVICES_H */
