/*
 * hal_sdl.c - Mac (or Linux/Windows) window host. Requires SDL2.
 * The game sees only the console's buttons and sticks (input_t); the keys below
 * are mapped onto them.
 *
 * Gamepad (PS / Xbox / Switch, USB or Bluetooth), any build:
 *   sticks = sticks, D-pad = D-pad, A B X Y = A B X Y, triggers = L / R,
 *   bumpers = X / Y, Start / Back = START / SELECT
 *
 * Keyboard, button build (default):
 *   D-pad  = W A S D or arrows      A = K, right click or Z    B = J, left click or X
 *   START  = Space or Enter         SELECT = Q or Backspace    Esc = quit
 *
 * Keyboard + mouse, sticks build (-DSDL_STICKS, used by sdl-lk), Minecraft PC style:
 *   W A S D = left stick (move)     mouse = look (input_t.mx/my)  arrows = D-pad
 *   Space or Enter = A (jump, menu OK)   Shift = B (sneak, menu back)
 *   left click = R (break / attack)      right click = L (use / place)
 *   wheel or Z / C = X / Y (hotbar)      E or Tab = SELECT (inventory)
 *   Esc = START (pause) and frees the mouse; click the window to capture it again
 *   F = D-pad up (the camera)            G = D-pad down (the arrow to the next thing)
 *   close the window (Cmd+Q) to quit: it saves
 *
 * HOTEL (LK_HOTEL, sdl-lk): the keys are the table in games/hotel/keys.c (and the CONTROLS screen shows it):
 *   W A S D walk, mouse look (click the window to capture it), left click = use the tool near, right click = throw it far,
 *   1 to 5 = pick a tool, Q or the wheel = next tool, F = lamp, E = interact, G = drop, N or Tab = notebook, H or F1 = controls,
 *   Shift = sneak, Space or Enter = OK, Backspace = back, Esc = pause (and frees the mouse); a screen closes with the key that opened it
 *   In play these are actions (input_t.act, games/hotel/keys.h), not buttons: only the menu keys (arrows, Space, Enter, Backspace, Esc, Shift) are buttons,
 *   so F, G, Q, E, N, Tab, H, F1, 1 to 5, the wheel and the clicks never move a menu's cursor or act in one.
 *   hal/hal_hotelkeys.c (build/hotelkeys) compiles this file with HK_TEST and feeds the same code real SDL events and a faked keyboard state.
 *
 * Text fields (any build, while game_wants_text): letters, digits and space type;
 *   arrows = D-pad, Enter = START, Backspace = B, Esc = SELECT, Tab = R, Shift+Tab = L
 *
 * Saves go to LK_SAVES, else ./saves/slotN.sav if ./saves exists, else the per-user folder (written to a temp file, then renamed).
 * Window shows the simulated LCD (only what was sent as dirty rects).
 * Live stats (fps, display bus, focus) in the terminal and the window title.
 * Prints the budget report when you close it.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/stat.h>
#include <SDL.h>
#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif
#include "hal.h"
#include "sdl_extra.h"
#ifdef LK_HOTEL
#include "keys.h"   /* HOTEL's keys are a table (see below; the hotel game's src is on the include path) */
#endif
#include "services.h"
#include "runner.h"
#include "game.h"
#include "budget.h"
#include "focus_mac.h"
_Bool world_progressive __attribute__((weak));   /* (world.h) a new world's window grows over frames: the eyes adjust; weak, so a game without it (iso, fp) still links */
#ifdef LK_DEV
void dev_toggle(void);                      /* games/lightkeep/dev.h: F3 shows the developer readout */
#endif

#ifndef WINDOW_TITLE
#define WINDOW_TITLE "console-core"   /* a game's build passes its name (LIGHTKEEP's builds); on the web it is the page's title */
#endif
#ifdef LK_DEV
#define WINDOW_DEV " DEV"   /* the developer build (make sdl-lk DEV=1) says so: it and the shipping one share build/sdl-lk */
#else
#define WINDOW_DEV ""
#endif

/* Pace frames at an estimated device fps (from `make cpu-fp`) to feel it,
 * e.g. make sdl-fp FP="-DSIM_FPS=20". Default: the platform target. */
#ifndef SIM_FPS
#define SIM_FPS TARGET_FPS
#endif

/* weak: a game that has in-play menus (a buy menu) defines game_keeps_mouse() = 1 while Esc should only close one; the others keep the old Esc */
__attribute__((weak)) _Bool game_keeps_mouse(void) { return 0; }

static uint16_t lcd[SCREEN_W * SCREEN_H];

#ifdef HK_TEST
/* The test seam (hal/hal_hotelkeys.c): the keyboard state, the mouse buttons and the capture are faked; events come from SDL_PushEvent as in play. */
static Uint8 hk_keys[SDL_NUM_SCANCODES];
static uint32_t hk_mouse;
static int hk_capture, hk_build_only, hk_frames, hk_mdx, hk_mdy;
static int hk_wx[64], hk_wy[64], hk_wn, hk_wr;          /* the wheel's values in order (this SDL zeroes a pushed wheel event) */
static input_t hk_last;                                /* the input the last frame built */
#define KEYBOARD_STATE() ((const Uint8 *)hk_keys)
static uint32_t hk_mouse_state(int *mx, int *my) { if (mx) *mx = hk_mdx; if (my) *my = hk_mdy; return hk_mouse; }
#define MOUSE_STATE(mx, my) hk_mouse_state((mx), (my))
#define MOUSE_CAPTURED() hk_capture
#define MOUSE_CAPTURE(on) (hk_capture = (on))
#else
#define KEYBOARD_STATE() SDL_GetKeyboardState(NULL)
#define MOUSE_STATE(mx, my) SDL_GetRelativeMouseState(mx, my)
#define MOUSE_CAPTURED() SDL_GetRelativeMouseMode()
#define MOUSE_CAPTURE(on) SDL_SetRelativeMouseMode((on) ? SDL_TRUE : SDL_FALSE)
#endif

