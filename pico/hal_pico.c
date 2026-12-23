/*
 * hal_pico.c - the Raspberry Pi Pico 2 (RP2350) host: runs include/game.h's game on the real board.
 *
 *   screen   ST7789V on an 8-bit 8080 bus (pins.h): a PIO state machine writes each byte under the WR strobe
 *            (lcd8080.pio), one DMA channel feeds it 16-bit pixels. The game draws in strips (GAME_STRIPS): no framebuffer, the
 *            panel keeps the picture. Each strip is a window of its own (a few bytes of commands), so strips
 *            may go out in any order.
 *   cores    core 0 runs the game (update, plan, audio, buttons), draws strips and feeds the DMA from its
 *            interrupt; core 1 only draws strips (game.h: GAME_CORES). The strips of a frame are shared by a
 *            split that moves one strip a frame toward whichever core finished last. 4 strip buffers: a
 *            buffer is drawn into, queued, sent, and given back.
 *   sound    22,050 Hz through PWM, paced by a DMA timer from a ring; the ring is topped up in between
 *            strips (game_audio makes any number of samples, so the sound does not depend on the frame rate).
 *            Mono on one pin by default; AUDIO_PWM2 (two PWM channels) or AUDIO_I2S (a PCM5102A) give stereo (pins.h).
 *   input    10 buttons on GPIOs, 7 more through a TCA9554 (one I2C read a frame); two thumbsticks through an
 *            ADS1115, read one axis at a time between strips. USB_HOST_NATIVE / USB_HOST_PIO: a USB mouse and keyboard
 *            (usb_host.c, core/hid_boot.c) fill input_t.mx, my, wheel, mbtn and key. BOARD_W (Pico 2 W) leaves the I2C pins to the radio.
 *   saves    the last 3 MB of flash (core/flashstore.c, svc_pico.c); a DS3231 gives the date, if there is one.
 *   bench    -DBENCH: runs the same scripted frames as the QEMU estimate and prints the real times over USB.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "pico/stdlib.h"
#include "pico/multicore.h"
#include "pico/flash.h"
#include "hardware/clocks.h"
#include "hardware/dma.h"
#include "hardware/gpio.h"
#ifdef LCD_ON_SPI
#include "hardware/spi.h"
#endif
#include "hardware/i2c.h"
#include "hardware/structs/qmi.h"
#include "pwm_q11.h"
#include "audio_ch.h"
#include "hid_boot.h"
#include "hardware/irq.h"
#include "hardware/pwm.h"
#include "hardware/pio.h"
#include "lcd8080.pio.h"
#ifdef AUDIO_I2S
#include "i2s_out.pio.h"
#endif
#include "hardware/sync.h"
#include "hardware/vreg.h"
#include "platform.h"
#include "game.h"
#include "gfx.h"
#include "strips.h"
#include "flashstore.h"
#include "pins.h"
#include "hal_pico.h"
#ifdef LK_MEASURE                                   /* games/lightkeep src/measure.h */
void measure_boot(uint32_t t_main_us);
void measure_input(input_t *in);
void measure_frame_done(uint32_t us, const uint32_t *parts, uint32_t marks);
void measure_probe(uint32_t mark_ns);
#endif
#ifdef BENCH
#include "testinput.h"
#endif
#ifdef BENCH_SAMPLE
/* Where the real chip spends its time (pico/bench.sh --sample): each core's SysTick notes the address it was at, 10,000 times a
   second, one count per 64 bytes. It sees what the QEMU model under-counts (waits on flash). All of it is in RAM, so sampling does
   not touch the flash cache. pico/samples.py turns the counts into function names. */
#include "hardware/exception.h"
#include "hardware/structs/systick.h"
#define SAMPLE_SHIFT 6
#define SAMPLE_FLASH (768u * 1024u >> SAMPLE_SHIFT)
#define SAMPLE_RAM   (520u * 1024u / 4 >> SAMPLE_SHIFT)     /* code in RAM sits at its start (the first 130 KB) */
static uint16_t hit_flash[SAMPLE_FLASH], hit_ram[SAMPLE_RAM];
static uint32_t hit_other[2], hit_full[2];                  /* per core: outside both ranges (ROM), and lost to a full counter */
static volatile bool sampling;

__attribute__((used)) static void __not_in_flash_func(sample)(const uint32_t *sp)
{
    if (!sampling) return;
    uint32_t pc = sp[6], c = sio_hw->cpuid;                 /* the stacked PC */
    uint32_t f = (pc - XIP_BASE) >> SAMPLE_SHIFT, r = (pc - SRAM_BASE) >> SAMPLE_SHIFT;
    uint16_t *h = f < SAMPLE_FLASH ? &hit_flash[f] : r < SAMPLE_RAM ? &hit_ram[r] : NULL;
    if (!h) hit_other[c]++;
    else if (*h != 0xFFFF) ++*h;
    else hit_full[c]++;
}

static void __attribute__((naked)) __not_in_flash_func(sample_tick)(void)
{
    __asm volatile("tst lr, #4\nite eq\nmrseq r0, msp\nmrsne r0, psp\nb sample");
}

static void sample_core_start(void)                         /* once on each core; the two share one vector table */
{
    exception_set_exclusive_handler(SYSTICK_EXCEPTION, sample_tick);
    systick_hw->rvr = clock_get_hz(clk_sys) / 10000 - 1;
    systick_hw->cvr = 0;
    systick_hw->csr = 7;
}

static void sample_print(void)
{
    printf("\n=== samples: 64 bytes a line, 10000 a second on each core ===\n");
    printf("!other %u %u\n!full %u %u\n", (unsigned)hit_other[0], (unsigned)hit_other[1], (unsigned)hit_full[0], (unsigned)hit_full[1]);
    for (unsigned i = 0; i < SAMPLE_FLASH; i++) if (hit_flash[i]) printf("@%x %u\n", (unsigned)(XIP_BASE + (i << SAMPLE_SHIFT)), hit_flash[i]);
    for (unsigned i = 0; i < SAMPLE_RAM; i++) if (hit_ram[i]) printf("@%x %u\n", (unsigned)(SRAM_BASE + (i << SAMPLE_SHIFT)), hit_ram[i]);
}
#endif
#if defined(LINK) || defined(LINK_KEYS) || defined(LK_MEASURE)
#include "pico/mutex.h"
#include "pico/stdio/driver.h"
#include "pico/stdio_usb.h"
#include "hardware/watchdog.h"
#include "usblink.h"
#endif
#ifdef USB_HOST
void usb_host_init(void);
void usb_host_task(void);
hid_state_t *usb_host_state(void);
#endif
__attribute__((weak)) const uint8_t game_audio_channels = 1;      /* a stereo game defines 2 (game.h) */
extern _Bool world_progressive;                   /* (world.h) a new world's window grows over frames: the eyes adjust */

/* ---------------------------------------------------------------- build knobs */

#ifndef LCD_MADCTL                  /* the orientation byte: change it if the picture is mirrored or turned */
#define LCD_MADCTL   0x60
#endif
#ifndef LCD_PIO_CLOCKS_MHZ_X10      /* the state machine's clock, in 0.1 MHz: 275 = 27.5 MHz, so a write cycle (2 clocks) is 73 ns (the panel needs 66) */
#define LCD_PIO_CLOCKS_MHZ_X10 275
#endif
#ifndef NBUF
#define NBUF         4              /* strip buffers (10 KB each) */
#endif
#define AUDIO_RING   2048           /* samples (a power of two): ~93 ms */
#define AUDIO_FILL   1024           /* kept queued while playing: ~46 ms */

#if SCREEN_W != 320 || SCREEN_H != 240
#error "the LCD setup below is for a 320 x 240 panel"
#endif

/* ---------------------------------------------------------------- the host's functions the game asks for */

int game_core(void) { return (int)get_core_num(); }

/* ---------------------------------------------------------------- audio */

#if defined(AUDIO_PWM2) || defined(AUDIO_I2S)
#define AUDIO_STEREO_OUT 1
typedef uint32_t aword_t;                       /* one frame: right << 16 | left (PWM: channel B high, channel A low; I2S: see i2s_out.pio) */
#else
typedef uint16_t aword_t;
#endif
#ifdef AUDIO_PWM2
#define PIN_PWM_L PIN_AUDIO_L
#else
#define PIN_PWM_L PIN_AUDIO                     /* mono: the one pin */
#endif
static aword_t  aring[AUDIO_RING] __attribute__((aligned(AUDIO_RING * sizeof(aword_t))));
static uint32_t awr;                            /* the next sample to write */
static int      audio_ch = -1;

