/*
 * pins.h - the handheld's wiring. Change a number here, never in the code.
 * Buttons connect a GPIO to GND (the chip's own pull-ups are used; never pull a pin down, see RP2350-E9).
 */
#ifndef PINS_H
#define PINS_H

/* The screen: 8-bit 8080 bus, eight contiguous data pins and a write strobe, driven by a PIO state machine. CS is wired
 * low and RD high, so there are no pins for them. */
#define PIN_LCD_D0    0           /* D0..D7 = GPIO0..7 = the module's DB10..DB17 */
#define PIN_LCD_WR    8
#define PIN_LCD_DC    9           /* the module's RS: low = command, high = data */
#define PIN_LCD_BL    10          /* the backlight sink's gate: high = on */
#define PIN_LCD_RST   11

/* The 4-wire SPI module of a breadboard build (-DSCREEN=spi): these GPIOs; VCC and LED to 3V3, GND to GND. */
#define PIN_SPI_LCD_SCK   18
#define PIN_SPI_LCD_MOSI  19          /* the module's SDI / MOSI */
#define PIN_SPI_LCD_CS    17
#define PIN_SPI_LCD_DC    20          /* the module's DC / RS */
#define PIN_SPI_LCD_RST   21
#define LCD_SPI           spi0

/* Sound: PWM on this pin (slice 3, channel A) into the PAM8302A amplifier. */
#define PIN_AUDIO     22

/* Stereo sound (build option AUDIO_OUT, pico/board.cmake; the default is the mono pin above).
 *   pwm2: two PWM channels of ONE slice (one DMA write sets both: left = channel A on an even pin, right = channel B on the pin after it),
 *         each into its own amplifier input. Handheld Pico 2: GPIO22 / GPIO23 (slice 3; 23 is the unused expander interrupt).
 *         Pico 2 W (BOARD_W): GPIO23 belongs to the radio, so GPIO20 / GPIO21 (slice 2; the L / R buttons, which the W build does not read).
 *   i2s:  a PCM5102A DAC on a PIO state machine (i2s_out.pio): DATA, then BCK and LRCK on the next two pins. The module's SCK pin to GND. */
#ifdef BOARD_W
#define PIN_AUDIO_L   20
#define PIN_AUDIO_R   21
#define PIN_I2S_DATA  12
#define PIN_I2S_BCK   13          /* LRCK = 14 */
#else
#define PIN_AUDIO_L   PIN_AUDIO
#define PIN_AUDIO_R   23
#define PIN_I2S_DATA  12
#define PIN_I2S_BCK   13
#endif

/* USB host (build option USB_HOST, pico/board.cmake). native: the Pico's own USB port, no pins (an OTG cable). pio: Pico-PIO-USB on two
 * consecutive pins, D+ then D- (the same pair as the co-op cable, which SHOOTER does not use); the Pico's port stays free. Either way the SDK
 * turns the USB serial console off (TinyUSB host is linked). */
#define PIN_USB_DP    26          /* D- = 27 */

/* I2C0: the thumbsticks' ADS1115 (0x48) and the TCA9554 (0x20) that reads seven buttons. */
#define PIN_SDA       24
#define PIN_SCL       25
#define PIN_EXP_INT   23          /* the TCA9554's open-drain interrupt (not used: the buttons are read every frame) */
#define I2C_PORT      i2c0
#define ADS1115_ADDR  0x48
#define EXP_ADDR      0x20
#define DS3231_ADDR   0x68

/* The co-op cable (KYAN, pico/coop_pio.c): a PIO UART on the free pins SPARE26 / SPARE27 (28 is left as a ground-side spare). The board has no connector on them yet. */
#define PIN_COOP_TX   26
#define PIN_COOP_RX   27

/* Battery: VSW through 100k / 100k (half of it), ADC channel 3. */
#define PIN_VBAT      29

/* Buttons on GPIOs (to GND). */
#define PIN_UP        12
#define PIN_DOWN      13
#define PIN_LEFT      14
#define PIN_RIGHT     15
#define PIN_A         16
#define PIN_B         17
#define PIN_X         18
#define PIN_Y         19
#define PIN_L         20          /* L1 */
#define PIN_R         21          /* R1 */

/* Buttons on the TCA9554 (its input port, which a plain read returns; 100k pull-ups inside): bit n of the byte read (P0..P6); 0 = pressed. LT / RT are the second shoulder pair (L2 / R2)
 * behind L / R; L3 / R3 are the sticks' own push switches; HOME is the centre button. */
#define EXP_START     0
#define EXP_SELECT    1
#define EXP_HOME      2
#define EXP_LT        3
#define EXP_RT        4
#define EXP_L3        5
#define EXP_R3        6

/* ADS1115 inputs of the sticks: A0 left X, A1 left Y, A2 right X, A3 right Y. Push up must read +y: which pot of an
 * RKJXV is X and which way it counts is not in the catalog; flip it here after the first power-up. */
#define STICK_FLIP_LX 0
#define STICK_FLIP_LY 0
#define STICK_FLIP_RX 0
#define STICK_FLIP_RY 0

#endif /* PINS_H */