uint32_t hal_time_us(void) { return (uint32_t)(SDL_GetPerformanceCounter() * 1000000ull / SDL_GetPerformanceFrequency()); }

void hal_present_rect(const uint16_t *fb, rect_t r)
{
    for (int y = r.y; y < r.y + r.h; y++)
        memcpy(&lcd[y * SCREEN_W + r.x], &fb[y * SCREEN_W + r.x], (size_t)r.w * 2);
}

static SDL_AudioDeviceID audio_dev;

/* Keep about two frames queued: make what the device is short of, so a slow frame (29 fps, not 30) makes
 * more samples instead of leaving a gap (a click) and a fast one makes fewer instead of dropping a chunk. */
int hal_audio_want(void)
{
    if (!audio_dev) return AUDIO_PER_FRAME;
    int queued = (int)(SDL_GetQueuedAudioSize(audio_dev) / 4u);        /* the device is stereo: 4 bytes a sample frame */
    int n = 2 * AUDIO_PER_FRAME - queued;
    return n < 0 ? 0 : n > AUDIO_MAX_PER_FRAME ? AUDIO_MAX_PER_FRAME : n;
}

void hal_audio(const int16_t *s, int n)
{
    if (!audio_dev || n <= 0) return;
    int16_t lr[AUDIO_MAX_PER_FRAME * 2];                    /* a mono game plays on both ears */
    if (n > AUDIO_MAX_PER_FRAME) n = AUDIO_MAX_PER_FRAME;
    for (int i = 0; i < n; i++) { lr[2 * i] = s[i]; lr[2 * i + 1] = s[i]; }
    SDL_QueueAudio(audio_dev, lr, (Uint32)n * 4u);
}

void hal_audio_stereo(const int16_t *lr, int n)             /* interleaved L R */
{
    if (!audio_dev || n <= 0) return;
    SDL_QueueAudio(audio_dev, lr, (Uint32)n * 4u);
}

/* ---------- services: clock and save files ---------- */

/* Days since 2000. LK_DAYS_AHEAD=n pretends it is n days later (to try "welcome back"). */
uint32_t svc_born(void) { return 0; }             /* a computer has a clock */

/* The system's "reduce motion" switch. */
int svc_calm(void)
{
    const char *e = getenv("LK_CALM");
    if (e) return atoi(e) != 0;
#ifdef __EMSCRIPTEN__
    return EM_ASM_INT({ return matchMedia('(prefers-reduced-motion: reduce)').matches ? 1 : 0; });
#elif defined(__APPLE__)
    int on = 0;
    FILE *p = popen("defaults read com.apple.universalaccess reduceMotion 2>/dev/null", "r");
    if (p) { if (fscanf(p, "%d", &on) != 1) on = 0; pclose(p); }
    return on == 1;
#else
    return 0;
#endif
}

const char *svc_zone(void)
{
    static char z[48];
#ifdef __EMSCRIPTEN__
    EM_ASM({ stringToUTF8(Intl.DateTimeFormat().resolvedOptions().timeZone || "", $0, 48); }, z);
#else
    char path[256];
    const char *e = getenv("LK_ZONE"), *p;
    ssize_t n = e ? -1 : readlink("/etc/localtime", path, sizeof path - 1);
    if (n > 0) path[n] = 0;
    p = e ? e : n > 0 && (p = strstr(path, "zoneinfo/")) ? p + 9 : "";
    snprintf(z, sizeof z, "%s", p);
#endif
    return z;
}

uint32_t svc_today(void)
{
    const char *e = getenv("LK_DAYS_AHEAD");
    return (uint32_t)(time(NULL) / 86400) - 10957u + (e ? (uint32_t)atoi(e) : 0u);
}

/* Minutes since 2000, the local time of day (the date from the calendar, so DST and zones need nothing). */
uint32_t svc_minutes(void)
{
    const char *e = getenv("LK_DAYS_AHEAD");
    time_t t = time(NULL);
    struct tm *lt = localtime(&t);
    if (!lt) return 0;
    int y = lt->tm_year + 1900, m = lt->tm_mon + 1;            /* Hinnant's days-from-civil */
    y -= m <= 2;
    int era = y / 400, yoe = y - era * 400, doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + lt->tm_mday - 1;
    int32_t days = era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468 - 10957;
    return (uint32_t)(days + (e ? atoi(e) : 0)) * 1440u + (uint32_t)(lt->tm_hour * 60 + lt->tm_min);
}

static FILE *save_f, *load_f;
static int   save_slot = -1;

/* Where saves live: LK_SAVES, else ./saves if it exists (a checkout), else the per-user folder (a packaged game). */
static char saves_dir[600];
static const char *saves(void)
{
    if (saves_dir[0]) return saves_dir;
    struct stat st;
    const char *e = getenv("LK_SAVES");
    if (e && *e) snprintf(saves_dir, sizeof saves_dir, "%s", e);
    else if (stat("saves", &st) == 0 && S_ISDIR(st.st_mode)) snprintf(saves_dir, sizeof saves_dir, "saves");
    else {
        char *pref = SDL_GetPrefPath("lightkeep", "LIGHTKEEP");   /* ~/Library/Application Support/LIGHTKEEP/, %APPDATA%, ~/.local/share */
        snprintf(saves_dir, sizeof saves_dir, "%s", pref ? pref : "saves");
        if (pref) SDL_free(pref);
        size_t n = strlen(saves_dir);
        if (n > 1 && (saves_dir[n - 1] == '/' || saves_dir[n - 1] == '\\')) saves_dir[n - 1] = 0;
    }
    mkdir(saves_dir, 0755);
    return saves_dir;
}
static void slot_path(char *b, size_t n, int slot, const char *ext) { snprintf(b, n, "%s/slot%d.%s", saves(), slot, ext); }

