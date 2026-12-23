/* usbhost/tusb_config.h - TinyUSB for the board's USB host (pico/usb_host.c): HID boot mouse and keyboard, through a hub. */
#ifndef TUSB_CONFIG_H
#define TUSB_CONFIG_H

#define CFG_TUSB_DEBUG              0
#define CFG_TUSB_MEM_ALIGN          __attribute__((aligned(4)))

#if defined(USB_HOST_PIO)
/* the host is Pico-PIO-USB on port 1 (pins.h PIN_USB_DP); the Pico's own port is left free (BOOTSEL flashing, power) */
#define CFG_TUSB_RHPORT0_MODE       OPT_MODE_NONE
#define CFG_TUSB_RHPORT1_MODE       OPT_MODE_HOST
#define CFG_TUH_RPI_PIO_USB         1
#define BOARD_TUH_RHPORT            1
#else
/* the Pico's own port is the host (an OTG cable): no serial console over it */
#define CFG_TUSB_RHPORT0_MODE       OPT_MODE_HOST
#define BOARD_TUH_RHPORT            0
#endif

#define CFG_TUH_ENABLED             1
#define CFG_TUH_HUB                 1                 /* a powered hub with the mouse, the keyboard and a DAC on it */
#define CFG_TUH_HID                 4                 /* keyboards and gaming mice often show two or three HID interfaces */
#define CFG_TUH_DEVICE_MAX          (CFG_TUH_HUB ? 4 : 1)
#define CFG_TUH_ENUMERATION_BUFSIZE 256
#define CFG_TUH_HID_EPIN_BUFSIZE    64

#endif
