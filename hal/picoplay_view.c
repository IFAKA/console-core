/*
 * picoplay_view.c - `build/pico-play`: play the game on the Mac with the real Pico 2 binary (hal_picoplay.c, the
 * Cortex-M33 code) running under QEMU, shown in a window at the speed the Pico 2 would run it.
 *
 * It makes two FIFOs, starts qemu as a child, and each frame: sends the keys, reads back the strips the game
 * drew and its instruction counts, and then waits until the Pico would have finished that frame before showing
 * it. The Pico's frame time is modelled as hal_qemu.c does it (that file's out_fps_line): the CPU time is
 * instructions x cycles-per-instruction at the clock; the update and the sound run on one core, the drawing is
 * split over the two cores; the LCD transfer (the dirty rects over the SPI link) overlaps the drawing, so a frame
 * takes the longer of the two, and never less than the 30 fps target. A frame the Pico would be slow on is slow
 * here too: nothing is dropped to catch up. If QEMU itself is slower than the Pico would be, the frame is late.
 *
 * Keys are those of hal_sdl.c's LIGHTKEEP build (W A S D, mouse, Space, Shift, E, Esc = pause ...).
 * Live status in the window title and, once a second, build/log/pico-play.log.
 *
 *   --cpi X (4.4, update and sound)   --cpi-draw X (1.5, drawing: its hot code is in SRAM)   --mhz N (the clock the game was built for, the board's 250)   --cores 1|2 (2)   --free (no pacing)   --seed N   --frames N   --csv PATH (a line a frame; with --serial: "frame frame_us update_us draw_us link_us bytes_so_far")   --stall S (exit 1 when the board is silent for S s; 60 with --headless, else off)   --skip N (the frame-time summary leaves out the first N frames)
 *   --no-capture (a click never takes the mouse)   --script (the seeded test input instead of keys)   --headless (no window, no pacing)   --ppm PATH
 *   --keys "F:BTN,..." (no window input: BTN is held on frame F; UP DOWN LEFT RIGHT A B X Y START SELECT L R)
 *        F may be a range "F-G" (held on frames F to G); a stick is "F-G:LY=127" (LX LY RX RY are -127..127, MX MY the
 *        mouse; held over the range, 0 elsewhere). Example: "0-159:LY=127,200-210:A" walks forward, then taps A.
 *   --plugin SPEC (or env PICOPLAY_PLUGIN): a QEMU TCG plugin, "path.so,arg=1,..", put on qemu's command line;
 *        ./prof.sh uses it to count the drawing's instructions (hal/qemu/prof_plugin.c)
 *   --hash PATH: one line per frame, "FRAME CRC32", the CRC of the whole shown screen after that frame; two runs
 *        draw the same picture exactly when their files are equal (./prof.sh --same)
 *   --elf PATH (build/picoplay.elf)   --log PATH   --scale N (3)   --native (the original 320x240, = --scale 1)
 *
 *   --serial [PORT]: no QEMU: the game runs on a real Pico 2 (built with -DLINK=ON; core/usblink.h) and this window shows it
 *        and sends it the keys. PORT defaults to the first /dev/cu.usbmodem*. The board's sound (UL_AUDIO) is played. PICO.md, "Play over USB".
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <errno.h>
#include <fcntl.h>
#include <glob.h>
#include <termios.h>
#include <poll.h>
#include <signal.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <SDL.h>
#include "picoplay.h"
#include "usblink.h"
#include "testinput.h"
#include "focus_mac.h"

/* Cycles per instruction: 4.4 measured on arcsim-gem5's Pico 2 model (flash cache, banked SRAM, M33 timing) over 9 game
 * frames, seed 1, 2026-10-22: 103.5 M cycles for 23.4 M instructions. The code runs from flash and the hot drawing code
 * is far bigger than the 16 KB cache (9.15 M misses, ~60% of the time). Start-up code measured 1.67-1.8. */
static int mhz_given;                                /* --mhz was on the command line */
static double cpi = 4.4, cpi_draw = 1.5, mhz = CPU_MHZ;   /* update and sound run from flash (4.4); the drawing's hot code runs from SRAM (1.5: gem5, PICO.md) */
static int cores = 2, free_run, script, headless, scale = 3;
static const char *keys_arg;          /* --keys: "FRAME:BUTTON,..." taps (see the top) */
static unsigned seed = 1, max_frames, skip_frames;
static const char *csv_path;                         /* --csv: one line a frame, "frame update audio draw dirty-rects cpu_ms frame_ms job" */
static FILE *csvf;
#define FT_MAX 100000
static float ft_ms[FT_MAX];                          /* each frame's modelled time (the summary's median and worst 5%) */
static int cmp_f(const void *a, const void *b) { float x = *(const float *)a, y = *(const float *)b; return (x > y) - (x < y); }
static const char *const SCR_NAME[] = {"PLAY","TITLE","SLOTS","MODE","DELETE","SETTINGS","PAUSE","INV","GOALS","DEAD","END","DAILY","RACE","ALBUM","WARDROBE","ENTRY","PARENT","REST","CAMERA","PHOTOS","BYE","PLACES","GALLERY","NAMES","GIFT","TRAVEL","KEEP"};   /* menus.h's SC_* order */
static const char *plugin_spec, *hash_path;
static const char *rawseq_path; static FILE *rawseqf;   /* --rawseq PATH: every frame's screen, 320x240 rgb24, appended (frame n = bytes n*230400) */
static int serial;                                   /* --serial: the board is real */
static const char *port;
static const char *ppm_path, *elf = "build/picoplay.elf", *log_path = "build/log/pico-play.log";

static uint16_t lcd[SCREEN_W * SCREEN_H];
static pid_t child;
static int fd_in = -1, fd_out = -1, got_hello;
static char dir[64];
static volatile sig_atomic_t running = 1;
static double stall_s = -1;                                  /* --stall S: give up when the board says nothing for S seconds (default 60 headless, off in a window) */
static unsigned cur_frame;
static int stalled;