bool svc_save_open(int slot)
{
    char p[700];
    slot_path(p, sizeof p, slot, "tmp");
    save_f = fopen(p, "wb");
    save_slot = save_f ? slot : -1;
    return save_f != NULL;
}

bool svc_save_write(const void *p, size_t n)
{
    if (!save_f) return false;
    if (fwrite(p, 1, n, save_f) == n) return true;
    fclose(save_f); save_f = NULL;
    return false;
}

bool svc_save_close(void)
{
    if (!save_f) return false;
    int bad = fclose(save_f) != 0;
    save_f = NULL;
    char a[700], b[700];
    slot_path(a, sizeof a, save_slot, "tmp");
    slot_path(b, sizeof b, save_slot, "sav");
    return !bad && rename(a, b) == 0;
}

size_t svc_load_open(int slot)
{
    char p[700];
    if (load_f) fclose(load_f);
    slot_path(p, sizeof p, slot, "sav");
    load_f = fopen(p, "rb");
    if (!load_f) return 0;
    fseek(load_f, 0, SEEK_END);
    long n = ftell(load_f);
    fseek(load_f, 0, SEEK_SET);
    return n > 0 ? (size_t)n : 0;
}

bool svc_load_read(void *p, size_t n) { return load_f && fread(p, 1, n, load_f) == n; }

void svc_erase(int slot)
{
    char p[700];
    slot_path(p, sizeof p, slot, "sav");
    remove(p);
}

/* Blobs: one file each, kept open. */
static FILE *blob_f[SVC_BLOBS];

static FILE *blob_open(int b)
{
    if (b < 0 || b >= SVC_BLOBS) return NULL;
    if (!blob_f[b]) {
        char p[700];
        snprintf(p, sizeof p, "%s/blob%d.bin", saves(), b);
        blob_f[b] = fopen(p, "r+b");
        if (!blob_f[b]) blob_f[b] = fopen(p, "w+b");
    }
    return blob_f[b];
}

size_t svc_blob_size(int b)
{
    FILE *f = blob_open(b);
    if (!f || fseek(f, 0, SEEK_END) != 0) return 0;
    long n = ftell(f);
    return n > 0 ? (size_t)n : 0;
}

bool svc_blob_read(int b, size_t off, void *p, size_t n)
{
    FILE *f = blob_open(b);
    return f && fseek(f, (long)off, SEEK_SET) == 0 && fread(p, 1, n, f) == n;
}

bool svc_blob_write(int b, size_t off, const void *p, size_t n)
{
    FILE *f = blob_open(b);
    return f && off <= svc_blob_size(b) && fseek(f, (long)off, SEEK_SET) == 0 && fwrite(p, 1, n, f) == n;
}

bool svc_blob_sync(int b)
{
    FILE *f = blob_open(b);
    return f && fflush(f) == 0;
}

void svc_blob_erase(int b)
{
    char p[700];
    if (b < 0 || b >= SVC_BLOBS) return;
    if (blob_f[b]) { fclose(blob_f[b]); blob_f[b] = NULL; }
    snprintf(p, sizeof p, "%s/blob%d.bin", saves(), b);
    remove(p);
}

/* Regions (services.h): one file each, "reg<world>_<rx>_<rz>.bin", the changes as they are; written to a temp name and renamed. */
#include <dirent.h>
static void reg_path(char *b, size_t n, int w, int rx, int rz, const char *ext) { snprintf(b, n, "%s/reg%d_%d_%d.%s", saves(), w, rx, rz, ext); }

int svc_region_read(int w, int rx, int rz, svc_change_t *out, int cap)
{
    char p[700];
    reg_path(p, sizeof p, w, rx, rz, "bin");
    FILE *f = fopen(p, "rb");
    if (!f) return SVC_REGION_NONE;
    fseek(f, 0, SEEK_END);
    long n = ftell(f) / (long)sizeof *out;
    fseek(f, 0, SEEK_SET);
    int r = n > cap ? SVC_REGION_FULL : (fread(out, sizeof *out, (size_t)n, f) == (size_t)n ? (int)n : SVC_REGION_NONE);
    fclose(f);
    return r;
}

static FILE *reg_rf, *reg_wf;
static char reg_wtmp[700], reg_wbin[700];
static int reg_wlast;

bool svc_region_open(int w, int rx, int rz)
{
    char p[700];
    if (reg_rf) { fclose(reg_rf); reg_rf = NULL; }
    reg_path(p, sizeof p, w, rx, rz, "bin");
    reg_rf = fopen(p, "rb");
    return reg_rf != NULL;
}

int svc_region_next(svc_change_t *out, int cap)
{
    if (!reg_rf) return 0;
    size_t k = fread(out, sizeof *out, (size_t)cap, reg_rf);
    if (!k) { fclose(reg_rf); reg_rf = NULL; }
    return (int)k;
}

void svc_region_abort(void)
{
    if (!reg_wf) return;
    fclose(reg_wf); reg_wf = NULL;
    remove(reg_wtmp);
}

bool svc_region_begin(int w, int rx, int rz)
{
    if (reg_wf) return false;
    reg_path(reg_wtmp, sizeof reg_wtmp, w, rx, rz, "tmp");
    reg_path(reg_wbin, sizeof reg_wbin, w, rx, rz, "bin");
    reg_wf = fopen(reg_wtmp, "wb");
    reg_wlast = -1;
    return reg_wf != NULL;
}

