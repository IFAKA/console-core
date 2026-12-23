/*
 * rdelta.h - the delta codec for flashstore's region sectors: the changes one region (32 x 32 columns)
 * made to the generated world, as a small byte stream. A change is (xz, y, block): xz = z * 32 + x
 * inside the region (0..1023), y 0..127, block any byte (the caller says what 0 means). A list is sorted
 * by (xz, y), each pair once.
 *
 * Stream (a part starts fresh, so a sector decodes on its own): column records
 *     delta xz from the last record of this part (0 at the start): 1 byte, or 2 bytes 0x80 | d >> 8, d & 255
 *     count - 1 (1 byte), then `count` items, each
 *         y, block                     one block
 *         y | 0x80, block, n - 1       n blocks up in a row (y .. y + n - 1) of the same block
 * A column of more than 256 items, or one that does not end in a sector, goes on in the next record
 * (delta 0). Cost: one block alone in its column 4 bytes, a wall column of any height 5, a column of
 * scattered blocks 2 bytes each + 3 for the column.
 */
#ifndef RDELTA_H
#define RDELTA_H

#include <stdint.h>

typedef struct { uint16_t xz; uint8_t y, block; } rc_change_t;

#define RD_MAXXZ 1024

/* Encodes changes c[0..n) from the start into out[0..cap) as many as fit (it stops at an item, so
 * every record is whole). Returns how many it took (0 only if cap is under 6), or -1 if the list is not
 * sorted / has a repeat / has y >= 128 / xz >= 1024. *used = bytes written. */
int rd_encode(const rc_change_t *c, int n, uint8_t *out, int cap, int *used);

/* The same in pieces (a region of any size is written and read a few changes at a time): an encoder fills one
 * part buffer; rd_enc_add appends as many of the sorted changes c[0..n) as fit and returns how many (0: the buffer
 * is full; -1: not sorted after what was added before, or a bad value). Changes may come in any chunks: a column
 * that goes on in the next chunk costs one more record head (2 bytes). A decoder gives the changes of one part
 * cap at a time: rd_dec_next returns how many (0: the part is done), or -1 if the bytes are not a stream. */
typedef struct { uint8_t *out; int cap, o, prev, last; } rd_enc_t;
void rd_enc_init(rd_enc_t *e, uint8_t *out, int cap);
int  rd_enc_add(rd_enc_t *e, const rc_change_t *c, int n);
typedef struct { const uint8_t *in; int len, p, prev, x, cnt, y, b, run; } rd_dec_t;
void rd_dec_init(rd_dec_t *d, const uint8_t *in, int len);
int  rd_dec_next(rd_dec_t *d, rc_change_t *out, int cap);

/* Decodes a part into out[0..cap). Returns how many changes, -1 if the bytes are not a stream, -2 if cap is too small. */
int rd_decode(const uint8_t *in, int len, rc_change_t *out, int cap);

/* Merges two sorted lists: the newer wins where both change the same (xz, y). Returns the count, -2 if cap is too small. */
int rd_merge(const rc_change_t *old, int no, const rc_change_t *nw, int nn, rc_change_t *out, int cap);

#endif