static double now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000.0 + t.tv_nsec / 1e6;
}

/* ---------- the emulated board ---------- */

static int child_alive(void)
{
    int st;
    return child > 0 && waitpid(child, &st, WNOHANG) == 0;
}

static void die(const char *why)
{
    fprintf(stderr, "pico-play: %s\n", why);
    running = 0;
}

static void cleanup(void)
{
    if (fd_in >= 0) { close(fd_in); fd_in = -1; }            /* the guest sees the end and exits */
    for (int i = 0; i < 100 && child_alive(); i++) usleep(10000);
    if (child_alive()) { kill(child, SIGKILL); waitpid(child, NULL, 0); }
    child = 0;
    if (fd_out >= 0) close(fd_out);
    if (dir[0]) {
        char p[96];
        snprintf(p, sizeof p, "%s/in", dir); unlink(p);
        snprintf(p, sizeof p, "%s/out", dir); unlink(p);
        snprintf(p, sizeof p, "%s/env", dir); unlink(p);
        rmdir(dir);
    }
}

static void on_signal(int s) { (void)s; running = 0; }
static void on_alarm(int s) { (void)s; }

/* The LK_DEV_* variables this window was started with go to "env" in the FIFO directory, for a pico-play-dev guest (hal_picoplay.c pp_dev_env). */
static void write_dev_env(void)
{
    static const char *const names[] = { "LK_DEV_START", "LK_DEV_SEED", "LK_DEV_NIGHT", "LK_DEV_MOON", "LK_DEV_FOOD", "LK_DEV_AT", "LK_DEV_HEAL", "LK_DEV_PANEL" };
    char p[96];
    snprintf(p, sizeof p, "%s/env", dir);
    FILE *f = fopen(p, "w");
    if (!f) return;
    for (size_t i = 0; i < sizeof names / sizeof *names; i++) { const char *v = getenv(names[i]); if (v && *v) fprintf(f, "%s=%s\n", names[i], v); }
    fclose(f);
}

static int start_qemu(void)
{
    char p[96], semi[128];
    snprintf(dir, sizeof dir, "/tmp/lkplay-XXXXXX");
    if (!mkdtemp(dir)) { dir[0] = 0; return 0; }
    snprintf(p, sizeof p, "%s/in", dir);  if (mkfifo(p, 0600)) return 0;
    snprintf(p, sizeof p, "%s/out", dir); if (mkfifo(p, 0600)) return 0;
    snprintf(semi, sizeof semi, "enable=on,target=native,arg=%s", dir);
    write_dev_env();
    snprintf(p, sizeof p, "%s/out", dir);
    fd_out = open(p, O_RDONLY | O_NONBLOCK | O_CLOEXEC);                 /* our reading end first, so the guest's open of it never waits */
    child = fork();
    if (child < 0) return 0;
    if (child == 0) {
        const char *av[24]; int n = 0;
        av[n++] = "qemu-system-arm";
        if (plugin_spec) { av[n++] = "-plugin"; av[n++] = plugin_spec; }
        av[n++] = "-M"; av[n++] = "mps2-an505"; av[n++] = "-display"; av[n++] = "none"; av[n++] = "-monitor"; av[n++] = "none";
        av[n++] = "-serial"; av[n++] = "none"; av[n++] = "-semihosting-config"; av[n++] = semi; av[n++] = "-icount"; av[n++] = "shift=0";
        av[n++] = "-kernel"; av[n++] = elf; av[n] = NULL;
        execvp("qemu-system-arm", (char *const *)av);
        perror("qemu-system-arm");
        _exit(127);
    }
    snprintf(p, sizeof p, "%s/in", dir);                     /* the guest opens "in" first: open our end, which waits for it */
    struct sigaction sa = {0};                               /* (macOS lets a non-blocking open fail while the reader waits) */
    sa.sa_handler = on_alarm;                                /* no SA_RESTART: the alarm interrupts the open */
    sigaction(SIGALRM, &sa, NULL);
    alarm(20);                                               /* qemu did not start */
    fd_in = open(p, O_WRONLY);
    alarm(0);
    return fd_in >= 0;
}

/* Read n bytes from the guest; before its hello a FIFO with no writer yet reads as the end, so wait for it. */
static int rd(void *p, size_t n)
{
    uint8_t *b = p;
    double t_wait = now_ms();
    while (n) {
        if (got_hello) {                                     /* (the pipe is blocking by now: wait in slices, so a silent board is noticed) */
            struct pollfd pf = { fd_out, POLLIN, 0 };
            if (poll(&pf, 1, 100) == 0) {
                if (!child_alive() || !running) return 0;
                if (stall_s > 0 && now_ms() - t_wait > stall_s * 1000.0) {
                    fprintf(stderr, "pico-play: stalled at frame %u (no reply from the emulated board for %.0f s)\n", cur_frame, stall_s);
                    stalled = 1; running = 0;
                    return 0;
                }
                continue;
            }
        }
        ssize_t k = read(fd_out, b, n);
        if (k > 0) { b += k; n -= (size_t)k; continue; }
        if (k < 0 && errno != EAGAIN && errno != EINTR) return 0;
        if (!child_alive() || !running) return 0;
        if (k == 0 && got_hello) return 0;                   /* the guest closed its end: it is gone */
        usleep(500);
        if (stall_s > 0 && now_ms() - t_wait > stall_s * 1000.0) {      /* qemu alive but silent (once seen idle at 0 % CPU for 55 min) */
            fprintf(stderr, "pico-play: stalled at frame %u (no reply from the emulated board for %.0f s)\n", cur_frame, stall_s);
            stalled = 1; running = 0;
            return 0;
        }
    }
    return 1;
}