bool svc_region_put(const svc_change_t *c, int n)
{
    if (!reg_wf) return false;
    for (int k = 0; k < n; k++) {
        int key = c[k].xz << 8 | c[k].y;
        if (key <= reg_wlast) { svc_region_abort(); return false; }
        reg_wlast = key;
    }
    if (fwrite(c, sizeof *c, (size_t)n, reg_wf) != (size_t)n) { svc_region_abort(); return false; }
    return true;
}

bool svc_region_commit(void)
{
    if (!reg_wf) return false;
    bool ok = fclose(reg_wf) == 0;
    reg_wf = NULL;
    if (ok && rename(reg_wtmp, reg_wbin) == 0) return true;
    remove(reg_wtmp);
    return false;
}

bool svc_region_write(int w, int rx, int rz, const svc_change_t *c, int n)
{
    if (n < 0 || !svc_region_begin(w, rx, rz)) return false;
    return svc_region_put(c, n) && svc_region_commit();
}
#include "svc_regpart.h"

int svc_region_list(int w, int16_t *rxz, int cap)
{
    DIR *d = opendir(saves());
    if (!d) return 0;
    char pre[24];
    snprintf(pre, sizeof pre, "reg%d_", w);
    int n = 0;
    for (struct dirent *e; (e = readdir(d));) {
        int rx, rz;
        char ext[8];
        if (strncmp(e->d_name, pre, strlen(pre)) || sscanf(e->d_name + strlen(pre), "%d_%d.%7s", &rx, &rz, ext) != 3 || strcmp(ext, "bin")) continue;
        if (n < cap) { rxz[2 * n] = (int16_t)rx; rxz[2 * n + 1] = (int16_t)rz; }
        n++;
    }
    closedir(d);
    return n;
}

void svc_region_erase(int w)
{
    DIR *d = opendir(saves());
    if (!d) return;
    char pre[24];
    snprintf(pre, sizeof pre, "reg%d_", w);
    for (struct dirent *e; (e = readdir(d));) {
        if (strncmp(e->d_name, pre, strlen(pre))) continue;
        char p[700];
        snprintf(p, sizeof p, "%s/%s", saves(), e->d_name);
        remove(p);
    }
    closedir(d);
}

static int8_t axis8(int v)                      /* clamp to a stick reading */
{
    return (int8_t)(v > 127 ? 127 : v < -127 ? -127 : v);
}

static int8_t pad_axis(SDL_GameController *pad, SDL_GameControllerAxis a, int flip)
{
    int v = SDL_GameControllerGetAxis(pad, a) / 256;
    return axis8(flip ? -v : v);
}

#ifdef SDL_STICKS
/* Bigger deflection of the two sources wins, so keyboard and pad both work. */
static int8_t pick(int8_t a, int8_t b) { return abs(a) >= abs(b) ? a : b; }
#endif

static input_t read_gamepad(SDL_GameController *pad)
{
    input_t in = {0};
    if (!pad) return in;
    static const struct { SDL_GameControllerButton b; uint16_t bit; } map[] = {
        {SDL_CONTROLLER_BUTTON_DPAD_UP, BTN_UP}, {SDL_CONTROLLER_BUTTON_DPAD_DOWN, BTN_DOWN},
        {SDL_CONTROLLER_BUTTON_DPAD_LEFT, BTN_LEFT}, {SDL_CONTROLLER_BUTTON_DPAD_RIGHT, BTN_RIGHT},
        {SDL_CONTROLLER_BUTTON_A, BTN_A}, {SDL_CONTROLLER_BUTTON_B, BTN_B},
        {SDL_CONTROLLER_BUTTON_X, BTN_X}, {SDL_CONTROLLER_BUTTON_Y, BTN_Y},
        {SDL_CONTROLLER_BUTTON_LEFTSHOULDER, BTN_X}, {SDL_CONTROLLER_BUTTON_RIGHTSHOULDER, BTN_Y},
        {SDL_CONTROLLER_BUTTON_START, BTN_START}, {SDL_CONTROLLER_BUTTON_BACK, BTN_SELECT},
#ifdef LK_HOTEL
        {SDL_CONTROLLER_BUTTON_LEFTSTICK, BTN_SNEAK},          /* HOTEL: sneak (keys.c) */
#endif
    };
    for (size_t i = 0; i < sizeof map / sizeof map[0]; i++)
        if (SDL_GameControllerGetButton(pad, map[i].b)) in.held |= map[i].bit;
    if (SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_TRIGGERLEFT) > 12000)  in.held |= BTN_L;
    if (SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_TRIGGERRIGHT) > 12000) in.held |= BTN_R;
    in.lx = pad_axis(pad, SDL_CONTROLLER_AXIS_LEFTX, 0);
    in.ly = pad_axis(pad, SDL_CONTROLLER_AXIS_LEFTY, 1);     /* SDL: +y is down */
    in.rx = pad_axis(pad, SDL_CONTROLLER_AXIS_RIGHTX, 0);
    in.ry = pad_axis(pad, SDL_CONTROLLER_AXIS_RIGHTY, 1);
    return in;
}

/* -DNO_MOUSE_CAPTURE: a click never takes the mouse (KYAN is played on the keyboard) */
#ifdef NO_MOUSE_CAPTURE
#define NO_MOUSE_CAPTURE_ON 1
#else
#define NO_MOUSE_CAPTURE_ON 0
#endif
static SDL_Window *win;
static SDL_Renderer *ren;
static SDL_Texture *tex;
static SDL_GameController *pad;

