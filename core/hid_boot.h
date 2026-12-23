/*
 * hid_boot.h - USB HID boot-protocol reports (mouse and keyboard) into input_t. Portable C, no USB code: the board's
 * USB host (pico/usb_host.c) calls it from the report callback; build/hidcheck feeds it reports on the Mac.
 *
 * Nothing is lost or scaled: mouse counts add up in 32 bits; a frame takes what fits in an int16 and the rest waits
 * for the next frame. The callback and hid_take must run in one context (the board calls both from core 0).
 * The cost of a report is a few dozen instructions (hid_cost in build/hidcheck prints the count from the Arm build).
 */
#ifndef HID_BOOT_H
#define HID_BOOT_H
#include "platform.h"

typedef struct {
    int32_t  dx, dy, wheel;         /* counts not yet handed to a frame */
    uint8_t  buttons;               /* MB_* now */
    uint8_t  key[KEY_BYTES];        /* keys held now */
    uint32_t mouse_reports, kbd_reports;
} hid_state_t;

/* Boot mouse: [buttons, dx, dy] and, if the mouse sends it, [wheel]. */
void hid_mouse_report(hid_state_t *h, const uint8_t *r, int len);
/* Boot keyboard: [modifier bits, reserved, key1..key6]; key = HID usage, 1 = too many keys (ignored). */
void hid_kbd_report(hid_state_t *h, const uint8_t *r, int len);
/* Fill in->mx, my, wheel, mbtn, key from the state; takes the counts (what does not fit an int16 / int8 stays). */
void hid_take(hid_state_t *h, input_t *in);

#endif