/* ---------- the Pico's frame time ---------- */

/* The board drives its LCD over an 8-bit 8080 bus from a PIO program (pico/lcd8080.pio), not SPI: one pixel
 * (2 bytes) takes 183 ns, so a whole 320x240 screen takes 76,800 x 183 ns = 14.1 ms (a 40 MHz SPI, SPI_HZ's
 * default, would take 30.7 ms). 183 ns a pixel is 16 bits / 87 MHz, the firmware's LCD_LINK_HZ (pico/CMakeLists.txt),
 * which it passes to the planner as SPI_HZ. This model uses that link, and leaves SPI_HZ alone for the other hosts. */
#ifndef LCD_LINK_HZ                                        /* the board's SPI screen at 250 MHz: 250 / 4 = 62.5 MHz (pico/board.cmake LCD_SPI_REAL_HZ); --link-hz 37500000 is a 150 MHz chip, 87000000 the 8-bit bus */
#define LCD_LINK_HZ 62500000u
#endif
static double link_hz = LCD_LINK_HZ;

static double bus_ms(const rect_t *r, int n)                /* = budget_bus_us at the board's link, summed over the dirty rects */
{
    double us = 0;
    for (int i = 0; i < n; i++)
        if (r[i].w > 0 && r[i].h > 0) us += (double)r[i].w * r[i].h * 16.0 * 1e6 / link_hz + SPI_RECT_OVERHEAD_US;
    return us / 1000.0;
}

/* ---------- keys: hal_sdl.c's LIGHTKEEP mapping ---------- */

static SDL_Window *win;
static SDL_Renderer *ren;
static SDL_Texture *tex;
static SDL_AudioDeviceID audio_dev;
static int text_on, ntyped, ignore_click;
static char typed[16];

static int8_t axis8(int v) { return (int8_t)(v > 127 ? 127 : v < -127 ? -127 : v); }

static void text_mode(int on)
{
    if (on == text_on) return;
    text_on = on;
    ntyped = 0;
    if (on) SDL_StartTextInput(); else SDL_StopTextInput();
}

