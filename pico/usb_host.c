/*
 * usb_host.c - the board's USB host for a mouse and a keyboard (TinyUSB host, HID in boot protocol), build option USB_HOST.
 *
 * Boot protocol keeps the reports fixed (3 or 4 byte mouse, 8 byte keyboard), so no report descriptor is parsed. The report
 * callbacks run inside usb_host_task() (TinyUSB without an OS), which hal_pico.c calls from core 0 only, in the same loops that
 * top up the sound (between strips, and while waiting for the next frame); so the callbacks and hid_take (read_input) share one
 * context and need no lock. Latency from a report to the game: the report is parsed in the next usb_host_task() after the USB IRQ
 * queued it (at most the longest gap between two strips), and read_input hands it to the next game_update.
 * USB_HOST_NATIVE: the Pico's port is the host; USB_HOST_PIO: Pico-PIO-USB on pins.h PIN_USB_DP, the port stays a device.
 */
#include "pico/stdlib.h"
#include "tusb.h"
#include "hid_boot.h"
#include "pins.h"
#ifdef USB_HOST_PIO
#include "pio_usb.h"
#endif

static hid_state_t hs;

hid_state_t *usb_host_state(void) { return &hs; }

void usb_host_init(void)
{
#ifdef USB_HOST_PIO
    pio_usb_configuration_t pio_cfg = PIO_USB_DEFAULT_CONFIG;
    pio_cfg.pin_dp = PIN_USB_DP;
    tuh_configure(BOARD_TUH_RHPORT, TUH_CFGID_RPI_PIO_USB_CONFIGURATION, &pio_cfg);
#endif
    tuh_init(BOARD_TUH_RHPORT);
}

void usb_host_task(void) { tuh_task(); }

void tuh_hid_mount_cb(uint8_t dev, uint8_t inst, uint8_t const *desc, uint16_t len)
{
    (void)desc; (void)len;
    uint8_t p = tuh_hid_interface_protocol(dev, inst);
    if (p == HID_ITF_PROTOCOL_KEYBOARD || p == HID_ITF_PROTOCOL_MOUSE) {
        tuh_hid_set_protocol(dev, inst, HID_PROTOCOL_BOOT);      /* a gaming mouse starts in report mode; boot mode is the fixed 3-4 byte report */
        tuh_hid_receive_report(dev, inst);
    }
}

void tuh_hid_umount_cb(uint8_t dev, uint8_t inst)
{
    uint8_t p = tuh_hid_interface_protocol(dev, inst);
    if (p == HID_ITF_PROTOCOL_KEYBOARD) for (unsigned i = 0; i < sizeof hs.key; i++) hs.key[i] = 0;   /* a keyboard pulled out: no key stays down */
    if (p == HID_ITF_PROTOCOL_MOUSE) hs.buttons = 0;
}

void tuh_hid_report_received_cb(uint8_t dev, uint8_t inst, uint8_t const *report, uint16_t len)
{
    uint8_t p = tuh_hid_interface_protocol(dev, inst);
    if (p == HID_ITF_PROTOCOL_KEYBOARD) hid_kbd_report(&hs, report, len);
    else if (p == HID_ITF_PROTOCOL_MOUSE) hid_mouse_report(&hs, report, len);
    tuh_hid_receive_report(dev, inst);
}