int svc_pad_ps(void)
{
    if (!pad) return 0;
    SDL_GameControllerType t = SDL_GameControllerGetType(pad);
    return t == SDL_CONTROLLER_TYPE_PS3 || t == SDL_CONTROLLER_TYPE_PS4 || t == SDL_CONTROLLER_TYPE_PS5;
}
static int running = 1, kbm = 1;                   /* which kind of device the player used last */
static uint32_t stat_t0, stat_frames, start;
static int pinned = 1;   /* on top only at launch, so it is not hidden behind the terminal */
#ifdef SDL_STICKS
static int ignore_click = 0;   /* the click that captures the mouse is not a game click */
#endif

/* Text fields (game_wants_text): what is typed goes to input_t.text, one character a
 * frame, and the letter keys stop being buttons. The keys that stay: arrows = D-pad,
 * Enter = START (done), Backspace = B (erase), Esc = SELECT (leave), Tab = R (take
 * the suggestion), Shift+Tab = L (another one). The pad works as always. */
static int text_on;
static char typed[16];                      /* typed but not sent yet */
static int ntyped;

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

static char text_next(void)
{
    if (!ntyped) return 0;
    char c = typed[0];
    memmove(typed, typed + 1, (size_t)--ntyped);
    return c;
}

/* The keys while a text field is open (see text_mode). */
static void keys_text(input_t *in, const Uint8 *k, uint16_t tap)
{
    int shift = k[SDL_SCANCODE_LSHIFT] || k[SDL_SCANCODE_RSHIFT];
    in->text = text_next();
    if (k[SDL_SCANCODE_UP])        in->held |= BTN_UP;
    if (k[SDL_SCANCODE_DOWN])      in->held |= BTN_DOWN;
    if (k[SDL_SCANCODE_LEFT])      in->held |= BTN_LEFT;
    if (k[SDL_SCANCODE_RIGHT])     in->held |= BTN_RIGHT;
    if (k[SDL_SCANCODE_RETURN])    in->held |= BTN_START;
    if (k[SDL_SCANCODE_BACKSPACE]) in->held |= BTN_B;
    if (k[SDL_SCANCODE_TAB])       in->held |= shift ? BTN_KEY_L : BTN_KEY_R;
    in->held |= tap;
    MOUSE_STATE((int *)NULL, (int *)NULL);          /* (the mouse does nothing here) */
}

#ifdef LK_HOTEL
/* HOTEL: every key of games/hotel/keys.c, looked up by its SDL name once. The wheel and Esc come from events (frame()). */
static int hk_code[32][6];
static int hk_ready;
static void hotel_keys_scan(input_t *in, const Uint8 *k, uint32_t mouse)
{
    if (!hk_ready) {
        hk_ready = 1;
        for (int i = 0; i < hotel_keys_n(); i++)
            for (int j = 0; hotel_keys_act(i)->k[j].sdl; j++) {
                const char *nm = hotel_keys_act(i)->k[j].sdl;
                hk_code[i][j] = !strncmp(nm, "Mouse ", 6) || !strncmp(nm, "Wheel ", 6) || !strcmp(nm, "Escape") ? 0 : (int)SDL_GetScancodeFromName(nm);
                if (!hk_code[i][j] && strncmp(nm, "Mouse ", 6) && strncmp(nm, "Wheel ", 6) && strcmp(nm, "Escape")) printf("HOTEL keys: SDL has no key named %s\n", nm);
            }
    }
    for (int i = 0; i < hotel_keys_n(); i++)
        for (int j = 0; hotel_keys_act(i)->k[j].sdl; j++) {
            const hkey_t *e = &hotel_keys_act(i)->k[j];
            int on = hk_code[i][j] ? k[hk_code[i][j]] : !strcmp(e->sdl, "Mouse Left") ? (mouse & SDL_BUTTON(SDL_BUTTON_LEFT)) != 0 :
                                                          !strcmp(e->sdl, "Mouse Right") ? (mouse & SDL_BUTTON(SDL_BUTTON_RIGHT)) != 0 : 0;
            if (on) { in->held |= e->bits; in->act |= e->act; }
        }
}
#endif