static void text_in(const char *s)
{
    for (; *s; s++) {
        char c = *s >= 'a' && *s <= 'z' ? (char)(*s - 32) : *s;
        if (((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == ' ') && ntyped < (int)sizeof typed) typed[ntyped++] = c;
    }
}

static int no_capture;                                  /* --no-capture: a click never takes the mouse (a game that is played on the keyboard) */
static input_t read_keys(void)
{
    uint16_t tap = 0;
    int f3 = 0;
    SDL_Event e;
    input_t in = {0};
    while (SDL_PollEvent(&e)) {
        if (e.type == SDL_QUIT) running = 0;
        if (e.type == SDL_TEXTINPUT && text_on) text_in(e.text.text);
        if (text_on && e.type == SDL_KEYDOWN && !e.key.repeat && e.key.keysym.sym == SDLK_ESCAPE) { tap |= BTN_SELECT; continue; }
        if (e.type == SDL_MOUSEBUTTONDOWN && !no_capture && !SDL_GetRelativeMouseMode()) {
            SDL_SetRelativeMouseMode(SDL_TRUE);
            SDL_GetRelativeMouseState(NULL, NULL);
            ignore_click = 1;
        }
        if (e.type == SDL_KEYDOWN && !e.key.repeat && e.key.keysym.sym == SDLK_F3) f3 = 1;   /* the developer readout (pico-play-dev guests; others ignore it) */
        if (e.type == SDL_MOUSEWHEEL) {
            int d = e.wheel.y ? e.wheel.y : -e.wheel.x;
            tap |= d > 0 ? BTN_X | BTN_WHEEL : d < 0 ? BTN_Y | BTN_WHEEL : 0;
        }
        if (e.type == SDL_KEYDOWN && !e.key.repeat && e.key.keysym.sym == SDLK_ESCAPE) {
            tap |= BTN_START;
            SDL_SetRelativeMouseMode(SDL_FALSE);
        }
    }
    const Uint8 *k = SDL_GetKeyboardState(NULL);
    in.kbm = (uint8_t)(1 | (f3 ? 2 : 0));
    if (text_on) {
        if (ntyped) { in.text = typed[0]; memmove(typed, typed + 1, (size_t)--ntyped); }
        if (k[SDL_SCANCODE_UP])        in.held |= BTN_UP;
        if (k[SDL_SCANCODE_DOWN])      in.held |= BTN_DOWN;
        if (k[SDL_SCANCODE_LEFT])      in.held |= BTN_LEFT;
        if (k[SDL_SCANCODE_RIGHT])     in.held |= BTN_RIGHT;
        if (k[SDL_SCANCODE_RETURN])    in.held |= BTN_START;
        if (k[SDL_SCANCODE_BACKSPACE]) in.held |= BTN_B;
        if (k[SDL_SCANCODE_TAB])       in.held |= (k[SDL_SCANCODE_LSHIFT] || k[SDL_SCANCODE_RSHIFT]) ? BTN_KEY_L : BTN_KEY_R;
        in.held |= tap;
        SDL_GetRelativeMouseState(NULL, NULL);
        return in;
    }
    int mx = 0, my = 0;
    uint32_t mouse = SDL_GetRelativeMouseState(&mx, &my);
    if (!SDL_GetRelativeMouseMode()) { mx = my = 0; mouse = 0; }
    if (ignore_click && !mouse) ignore_click = 0;
    if (ignore_click) mouse = 0;
    in.lx = axis8((k[SDL_SCANCODE_D] ? 127 : 0) - (k[SDL_SCANCODE_A] ? 127 : 0));
    in.ly = axis8((k[SDL_SCANCODE_W] ? 127 : 0) - (k[SDL_SCANCODE_S] ? 127 : 0));
    in.mx = (int16_t)mx; in.my = (int16_t)my;
    if (k[SDL_SCANCODE_UP] || k[SDL_SCANCODE_F])         in.held |= BTN_UP;
    if (k[SDL_SCANCODE_DOWN] || k[SDL_SCANCODE_G])       in.held |= BTN_DOWN;
    if (k[SDL_SCANCODE_LEFT])                            in.held |= BTN_LEFT;
    if (k[SDL_SCANCODE_RIGHT])                           in.held |= BTN_RIGHT;
    if (k[SDL_SCANCODE_SPACE] || k[SDL_SCANCODE_RETURN]) in.held |= BTN_A;
    if (k[SDL_SCANCODE_LSHIFT] || k[SDL_SCANCODE_RSHIFT]) in.held |= BTN_SNEAK;
    if (k[SDL_SCANCODE_Z] || k[SDL_SCANCODE_X])          in.held |= BTN_X;
    if (k[SDL_SCANCODE_C])                               in.held |= BTN_Y;
    if (k[SDL_SCANCODE_B] || k[SDL_SCANCODE_BACKSPACE]) in.held |= BTN_B;      /* B: back, help (the pad B) */
    if (mouse & SDL_BUTTON(SDL_BUTTON_LEFT))             in.held |= BTN_R;
    if (mouse & SDL_BUTTON(SDL_BUTTON_RIGHT))            in.held |= BTN_L;
    if (k[SDL_SCANCODE_E] || k[SDL_SCANCODE_H] || k[SDL_SCANCODE_TAB]) in.held |= BTN_SELECT;
    if (k[SDL_SCANCODE_M])                               in.held |= BTN_SNEAK;      /* (KYAN: M is sound) */
    if (k[SDL_SCANCODE_Q])                               in.held |= BTN_KEY_L;
    if (k[SDL_SCANCODE_R])                               in.held |= BTN_KEY_R;
    in.held |= tap;
    return in;
}

/* ---------- the run ---------- */

static uint32_t crc32_screen(void)
{
    static uint32_t tab[256];
    if (!tab[1]) for (uint32_t i = 0; i < 256; i++) { uint32_t c = i; for (int k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1; tab[i] = c; }
    uint32_t c = 0xFFFFFFFFu;
    for (int i = 0; i < SCREEN_W * SCREEN_H; i++) { c = tab[(c ^ lcd[i]) & 255] ^ (c >> 8); c = tab[(c ^ (lcd[i] >> 8)) & 255] ^ (c >> 8); }
    return ~c;
}

static void write_ppm(const char *path)
{
    FILE *f = fopen(path, "wb");
    if (!f) { perror(path); return; }
    fprintf(f, "P6\n%d %d\n255\n", SCREEN_W, SCREEN_H);
    for (int i = 0; i < SCREEN_W * SCREEN_H; i++) {
        uint16_t c = lcd[i];
        uint8_t rgb[3] = { (uint8_t)((c >> 11) * 255 / 31), (uint8_t)(((c >> 5) & 63) * 255 / 63), (uint8_t)((c & 31) * 255 / 31) };
        fwrite(rgb, 1, 3, f);
    }
    fclose(f);
}

static void write_raw(FILE *f)
{
    static uint8_t buf[SCREEN_W * SCREEN_H * 3];
    for (int i = 0; i < SCREEN_W * SCREEN_H; i++) {
        uint16_t c = lcd[i];
        buf[3 * i] = (uint8_t)((c >> 11) * 255 / 31); buf[3 * i + 1] = (uint8_t)(((c >> 5) & 63) * 255 / 63); buf[3 * i + 2] = (uint8_t)((c & 31) * 255 / 31);
    }
    fwrite(buf, 1, sizeof buf, f);
}

static int num_arg(int argc, char **argv, int *i, double *out)
{
    if (*i + 1 >= argc) { fprintf(stderr, "pico-play: %s needs a value\n", argv[*i]); exit(2); }
    *out = atof(argv[++*i]);
    return 1;
}

/* The frame's input: --keys, --script or the window's keys. */
static input_t next_input(unsigned frame, testinput_t *ti, int wants_text)
{
    input_t in;
    if (keys_arg) {
        in = (input_t){0}; in.kbm = 1;
        static const char *nm[] = {"UP","DOWN","LEFT","RIGHT","A","B","START","SELECT","X","Y","L","R"};
        static const char *sn[] = {"LX","LY","RX","RY","MX","MY"};
        for (const char *q = keys_arg; *q; ) {
            unsigned f = (unsigned)strtoul(q, (char **)&q, 10), g = f;
            if (*q == '-') { q++; g = (unsigned)strtoul(q, (char **)&q, 10); }
            if (*q == ':') q++;
            int on = frame >= f && frame <= g, done = 0;
            for (int b = 0; b < 6 && !done; b++) {
                size_t n = strlen(sn[b]);
                if (strncmp(q, sn[b], n) || q[n] != '=') continue;
                int v = atoi(q + n + 1);
                if (on) switch (b) { case 0: in.lx = (int8_t)v; break; case 1: in.ly = (int8_t)v; break; case 2: in.rx = (int8_t)v; break; case 3: in.ry = (int8_t)v; break; case 4: in.mx = (int16_t)v; break; default: in.my = (int16_t)v; }
                done = 1;
            }
            for (int b = 0; b < 12 && !done; b++) {
                size_t n = strlen(nm[b]);
                if (!strncmp(q, nm[b], n) && (q[n] == ',' || !q[n])) { if (on) in.held |= (uint16_t)(1u << b); break; }
            }
            while (*q && *q != ',') q++;
            if (*q == ',') q++;
        }
    }
    else if (script) { in = testinput_next(ti); }
    else { text_mode(wants_text); in = headless ? (input_t){0} : read_keys(); }
    return in;
}

static int open_window(const char *title)
{
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO) != 0) { fprintf(stderr, "SDL: %s\n", SDL_GetError()); return 0; }
    win = SDL_CreateWindow(title, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                           SCREEN_W * scale, SCREEN_H * scale, 0);    /* never always-on-top */
    ren = SDL_CreateRenderer(win, -1, 0);                             /* no vsync: it would jitter the pacing */
    if (ren) SDL_RenderSetLogicalSize(ren, SCREEN_W, SCREEN_H);
    if (ren) tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_RGB565, SDL_TEXTUREACCESS_STREAMING, SCREEN_W, SCREEN_H);
    if (!win || !ren || !tex) { fprintf(stderr, "SDL: %s\n", SDL_GetError()); return 0; }
    SDL_AudioSpec want = {0}, have;
    want.freq = AUDIO_HZ; want.format = AUDIO_S16SYS; want.channels = 1; want.samples = 512;
    if (!free_run && (audio_dev = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0))) SDL_PauseAudioDevice(audio_dev, 0);
    SDL_StopTextInput();
    SDL_RaiseWindow(win); focus_app();
    return 1;
}