static uint32_t audio_rd(void) { return ((dma_channel_hw_addr((uint)audio_ch)->read_addr - (uint32_t)aring) / sizeof(aword_t)) & (AUDIO_RING - 1); }

static void audio_init(void)
{
    int timer = -1;
#if defined(AUDIO_I2S)
    PIO ipio = pio1;                            /* (the screen has pio0) */
    uint ism = (uint)pio_claim_unused_sm(ipio, true);
    uint ioff = (uint)pio_add_program(ipio, &i2s_out_program);
    i2s_out_program_init(ipio, ism, ioff, PIN_I2S_DATA, PIN_I2S_BCK, (float)clock_get_hz(clk_sys) / (AUDIO_HZ * 64.0f));   /* 2 cycles a bit, 32 bits a frame */
    for (int i = 0; i < AUDIO_RING; i++) aring[i] = 0;
    volatile void *dst = &ipio->txf[ism];
    uint dreq = pio_get_dreq(ipio, ism, true);
#else
    gpio_set_function(PIN_PWM_L, GPIO_FUNC_PWM);
#ifdef AUDIO_PWM2
    gpio_set_function(PIN_AUDIO_R, GPIO_FUNC_PWM);
#endif
    uint slice = pwm_gpio_to_slice_num(PIN_PWM_L);
    pwm_config pc = pwm_get_default_config();
    pwm_config_set_wrap(&pc, 2047);             /* 11 bits; at 150 MHz the carrier is 73 kHz, at 250 MHz 122 kHz, out of hearing */
    pwm_init(slice, &pc, true);
#ifdef AUDIO_PWM2
    for (int i = 0; i < AUDIO_RING; i++) aring[i] = 1024u | (1024u << 16);
    pwm_set_both_levels(slice, 1024, 1024);
#else
    for (int i = 0; i < AUDIO_RING; i++) aring[i] = 1024;
    pwm_set_gpio_level(PIN_PWM_L, 1024);
#endif
    volatile void *dst = &pwm_hw->slice[slice].cc;   /* the write lands on the slice's compare register (mono: both channels get the same sample) */
    timer = dma_claim_unused_timer(true);
    uint dreq = dma_get_timer_dreq((uint)timer);
    dma_timer_set_fraction((uint)timer, 1, (uint16_t)(clock_get_hz(clk_sys) / AUDIO_HZ));
#endif
    (void)timer;
    audio_ch = dma_claim_unused_channel(true);
    dma_channel_config c = dma_channel_get_default_config((uint)audio_ch);
    channel_config_set_transfer_data_size(&c, sizeof(aword_t) == 4 ? DMA_SIZE_32 : DMA_SIZE_16);
    channel_config_set_read_increment(&c, true);
    channel_config_set_write_increment(&c, false);
    channel_config_set_ring(&c, false, sizeof(aword_t) == 4 ? 13 : 12);     /* the read address wraps in the ring */
    channel_config_set_dreq(&c, dreq);
    dma_channel_configure((uint)audio_ch, &c, dst, aring, dma_encode_endless_transfer_count(), true);
}

#ifdef LK_MEASURE
/* Where a frame's time goes (the game's src/measure.h MP_*, same order): core 0 charges each stretch of the frame to the part named when it
   began (mp_to), so the parts add up to the frame. Core 1's three go to mp1. Only inside a frame (mp_on). Fixed counters: no log. */
enum { MP_UPDATE, MP_PLAN, MP_DRAW, MP_QUEUE, MP_SPI, MP_C1WAIT, MP_AUDIO, MP_STICKS, MP_OTHER, MP_FLASH, MP_C1JOB, MP_C1DRAW, MP_C1SPI, MP_N };
static uint32_t mp[MP_N], mp_t, mp_marks;
static volatile uint32_t mp1[MP_N];                          /* core 1: MP_C1JOB, MP_C1DRAW, MP_C1SPI (it writes, core 0 reads after done_frame) */
static int mp_cur;
static bool mp_on;
static inline void mp_to(int b)
{
    uint32_t n = time_us_32();
    mp[mp_cur] += n - mp_t;
    mp_t = n; mp_cur = b; mp_marks++;
}
#define MP_TO(b) do { if (mp_on) mp_to(b); } while (0)
#else
#define MP_TO(b) do { } while (0)
#endif

/* Make samples until about `fill` are queued. */
static void __not_in_flash_func(audio_top_up)(uint32_t fill)
{
    uint32_t rd = audio_rd();
    uint32_t queued = (awr - rd) & (AUDIO_RING - 1);
    if (queued >= fill) return;
#ifdef LK_MEASURE
    int mp_back = mp_cur;                               /* the work below is the audio's part, whatever part was waiting */
    MP_TO(MP_AUDIO);
#endif
#ifndef AUDIO_I2S
    static pwm_q11_t q[2] = {{0, 12345u}, {0, 54321u}};
#endif
    int16_t s[512];                                     /* up to 256 frames: interleaved L R for a stereo game */
    while (queued < fill) {
        uint32_t n = fill - queued < 256 ? fill - queued : 256;
        if (game_audio_channels == 2) game_audio_stereo(s, (int)n);
        else {
            game_audio(s, (int)n);
#ifdef AUDIO_STEREO_OUT
            stereo_from_mono(s, s, (int)n);             /* a mono game plays on both ears */
#endif
        }
#ifdef AUDIO_STEREO_OUT
        for (uint32_t i = 0; i < n; i++) {
#ifdef AUDIO_I2S
            aring[(awr + i) & (AUDIO_RING - 1)] = ((uint32_t)(uint16_t)s[2 * i + 1] << 16) | (uint16_t)s[2 * i];
#else
            aring[(awr + i) & (AUDIO_RING - 1)] = pwm_q11(&q[0], s[2 * i]) | ((uint32_t)pwm_q11(&q[1], s[2 * i + 1]) << 16);
#endif
        }
#else
        if (game_audio_channels == 2) stereo_downmix(s, s, (int)n);    /* a stereo game on one speaker */
        for (uint32_t i = 0; i < n; i++) aring[(awr + i) & (AUDIO_RING - 1)] = pwm_q11(&q[0], s[i]);
#endif
        awr = (awr + n) & (AUDIO_RING - 1);
        queued += n;
    }
#ifdef LK_MEASURE
    MP_TO(mp_back);
#endif
}

static void audio_pump(void) { audio_top_up(AUDIO_FILL); }

void hal_before_flash(void) { if (audio_ch >= 0) audio_top_up(AUDIO_RING - 64); }   /* the chip is away for a while */

void hal_before_stall(void) { hal_before_flash(); }       /* a world's load: the same top-up */

/* Once a frame, after it: the save store's pool of erased sectors (core/flashstore.c) gets the time left until `next`, less 200 us for the
   lockout of the other core and the return, at most 4 ms: a sector erase is sliced, so no frame waits for one. A play frame leaves about
   1 ms, so a sector takes ~40 frames there; a light frame (title, menus, the loading of a world) leaves more and fills the pool in a few (the
   slice is over 2 ms: slice_run tops the sound ring up first). */
#define FLASH_TICK_MAX_US 4000
#define FLASH_TICK_GUARD_US 200
static void flash_tick(uint32_t next)
{
    int32_t left = (int32_t)(next - time_us_32()) - FLASH_TICK_GUARD_US;
    if (left > FLASH_TICK_MAX_US) left = FLASH_TICK_MAX_US;
    svc_flash_tick(left > 0 ? (uint32_t)left : 0);
}

/* ---------------------------------------------------------------- input */

#define NPAD 10
static const uint8_t pad_pins[NPAD] = {PIN_UP, PIN_DOWN, PIN_LEFT, PIN_RIGHT, PIN_A, PIN_B, PIN_X, PIN_Y, PIN_L, PIN_R};
static const uint16_t pad_bits[NPAD] __attribute__((unused)) = {BTN_UP, BTN_DOWN, BTN_LEFT, BTN_RIGHT, BTN_A, BTN_B, BTN_X, BTN_Y, BTN_L, BTN_R};
/* The TCA9554's seven buttons. LT / RT act as the hotbar keys X / Y (so the right thumb can stay on the camera stick), L3 as sneak,
 * HOME as START; R3 is read but has no action: the game has no sprint and the input word has no free bit for a new one. */
#define NEXP 7
static const uint8_t  exp_bits_n[NEXP] = {EXP_START, EXP_SELECT, EXP_HOME, EXP_LT, EXP_RT, EXP_L3, EXP_R3};
static const uint16_t exp_bits[NEXP]   = {BTN_START, BTN_SELECT, BTN_START, BTN_X, BTN_Y, BTN_SNEAK, 0};
static bool    exp_here;
static uint8_t exp_last = 0xFF;                         /* the last byte read: 1 = released */