/* The keys (and the mouse) everywhere else: see the top of the file. */
static void keys_play(input_t *in, const Uint8 *k, uint16_t tap)
{
#ifdef SDL_STICKS
    int mx = 0, my = 0;
    uint32_t mouse = MOUSE_STATE(&mx, &my);
    int captured = MOUSE_CAPTURED();
    if (!captured) { mx = my = 0; mouse = 0; }
    if (ignore_click && !mouse) ignore_click = 0;
    if (ignore_click) mouse = 0;
    int8_t klx = (int8_t)((k[SDL_SCANCODE_D] ? 127 : 0) - (k[SDL_SCANCODE_A] ? 127 : 0));
    int8_t kly = (int8_t)((k[SDL_SCANCODE_W] ? 127 : 0) - (k[SDL_SCANCODE_S] ? 127 : 0));
    in->lx = pick(in->lx, klx); in->ly = pick(in->ly, kly);
    in->mx = (int16_t)mx; in->my = (int16_t)my;           /* raw: no stick dead zone, curve or cap */
    sdl_extra_fill(in, k, mouse);                         /* key map, mouse buttons, wheel */
#ifdef LK_HOTEL
    hotel_keys_scan(in, k, mouse);
#else
    if (k[SDL_SCANCODE_UP] || k[SDL_SCANCODE_F])         in->held |= BTN_UP;
    if (k[SDL_SCANCODE_DOWN] || k[SDL_SCANCODE_G])       in->held |= BTN_DOWN;
    if (k[SDL_SCANCODE_LEFT])                            in->held |= BTN_LEFT;
    if (k[SDL_SCANCODE_RIGHT])                           in->held |= BTN_RIGHT;
    if (k[SDL_SCANCODE_SPACE] || k[SDL_SCANCODE_RETURN]) in->held |= BTN_A;
    if (k[SDL_SCANCODE_LSHIFT] || k[SDL_SCANCODE_RSHIFT]) in->held |= BTN_SNEAK;
    if (k[SDL_SCANCODE_Z] || k[SDL_SCANCODE_X])          in->held |= BTN_X;
    if (k[SDL_SCANCODE_C])                               in->held |= BTN_Y;
    if (k[SDL_SCANCODE_B] || k[SDL_SCANCODE_BACKSPACE]) in->held |= BTN_B;      /* B: back, help (the pad B) */
    if (mouse & SDL_BUTTON(SDL_BUTTON_LEFT))             in->held |= BTN_R;
    if (mouse & SDL_BUTTON(SDL_BUTTON_RIGHT))            in->held |= BTN_L;
    if (k[SDL_SCANCODE_E] || k[SDL_SCANCODE_H] || k[SDL_SCANCODE_TAB]) in->held |= BTN_SELECT;
    if (k[SDL_SCANCODE_M])                               in->held |= BTN_SNEAK;      /* (KYAN: M is sound) */
    if (k[SDL_SCANCODE_Q])                               in->held |= BTN_KEY_L;
    if (k[SDL_SCANCODE_R])                               in->held |= BTN_KEY_R;
#endif
    in->held |= tap;
#else
    uint32_t mouse = SDL_GetMouseState(NULL, NULL);
    if (k[SDL_SCANCODE_W] || k[SDL_SCANCODE_UP])        in->held |= BTN_UP;
    if (k[SDL_SCANCODE_S] || k[SDL_SCANCODE_DOWN])      in->held |= BTN_DOWN;
    if (k[SDL_SCANCODE_A] || k[SDL_SCANCODE_LEFT])      in->held |= BTN_LEFT;
    if (k[SDL_SCANCODE_D] || k[SDL_SCANCODE_RIGHT])     in->held |= BTN_RIGHT;
    if (k[SDL_SCANCODE_K] || k[SDL_SCANCODE_Z] || (mouse & SDL_BUTTON(SDL_BUTTON_RIGHT))) in->held |= BTN_A;
    if (k[SDL_SCANCODE_J] || k[SDL_SCANCODE_X] || (mouse & SDL_BUTTON(SDL_BUTTON_LEFT)))  in->held |= BTN_B;
    if (k[SDL_SCANCODE_SPACE] || k[SDL_SCANCODE_RETURN]) in->held |= BTN_START;
    if (k[SDL_SCANCODE_Q] || k[SDL_SCANCODE_BACKSPACE]) in->held |= BTN_SELECT;
    (void)tap;
#endif
}

#ifdef LK_HOTEL
static uint16_t act_tap;                    /* one-frame actions from events (the wheel) */
#endif

static unsigned ev_keys, ev_clicks;        /* shown in the status line: do the key and click events arrive at all? */

static void frame(void)
{
    uint16_t tap = 0;                       /* one-frame presses from events (mouse wheel) */
    SDL_Event e;
    text_mode(game_wants_text());
    while (SDL_PollEvent(&e)) {
        if (e.type == SDL_QUIT) running = 0;
        if (e.type == SDL_KEYDOWN) ev_keys++;
        if (e.type == SDL_MOUSEBUTTONDOWN) ev_clicks++;
        if (e.type == SDL_MOUSEWHEEL) sdl_extra_wheel(e.wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -e.wheel.y : e.wheel.y);
        if (e.type == SDL_WINDOWEVENT && e.window.event == SDL_WINDOWEVENT_FOCUS_LOST) MOUSE_CAPTURE(0);   /* focus lost: the mouse is free again */
        if (e.type == SDL_KEYDOWN && !e.key.repeat && (e.key.keysym.sym == SDLK_F11 ||
            (e.key.keysym.sym == SDLK_RETURN && (e.key.keysym.mod & KMOD_ALT))))   /* F11 or Alt+Enter: fullscreen */
            SDL_SetWindowFullscreen(win, (SDL_GetWindowFlags(win) & SDL_WINDOW_FULLSCREEN_DESKTOP) ? 0 : SDL_WINDOW_FULLSCREEN_DESKTOP);
        if (e.type == SDL_TEXTINPUT && text_on) { text_in(e.text.text); kbm = 1; }
        if (text_on && e.type == SDL_KEYDOWN && !e.key.repeat && e.key.keysym.sym == SDLK_ESCAPE) { tap |= BTN_SELECT; kbm = 1; continue; }
#ifdef LK_DEV
        if (e.type == SDL_KEYDOWN && !e.key.repeat && e.key.keysym.sym == SDLK_F3) dev_toggle();   /* the developer readout (games/lightkeep/dev.h) */
#endif
        if (e.type == SDL_KEYDOWN || e.type == SDL_MOUSEBUTTONDOWN || e.type == SDL_MOUSEWHEEL) kbm = 1;
        if (e.type == SDL_CONTROLLERBUTTONDOWN ||
            (e.type == SDL_CONTROLLERAXISMOTION && (e.caxis.value > 12000 || e.caxis.value < -12000))) kbm = 0;
        if (e.type == SDL_CONTROLLERDEVICEADDED && !pad) {
            pad = SDL_GameControllerOpen(e.cdevice.which);
            if (pad) printf("\ngamepad: %s\n", SDL_GameControllerName(pad));
        }
        if (e.type == SDL_CONTROLLERDEVICEREMOVED && pad &&
            e.cdevice.which == SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(pad))) {
            SDL_GameControllerClose(pad);
            pad = NULL;
        }
#ifdef SDL_STICKS
        if (e.type == SDL_MOUSEBUTTONDOWN && !MOUSE_CAPTURED() && !NO_MOUSE_CAPTURE_ON) {
            MOUSE_CAPTURE(1);
            MOUSE_STATE((int *)NULL, (int *)NULL);      /* drop the jump of the capture */
            ignore_click = 1;
        }
        if (e.type == SDL_MOUSEWHEEL) {                 /* macOS turns Shift + wheel into a sideways scroll */
#ifdef HK_TEST
            e.wheel.x = hk_wx[hk_wr & 63]; e.wheel.y = hk_wy[hk_wr & 63]; hk_wr++;
#endif
            int d = e.wheel.y ? e.wheel.y : -e.wheel.x;
#ifdef LK_HOTEL
            act_tap |= d > 0 ? HX_PREV : d < 0 ? HX_NEXT : 0;       /* the wheel: the tool, an action and no button (keys.c "Wheel Up", "Wheel Down") */
#else
            tap |= d > 0 ? BTN_X | BTN_WHEEL : d < 0 ? BTN_Y | BTN_WHEEL : 0;
#endif
        }
#ifdef LK_HOTEL
        if (e.type == SDL_KEYDOWN && !e.key.repeat && e.key.keysym.sym >= SDLK_1 && e.key.keysym.sym <= SDLK_5)
            hotel_key_pick(e.key.keysym.sym - SDLK_1);      /* 1..5: that place of the tool ring */
#endif
        if (e.type == SDL_KEYDOWN && !e.key.repeat && e.key.keysym.sym == SDLK_ESCAPE) {
            tap |= BTN_START;                           /* pause / close the menu */
#ifdef LK_HOTEL
            if (hotel_scr_kind() == 1) MOUSE_CAPTURE(0);       /* HOTEL: Esc in play pauses and frees the mouse; Esc in a screen only closes it */
#else
            if (!game_keeps_mouse()) MOUSE_CAPTURE(0);          /* a game can say: this Esc only closes a menu, keep the mouse */
#endif
        }
#else
        if (e.type == SDL_KEYDOWN && e.key.keysym.sym == SDLK_ESCAPE) running = 0;
#endif
    }
    if (pinned && ((SDL_GetWindowFlags(win) & SDL_WINDOW_INPUT_FOCUS) ||
                   SDL_GetTicks() - start > 2000)) {
        SDL_SetWindowAlwaysOnTop(win, SDL_FALSE);
        pinned = 0;
    }
    const Uint8 *k = KEYBOARD_STATE();
    input_t in = read_gamepad(pad);
    in.kbm = (uint8_t)kbm;
    if (text_on) keys_text(&in, k, tap);
    else keys_play(&in, k, tap);