static void show(void)
{
    SDL_UpdateTexture(tex, NULL, lcd, SCREEN_W * 2);
    SDL_RenderClear(ren);
    SDL_RenderCopy(ren, tex, NULL, NULL);
    SDL_RenderPresent(ren);
}

/* ---------- a real board on the USB serial port (--serial) ---------- */

static uint8_t lbuf[8192];
static size_t lat, lend;
static uint64_t link_bytes;

/* n bytes from the port; 0 when it says nothing for a second (the caller asks again) or is gone. */
static int link_get(void *p, size_t n)
{
    uint8_t *b = p;
    while (n) {
        if (lat == lend) {
            struct pollfd pf = { fd_out, POLLIN, 0 };
            double t = now_ms();
            while (poll(&pf, 1, 100) == 0)
                if (!running || now_ms() - t > 1000) return 0;
            ssize_t k = read(fd_out, lbuf, sizeof lbuf);
            if (k <= 0) {
                if (k < 0 && (errno == EAGAIN || errno == EINTR)) continue;
                die("the Pico is gone from the USB port");
                return 0;
            }
            lat = 0; lend = (size_t)k; link_bytes += (uint64_t)k;
        }
        size_t c = lend - lat < n ? lend - lat : n;
        memcpy(b, lbuf + lat, c);
        lat += c; b += c; n -= c;
    }
    return 1;
}

/* Packets until the frame's end. Bytes that are not a packet (or a damaged one) are skipped up to the next mark. */
static int link_frame(ul_end_t *end)
{
    static uint16_t px[SCREEN_W * SCREEN_H];
    int m = 0;
    uint8_t c;
    while (link_get(&c, 1)) {
        if (m < 3) { m = c == (uint8_t)UL_MAGIC[m] ? m + 1 : c == (uint8_t)UL_MAGIC[0]; continue; }
        m = 0;
        if (c == UL_END) return link_get(end, sizeof *end);
        if (c == UL_AUDIO) {
            static int16_t snd[2048];
            uint16_t n;
            if (!link_get(&n, 2)) return 0;
            if (n > 2048 || !link_get(snd, (size_t)n * 2)) continue;
            if (audio_dev) {
                if (SDL_GetQueuedAudioSize(audio_dev) > (Uint32)AUDIO_HZ * 2) SDL_ClearQueuedAudio(audio_dev);
                SDL_QueueAudio(audio_dev, snd, (Uint32)n * 2);
            }
            continue;
        }
        if (c != UL_PART) continue;
        rect_t r;
        if (!link_get(&r, sizeof r)) return 0;
        if (r.x < 0 || r.y < 0 || r.w <= 0 || r.h <= 0 || r.x + r.w > SCREEN_W || r.y + r.h > SCREEN_H) continue;
        if (!ul_decode(px, (size_t)r.w * r.h, link_get)) continue;
        for (int y = 0; y < r.h; y++) memcpy(&lcd[(r.y + y) * SCREEN_W + r.x], px + y * r.w, (size_t)r.w * 2);
    }
    return 0;
}

static int open_port(void)
{
    static char found[64];
    if (!port) {
        glob_t g;
        if (glob("/dev/cu.usbmodem*", 0, NULL, &g) || !g.gl_pathc) { fprintf(stderr, "pico-play: no Pico on USB (no /dev/cu.usbmodem*)\n"); return 0; }
        snprintf(found, sizeof found, "%s", g.gl_pathv[0]); port = found;
        globfree(&g);
    }
    int fd = open(port, O_RDWR | O_NOCTTY | O_NONBLOCK);
    struct termios t;
    if (fd < 0 || tcgetattr(fd, &t)) { perror(port); return 0; }
    cfmakeraw(&t);
    t.c_cflag |= CLOCAL | CREAD;
    tcsetattr(fd, TCSANOW, &t);
    tcflush(fd, TCIOFLUSH);
    fd_in = fd_out = fd;
    return 1;
}