static bool    ads_here;
static int16_t ads_raw[4], ads_mid[4] = {13000, 13000, 13000, 13000};   /* 1.65 V at +-4.096 V full scale */
static int     ads_ch, ads_n;
static bool    ads_busy;
static uint32_t ads_t0;

static void ads_start(int ch)
{
    uint16_t cfg = (uint16_t)(0x8000 | (0x4000 + ch * 0x1000) | 0x0200 | 0x0100 | 0x00E0 | 0x0003);   /* start, AINch vs GND, +-4.096 V, single shot, 860 SPS, no comparator */
    uint8_t w[3] = {0x01, (uint8_t)(cfg >> 8), (uint8_t)cfg};
    i2c_write_timeout_us(I2C_PORT, ADS1115_ADDR, w, 3, false, 1000);
    ads_t0 = time_us_32();
    ads_busy = true;
}

/* A step of the sticks' reading that never waits: collect the axis converted, start the next. */
static void sticks_poll(void)
{
#ifdef USB_HOST
    usb_host_task();                                    /* the USB host's events (core 0 only: the callbacks fill hid_state_t) */
#endif
    if (!ads_here) return;
    if (ads_busy && time_us_32() - ads_t0 >= 1300) {
#ifdef LK_MEASURE
        int mp_back = mp_cur;
        MP_TO(MP_STICKS);
#endif
        uint8_t reg = 0, r[2];
        if (i2c_write_timeout_us(I2C_PORT, ADS1115_ADDR, &reg, 1, true, 1000) == 1 &&
            i2c_read_timeout_us(I2C_PORT, ADS1115_ADDR, r, 2, false, 1000) == 2)
            ads_raw[ads_ch] = (int16_t)(r[0] << 8 | r[1]);
        ads_busy = false;
        ads_ch = (ads_ch + 1) & 3;
        if (ads_n < 64) ads_n++;
#ifdef LK_MEASURE
        MP_TO(mp_back);
#endif
    }
    if (!ads_busy) {
#ifdef LK_MEASURE
        int mp_back = mp_cur;
        MP_TO(MP_STICKS);
#endif
        ads_start(ads_ch);
#ifdef LK_MEASURE
        MP_TO(mp_back);
#endif
    }
}

static int8_t axis(int i, bool flip)
{
    int v = (ads_raw[i] - ads_mid[i]) * 127 / 9500;      /* a stick moves ~ +-1.4 V of its 1.65 V */
    if (flip) v = -v;
    return (int8_t)(v > 127 ? 127 : v < -127 ? -127 : v);
}

static void sticks_init(void)
{
    uint8_t reg = 0, r[2];
    ads_here = i2c_write_timeout_us(I2C_PORT, ADS1115_ADDR, &reg, 1, false, 2000) == 1 &&
               i2c_read_timeout_us(I2C_PORT, ADS1115_ADDR, r, 2, false, 2000) == 2;
    if (!ads_here) return;
    int32_t sum[4] = {0};
    for (int k = 0; k < 8; k++)                          /* the sticks at rest: their middle */
        for (int ch = 0; ch < 4; ch++) {
            ads_start(ch);
            sleep_us(1400);
            uint8_t rr[2];
            i2c_write_timeout_us(I2C_PORT, ADS1115_ADDR, &reg, 1, true, 1000);
            if (i2c_read_timeout_us(I2C_PORT, ADS1115_ADDR, rr, 2, false, 1000) == 2) sum[ch] += (int16_t)(rr[0] << 8 | rr[1]);
        }
    for (int ch = 0; ch < 4; ch++) { ads_mid[ch] = (int16_t)(sum[ch] / 8); ads_raw[ch] = ads_mid[ch]; }
    ads_busy = false;
}

__attribute__((unused)) static void input_init(void)
{
#ifdef USB_HOST
    usb_host_init();
#endif
#ifdef BOARD_W
    return;                                             /* Pico 2 W: GPIO23 / 24 / 25 / 29 are the radio's, so no I2C (expander, sticks, clock) and the pad pins are not read */
#endif
    for (int i = 0; i < NPAD; i++) { gpio_init(pad_pins[i]); gpio_set_dir(pad_pins[i], GPIO_IN); gpio_pull_up(pad_pins[i]); }
    gpio_set_function(PIN_SDA, GPIO_FUNC_I2C); gpio_set_function(PIN_SCL, GPIO_FUNC_I2C);
    gpio_pull_up(PIN_SDA); gpio_pull_up(PIN_SCL);       /* the board has 4.7k pull-ups; these only help */
    i2c_init(I2C_PORT, 400000);
    uint8_t e0;                                         /* all its pins are inputs after reset, and a read returns the input port */
    exp_here = i2c_read_timeout_us(I2C_PORT, EXP_ADDR, &e0, 1, false, 2000) == 1;
    sticks_init();
}

__attribute__((unused)) static input_t read_input(void)
{
    input_t in;
    memset(&in, 0, sizeof in);
#ifndef BOARD_W
    uint32_t g = gpio_get_all();
    for (int i = 0; i < NPAD; i++) if (!(g >> pad_pins[i] & 1)) in.held |= pad_bits[i];
#endif
    if (exp_here) {
        uint8_t e;
        if (i2c_read_timeout_us(I2C_PORT, EXP_ADDR, &e, 1, false, 500) == 1) exp_last = e;   /* a failed read keeps the last */
        for (int i = 0; i < NEXP; i++) if (!(exp_last >> exp_bits_n[i] & 1)) in.held |= exp_bits[i];
    }
    if (ads_here) {
        in.lx = axis(0, STICK_FLIP_LX); in.ly = axis(1, STICK_FLIP_LY);
        in.rx = axis(2, STICK_FLIP_RX); in.ry = axis(3, STICK_FLIP_RY);
    }
    in.kbm = 0;
#ifdef USB_HOST
    hid_take(usb_host_state(), &in);                    /* mouse counts, wheel, buttons and the key map (nothing lost: core/hid_boot.h) */
    if (in.mbtn & MB_LEFT)  in.held |= BTN_R;           /* as the SDL host: left click = R, right click = L */
    if (in.mbtn & MB_RIGHT) in.held |= BTN_L;
    if (in.mx || in.my || in.mbtn || in.wheel) in.kbm = 1;
#endif
    return in;
}

/* ---------------------------------------------------------------- the screen */

#ifdef LCD_ON_SPI
/* The 4-wire SPI module (ILI9341, or ST7789 with -DLCD_DRIVER=ST7789): a breadboard Pico 2. Its LED pin goes to 3V3. */
#define SPI_DR   (&spi_get_hw(LCD_SPI)->dr)

static inline void spi_idle(void) { while (spi_get_hw(LCD_SPI)->sr & SPI_SSPSR_BSY_BITS) tight_loop_contents(); }

static inline void spi_bits(int n)              /* 8 or 16 bits a word; only while the SPI is idle */
{
    hw_write_masked(&spi_get_hw(LCD_SPI)->cr0, (uint32_t)(n - 1) << SPI_SSPCR0_DSS_LSB, SPI_SSPCR0_DSS_BITS);
}

static inline void spi_put(uint32_t v)
{
    while (!(spi_get_hw(LCD_SPI)->sr & SPI_SSPSR_TNF_BITS)) tight_loop_contents();
    *SPI_DR = v;
}

static void lcd_cmd(uint8_t c, const uint8_t *d, int n)
{
    spi_bits(8);
    gpio_put(PIN_SPI_LCD_CS, 0);
    gpio_put(PIN_SPI_LCD_DC, 0);
    spi_put(c);
    spi_idle();
    gpio_put(PIN_SPI_LCD_DC, 1);
    for (int i = 0; i < n; i++) spi_put(d[i]);
    spi_idle();
    gpio_put(PIN_SPI_LCD_CS, 1);
}

#define CMD(c, ...) do { static const uint8_t d_[] = {0, ##__VA_ARGS__}; lcd_cmd(c, d_ + 1, (int)sizeof d_ - 1); } while (0)