#ifdef LK_HOTEL
    in.act_pressed |= act_tap; act_tap = 0;
#ifdef SDL_STICKS
    hotel_mouse_free = (uint8_t)(kbm && !MOUSE_CAPTURED());
#endif
    if (text_on) in.act = in.act_pressed = 0;
#endif
#ifdef HK_TEST
    hk_last = in; hk_frames++;
    if (hk_build_only) return;
#endif

#ifdef LK_HOTEL
    int sk0 = hotel_scr_kind();
#endif
    runner_step(in);                        /* a wheel notch is held for this frame only */
#ifdef LK_HOTEL
    if (sk0 == 2 && hotel_scr_kind() == 1 && kbm && !MOUSE_CAPTURED()) {   /* the pause list closed: the mouse looks again, no second click */
        MOUSE_CAPTURE(1);
        MOUSE_STATE((int *)NULL, (int *)NULL);
    }
#endif

    SDL_UpdateTexture(tex, NULL, lcd, SCREEN_W * 2);
    SDL_RenderClear(ren);
    SDL_RenderCopy(ren, tex, NULL, NULL);
    SDL_RenderPresent(ren);

    stat_frames++;
    uint32_t now = SDL_GetTicks();
    if (now - stat_t0 >= 500) {
        uint32_t frames, bus_us, px;
        budget_last(&frames, &bus_us, &px);
        double fps = stat_frames * 1000.0 / (now - stat_t0);
        int focused = (SDL_GetWindowFlags(win) & SDL_WINDOW_INPUT_FOCUS) != 0;
        const char *state = !focused ? "CLICK THE WINDOW to play" : "OK (window focused)";
#ifdef SDL_STICKS
        if (focused && !MOUSE_CAPTURED()) state = "click to capture the mouse";
        else if (focused) state = "OK (mouse captured, Esc frees)";
#endif
        char title[200];
        snprintf(title, sizeof title,
                 WINDOW_TITLE WINDOW_DEV " | %.0f fps | bus %.2f/%.1f ms | RAM %zu/%d KB | px %.0fk | frame %u",
                 fps, bus_us / 1000.0, FRAME_BUDGET_US / 1000.0,
                 runner_ram() / 1024, RAM_BUDGET_BYTES / 1024,
                 px / 1000.0, frames);   /* px counts overdraw, so it has no fixed limit */
        SDL_SetWindowTitle(win, title);
        printf("\r  frame %6u | %4.1f fps | last bus %5.2f ms of %.1f | px %6u | keys %u clicks %u | %-31s",
               frames, fps, bus_us / 1000.0, FRAME_BUDGET_US / 1000.0, px, ev_keys, ev_clicks, state);
        fflush(stdout);
        stat_t0 = now;
        stat_frames = 0;
    }

}

#ifdef __EMSCRIPTEN__
/* Saves live in ./saves on an IndexedDB-backed filesystem so they survive a page reload. */
static int fs_ready, fs_ticks;
EMSCRIPTEN_KEEPALIVE void lk_fs_ready(void) { fs_ready = 1; }

