/* usblinkcheck.c - usblink.h's packing gives back every pixel: flat, noise, mixed and edge-length stretches. With the path of
 * build/pico-play it also plays a board on a pseudo-terminal: the window (--serial --headless) must show the pixels this sends, through
 * junk between packets and writes cut in odd places. Exits 1 on a failure. */
#define _DARWIN_C_SOURCE
#define _DEFAULT_SOURCE
#define _XOPEN_SOURCE 600
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>
#include <stdlib.h>
#include <string.h>
#include "usblink.h"
#include "platform.h"

static uint8_t wire[400000];
static size_t wn, rn;
static int big_chunk;
static void put(const char *p, int n) { if (n > UL_CHUNK) big_chunk = 1; memcpy(wire + wn, p, (size_t)n); wn += (size_t)n; }
static int get(void *p, size_t n) { if (rn + n > wn) return 0; memcpy(p, wire + rn, n); rn += n; return 1; }

static int pty = -1;
static void say(const void *p, int n)                        /* in pieces of 1..97 bytes, as a serial port may deliver them */
{
    const char *b = p;
    while (n) {
        int c = 1 + rand() % 97, k;
        if (c > n) c = n;
        k = (int)write(pty, b, (size_t)c);
        if (k <= 0) { struct pollfd pf = {pty, POLLOUT, 0}; if (poll(&pf, 1, 2000) <= 0) exit(1); continue; }
        b += k; n -= k;
    }
}
static void say_chunk(const char *p, int n) { say(p, n); }
static void packet(int type, const void *head, int n)
{
    char h[4] = {UL_MAGIC[0], UL_MAGIC[1], UL_MAGIC[2], (char)type};
    say(h, 4);
    say(head, n);
}

static uint16_t tab[UL_HASH];
static int board(const char *view)
{
    static uint16_t screen[SCREEN_W * SCREEN_H], strip[SCREEN_W * 16];
    pty = posix_openpt(O_RDWR | O_NOCTTY);
    if (pty < 0 || grantpt(pty) || unlockpt(pty)) return 1;
    const char *name = ptsname(pty), *ppm = "/tmp/usblinkcheck.ppm";
    pid_t pid = fork();
    if (!pid) { execl(view, view, "--serial", name, "--headless", "--script", "--frames", "6", "--ppm", ppm, (char *)0); _exit(127); }
    for (int f = 0; f < 6; f++) {
        uint8_t in[2 + sizeof(input_t)];
        for (size_t got = 0; got < sizeof in;) {
            struct pollfd pf = {pty, POLLIN, 0};
            if (poll(&pf, 1, 5000) <= 0) { printf("FAIL no input for frame %d\n", f); kill(pid, SIGTERM); return 1; }
            ssize_t k = read(pty, in + got, sizeof in - got);
            if (k > 0) got += (size_t)k; else usleep(1000);
        }
        if (in[0] != UL_IN0 || in[1] != UL_IN1) { printf("FAIL input marks, frame %d\n", f); kill(pid, SIGTERM); return 1; }
        say("junk \xA5 \xA5L noise\r\n", 17);
        for (int y = 0; y < SCREEN_H; y += 16) {             /* frame 0 the whole screen, then a changing box in every strip */
            rect_t r = {0, y, SCREEN_W, 16};
            if (f) r = (rect_t){f * 7, y, 100 + f, 16};
            for (int i = 0; i < r.w * r.h; i++) strip[i] = (uint16_t)(f * 1000 + y + (i / 9) * (f & 1 ? 1 : 77));
            for (int k = 0; k < r.h; k++) memcpy(&screen[(r.y + k) * SCREEN_W + r.x], strip + k * r.w, (size_t)r.w * 2);
            packet(UL_PART, &r, sizeof r);
            ul_encode(strip, (size_t)r.w * r.h, (size_t)r.w, tab, say_chunk);
        }
        ul_end_t e = {(uint32_t)f + 1, 1000, 2000, 3000, 0, 0};
        packet(UL_END, &e, sizeof e);
    }
    int st;
    for (int i = 0; i < 500 && waitpid(pid, &st, WNOHANG) == 0; i++) { uint8_t c[64]; struct pollfd pf = {pty, POLLIN, 0}; if (poll(&pf, 1, 10) > 0 && read(pty, c, sizeof c) <= 0) usleep(10000); }
    FILE *fp = fopen(ppm, "rb");
    int w = 0, h = 0, max = 0, wrong = 0;
    if (!fp || fscanf(fp, "P6 %d %d %d", &w, &h, &max) != 3 || w != SCREEN_W || h != SCREEN_H) { printf("FAIL no picture from the window\n"); return 1; }
    fgetc(fp);
    for (int i = 0; i < SCREEN_W * SCREEN_H; i++) {
        int r = fgetc(fp), g = fgetc(fp), b = fgetc(fp);
        if ((r >> 3) != screen[i] >> 11 || (g >> 2) != (screen[i] >> 5 & 63) || (b >> 3) != (screen[i] & 31)) wrong++;
    }
    fclose(fp);
    unlink(ppm);
    printf("usblinkcheck: the window on a pretend board: %d of %d pixels wrong\n", wrong, SCREEN_W * SCREEN_H);
    return wrong != 0;
}

int main(int argc, char **argv)
{
    static uint16_t a[76800], b[76800];
    static const size_t len[] = {1, 2, 3, 127, 128, 129, 130, 255, 256, 257, 5120, 76800};
    int bad = 0, cases = 0;
    srand(1);
    for (int kind = 0; kind < 4; kind++)
        for (size_t l = 0; l < sizeof len / sizeof *len; l++) {
            size_t n = len[l];
            for (size_t i = 0; i < n; i++)
                a[i] = (uint16_t)(kind == 0 ? 7 : kind == 1 ? rand() : kind == 2 ? (rand() % 9 ? (i ? a[i - 1] : 3) : rand()) : i / 2);
            wn = rn = 0;
            ul_encode(a, n, n > 320 ? 320 : 17, tab, put);
            memset(b, 0, sizeof b);
            cases++;
            if (!ul_decode(b, n, get) || rn != wn || memcmp(a, b, n * 2)) { bad++; printf("FAIL kind %d length %zu\n", kind, n); }
        }
    printf("usblinkcheck: %d cases, %d failed%s\n", cases, bad, big_chunk ? ", a chunk was too big" : "");
    if (argc > 1) bad += board(argv[1]);
    return bad || big_chunk;
}