static void lcd_init(void)
{
    clock_configure(clk_peri, 0, CLOCKS_CLK_PERI_CTRL_AUXSRC_VALUE_CLK_SYS, clock_get_hz(clk_sys), clock_get_hz(clk_sys));
    spi_init(LCD_SPI, LCD_SPI_HZ);
    spi_set_format(LCD_SPI, 8, SPI_CPOL_0, SPI_CPHA_0, SPI_MSB_FIRST);
    gpio_set_function(PIN_SPI_LCD_SCK, GPIO_FUNC_SPI);
    gpio_set_function(PIN_SPI_LCD_MOSI, GPIO_FUNC_SPI);
    gpio_init(PIN_SPI_LCD_CS); gpio_set_dir(PIN_SPI_LCD_CS, GPIO_OUT); gpio_put(PIN_SPI_LCD_CS, 1);
    gpio_init(PIN_SPI_LCD_DC); gpio_set_dir(PIN_SPI_LCD_DC, GPIO_OUT);
    gpio_init(PIN_SPI_LCD_RST); gpio_set_dir(PIN_SPI_LCD_RST, GPIO_OUT);
    gpio_put(PIN_SPI_LCD_RST, 1); sleep_ms(10);
    gpio_put(PIN_SPI_LCD_RST, 0); sleep_ms(20);
    gpio_put(PIN_SPI_LCD_RST, 1); sleep_ms(150);
#ifdef LCD_DRIVER_ST7789
    CMD(0x01); sleep_ms(150);                           /* software reset */
    CMD(0x11); sleep_ms(120);                           /* sleep out */
    CMD(0x3A, 0x55);                                    /* 16 bits a pixel */
    CMD(0x36, LCD_MADCTL);
    CMD(0xB2, 0x0C, 0x0C, 0x00, 0x33, 0x33);
    CMD(0xB7, 0x35);
    CMD(0xBB, 0x19);
    CMD(0xC0, 0x2C);
    CMD(0xC2, 0x01);
    CMD(0xC3, 0x12);
    CMD(0xC4, 0x20);
    CMD(0xC6, 0x0F);
    CMD(0xD0, 0xA4, 0xA1);
    CMD(0xE0, 0xD0, 0x04, 0x0D, 0x11, 0x13, 0x2B, 0x3F, 0x54, 0x4C, 0x18, 0x0D, 0x0B, 0x1F, 0x23);
    CMD(0xE1, 0xD0, 0x04, 0x0C, 0x11, 0x13, 0x2C, 0x3F, 0x44, 0x51, 0x2F, 0x1F, 0x1F, 0x20, 0x23);
    CMD(0x21);                                          /* inversion on (an IPS panel's colours) */
    CMD(0x13);
#else
    /* The basic commands only. The long ILI9341 vendor list left the first breadboard module (sold as "2.4 TFT SPI
       240x320 V1.3") upright: it received MADCTL (checked on the wires) and did not obey it. */
    CMD(0x01); sleep_ms(150);                           /* software reset */
    CMD(0x11); sleep_ms(120);                           /* sleep out */
    CMD(0x3A, 0x55);                                    /* 16 bits a pixel */
    CMD(0x36, LCD_MADCTL);
#endif
    CMD(0x29); sleep_ms(20);                            /* display on */
}

#else
static PIO  lcd_pio = pio0;
static uint lcd_sm, lcd_off;

/* The state machine waits at the pixel loop's `pull` with an empty FIFO once everything queued has left. */
static inline void lcd_idle(void)
{
    while (!pio_sm_is_tx_fifo_empty(lcd_pio, lcd_sm) || pio_sm_get_pc(lcd_pio, lcd_sm) != lcd_off + lcd8080_offset_pixel) tight_loop_contents();
}

static inline void lcd_byte(uint8_t v)                  /* a control byte; only while the bus is idle */
{
    pio_sm_exec(lcd_pio, lcd_sm, pio_encode_jmp(lcd_off + lcd8080_offset_single));
    pio_sm_put_blocking(lcd_pio, lcd_sm, (uint32_t)v << 24);
    lcd_idle();
}

static void lcd_cmd(uint8_t c, const uint8_t *d, int n)
{
    lcd_idle();
    gpio_put(PIN_LCD_DC, 0);
    lcd_byte(c);
    gpio_put(PIN_LCD_DC, 1);
    for (int i = 0; i < n; i++) lcd_byte(d[i]);
}

#define CMD(c, ...) do { static const uint8_t d_[] = {0, ##__VA_ARGS__}; lcd_cmd(c, d_ + 1, (int)sizeof d_ - 1); } while (0)

static void lcd_init(void)
{
    lcd_sm = (uint)pio_claim_unused_sm(lcd_pio, true);
    lcd_off = (uint)pio_add_program(lcd_pio, &lcd8080_program);
    lcd8080_program_init(lcd_pio, lcd_sm, lcd_off, PIN_LCD_D0, PIN_LCD_WR, (float)clock_get_hz(clk_sys) / (LCD_PIO_CLOCKS_MHZ_X10 * 1e5f));
    gpio_init(PIN_LCD_DC); gpio_set_dir(PIN_LCD_DC, GPIO_OUT);
    gpio_init(PIN_LCD_RST); gpio_set_dir(PIN_LCD_RST, GPIO_OUT);
    gpio_init(PIN_LCD_BL); gpio_set_dir(PIN_LCD_BL, GPIO_OUT); gpio_put(PIN_LCD_BL, 0);
    gpio_put(PIN_LCD_RST, 1); sleep_ms(10);
    gpio_put(PIN_LCD_RST, 0); sleep_ms(20);
    gpio_put(PIN_LCD_RST, 1); sleep_ms(150);
    CMD(0x01); sleep_ms(150);                           /* software reset */
    CMD(0x11); sleep_ms(120);                           /* sleep out */
    CMD(0x3A, 0x55);                                    /* 16 bits a pixel */
    CMD(0x36, LCD_MADCTL);
    CMD(0xB2, 0x0C, 0x0C, 0x00, 0x33, 0x33);
    CMD(0xB7, 0x35);
    CMD(0xBB, 0x19);
    CMD(0xC0, 0x2C);
    CMD(0xC2, 0x01);
    CMD(0xC3, 0x12);
    CMD(0xC4, 0x20);
    CMD(0xC6, 0x0F);
    CMD(0xD0, 0xA4, 0xA1);
    CMD(0xE0, 0xD0, 0x04, 0x0D, 0x11, 0x13, 0x2B, 0x3F, 0x54, 0x4C, 0x18, 0x0D, 0x0B, 0x1F, 0x23);
    CMD(0xE1, 0xD0, 0x04, 0x0C, 0x11, 0x13, 0x2C, 0x3F, 0x44, 0x51, 0x2F, 0x1F, 0x1F, 0x20, 0x23);
    CMD(0x21);                                          /* inversion on (an IPS panel's colours) */
    CMD(0x13);
    CMD(0x29); sleep_ms(20);                            /* display on */
    gpio_put(PIN_LCD_BL, 1);
}

#endif

/* ---------------------------------------------------------------- strips: buffers, the queue, the DMA */

typedef struct { const uint16_t *src; rect_t r; uint8_t buf; } job_t;

static uint16_t strips[NBUF][SCREEN_W * STRIP_H] __attribute__((aligned(4)));
static volatile uint32_t free_bufs = (1u << NBUF) - 1;    /* a bit a buffer: not in use */
static job_t    queue[16];
static volatile uint32_t q_head, q_tail;                  /* (head - tail) jobs wait */
static volatile bool dma_busy;
static int      lcd_ch = -1;
static uint8_t  sending = 0xFF;                           /* the buffer the DMA is reading */
static spin_lock_t *qlock;

#ifdef LCD_ON_SPI
/* Called with the lock held: send the next job's window, then its pixels by DMA. */
static void __not_in_flash_func(start_next)(void)
{
    job_t *j = &queue[q_tail++ & 15];
    uint8_t ca[4] = {(uint8_t)(j->r.x >> 8), (uint8_t)j->r.x, (uint8_t)((j->r.x + j->r.w - 1) >> 8), (uint8_t)(j->r.x + j->r.w - 1)};
    uint8_t ra[4] = {(uint8_t)(j->r.y >> 8), (uint8_t)j->r.y, (uint8_t)((j->r.y + j->r.h - 1) >> 8), (uint8_t)(j->r.y + j->r.h - 1)};
    spi_bits(8);
    gpio_put(PIN_SPI_LCD_CS, 0);
    gpio_put(PIN_SPI_LCD_DC, 0); spi_put(0x2A); spi_idle(); gpio_put(PIN_SPI_LCD_DC, 1); for (int i = 0; i < 4; i++) spi_put(ca[i]); spi_idle();
    gpio_put(PIN_SPI_LCD_DC, 0); spi_put(0x2B); spi_idle(); gpio_put(PIN_SPI_LCD_DC, 1); for (int i = 0; i < 4; i++) spi_put(ra[i]); spi_idle();
    gpio_put(PIN_SPI_LCD_DC, 0); spi_put(0x2C); spi_idle(); gpio_put(PIN_SPI_LCD_DC, 1);
    spi_bits(16);                                         /* a pixel in one word: the high byte goes first */
    sending = j->buf;
    dma_busy = true;
    dma_channel_set_read_addr((uint)lcd_ch, j->src, false);
    dma_channel_set_trans_count((uint)lcd_ch, (uint32_t)(j->r.w * j->r.h), true);
}

