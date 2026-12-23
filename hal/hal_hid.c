/*
 * hal_hid.c - check of the mouse and keyboard contract: core/hid_boot.c (the board's report parser) and hal/sdl_extra.h (the SDL host's fill).
 *
 * 1. Counts: 200,000 random boot-mouse reports; the sum of every dx, dy and wheel step handed out by hid_take over many frames equals the
 *    sum fed in (nothing lost, nothing scaled), also when one frame gets more than an int16 holds (the rest comes next frame).
 * 2. Buttons: bits 0..4 of the report are MB_LEFT .. MB_FWD.
 * 3. Keys: boot keyboard reports (modifier byte + 6 keys) become the held-key map; a released key clears; the roll-over code 1 is ignored.
 * 4. The key numbers are the SDL scancodes (so sdl_extra_fill and the board agree): static asserts below, and a fake SDL key state.
 * 5. Cost: the host time of a report and of hid_take (the board's instruction count is `tools/hid_cost.sh` / PICO.md).
 *
 * usage: build/hid        exit 1 on a failure
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "platform.h"
#include "hid_boot.h"
#include "sdl_extra.h"

_Static_assert(KEY_A == SDL_SCANCODE_A && KEY_Z == SDL_SCANCODE_Z && KEY_W == SDL_SCANCODE_W && KEY_1 == SDL_SCANCODE_1 && KEY_0 == SDL_SCANCODE_0, "letters and digits");
_Static_assert(KEY_SPACE == SDL_SCANCODE_SPACE && KEY_ESC == SDL_SCANCODE_ESCAPE && KEY_TAB == SDL_SCANCODE_TAB && KEY_ENTER == SDL_SCANCODE_RETURN, "specials");
_Static_assert(KEY_UP == SDL_SCANCODE_UP && KEY_LEFT == SDL_SCANCODE_LEFT && KEY_F1 == SDL_SCANCODE_F1 && KEY_F12 == SDL_SCANCODE_F12, "arrows, F keys");
_Static_assert(KEY_LCTRL + 122 == SDL_SCANCODE_LCTRL && KEY_LSHIFT + 122 == SDL_SCANCODE_LSHIFT && KEY_RGUI + 122 == SDL_SCANCODE_RGUI, "modifiers");

static int fails;
static void check(int ok, const char *what) { if (!ok) { printf("FAIL: %s\n", what); fails++; } }
static uint32_t rng = 12345;
static uint32_t rnd(void) { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return rng; }

int main(void)
{
    static hid_state_t h;
    input_t in;
    long fed_x = 0, fed_y = 0, fed_w = 0, got_x = 0, got_y = 0, got_w = 0;
    for (int frame = 0; frame < 2000; frame++) {
        int reports = (int)(rnd() % 200);
        for (int i = 0; i < reports; i++) {
            uint8_t r[4] = {(uint8_t)(rnd() & 31), (uint8_t)rnd(), (uint8_t)rnd(), (uint8_t)(rnd() % 5 == 0 ? rnd() : 0)};
            hid_mouse_report(&h, r, 4);
            fed_x += (int8_t)r[1]; fed_y += (int8_t)r[2]; fed_w += (int8_t)r[3];
        }
        memset(&in, 0, sizeof in);
        hid_take(&h, &in);
        got_x += in.mx; got_y += in.my; got_w += in.wheel;
    }
    for (int k = 0; k < 5; k++) { memset(&in, 0, sizeof in); hid_take(&h, &in); got_x += in.mx; got_y += in.my; got_w += in.wheel; }
    check(got_x == fed_x && got_y == fed_y && got_w == fed_w, "every mouse count handed out (nothing lost)");
    printf("counts: fed dx %ld dy %ld wheel %ld, handed out %ld %ld %ld\n", fed_x, fed_y, fed_w, got_x, got_y, got_w);

    /* a burst bigger than an int16: 300 reports of +127 = 38,100 */
    memset(&h, 0, sizeof h);
    for (int i = 0; i < 300; i++) { uint8_t r[3] = {0, 127, 0}; hid_mouse_report(&h, r, 3); }
    memset(&in, 0, sizeof in); hid_take(&h, &in);
    check(in.mx == 32767, "a frame hands out at most int16");
    int first = in.mx;
    memset(&in, 0, sizeof in); hid_take(&h, &in);
    check(first + in.mx == 38100, "the rest of the burst comes next frame");

    uint8_t r3[3] = {0x1f, 0, 0};
    hid_mouse_report(&h, r3, 3); memset(&in, 0, sizeof in); hid_take(&h, &in);
    check(in.mbtn == (MB_LEFT | MB_RIGHT | MB_MIDDLE | MB_BACK | MB_FWD), "five mouse buttons");
    r3[0] = 2; hid_mouse_report(&h, r3, 3); memset(&in, 0, sizeof in); hid_take(&h, &in);
    check(in.mbtn == MB_RIGHT, "right button alone");

    uint8_t kb[8] = {0x02, 0, KEY_W, KEY_A, KEY_SPACE, 0, 0, 0};              /* left shift, W, A, space */
    hid_kbd_report(&h, kb, 8); memset(&in, 0, sizeof in); hid_take(&h, &in);
    check(input_key_held(&in, KEY_W) && input_key_held(&in, KEY_A) && input_key_held(&in, KEY_SPACE) && input_key_held(&in, KEY_LSHIFT), "keys and modifier held");
    check(!input_key_held(&in, KEY_S) && !input_key_held(&in, KEY_LCTRL), "other keys not held");
    kb[2] = 0; kb[3] = 1; kb[4] = 0; kb[0] = 0;                                /* W released, roll-over code, space released */
    hid_kbd_report(&h, kb, 8); memset(&in, 0, sizeof in); hid_take(&h, &in);
    check(!input_key_held(&in, KEY_W) && input_key_held(&in, KEY_A) == 1 - 1 + (kb[3] == KEY_A) && !input_key_held(&in, KEY_SPACE) && !input_key_held(&in, KEY_LSHIFT), "released keys clear");
    int any = 0; for (int i = 0; i < KEY_BYTES; i++) any |= in.key[i];
    check(any == 0, "roll-over code 1 sets nothing");

    /* SDL: a fake keyboard state */
    Uint8 st[SDL_NUM_SCANCODES]; memset(st, 0, sizeof st);
    st[SDL_SCANCODE_W] = st[SDL_SCANCODE_LSHIFT] = st[SDL_SCANCODE_SPACE] = st[SDL_SCANCODE_F12] = 1;
    memset(&in, 0, sizeof in);
    sdl_extra_wheel(3); sdl_extra_wheel(-1);
    sdl_extra_fill(&in, st, SDL_BUTTON(SDL_BUTTON_LEFT) | SDL_BUTTON(SDL_BUTTON_X1));
    check(input_key_held(&in, KEY_W) && input_key_held(&in, KEY_LSHIFT) && input_key_held(&in, KEY_SPACE) && input_key_held(&in, KEY_F12) && !input_key_held(&in, KEY_A), "SDL keys map to the key map");
    check(in.mbtn == (MB_LEFT | MB_BACK) && in.wheel == 2, "SDL buttons and wheel");

    /* host cost */
    clock_t t0 = clock();
    uint8_t rr[4] = {1, 3, 250, 0};
    for (int i = 0; i < 5000000; i++) { rr[1] = (uint8_t)i; hid_mouse_report(&h, rr, 4); }
    double ns_rep = (double)(clock() - t0) / CLOCKS_PER_SEC * 1e9 / 5e6;
    t0 = clock();
    for (int i = 0; i < 5000000; i++) hid_take(&h, &in);
    double ns_take = (double)(clock() - t0) / CLOCKS_PER_SEC * 1e9 / 5e6;
    printf("host cost: report %.1f ns, hid_take %.1f ns (the board: tools/hid_cost.sh)\n", ns_rep, ns_take);

    printf(fails ? "hid: %d FAILED\n" : "hid: all checks passed\n", fails);
    return fails != 0;
}
