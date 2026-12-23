/*
 * game.h - the whole API a game implements. Nothing else is required.
 *
 * A game never talks to hardware. It updates its state, draws into the
 * framebuffer, and reports WHICH rectangles changed. The platform sends only
 * those rectangles to the LCD (exactly what a real ST7789/ILI9341 allows) and
 * charges the bus time for them.
 */
#ifndef GAME_H
#define GAME_H

#include <stdbool.h>
#include "platform.h"

#define MAX_DIRTY 8

typedef struct {
    rect_t r[MAX_DIRTY];
    int    n;
} dirty_t;

/* Called once. The first frame MUST mark the whole screen dirty. */
void game_init(void);

/* Called once per frame with the buttons and sticks (see input_t). */
void game_update(const input_t *in);

/* Draw changes into fb and list the rectangles that changed in *dirty. */
void game_render(uint16_t *fb, dirty_t *dirty);

/* Optional (a build that defines GAME_STRIPS): drawing without a framebuffer.
 * The LCD (ST7789 / ILI9341) keeps the picture in its own RAM, so a host can
 * draw each dirty rectangle a strip at a time into a small buffer and send it,
 * instead of keeping the whole screen in RAM. game_render must equal
 * game_plan + game_draw of each rectangle + game_drawn.
 *   game_plan:  once per frame, after game_update: which rectangles change.
 *   game_draw:  draw what a full redraw puts inside clip, nothing else. fb is
 *               addressed as the whole screen (fb[y * SCREEN_W + x]), but only
 *               the rows of clip exist: no other row may be read or written.
 *               The host calls it for the parts of a rectangle top to bottom.
 *   game_drawn: every part of every rectangle has been drawn. */
void game_plan(dirty_t *dirty);
void game_draw(uint16_t *fb, rect_t clip);
void game_drawn(void);

/* Work the update leaves for the idle core (world columns). A host may call game_job() once, on any core, from the moment game_update
 * has returned: on a two-core board core 1 runs it while core 0 plans, then draws parts. It may also run in the draw, or after game_plan
 * on one core (the last one: a host that does so gets the same game). It has returned before the next game_update. A game that defines
 * GAME_CORES ends game_update with everything the job and the plan share made ready (it reads nothing the job writes in game_plan;
 * what game_draw reads is as before: nothing the job writes). A host that never calls it gets the same game: the next update does the job first. */
void game_job(void);

/* Optional (a build that defines GAME_CORES, the number of cores): both cores of a two-core board draw the
 * same frame. After game_plan the host calls game_serial_rect() once; any part of a rectangle outside it
 * may then be drawn by either core, two game_draw calls at once (different clips, never the same row);
 * game_plan, game_drawn and the audio stay on core 0, and the other core is idle between frames. The game
 * asks the host which core it is on with game_core() (0 or 1) and keeps whatever game_draw writes once per
 * core. Inside the serial rectangle (a menu, which keeps its text in variables of its own; everything
 * for a frame that grabs a picture) only core 0 draws. An empty
 * rectangle: no limit. */
#ifdef GAME_CORES
int    game_core(void);
rect_t game_serial_rect(void);
#endif

/* Reference render of the entire current state from scratch.
 * Used by the selftest to prove game_render's dirty rectangles are correct. */
void game_render_full(uint16_t *fb);

/* Fill the next n sound samples (AUDIO_HZ, mono). Called once per frame. */
void game_audio(int16_t *out, int n);

/* Stereo (optional). A game with two ears defines `const uint8_t game_audio_channels = 2;` (the platform has a weak default of 1,
 * include/audio_ch.h) and this: n sample frames, interleaved L R, so out holds 2n int16 and out[2i] is the left ear. A host
 * with one speaker, or a check that only listens to the mono path, still calls game_audio, so a stereo game defines that too
 * (usually the two ears added and halved, stereo_downmix in audio_ch.h). */
void game_audio_stereo(int16_t *out, int n);

/* The host is about to power off or close: save now if the game saves. A board with its own screen may keep calling game_update/render
   with no input afterwards (the window is gone): the game leaves a quiet screen up, not a menu. */
void game_suspend(void);

/* Bytes of persistent game state (for the RAM meter). */
size_t game_state_bytes(void);

const char *game_name(void);

/* True while a text field is open. A host with a keyboard then sends what is typed in
 * input_t.text and keeps the letter keys off the buttons; the pad works as always. */
bool game_wants_text(void);

#endif /* GAME_H */