#else
/* Called with the lock held: send the next job's window, then its pixels by DMA. */
static void __not_in_flash_func(start_next)(void)
{
    job_t *j = &queue[q_tail++ & 15];
    uint8_t ca[4] = {(uint8_t)(j->r.x >> 8), (uint8_t)j->r.x, (uint8_t)((j->r.x + j->r.w - 1) >> 8), (uint8_t)(j->r.x + j->r.w - 1)};
    uint8_t ra[4] = {(uint8_t)(j->r.y >> 8), (uint8_t)j->r.y, (uint8_t)((j->r.y + j->r.h - 1) >> 8), (uint8_t)(j->r.y + j->r.h - 1)};
    lcd_idle();
    gpio_put(PIN_LCD_DC, 0); lcd_byte(0x2A); gpio_put(PIN_LCD_DC, 1); for (int i = 0; i < 4; i++) lcd_byte(ca[i]);
    gpio_put(PIN_LCD_DC, 0); lcd_byte(0x2B); gpio_put(PIN_LCD_DC, 1); for (int i = 0; i < 4; i++) lcd_byte(ra[i]);
    gpio_put(PIN_LCD_DC, 0); lcd_byte(0x2C); gpio_put(PIN_LCD_DC, 1);   /* the pixels follow, 16 bits each, high byte first */
    sending = j->buf;
    dma_busy = true;
    dma_channel_set_read_addr((uint)lcd_ch, j->src, false);
    dma_channel_set_trans_count((uint)lcd_ch, (uint32_t)(j->r.w * j->r.h), true);
}

#endif

static void __not_in_flash_func(dma_irq)(void)
{
    dma_hw->ints0 = 1u << lcd_ch;
    spin_lock_unsafe_blocking(qlock);
#ifdef LCD_ON_SPI
    spi_idle();                                           /* the last words are still in the FIFO */
    gpio_put(PIN_SPI_LCD_CS, 1);
#else
    lcd_idle();                                           /* the last words are still in the FIFO */
#endif
    free_bufs |= 1u << sending;
    if (q_head != q_tail) start_next();
    else dma_busy = false;
    spin_unlock_unsafe(qlock);
}

static void dma_init(void)
{
    qlock = spin_lock_instance((uint)spin_lock_claim_unused(true));
    lcd_ch = dma_claim_unused_channel(true);
    dma_channel_config c = dma_channel_get_default_config((uint)lcd_ch);
    channel_config_set_transfer_data_size(&c, DMA_SIZE_16);
    channel_config_set_read_increment(&c, true);
    channel_config_set_write_increment(&c, false);
#ifdef LCD_ON_SPI
    channel_config_set_dreq(&c, spi_get_dreq(LCD_SPI, true));
    dma_channel_configure((uint)lcd_ch, &c, SPI_DR, strips[0], 0, false);
#else
    channel_config_set_dreq(&c, pio_get_dreq(lcd_pio, lcd_sm, true));
    dma_channel_configure((uint)lcd_ch, &c, &lcd_pio->txf[lcd_sm], strips[0], 0, false);
#endif
    dma_channel_set_irq0_enabled((uint)lcd_ch, true);
    irq_set_exclusive_handler(DMA_IRQ_0, dma_irq);        /* on core 0: the cores that draw never wait for it */
    irq_set_enabled(DMA_IRQ_0, true);
}

static void queue_job(const job_t *j)
{
    uint32_t s = spin_lock_blocking(qlock);
    queue[q_head++ & 15] = *j;
    if (!dma_busy) start_next();
    spin_unlock(qlock, s);
}

static bool take_buf(int *b)
{
    uint32_t s = spin_lock_blocking(qlock);
    uint32_t f = free_bufs;
    bool ok = f != 0;
    if (ok) { *b = __builtin_ctz(f); free_bufs = f & (f - 1); }
    spin_unlock(qlock, s);
    return ok;
}

__attribute__((unused)) static void wait_sent(void) { while (dma_busy || q_head != q_tail) { audio_pump(); sticks_poll(); } }

/* ---------------------------------------------------------------- the frame: parts shared by two cores */

static volatile uint32_t spi_wait_us[2];                     /* this frame: each core's time waiting for a free strip buffer (an idle core: not drawing), sound work in the wait left out */
static part_t parts[STRIPS_MAX_PARTS];
static int    nparts;
static volatile uint32_t go_job, go_frame, done_frame;    /* core 0 raises go_job after the update (core 1 makes the world's columns while core 0 plans), then go_frame; core 1 raises done_frame to match */
static volatile uint32_t end_us[2];                       /* when each core finished its parts (us) */

#ifdef LINK
/* The strips go to the Mac, not to a screen. Each core packs its own into its own buffer without waiting for the other,
   and takes the link only when the buffer is full or the part is done; from then to the part's end the link is its. */
auto_init_mutex(link_mx);
#define LINK_BUF 1536                        /* most parts fit; 4 KB did not fit in RAM */
static struct { char b[LINK_BUF]; int n; bool mine; rect_t r; uint16_t tab[UL_HASH]; } lk[2];
static uint32_t link_us[2];                              /* this frame: time spent waiting for the link and writing to it */
/* Both cores' time drawing, packing and sending the last frame, as instructions at 1.5 cycles each (services.h): the frame
   governor then lowers the detail of a view that USB makes too dear. */
static uint32_t link_busy[2], link_insns;
uint32_t svc_draw_insns(void) { return link_insns; }
static void link_write(const char *p, int n) { stdio_usb.out_chars(p, n); }
static void link_packet(int type, const void *head, int n)
{
    char h[4] = {UL_MAGIC[0], UL_MAGIC[1], UL_MAGIC[2], (char)type};
    link_write(h, 4);
    link_write(head, n);
}
static void link_flush(int core)
{
    uint32_t t = time_us_32();
    if (!lk[core].mine) {
        mutex_enter_blocking(&link_mx);
        lk[core].mine = true;
        link_packet(UL_PART, &lk[core].r, sizeof lk[core].r);
    }
    link_write(lk[core].b, lk[core].n);
    lk[core].n = 0;
    link_us[core] += time_us_32() - t;
}
static void link_put(const char *p, int n)
{
    int core = (int)get_core_num();
    if (lk[core].n + n > LINK_BUF) link_flush(core);
    memcpy(lk[core].b + lk[core].n, p, (size_t)n);
    lk[core].n += n;
}
/* The packing runs from SRAM: from flash it shares the 16 KB cache with both cores' drawing and stalls. */
static void __attribute__((noinline, flatten)) __not_in_flash_func(link_pack)(const uint16_t *px, size_t n, size_t w, uint16_t *tab)
{
    ul_encode(px, n, w, tab, link_put);
}
static void __not_in_flash_func(draw_part)(const part_t *p)
{
    int core = (int)get_core_num();
    uint16_t *base = strips[core];
    uint32_t busy0 = time_us_32();
    game_draw(strips_screen(base, p->r.y / STRIP_H * STRIP_H), p->r);
    const uint16_t *px = strips_pack(base, p->r);
    lk[core].r = p->r;
    link_pack(px, (size_t)p->r.w * p->r.h, (size_t)p->r.w, lk[core].tab);
    link_flush(core);
    lk[core].mine = false;
    link_busy[core] += time_us_32() - busy0;
    mutex_exit(&link_mx);
}
#else
static void __not_in_flash_func(draw_part)(const part_t *p)
{
    int b;
    const int core = (int)get_core_num();
    uint32_t t1 = time_us_32(), pump = 0;
#ifdef LK_MEASURE
    if (core == 0) MP_TO(MP_SPI);
#endif
    while (!take_buf(&b)) {
        if (core == 0) { uint32_t a = time_us_32(); audio_pump(); sticks_poll(); pump += time_us_32() - a; }
    }
    uint32_t t2 = time_us_32();
    spi_wait_us[core] += t2 - t1 - pump;
#ifdef LK_MEASURE
    if (core == 0) MP_TO(MP_DRAW); else mp1[MP_C1SPI] += t2 - t1;
#endif
    uint16_t *base = strips[b];
    game_draw(strips_screen(base, p->r.y / STRIP_H * STRIP_H), p->r);
    job_t j = {strips_pack(base, p->r), p->r, (uint8_t)b};
#ifdef LK_MEASURE
    if (core == 0) MP_TO(MP_QUEUE); else mp1[MP_C1DRAW] += time_us_32() - t2;
#endif
    queue_job(&j);
#ifdef LK_MEASURE
    if (core == 0) MP_TO(MP_OTHER);
#endif
}
#endif