static int serial_run(void)
{
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
    if (!open_port()) return 1;
    if (!headless && !open_window("LIGHTKEEP on the Pico (waiting)")) return 1;
    testinput_t ti;
    testinput_init(&ti, seed);
    ul_end_t e = {0};
    unsigned frame = 0, n = 0, silent = 0;
    double sec = now_ms(), t_start = sec, draw_us = 0, up_us = 0, board_us = 0, worst_us = 0, send_us = 0;
    uint64_t bytes0 = 0, total_us = 0;
    uint32_t worst = 0, over = 0;
    while (running && (!max_frames || frame < max_frames)) {
        input_t in = next_input(frame, &ti, (int)e.wants_text);
        uint8_t msg[2 + sizeof in] = {UL_IN0, UL_IN1};
        memcpy(msg + 2, &in, sizeof in);
        if (write(fd_in, msg, sizeof msg) != (ssize_t)sizeof msg) { die("the Pico is gone from the USB port"); break; }
        if (!link_frame(&e)) {                                 /* a second of silence: it is still starting, or bytes were lost */
            if (++silent > 15) die("the Pico says nothing (build both from the same console-core: the board with -DLINK=ON, then `make build/pico-play`)");
            continue;
        }
        silent = 0;
        frame++; n++;
        if (csv_path && !csvf) csvf = fopen(csv_path, "w");
        if (csvf) fprintf(csvf, "%u %u %u %u %u %llu\n", frame, e.frame_us, e.update_us, e.draw_us, e.link_us, (unsigned long long)link_bytes);
        total_us += e.frame_us; board_us += e.frame_us; up_us += e.update_us; draw_us += e.draw_us; send_us += e.link_us;
        if (e.frame_us > worst_us) worst_us = e.frame_us;
        if (e.frame_us > worst) worst = e.frame_us;
        if (e.frame_us > 33300) over++;
        if (win) show();
        double t = now_ms();
        if (t - sec >= 1000 && n) {
            char title[256];
            snprintf(title, sizeof title, "LIGHTKEEP on the Pico | %.1f fps | frame %.1f ms (update %.1f, draw and send %.1f, of it %.1f on the cable), worst %.1f | %.0f KB/s",
                     1000.0 * n / (t - sec), board_us / n / 1000, up_us / n / 1000, draw_us / n / 1000, send_us / n / 1000, worst_us / 1000, (link_bytes - bytes0) / (t - sec));
            if (win) SDL_SetWindowTitle(win, title); else puts(title);
            sec = t; n = 0; board_us = up_us = draw_us = send_us = worst_us = 0; bytes0 = link_bytes;
        }
    }
    if (ppm_path) write_ppm(ppm_path);
    if (csvf) fclose(csvf);
    if (frame)
        printf("pico-play: %u frames on the Pico, %.1f fps; frame avg %.1f ms, worst %.1f ms, %u over 33.3 ms; %.1f KB a frame\n",
               frame, 1000.0 * frame / (now_ms() - t_start), total_us / 1000.0 / frame, worst / 1000.0, over, link_bytes / 1024.0 / frame);
    close(fd_out);
    if (win) SDL_Quit();
    return frame && (!max_frames || frame >= max_frames || !running) ? 0 : 1;
}