static void web_frame(void)
{
    if (!fs_ready) return;                       /* wait until the saved worlds are loaded */
    static int inited;
    if (!inited) { inited = 1; world_progressive = 1; runner_init(); start = stat_t0 = SDL_GetTicks(); }
    static uint32_t last;                        /* the game is one fixed step per frame: hold it to SIM_FPS */
    uint32_t now = SDL_GetTicks();
    if (last && now - last < 1000 / SIM_FPS - 2) return;
    last = now;
    frame();
    if (++fs_ticks >= 120) { fs_ticks = 0; EM_ASM(FS.syncfs(false, function (e) {})); }
}
#endif

#ifdef HK_TEST
#define VSYNC_FLAG 0
#else
#define VSYNC_FLAG SDL_RENDERER_PRESENTVSYNC
#endif
/* The window, its renderer and the LCD texture (0: made). The test (HK_TEST) makes the same ones on SDL's dummy video driver. */
static int video_start(int scale)
{
    win = SDL_CreateWindow(WINDOW_TITLE, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                       SCREEN_W * scale, SCREEN_H * scale,
                                       SDL_WINDOW_RESIZABLE);
    ren = SDL_CreateRenderer(win, -1, VSYNC_FLAG);
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "nearest");   /* before the texture: crisp pixels */
    SDL_RenderSetLogicalSize(ren, SCREEN_W, SCREEN_H);
    SDL_RenderSetIntegerScale(ren, SDL_TRUE);                /* whole-number zoom only (black bars between sizes) */
    SDL_SetWindowMinimumSize(win, SCREEN_W, SCREEN_H);
    tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_RGB565, SDL_TEXTUREACCESS_STREAMING,
                                         SCREEN_W, SCREEN_H);
    if (!win || !ren || !tex) { fprintf(stderr, "SDL: %s\n", SDL_GetError()); return 1; }
    return 0;
}



__attribute__((weak)) void hal_cmdline(int argc, char **argv) { (void)argc; (void)argv; }   /* a game's host file may read its own flags (KYAN: --host, --join) */
int main(int argc, char **argv)
{
    if (argc > 1 && !strcmp(argv[1], "--ram-check")) return runner_ram_check();   /* run by make after linking */
    hal_cmdline(argc, argv);
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER | SDL_INIT_AUDIO) != 0) { fprintf(stderr, "SDL: %s\n", SDL_GetError()); return 1; }
    int scale = 3;                               /* SCALE=1 shows the LCD at its real 320x240 */
    if (getenv("SCALE") && atoi(getenv("SCALE")) > 0) scale = atoi(getenv("SCALE"));
    if (video_start(scale)) return 1;
    SDL_AudioSpec want = {0}, have;
    want.freq = AUDIO_HZ; want.format = AUDIO_S16SYS; want.channels = 2; want.samples = 512;
    audio_dev = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
    if (audio_dev) SDL_PauseAudioDevice(audio_dev, 0);

    SDL_StopTextInput();                         /* on only while the game asks for text (text_mode) */
    /* macOS does not let a terminal-launched program take focus by itself. */
    SDL_RaiseWindow(win); focus_app();
    printf("console-core running: window \"" WINDOW_TITLE "\" (%dx%d LCD shown at %dx).\n", SCREEN_W, SCREEN_H, scale);
#if defined(SDL_STICKS) && defined(LK_HOTEL)
    printf("Click the window to play (captures the mouse). Close the window to quit (it saves).\n"
           "  walk: W A S D    look: mouse    use tool near: left click    throw it far: right click\n"
           "  tool: 1-5, Q or wheel    lamp: F    interact: E    drop: G    notebook: N or Tab    controls: H or F1\n"
           "  sneak: Shift    pause: Esc (frees the mouse)    a screen closes with the key that opened it, or Esc\n"
           "  menus: arrows or W S, Space or Enter = OK, Backspace = back\n\n");
#elif defined(SDL_STICKS)
    printf("Click the window to play (captures the mouse). Close the window to quit (it saves).\n"
           "  move: W A S D    look: mouse    jump: Space    sneak: Shift\n"
           "  break/attack: left click    use/place: right click    hotbar: wheel or Z / C\n"
           "  inventory + crafting: E    pause: Esc (frees the mouse)    fly (creative): F\n"
           "  menus: W/S or arrows, Space or Enter = OK, Shift = back, Esc = close\n"
           "  A gamepad also works: sticks, triggers break/place, bumpers hotbar, A jump.\n\n");
#else
    printf("Click the window so it gets the keys.\n"
           "  D-pad: W A S D (or arrows)   A: K / right click   B: J / left click\n"
           "  START: Space                 SELECT: Q            quit: Esc\n\n");
#endif
    fflush(stdout);

#ifdef __EMSCRIPTEN__
    EM_ASM(
        FS.mkdir('/saves'); FS.mount(IDBFS, {}, '/saves'); FS.chdir('/');
        FS.syncfs(true, function (e) { Module._lk_fs_ready(); });
    );
    emscripten_set_main_loop(web_frame, 0, 1);   /* 0 fps = follow the display's refresh */
    return 0;
#else
    world_progressive = 1;
    runner_init();
    start = stat_t0 = SDL_GetTicks();
    while (running) {
        uint32_t frame_start = SDL_GetTicks();
        frame();
        uint32_t el = SDL_GetTicks() - frame_start;
        uint32_t want = 1000 / SIM_FPS;
        if (el < want) SDL_Delay(want - el);
    }
    printf("\n");
    runner_suspend();
    runner_report(stdout);
    if (pad) SDL_GameControllerClose(pad);
    if (audio_dev) SDL_CloseAudioDevice(audio_dev);
    SDL_Quit();
    return 0;
#endif
}