/* No fixed split: each core takes the next part when it is free (strips_take), so neither waits for the other and a frame whose core 1 first
   makes world columns (game_job) just gives core 0 more parts. The old split moved one strip a frame toward the core that ended last, from the
   last frame's ends: a run of job frames (the columns of a row that came, 8, 7, 6 ...) kept core 1 late and then left core 0 late (board run 6:
   core 0 drew 18.4 ms in the frames over 33.3 ms, 16.2 ms in all frames; core 1 13.8 against 15.5). Any core can draw any part: each has its
   own strip (LINK) or takes one of the strip buffers (the board). part.core 0 = core 0 only, the serial rectangle. */
static uint8_t taken[STRIPS_MAX_PARTS];
static volatile int c1_cnt;                                /* parts core 1 has drawn this frame */
auto_init_mutex(take_mx);
static int take_part(int core)
{
    mutex_enter_blocking(&take_mx);
    int got = strips_take(parts, nparts, taken, core);
    mutex_exit(&take_mx);
    return got;
}
static void run_parts(int core)
{
    for (int i; (i = take_part(core)) >= 0;) { draw_part(&parts[i]); if (core) c1_cnt++; }
    end_us[core] = time_us_32();
}

static uint8_t core1_stack[8192] __attribute__((aligned(8)));

static void core1_main(void)
{
#ifdef BENCH_SAMPLE
    sample_core_start();
#endif
    flash_safe_execute_core_init();                       /* so a save on core 0 can stop this one for a while */
    uint32_t seen = 0;
    uint32_t seen_job = 0;
    for (;;) {
        while (go_job == seen_job) __wfe();
        seen_job = go_job;
        __dmb();
#ifdef LK_MEASURE
        uint32_t tj = time_us_32();
#endif
        game_job();                                       /* the frame's new world columns, while core 0 plans (game.h); what is left when go_frame comes delays core 1's parts (the split below moves parts to core 0) */
#ifdef LK_MEASURE
        mp1[MP_C1JOB] = time_us_32() - tj;
#endif
        while (go_frame == seen) __wfe();
        seen = go_frame;
        __dmb();
        run_parts(1);
        __dmb();
        done_frame = seen;
        __sev();
    }
}

/* ---------------------------------------------------------------- a frame, and the loop */

static bool     two_cores = true;
static unsigned t_update, t_plan, t_draw, t_frame;           /* the last frame's times, us */
static unsigned frame_no;
static int      c1_parts;                                  /* the last frame's parts that core 1 drew */
static uint32_t last_upd_insns, spi_wait_insns;
uint32_t svc_update_insns(void) { return last_upd_insns; }   /* the update's time as the instructions it would be at 4.4 cycles (the frame governor's budget) */

uint32_t svc_spi_wait_insns(void) { return spi_wait_insns; }   /* both cores' idle time at the strip buffers last frame, as update instructions at 4.4 cycles (the governor's budget) */
static uint32_t upd_t0;
uint32_t svc_update_so_far(void) { return (uint32_t)((uint64_t)(time_us_32() - upd_t0) * (CPU_MHZ * 10u) / 44u); }

static void frame(const input_t *in)
{
    uint32_t t0 = time_us_32();
    upd_t0 = t0;
    spi_wait_insns = (uint32_t)((uint64_t)(spi_wait_us[0] + spi_wait_us[1]) * (CPU_MHZ * 10u) / 44u);   /* the frame before's waits for a free strip buffer, both cores (both are done: game_update reads it) */
    spi_wait_us[0] = spi_wait_us[1] = 0;
#ifdef LK_MEASURE
    memset(mp, 0, sizeof mp);
    mp1[MP_C1JOB] = mp1[MP_C1DRAW] = mp1[MP_C1SPI] = 0;
    mp_marks = 0; mp_t = t0; mp_cur = MP_UPDATE; mp_on = true;
#endif
    game_update(in);
    MP_TO(MP_PLAN);
    uint32_t t1 = time_us_32();
    last_upd_insns = (uint32_t)((uint64_t)(t1 - t0) * (CPU_MHZ * 10u) / 44u);
    dirty_t d;
    d.n = 0;
    game_plan(&d);
    rect_t serial = game_serial_rect();
    nparts = two_cores ? strips_build_shared(&d, serial, parts) : strips_build(&d, serial, 64, parts);   /* one core: all core 0's */
    memset(taken, 0, sizeof taken);
    c1_cnt = 0;
    uint32_t t2 = time_us_32();
    last_upd_insns = (uint32_t)((uint64_t)(t2 - t0) * (CPU_MHZ * 10u) / 44u);   /* the plan too: core 1 waits through it (the board measured 4.0 ms of it a frame, 14% of the frame) */
#ifdef LINK
    link_busy[0] = link_busy[1] = 0;
#endif
    MP_TO(MP_OTHER);
    end_us[0] = end_us[1] = t2;
    if (two_cores) {
        __dmb();
        go_job++;                                       /* the plan is done: core 1 makes the columns now, then takes parts. Not while core 0 plans: plan code runs from flash, and the job's (noise, far cells) from flash on the other core; the board's plan took 3.2-3.9 ms with the job running against 1.4 without (board-run17) */
        go_frame++;
        __sev();
    } else {
        game_job();
    }
    run_parts(0);
    MP_TO(MP_C1WAIT);
    if (two_cores) while (done_frame != go_frame) { audio_pump(); sticks_poll(); __wfe(); }
    MP_TO(MP_OTHER);
    uint32_t t3 = time_us_32();
#ifdef LINK
    link_insns = (uint32_t)((uint64_t)(link_busy[0] + link_busy[1]) * (CPU_MHZ * 10u) / 15u);
#endif
    game_drawn();
    c1_parts = c1_cnt;
    t_update = t1 - t0; t_plan = t2 - t1; t_draw = t3 - t2;
    audio_pump();
    sticks_poll();
}

/* "date 2026-10-19 18:30", "stats" and "blob 16" over USB. */
static char cmd[40];
static int  cmd_n;

/* A blob as hex, 32 bytes a line (build/report --hex reads it: blob 16 is the play diary). */
static void blob_dump(int b)
{
    size_t n = svc_blob_size(b);
    uint8_t p[32];
    printf("blob %d: %u bytes\n", b, (unsigned)n);
    for (size_t off = 0; off < n; off += sizeof p) {
        size_t k = n - off < sizeof p ? n - off : sizeof p;
        if (!svc_blob_read(b, off, p, k)) break;
        for (size_t i = 0; i < k; i++) printf("%02x", p[i]);
        printf("\n");
    }
    printf("end\n");
}

/* One line that says the clocks the board really runs (clk_sys, clk_peri, the SPI bit rate the SDK settled on, the flash clock): what was
   asked for is not always what the divider gives (spi_set_baudrate rounds down to clk_peri / (2 k)). Printed at boot, at frame 150 and on "clock". */
static bool sys_clock_ok = true;                 /* set_sys_clock_khz found a PLL setting (false: the chip stayed at 150 MHz) */
static void clock_report(void)
{
    unsigned div = (qmi_hw->m[0].timing & QMI_M0_TIMING_CLKDIV_BITS) >> QMI_M0_TIMING_CLKDIV_LSB;
    printf("clock: clk_sys %u Hz (asked %u MHz, pll %s), clk_peri %u Hz, flash %u Hz (div %u)"
#ifdef LCD_ON_SPI
           ", SPI asked %u Hz got %u Hz, full screen %.1f ms"
#endif
           "\n", (unsigned)clock_get_hz(clk_sys), (unsigned)CPU_MHZ, sys_clock_ok ? "ok" : "FAILED", (unsigned)clock_get_hz(clk_peri),
           div ? (unsigned)(clock_get_hz(clk_sys) / div) : 0u, div
#ifdef LCD_ON_SPI
           , (unsigned)LCD_SPI_HZ, (unsigned)spi_get_baudrate(LCD_SPI), 320.0 * 240 * 16 * 1e3 / (double)spi_get_baudrate(LCD_SPI)
#endif
           );
}

