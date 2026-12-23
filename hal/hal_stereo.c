/*
 * hal_stereo.c - check of the stereo sound contract (platform.h, game.h, core/runner.c).
 *
 * Built twice. As a MONO game (no -DSTEREO_GAME): the game gives only game_audio; runner.c must hand exactly those samples to
 * hal_audio and never call hal_audio_stereo (a mono game sounds the same as before).
 * As a STEREO game (-DSTEREO_GAME, game_audio_channels = 2): a frame with a tone on the left ear only, then on the right only;
 * hal_audio_stereo must see the tone in out[2i] / out[2i+1] and silence in the other ear. Then the host with one speaker
 * (runner's default hal_audio_stereo) must get both ears added and halved. Also the two helpers of audio_ch.h.
 *
 * usage: build/stereo        build/stereo_mono        exit 1 on a failure
 */
#include <stdio.h>
#include <string.h>
#include "platform.h"
#include "game.h"
#include "runner.h"
#include "../hal/hal.h"
#include "audio_ch.h"

static int fails, ear;                       /* ear: which ear the game plays this frame (0 left, 1 right) */
static int16_t got[AUDIO_MAX_PER_FRAME * 2];
static int got_n, got_mono;
#ifdef STEREO_GAME
static int got_stereo;
#endif

static void check(int ok, const char *what) { if (!ok) { printf("FAIL: %s\n", what); fails++; } }

#ifdef STEREO_GAME
const uint8_t game_audio_channels = 2;
void game_audio_stereo(int16_t *out, int n)
{
    for (int i = 0; i < n; i++) { int16_t v = (int16_t)(i % 2 ? 12000 : -12000); out[2 * i] = ear == 0 ? v : 0; out[2 * i + 1] = ear == 1 ? v : 0; }
}
void game_audio(int16_t *out, int n) { int16_t t[AUDIO_MAX_PER_FRAME * 2]; game_audio_stereo(t, n); stereo_downmix(out, t, n); }
#else
void game_audio(int16_t *out, int n) { for (int i = 0; i < n; i++) out[i] = (int16_t)(i * 7 - 300); }
void game_audio_stereo(int16_t *out, int n) { (void)out; (void)n; fails++; printf("FAIL: a mono game's game_audio_stereo was called\n"); }
#endif

void hal_audio(const int16_t *s, int n) { got_mono++; got_n = n; for (int i = 0; i < n; i++) got[i] = s[i]; }
#ifdef STEREO_GAME
void hal_audio_stereo(const int16_t *lr, int n)
{
    got_stereo++; got_n = n; memcpy(got, lr, (size_t)n * 4);
}
#endif
int  hal_audio_want(void) { return AUDIO_PER_FRAME; }
uint32_t hal_time_us(void) { return 0; }
void hal_present_rect(const uint16_t *fb, rect_t r) { (void)fb; (void)r; }
void game_update(const input_t *in) { (void)in; }
void game_render(uint16_t *fb, dirty_t *d) { (void)fb; (void)d; }
void game_render_full(uint16_t *fb) { (void)fb; }
void game_init(void) {}
void game_suspend(void) {}
size_t game_state_bytes(void) { return 0; }
const char *game_name(void) { return "stereo check"; }
_Bool game_wants_text(void) { return 0; }

int main(void)
{
    input_t in;
    memset(&in, 0, sizeof in);
    const int n = AUDIO_PER_FRAME;
#ifdef STEREO_GAME
    for (ear = 0; ear < 2; ear++) {
        got_stereo = got_mono = 0;
        runner_sim(in);
        check(got_stereo == 1 && got_mono == 0, "a stereo game goes to hal_audio_stereo only");
        check(got_n == n, "n sample frames");
        int mine = 0, other = 0;
        for (int i = 0; i < got_n; i++) { mine += got[2 * i + ear] != 0; other += got[2 * i + 1 - ear] != 0; }
        check(mine == got_n && other == 0, ear == 0 ? "left-only tone: the left ear sounds, the right is silent" : "right-only tone: the right ear sounds, the left is silent");
        check(got[ear] == -12000 && got[2 + ear] == 12000, "the sample values arrive exactly, in L R order");
        printf("%s-only tone: %d of %d samples in that ear, %d in the other\n", ear ? "right" : "left", mine, got_n, other);
    }
    /* the one-speaker default: ears added and halved */
    ear = 0;
    int16_t lr[8] = {1000, 3000, -2000, 2000, 5, 6, 32767, 32767}, m[4];
    stereo_downmix(m, lr, 4);
    check(m[0] == 2000 && m[1] == 0 && m[2] == 5 && m[3] == 32767, "downmix adds the ears and halves (no overflow)");
#else
    for (int f = 0; f < 3; f++) {
        got_mono = 0;
        runner_sim(in);
        check(got_mono == 1 && got_n == n, "a mono game goes to hal_audio");
        int same = 1;
        for (int i = 0; i < n; i++) same &= got[i] == (int16_t)(i * 7 - 300);
        check(same, "the mono samples reach the host unchanged");
    }
    printf("mono game: %d samples per frame reach hal_audio unchanged, hal_audio_stereo never called\n", n);
#endif
    int16_t m1[5] = {1, -2, 3, 32767, -32768}, s2[10];
    stereo_from_mono(s2, m1, 5);
    int ok = 1;
    for (int i = 0; i < 5; i++) ok &= s2[2 * i] == m1[i] && s2[2 * i + 1] == m1[i];
    check(ok, "mono to stereo puts the same sample in both ears");
    printf(fails ? "stereo: %d FAILED\n" : "stereo: all checks passed\n", fails);
    return fails != 0;
}
