/* hid_boot.c - see hid_boot.h. */
#include <string.h>
#include "hid_boot.h"

void hid_mouse_report(hid_state_t *h, const uint8_t *r, int len)
{
    if (len < 3) return;
    h->buttons = r[0] & 0x1f;                                     /* bit 0..4: left, right, middle, back, forward = MB_* */
    h->dx += (int8_t)r[1];
    h->dy += (int8_t)r[2];
    if (len >= 4) h->wheel += (int8_t)r[3];
    h->mouse_reports++;
}

void hid_kbd_report(hid_state_t *h, const uint8_t *r, int len)
{
    if (len < 8) return;
    memset(h->key, 0, sizeof h->key);
    for (int b = 0; b < 8; b++) if (r[0] >> b & 1) { int k = KEY_LCTRL + b; h->key[k >> 3] |= (uint8_t)(1u << (k & 7)); }   /* HID 224+b */
    for (int i = 2; i < 8; i++) {
        int k = key_from_hid(r[i]);
        if (r[i] >= 4 && k >= 0) h->key[k >> 3] |= (uint8_t)(1u << (k & 7));
    }
    h->kbd_reports++;
}

static int32_t clamp_take(int32_t *acc, int32_t lo, int32_t hi)
{
    int32_t v = *acc < lo ? lo : *acc > hi ? hi : *acc;
    *acc -= v;
    return v;
}

void hid_take(hid_state_t *h, input_t *in)
{
    in->mx = (int16_t)clamp_take(&h->dx, -32768, 32767);
    in->my = (int16_t)clamp_take(&h->dy, -32768, 32767);
    in->wheel = (int8_t)clamp_take(&h->wheel, -127, 127);
    in->mbtn = h->buttons;
    memcpy(in->key, h->key, sizeof in->key);
}