static void serial_poll(void)
{
    for (int c; (c = getchar_timeout_us(0)) >= 0;) {
        if (c == '\r' || c == '\n') {
            cmd[cmd_n] = 0; cmd_n = 0;
            int y, m, d, hh = 0, mm = 0, n = sscanf(cmd, "date %d-%d-%d %d:%d", &y, &m, &d, &hh, &mm), b;
            if (n == 3 || n == 5) printf(svc_pico_set_date(y, m, d, hh, mm) ? "date set\n" : "no clock chip answered (DS3231 on the I2C pins)\n");
            else if (sscanf(cmd, "blob %d", &b) == 1 && b >= 0 && b < SVC_BLOBS) blob_dump(b);
            else if (!strcmp(cmd, "clock")) clock_report();
#ifdef LCD_ON_SPI
            else if (sscanf(cmd, "spi %d", &b) == 1 && b >= 1000000) {     /* try a screen rate without a new flash: "spi 50000000" (the divider rounds down) */
                spin_lock_unsafe_blocking(qlock);
                bool idle = !dma_busy && q_head == q_tail;
                if (idle) { spi_idle(); spi_set_baudrate(LCD_SPI, (uint)b); }
                spin_unlock_unsafe(qlock);
                if (idle) clock_report(); else printf("spi: busy, send again\n");
            }
#endif
            else if (!strcmp(cmd, "stats")) {
                fs_stats_t s = fs_stats();
                printf("frame %u: update %u us, plan %u, draw %u, whole %u; core 1 drew %d of %d parts; saves: %u of %u sectors live, %u writes, %u erases\n",
                       frame_no, t_update, t_plan, t_draw, t_frame, c1_parts, nparts, (unsigned)s.live, (unsigned)s.sectors, (unsigned)s.writes, (unsigned)s.erases);
            }
        } else if (cmd_n < (int)sizeof cmd - 1) cmd[cmd_n++] = (char)c;
    }
}

#ifdef BENCH
/* The same scripted frames as `make cpu-lk` (seed 1, 600 frames, the world already started): what the board
 * really takes, to put beside the QEMU estimate. Send 1 over USB within 5 s of the start for one core only. */
#ifndef BENCH_FRAMES
#define BENCH_FRAMES 600
#endif

static void bench(void)
{
    unsigned t_init0 = time_us_32();
    game_init();
    unsigned init_us = time_us_32() - t_init0;
    testinput_t ti;
    testinput_init(&ti, 1);
    uint16_t prev = 0;
    unsigned long long sum_frame = 0, sum_draw = 0, sum_upd = 0;
    unsigned worst = 0, worst_f = 0, over = 0, n = 0, hist[8] = {0};
#ifdef BENCH_SAMPLE
    sample_core_start();
#endif
    unsigned t_start = time_us_32();
    static unsigned ft[60];                       /* only frames 100..159 are printed: the rest would cost RAM the board has not got */
    for (unsigned f = 0; f < BENCH_FRAMES; f++) {
        input_t in = testinput_next(&ti);
        in.pressed = (uint16_t)(in.held & ~prev);
        prev = in.held;
        unsigned t0 = time_us_32();
        frame(&in);
        wait_sent();                                       /* the frame is on the glass */
        unsigned t = time_us_32() - t0;
        if (f >= 100 && f < 160) ft[f - 100] = t;
#ifdef BENCH_SAMPLE
        sampling = f + 1 < BENCH_FRAMES;                   /* from frame 1 to the last */
#endif
        if (f == 0) continue;                              /* the first frame is the whole screen */
        n++; sum_frame += t; sum_draw += t_draw; sum_upd += t_update;
        if (t > worst) { worst = t; worst_f = f; }
        if (t > FRAME_BUDGET_US) over++;
        hist[t < 20000 ? 0 : t < 25000 ? 1 : t < 30000 ? 2 : t < 33334 ? 3 : t < 40000 ? 4 : t < 50000 ? 5 : t < 66667 ? 6 : 7]++;
    }
    unsigned total = time_us_32() - t_start;
    while (!stdio_usb_connected()) sleep_ms(100);
    sleep_ms(500);
#ifdef LCD_ON_SPI
    printf("\n=== Pico 2 benchmark: %s, %d core%s, %u MHz, SPI at %u Hz ===\n", game_name(), two_cores ? 2 : 1, two_cores ? "s" : "",
           (unsigned)(clock_get_hz(clk_sys) / 1000000), (unsigned)spi_get_baudrate(LCD_SPI));
#else
    printf("\n=== Pico 2 benchmark: %s, %d core%s, %u MHz, 8-bit bus at %u.%u MHz ===\n", game_name(), two_cores ? 2 : 1, two_cores ? "s" : "",
           (unsigned)(clock_get_hz(clk_sys) / 1000000), LCD_PIO_CLOCKS_MHZ_X10 / 10, LCD_PIO_CLOCKS_MHZ_X10 % 10);
#endif
    clock_report();
    printf("  frames timed         : %u scripted frames (seed 1) at full speed, each until its last pixel left\n", n);
    printf("  frame time           : avg %u us, worst %u us (frame %u)\n", (unsigned)(sum_frame / n), worst, worst_f);
    printf("  fps (paced to %d)     : avg frame %.1f fps, worst frame %.1f fps\n", TARGET_FPS, 1e6 / (double)(sum_frame / n) > TARGET_FPS ? (double)TARGET_FPS : 1e6 / (double)(sum_frame / n),
           1e6 / worst > TARGET_FPS ? (double)TARGET_FPS : 1e6 / worst);
    printf("  frames over 33.3 ms  : %u of %u\n", over, n);
    printf("  histogram (ms)       : <20 %u | <25 %u | <30 %u | <33 %u | <40 %u | <50 %u | <67 %u | more %u\n", hist[0], hist[1], hist[2], hist[3], hist[4], hist[5], hist[6], hist[7]);
    printf("  update / draw (avg)  : %u us / %u us\n", (unsigned)(sum_upd / n), (unsigned)(sum_draw / n));
    printf("  game_init            : %u us\n", init_us);
    printf("  whole run            : %u us for %d frames = %.1f fps unpaced\n", total, BENCH_FRAMES, BENCH_FRAMES * 1e6 / total);
    unsigned t_save = time_us_32();
    game_suspend();
    printf("  a save (game_suspend): %u us\n", (unsigned)(time_us_32() - t_save));
    fs_stats_t fs = fs_stats();
    unsigned s_sectors = fs.sectors, s_live = fs.live, s_stale = fs.stale, s_blank = fs.blank, s_writes = fs.writes, s_erases = fs.erases;
    printf("  save store           : %u sectors, %u live, %u stale, %u blank; %u writes, %u erases\n", s_sectors, s_live, s_stale, s_blank, s_writes, s_erases);
    printf("  QEMU said (make cpu-lk): avg 6.32 M, worst 10.43 M instructions a frame: cycles per instruction = %.2f avg (one core: frame time x %u MHz / 6.32 M)\n",
           (double)(sum_frame / n) * (double)(clock_get_hz(clk_sys) / 1000000) / 6.32e6 * (two_cores ? 2.0 : 1.0), (unsigned)(clock_get_hz(clk_sys) / 1000000));
    printf("  frame times (us), 60 in a row from frame 100:");
    for (int i = 100; i < 160 && i < BENCH_FRAMES; i++) printf("%s%u", i % 12 == 4 ? "\n    " : " ", ft[i - 100]);
#ifdef BENCH_SAMPLE
    sample_print();
#endif
    printf("\n=== done ===\n");
}
#endif

#ifdef LK_MEASURE
/* The measuring build (games/lightkeep src/measure.c): what the game's measure.h asks of the host. The 4 watchdog scratch words 0-3 survive
   watchdog_reboot (4-7 are the SDK's own). Nothing here touches the flash. */
static uint32_t main_t0_us;
uint32_t measure_us(void) { return time_us_32(); }
void measure_reboot(void) { watchdog_reboot(0, 0, 10); for (;;) { } }
uint32_t measure_scratch_get(int i) { return watchdog_hw->scratch[i]; }
void measure_scratch_set(int i, uint32_t v) { watchdog_hw->scratch[i] = v; }
bool measure_connected(void) { return stdio_usb_connected(); }
#endif

static uint8_t main_stack[16384] __attribute__((aligned(8)));    /* the game's stack: the chip's own is 4 KB */
static void main_loop(void) __attribute__((noreturn));

