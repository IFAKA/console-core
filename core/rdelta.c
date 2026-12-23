/* rdelta.c - the region delta codec. See rdelta.h. */
#include "rdelta.h"

static int key(const rc_change_t *c) { return c->xz << 8 | c->y; }

void rd_enc_init(rd_enc_t *e, uint8_t *out, int cap) { e->out = out; e->cap = cap; e->o = 0; e->prev = 0; e->last = -1; }

int rd_enc_add(rd_enc_t *e, const rc_change_t *c, int n)
{
    for (int i = 0; i < n; i++) {
        if (c[i].y >= 128 || c[i].xz >= RD_MAXXZ || key(&c[i]) <= (i ? key(&c[i - 1]) : e->last)) return -1;
    }
    uint8_t *out = e->out;
    int cap = e->cap, o = e->o, i = 0, prev = e->prev;
    while (i < n) {
        int x = c[i].xz, d = x - prev, hl = (d < 128 ? 1 : 2) + 1;
        if (o + hl + 3 > cap) break;                                  /* a record needs its head and one run item */
        int hp = o;
        o += hl;
        int cnt = 0;
        while (i < n && c[i].xz == x && cnt < 256) {
            int r = 1;                                                /* the run of the same block up */
            while (i + r < n && c[i + r].xz == x && c[i + r].y == c[i].y + r && c[i + r].block == c[i].block && r < 128) r++;
            int need = r > 1 ? 3 : 2;
            if (o + need > cap) break;
            if (r > 1) { out[o++] = (uint8_t)(c[i].y | 0x80); out[o++] = c[i].block; out[o++] = (uint8_t)(r - 1); }
            else { out[o++] = c[i].y; out[o++] = c[i].block; }
            i += r; cnt++;
        }
        if (d < 128) out[hp] = (uint8_t)d; else { out[hp] = (uint8_t)(0x80 | d >> 8); out[hp + 1] = (uint8_t)d; }
        out[hp + hl - 1] = (uint8_t)(cnt - 1);
        prev = x;
        if (o + 6 > cap && i < n) break;
    }
    e->o = o; e->prev = prev;
    if (i) e->last = key(&c[i - 1]);
    return i;
}

int rd_encode(const rc_change_t *c, int n, uint8_t *out, int cap, int *used)
{
    rd_enc_t e;
    rd_enc_init(&e, out, cap);
    int k = rd_enc_add(&e, c, n);
    *used = e.o;
    return k;
}

void rd_dec_init(rd_dec_t *d, const uint8_t *in, int len) { *d = (rd_dec_t){in, len, 0, 0, 0, 0, 0, 0, 0}; }

int rd_dec_next(rd_dec_t *d, rc_change_t *out, int cap)
{
    const uint8_t *in = d->in;
    int n = 0;
    while (n < cap) {
        if (d->run) { out[n++] = (rc_change_t){(uint16_t)d->x, (uint8_t)d->y++, (uint8_t)d->b}; d->run--; continue; }
        if (d->cnt) {
            if (d->p + 2 > d->len) return -1;
            int y = in[d->p++], b = in[d->p++], r = 1;
            if (y & 0x80) { if (d->p >= d->len) return -1; y &= 0x7F; r = in[d->p++] + 1; }
            if (y + r > 128) return -1;
            d->cnt--; d->y = y; d->b = b; d->run = r;
            continue;
        }
        if (d->p >= d->len) break;
        int dl = in[d->p++];
        if (dl & 0x80) { if (d->p >= d->len) return -1; dl = (dl & 0x7F) << 8 | in[d->p++]; }
        if (d->p >= d->len) return -1;
        d->x = d->prev + dl; d->cnt = in[d->p++] + 1;
        if (d->x >= RD_MAXXZ) return -1;
        d->prev = d->x;
    }
    return n;
}

int rd_decode(const uint8_t *in, int len, rc_change_t *out, int cap)
{
    int p = 0, n = 0, prev = 0;
    while (p < len) {
        int d = in[p++];
        if (d & 0x80) { if (p >= len) return -1; d = (d & 0x7F) << 8 | in[p++]; }
        if (p >= len) return -1;
        int x = prev + d, cnt = in[p++] + 1;
        if (x >= RD_MAXXZ) return -1;
        while (cnt--) {
            if (p + 2 > len) return -1;
            int y = in[p++], b = in[p++], r = 1;
            if (y & 0x80) { if (p >= len) return -1; y &= 0x7F; r = in[p++] + 1; }
            if (y + r > 128) return -1;
            if (n + r > cap) return -2;
            for (int k = 0; k < r; k++) out[n++] = (rc_change_t){(uint16_t)x, (uint8_t)(y + k), (uint8_t)b};
        }
        prev = x;
    }
    return n;
}

int rd_merge(const rc_change_t *a, int na, const rc_change_t *b, int nb, rc_change_t *out, int cap)
{
    int i = 0, j = 0, n = 0;
    while (i < na || j < nb) {
        const rc_change_t *t;
        if (j >= nb || (i < na && key(&a[i]) < key(&b[j]))) t = &a[i++];
        else { if (i < na && key(&a[i]) == key(&b[j])) i++; t = &b[j++]; }
        if (n >= cap) return -2;
        out[n++] = *t;
    }
    return n;
}
