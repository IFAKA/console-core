/*
 * usblink.h - what a board built with -DLINK=ON (pico/hal_pico.c) and the Mac window (build/pico-play --serial,
 * hal/picoplay_view.c) say to each other over the USB serial port. Both ends are little-endian.
 *
 * Mac to board, one a frame:  UL_IN0 UL_IN1, then one input_t.
 * Board to Mac: packets that start with UL_MAGIC (3 bytes) and a type byte.
 *   UL_PART  rect_t, then the rect's w x h RGB565 pixels packed (below). No length: the count is w x h.
 *   UL_AUDIO uint16 n, then n mono int16 samples (AUDIO_HZ): what the board's sound made since the last one; the window plays them.
 *   UL_END   ul_end_t. The frame is complete; the board now waits for the next input.
 * Packing: pieces already sent in this rect are copied, not sent again. A control byte c:
 *   c < 128   c + 1 pixels follow as they are.
 *   c >= 128  a copy of len pixels from off pixels back (off may be less than len: a run). len = (c - 128) + 2; when c is 255,
 *             bytes follow that add to len, up to and including the first one under 255. Then off, 16 bits.
 */
#ifndef USBLINK_H
#define USBLINK_H

#include <stddef.h>
#include <stdint.h>

#define UL_MAGIC "\xA5L2"
enum { UL_PART = 1, UL_END = 2, UL_AUDIO = 3, UL_IN0 = 0x5A, UL_IN1 = 0x49, UL_CHUNK = 256 };

typedef struct { uint32_t frame, update_us, draw_us, frame_us, wants_text, link_us; } ul_end_t;   /* link_us: both cores' time on the link */

typedef void (*ul_put_t)(const char *p, int n);

#define UL_HASH_BITS 10
#define UL_HASH (1 << UL_HASH_BITS)         /* entries of the encoder's table (the caller's, one a core) */

static inline void ul_room(char *out, int *len, int need, ul_put_t put)
{
    if (*len + need > UL_CHUNK) { put(out, *len); *len = 0; }
}

/* Pack n pixels of rows w wide and hand them to put in chunks of at most UL_CHUNK bytes. tab: UL_HASH entries, any content. */
static inline void ul_encode(const uint16_t *px, size_t n, size_t w, uint16_t *tab, ul_put_t put)
{
    char out[UL_CHUNK];
    int len = 0;
    size_t lit = 0;                                          /* the first pixel not yet sent */
    for (size_t k = 0; k < UL_HASH; k++) tab[k] = 0;
    for (size_t i = 0; i <= n;) {
        size_t best = 0, off = 0;
        if (i < n) {                                         /* three places to copy from: the pixel before, the row above, the last same pair */
            size_t from[3] = {i >= 1 ? 1 : 0, i >= w ? w : 0, 0};
            if (i + 1 < n) {
                uint32_t h = ((px[i] | (uint32_t)px[i + 1] << 16) * 2654435761u) >> (32 - UL_HASH_BITS);
                if (tab[h]) from[2] = i - (size_t)(tab[h] - 1);
                if (i < 0xFFFF) tab[h] = (uint16_t)(i + 1);
            }
            for (int k = 0; k < 3; k++) {
                size_t o = from[k], l = 0;
                if (!o || o > 0xFFFF) continue;
                while (i + l < n && px[i + l - o] == px[i + l]) l++;
                if (l > best) { best = l; off = o; }
            }
        }
        if (best < 2 && i < n) { i++; continue; }
        while (lit < i) {                                    /* what had no copy goes as it is */
            size_t c = i - lit > 100 ? 100 : i - lit;
            ul_room(out, &len, 1 + 2 * (int)c, put);
            out[len++] = (char)(c - 1);
            for (size_t k = 0; k < c; k++) { out[len++] = (char)(px[lit + k] & 255); out[len++] = (char)(px[lit + k] >> 8); }
            lit += c;
        }
        if (i == n) break;
        size_t x = best - 2;
        ul_room(out, &len, 1, put);
        out[len++] = (char)(128 + (x < 127 ? x : 127));
        if (x >= 127) {
            for (x -= 127;; x -= 255) {
                ul_room(out, &len, 1, put);
                out[len++] = (char)(x < 255 ? x : 255);
                if (x < 255) break;
            }
        }
        ul_room(out, &len, 2, put);
        out[len++] = (char)(off & 255); out[len++] = (char)(off >> 8);
        i += best; lit = i;
    }
    if (len) put(out, len);
}

/* Read a packed stretch of n pixels through get (returns 0 when the link is gone). Returns 0 on that or a bad count or offset. */
static inline int ul_decode(uint16_t *px, size_t n, int (*get)(void *p, size_t len))
{
    for (size_t i = 0; i < n;) {
        uint8_t c, b[2];
        if (!get(&c, 1)) return 0;
        if (c < 128) {
            size_t cnt = (size_t)c + 1;
            if (cnt > n - i || !get(px + i, cnt * 2)) return 0;
            i += cnt;
            continue;
        }
        size_t cnt = (size_t)(c - 128) + 2;
        if (c == 255) do { if (!get(b, 1)) return 0; cnt += b[0]; } while (b[0] == 255 && cnt <= n);
        if (!get(b, 2)) return 0;
        size_t off = (size_t)(b[0] | b[1] << 8);
        if (!off || off > i || cnt > n - i) return 0;
        for (; cnt; cnt--, i++) px[i] = px[i - off];
    }
    return 1;
}

#endif