int main(void)
{
#ifdef LK_MEASURE
    main_t0_us = time_us_32();
#endif
#if CPU_MHZ > 150
    /* the core voltage first, then the clock. 1.10 V (the chip's default) is enough to 250 MHz; 300 needs 1.15 V; past that 1.30 V.
       The flash clock is the system clock over the QMI divider the boot ROM left (4: 62.5 MHz at 250, under the flash's 133 MHz). */
#if CPU_MHZ <= 250
    vreg_set_voltage(VREG_VOLTAGE_1_10);
#elif CPU_MHZ <= 300
    vreg_set_voltage(VREG_VOLTAGE_1_15);
#else
    vreg_set_voltage(VREG_VOLTAGE_1_30);
#endif
    sleep_ms(2);
    sys_clock_ok = set_sys_clock_khz(CPU_MHZ * 1000, true);
#endif
    stdio_init_all();
    svc_pico_init();
#ifndef LINK_KEYS
    input_init();                                         /* with keys from the Mac no pads are wired, and their pins are the screen's */
#endif
    lcd_init();
    dma_init();
    audio_init();
#if !defined(LINK) && !defined(LINK_KEYS)
    clock_report();
#endif
    multicore_launch_core1_with_stack(core1_main, (uint32_t *)core1_stack, sizeof core1_stack);

    __asm volatile("msr msp, %0\n\tbx %1" : : "r"(main_stack + sizeof main_stack), "r"(main_loop));   /* from here on the big stack */
    __builtin_unreachable();
}

#ifdef LINK_KEYS
/* The picture stays on the board's screen: the window gets only the frame's end, and sends the next keys. */
static uint32_t link_us[2];
static void link_packet(int type, const void *head, int n)
{
    char h[4] = {UL_MAGIC[0], UL_MAGIC[1], UL_MAGIC[2], (char)type};
    stdio_usb.out_chars(h, 4);
    stdio_usb.out_chars(head, n);
}
#endif

#if defined(LINK) || defined(LINK_KEYS)
/* The newest input from the Mac; false if none came in wait_us. (The window asks again after a second of silence,
   so two can be waiting: taking the last one keeps it one frame behind, not two.) */
static bool link_read(input_t *in, uint32_t wait_us)
{
    static uint8_t buf[sizeof(input_t)];
    static int at = -2;                                   /* -2, -1: looking for the two marks */
    bool got = false;
    for (uint32_t t = time_us_32();;) {
        int c = getchar_timeout_us(wait_us ? 100 : 0);
        if (c < 0) { if (time_us_32() - t >= wait_us) return got; continue; }
        if (at == -2) at = c == UL_IN0 ? -1 : -2;
        else if (at == -1) at = c == UL_IN1 ? 0 : -2;
        else {
            buf[at++] = (uint8_t)c;
            if (at == (int)sizeof buf) { at = -2; memcpy(in, buf, sizeof buf); got = true; wait_us = 0; t = time_us_32(); }
        }
    }
}

/* The board has no speaker here: the samples made since the last frame (the ring holds 11-bit PWM values, centred on 1024,
   mono) go to the Mac with the frame. The ring is 2,048 deep and the DMA keeps 1,024 queued, so a frame under ~1 s is whole. */
static void link_audio(void)
{
#if !defined(AUDIO_STEREO_OUT)
    static uint32_t sent;
    uint32_t n = (awr - sent) & (AUDIO_RING - 1);
    if (n > 1024) { sent = (awr - 1024) & (AUDIO_RING - 1); n = 1024; }     /* far behind: keep the newest */
    uint16_t an = (uint16_t)n;
    int16_t s[256];
    if (!an) return;
    link_packet(UL_AUDIO, &an, 2);
    while (n) {
        uint32_t c = n < 256 ? n : 256;
        for (uint32_t i = 0; i < c; i++) s[i] = (int16_t)(((int)aring[(sent + i) & (AUDIO_RING - 1)] - 1024) * 32);
        stdio_usb.out_chars((const char *)s, (int)c * 2);
        sent = (sent + c) & (AUDIO_RING - 1);
        n -= c;
    }
#endif
}

/* The game runs only while the Mac window plays it. When the window goes away it saves and restarts, so the next
   window starts from the title with a whole picture. */
__attribute__((unused)) static void link_loop(void)
{
    world_progressive = 1;
    game_init();
    input_t in;
#ifdef LINK_KEYS
    memset(&in, 0, sizeof in);
    frame(&in);                                           /* the title is on the screen before any window: the wiring check */
#endif
    while (!link_read(&in, 100000)) { }
    uint16_t prev = 0;
    for (uint32_t next = time_us_32();;) {
        in.pressed = (uint16_t)(in.held & ~prev);
        prev = in.held;
        uint32_t t0 = time_us_32();
        link_us[0] = link_us[1] = 0;
        frame(&in);
        frame_no++;
#if !defined(LINK) && !defined(LINK_KEYS)
        if (frame_no == 150) clock_report();                      /* the Mac's terminal is attached by now */
#endif
        t_frame = time_us_32() - t0;
        ul_end_t e = {frame_no, t_update, t_draw, t_frame, (uint32_t)game_wants_text(), link_us[0] + link_us[1]};
        link_audio();
        link_packet(UL_END, &e, sizeof e);
        next += FRAME_BUDGET_US;
        flash_tick(next);
        if ((int32_t)(next - time_us_32()) < 0) next = time_us_32();
        while ((int32_t)(next - time_us_32()) > 0) { }
        if (!link_read(&in, 3000000)) {                   /* the window is gone (or stopped for 3 s) */
            game_suspend();
#ifdef LINK_KEYS
            /* the screen is the board's own: the game's wallpaper stays on it (game_suspend left it up) until a window comes back */
            memset(&in, 0, sizeof in);
            for (uint32_t w = time_us_32(); !link_read(&in, 0);) {
                frame(&in);
                w += FRAME_BUDGET_US;
                while ((int32_t)(w - time_us_32()) > 0) { }
            }
#endif
            watchdog_reboot(0, 0, 10);
            for (;;) { }
        }
    }
}
#endif

static void main_loop(void)
{
#ifdef LK_MEASURE
    {
    /* the game's own loop with no keys and no window: the measuring run (measure.c) drives it and prints when a terminal is open */
    world_progressive = 1;
    game_init();
    measure_boot(main_t0_us);
    {                                                      /* what one mark costs: 20000 of them (inside a pretend frame) */
        uint32_t t = time_us_32();
        mp_t = t; mp_cur = MP_OTHER; mp_on = true;
        for (int i = 0; i < 20000; i++) mp_to(MP_OTHER);
        mp_on = false;
        measure_probe((time_us_32() - t) / 20u);           /* us x 1000 / 20000 = ns */
    }
    uint32_t next = time_us_32(), flash_us = 0;
    for (;;) {
        input_t in;
        measure_input(&in);
        uint32_t t0 = time_us_32();
        frame(&in);                                        /* (frame() started the marks at its t0, a few cycles after this one) */
        MP_TO(MP_SPI);
        wait_sent();                                       /* the frame is on the glass, as bench() times it */
        MP_TO(MP_OTHER);
        mp_on = false;
        frame_no++;
        t_frame = time_us_32() - t0;
        mp[MP_FLASH] = flash_us;
        mp[MP_C1JOB] = mp1[MP_C1JOB]; mp[MP_C1DRAW] = mp1[MP_C1DRAW]; mp[MP_C1SPI] = mp1[MP_C1SPI];
        measure_frame_done(t_frame, mp, mp_marks);
        next += FRAME_BUDGET_US;
        int32_t wait = (int32_t)(next - time_us_32());
        if (wait < -(int32_t)FRAME_BUDGET_US) next = time_us_32();
        uint32_t tf = time_us_32();
        flash_tick(next);                                  /* as the play loop: the save store's erased sectors in the time left */
        flash_us = time_us_32() - tf;
        while ((int32_t)(next - time_us_32()) > 0) { audio_pump(); }
    }
    }
#endif
#if (defined(LINK) || defined(LINK_KEYS)) && !defined(BENCH) && !defined(LK_MEASURE)      /* the benchmark plays itself: no window */
    link_loop();
#endif
#ifdef BENCH
    for (uint32_t t = time_us_32(); time_us_32() - t < 5000000u;) {      /* a '1' on USB: one core */
        int c = getchar_timeout_us(100000);
        if (c == '1') { two_cores = false; break; }
        if (c == '2') break;
    }
    bench();
    for (;;) { serial_poll(); sleep_ms(50); }
#else
    world_progressive = 1;
    game_init();
    uint32_t next = time_us_32();
    uint16_t prev = 0;
    for (;;) {
        input_t in = read_input();
        in.pressed = (uint16_t)(in.held & ~prev);
        prev = in.held;
        uint32_t t0 = time_us_32();
        frame(&in);
        frame_no++;
        t_frame = time_us_32() - t0;
        serial_poll();
        next += FRAME_BUDGET_US;
        flash_tick(next);                                             /* the save store's erased sectors, in the time the frame leaves */
        int32_t wait = (int32_t)(next - time_us_32());
        if (wait < -(int32_t)FRAME_BUDGET_US) next = time_us_32();    /* far behind: do not try to catch up */
        while ((int32_t)(next - time_us_32()) > 0) { audio_pump(); sticks_poll(); }
    }
#endif
}