int main(int argc, char **argv)
{
    for (int i = 1; i < argc; i++) {
        double v;
        if (!strcmp(argv[i], "--cpi") && num_arg(argc, argv, &i, &v)) cpi = v;
        else if (!strcmp(argv[i], "--cpi-draw") && num_arg(argc, argv, &i, &v)) cpi_draw = v;
        else if (!strcmp(argv[i], "--mhz") && num_arg(argc, argv, &i, &v)) { mhz = v; mhz_given = 1; }
        else if (!strcmp(argv[i], "--link-hz") && num_arg(argc, argv, &i, &v)) link_hz = v;
        else if (!strcmp(argv[i], "--cores") && num_arg(argc, argv, &i, &v)) cores = v >= 2 ? 2 : 1;
        else if (!strcmp(argv[i], "--seed") && num_arg(argc, argv, &i, &v)) seed = (unsigned)v;
        else if (!strcmp(argv[i], "--csv") && i + 1 < argc) csv_path = argv[++i];
        else if (!strcmp(argv[i], "--skip") && num_arg(argc, argv, &i, &v)) skip_frames = (unsigned)v;
        else if (!strcmp(argv[i], "--frames") && num_arg(argc, argv, &i, &v)) max_frames = (unsigned)v;
        else if (!strcmp(argv[i], "--scale") && num_arg(argc, argv, &i, &v)) scale = v >= 1 ? (int)v : 1;
        else if (!strcmp(argv[i], "--native")) scale = 1;                  /* the Pico's own 320x240 pixels */
        else if (!strcmp(argv[i], "--free")) free_run = 1;
        else if (!strcmp(argv[i], "--script")) script = 1;
        else if (!strcmp(argv[i], "--keys") && i + 1 < argc) keys_arg = argv[++i];
        else if (!strcmp(argv[i], "--headless")) headless = 1;
        else if (!strcmp(argv[i], "--serial")) { serial = 1; if (i + 1 < argc && argv[i + 1][0] == '/') port = argv[++i]; }
        else if (!strcmp(argv[i], "--no-capture")) no_capture = 1;
        else if (!strcmp(argv[i], "--stall") && num_arg(argc, argv, &i, &v)) stall_s = v;
        else if (!strcmp(argv[i], "--ppm") && i + 1 < argc) ppm_path = argv[++i];
        else if (!strcmp(argv[i], "--rawseq") && i + 1 < argc) rawseq_path = argv[++i];
        else if (!strcmp(argv[i], "--plugin") && i + 1 < argc) plugin_spec = argv[++i];
        else if (!strcmp(argv[i], "--hash") && i + 1 < argc) hash_path = argv[++i];
        else if (!strcmp(argv[i], "--elf") && i + 1 < argc) elf = argv[++i];
        else if (!strcmp(argv[i], "--log") && i + 1 < argc) log_path = argv[++i];
        else { fprintf(stderr, "pico-play: unknown or incomplete option %s\n(see the top of hal/picoplay_view.c)\n", argv[i]); return 2; }
    }
    if (serial) return serial_run();
    if (headless) free_run = 1;
    if (stall_s < 0) stall_s = headless ? 60 : 0;
    if (!plugin_spec) plugin_spec = getenv("PICOPLAY_PLUGIN");
    FILE *hashf = hash_path ? fopen(hash_path, "w") : NULL;
    if (rawseq_path) rawseqf = fopen(rawseq_path, "wb");
    if (access(elf, R_OK)) { fprintf(stderr, "pico-play: %s not found (make build/picoplay.elf)\n", elf); return 1; }

    signal(SIGPIPE, SIG_IGN);
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
    if (!start_qemu()) { cleanup(); fprintf(stderr, "pico-play: could not start qemu-system-arm (brew install qemu)\n"); return 1; }

    if (!headless && !open_window("LIGHTKEEP on a Pico 2 (starting)")) { cleanup(); return 1; }
    mkdir("build", 0755); mkdir("build/log", 0755);
    char auto_path[96];
    if (!strcmp(log_path, "build/log/pico-play.log")) {         /* one file a session, named by its start; pico-play.log is the latest */
        time_t tn = time(NULL);
        strftime(auto_path, sizeof auto_path, "build/log/pico-play-%Y%m%d-%H%M%S.log", localtime(&tn));
        remove(log_path); symlink(auto_path + 10, log_path);
        log_path = auto_path;
    }
    FILE *logf = fopen(log_path, "w");

    pp_hello_t hello;
    if (!rd(&hello, sizeof hello) || hello.tag != PP_HELLO) { die("the emulated board did not start"); }
    got_hello = 1;
    /* The clock is the one the game was built for (its governor budgets for it): a window binary built without -DCPU_MHZ (150) or
       with another one would show every frame at the wrong speed (the title read 49.6 ms at 150 MHz against 27 ms at the board's 250). */
    if (!mhz_given && hello.mhz) mhz = hello.mhz;
    {   int fl = fcntl(fd_out, F_GETFL); fcntl(fd_out, F_SETFL, fl & ~O_NONBLOCK); }

    testinput_t ti;
    testinput_init(&ti, seed);
    static int16_t snd[AUDIO_MAX_PER_FRAME];
    double t_start = now_ms(), deadline = t_start, run_start = t_start, sec_start = t_start;
    unsigned frame = 0, redrawn = 0;
    unsigned s_n = 0, s_late = 0;                              /* this second */
    const char *cur_scr = "?", *prev_scr = "?", *s_worst_scr = "?";
    double s_cpu = 0, s_lcd = 0, s_frame = 0, s_worst = 0, s_insn = 0;
    const char *s_worst_what = "target";
    double all_model_ms = 0;
    uint64_t sum = 0, sum_up = 0, sum_dr = 0;
    uint32_t worst = 0, worst_f = 0;
    int wants_text = 0;

    while (running && (!max_frames || frame < max_frames)) {
        cur_frame = frame;
        input_t in = next_input(frame, &ti, wants_text);
        if (write(fd_in, &in, sizeof in) != (ssize_t)sizeof in) { die("the emulated board stopped"); break; }

        pp_end_t e;
        for (;;) {                                             /* the strips, then the frame's end */
            uint32_t tag;
            if (!rd(&tag, 4)) { die("the emulated board stopped"); break; }
            if (tag == PP_PART) {
                rect_t r;
                if (!rd(&r, sizeof r)) { die("the emulated board stopped"); break; }
                int ok = r.x >= 0 && r.y >= 0 && r.w > 0 && r.h > 0 && r.x + r.w <= SCREEN_W && r.y + r.h <= SCREEN_H;
                static uint16_t junk[SCREEN_W];
                for (int y = r.y; y < r.y + r.h && running; y++)
                    if (!rd(ok ? &lcd[y * SCREEN_W + r.x] : junk, (size_t)r.w * 2)) { die("the emulated board stopped"); break; }
            } else if (tag == PP_END) {
                e.tag = tag;
                if (!rd((char *)&e + 4, sizeof e - 4)) { die("the emulated board stopped"); }
                break;
            } else { die("lost the thread of the emulated board's output"); break; }
        }
        if (!running) break;
        if (e.nsamples > AUDIO_MAX_PER_FRAME || !rd(snd, e.nsamples * 2)) { die("the emulated board stopped"); break; }
        wants_text = (int)e.wants_text;
        cur_scr = e.screen < sizeof SCR_NAME / sizeof *SCR_NAME ? SCR_NAME[e.screen] : "?";

        /* the Pico's frame: update and sound on one core, the drawing over the cores, the LCD link alongside */
        double per_ms = 1.0 / (mhz * 1000.0 / cpi);            /* ms per instruction */
        double per_draw = 1.0 / (mhz * 1000.0 / cpi_draw);
        double serial = (e.update_insns + e.audio_insns) * per_ms;
        /* the drawing and the job (the world's new columns, game_job) share the cores: the job starts on core 1 as the drawing does and core 1
           then takes parts, so (with the parts small) they finish together; the job is one piece of work, so the frame is never shorter than it */
        double job_ms = e.job_insns * per_ms;
        double cpu_ms = serial + (e.draw_insns * per_draw + job_ms) / cores;
        if (cores > 1 && serial + job_ms > cpu_ms) cpu_ms = serial + job_ms;
        double lcd_ms = bus_ms(e.dirty, e.ndirty);
        double target_ms = 1000.0 / TARGET_FPS;
        double frame_ms = cpu_ms > lcd_ms ? cpu_ms : lcd_ms;
        const char *what = cpu_ms > lcd_ms ? "cpu" : "lcd";
        if (frame_ms < target_ms) { frame_ms = target_ms; what = "target"; }
        uint32_t n_insn = e.update_insns + e.draw_insns + e.audio_insns;

        if (frame > 0 && e.ndirty > 0) {                       /* hal_qemu.c's "redrawn" frames */
            redrawn++; sum += n_insn; sum_up += e.update_insns; sum_dr += e.draw_insns;
            if (n_insn > worst) { worst = n_insn; worst_f = frame; }
        }
        all_model_ms += frame_ms;
        if (csv_path && !csvf) csvf = fopen(csv_path, "w");
        if (csvf) fprintf(csvf, "%u %u %u %u %d %.2f %.2f %u %u\n", frame, e.update_insns, e.audio_insns, e.draw_insns, (int)e.ndirty, cpu_ms, frame_ms, e.job_insns, e.gov);
        if (frame < FT_MAX) ft_ms[frame] = (float)frame_ms;

        if (!free_run) {                                       /* wait until the Pico would have finished the frame */
            deadline += frame_ms;
            double t;
            while ((t = now_ms()) < deadline && running) {
                double left = deadline - t;
                if (win) SDL_PumpEvents();
                usleep(left > 2 ? 1000 : 200);
            }
            if (now_ms() > deadline + frame_ms) { deadline = now_ms(); s_late++; }   /* QEMU itself too slow: no backlog */
        }
        if (audio_dev) {
            if (SDL_GetQueuedAudioSize(audio_dev) > (Uint32)AUDIO_HZ * 2) SDL_ClearQueuedAudio(audio_dev);
            SDL_QueueAudio(audio_dev, snd, e.nsamples * 2);
        }
        if (win) show();
        if (hashf) fprintf(hashf, "%u %08x\n", frame, crc32_screen());
        if (rawseqf) write_raw(rawseqf);
        frame++;

        s_n++; s_cpu += cpu_ms; s_lcd += lcd_ms; s_frame += frame_ms; s_insn += n_insn;
        if (logf && cpu_ms > 100 && frame > 0) { fprintf(logf, "  slow frame %u on %s (after %s): update %.0f ms, draw %.0f ms (%d rects, first %d,%d %dx%d, %.1f M insn)\n", frame, cur_scr, prev_scr, e.update_insns * per_ms, e.draw_insns * per_draw / cores, e.ndirty, e.ndirty ? e.dirty[0].x : 0, e.ndirty ? e.dirty[0].y : 0, e.ndirty ? e.dirty[0].w : 0, e.ndirty ? e.dirty[0].h : 0, n_insn / 1e6); fflush(logf); }
        if (frame > 0) prev_scr = cur_scr;
        if (frame_ms > s_worst) { s_worst = frame_ms; s_worst_what = what; s_worst_scr = cur_scr; }
        double t = now_ms();
        if (t - sec_start >= 1000) {
            char line[256];
            snprintf(line, sizeof line,
                     "Pico %.1f fps | %.1f ms/frame (cpu %.1f, lcd %.1f) | worst %.1f ms (%s, %s) | screen %s | %.2f M insn/frame | %.0f MHz | shown %.1f fps%s",
                     1000.0 * s_n / s_frame, s_frame / s_n, s_cpu / s_n, s_lcd / s_n, s_worst, s_worst_what, s_worst_scr, cur_scr,
                     s_insn / s_n / 1e6, mhz, 1000.0 * s_n / (t - sec_start), free_run ? " (free)" : s_late ? " (QEMU late)" : "");
            if (win) {
                char title[300];
                snprintf(title, sizeof title, "LIGHTKEEP on a Pico 2 | %s%s", line,
                         !SDL_GetRelativeMouseMode() ? " | click to capture the mouse" : "");
                SDL_SetWindowTitle(win, title);
            }
            if (logf) { fprintf(logf, "t=%.0fs frame %u: %s\n", (t - run_start) / 1000, frame, line); fflush(logf); }
            s_n = s_late = 0; s_cpu = s_lcd = s_frame = s_worst = s_insn = 0; s_worst_what = "target"; s_worst_scr = cur_scr;
            sec_start = t;
        }
    }
    double wall = now_ms() - run_start;

    if (ppm_path) write_ppm(ppm_path);
    if (hashf) fclose(hashf);
    if (rawseqf) fclose(rawseqf);
    printf("pico-play: %u frames, %u redrawn (frame 0 and frames with nothing to redraw not counted), seed %u, CPI %.2f at %.0f MHz, %d core%s\n",
           frame, redrawn, seed, cpi, mhz, cores, cores > 1 ? "s" : "");
    printf("  game_init                : %u instructions\n", hello.init_insns);
    if (redrawn)
        printf("  instructions / redrawn   : avg %llu (update %llu, draw %llu), worst %u (frame %u)\n",
               (unsigned long long)(sum / redrawn), (unsigned long long)(sum_up / redrawn), (unsigned long long)(sum_dr / redrawn), worst, worst_f);
    if (frame)
        printf("  model: %.1f fps over all frames (%.1f ms each); wall clock: %.1f fps%s\n",
               1000.0 * frame / all_model_ms, all_model_ms / frame, 1000.0 * frame / wall, free_run ? " (unpaced)" : "");
    if (frame > skip_frames + 1) {                             /* the frames after --skip: the median and the worst 5% (the 95th percentile) */
        unsigned n = (frame < FT_MAX ? frame : FT_MAX) - skip_frames;
        qsort(ft_ms + skip_frames, n, sizeof(float), cmp_f);
        float med = ft_ms[skip_frames + n / 2], p95 = ft_ms[skip_frames + n * 95 / 100], mx = ft_ms[skip_frames + n - 1];
        unsigned over = 0;
        for (unsigned i = skip_frames; i < skip_frames + n; i++) if (ft_ms[i] > 1000.0 / TARGET_FPS + 0.05) over++;
        printf("  frame time (frames %u on): median %.1f ms (%.1f fps), worst 5%% from %.1f ms (%.1f fps), worst %.1f ms; %u of %u frames over %.1f ms\n",
               skip_frames, med, 1000.0 / med, p95, 1000.0 / p95, mx, over, n, 1000.0 / TARGET_FPS);
    }
    if (csvf) fclose(csvf);
    if (logf) fclose(logf);
    cleanup();
    if (audio_dev) SDL_CloseAudioDevice(audio_dev);
    if (win) SDL_Quit();
    return stalled ? 1 : 0;
}
