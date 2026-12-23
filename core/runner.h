#ifndef RUNNER_H
#define RUNNER_H

#include <stdio.h>
#include "platform.h"

void runner_init(void);
/* One frame: update, render, send dirty rects, record the meters.
 * The host fills held and the sticks; the runner computes pressed. */
void runner_step(input_t in);
/* The same frame without drawing (update and sound only), for a test's logic-only loops. The game draws by
 * comparing what it last showed with the state now, so the next runner_step redraws whatever changed. */
void runner_sim(input_t in);
void runner_report(FILE *out);
size_t runner_ram(void);        /* game state + framebuffer (or strips): what RAM_BUDGET_BYTES limits */
/* The build check (`build/sdl-lk --ram-check`): prints the total, returns 1 when over budget. */
int runner_ram_check(void);
void runner_suspend(void);      /* host closing: let the game save */

#endif /* RUNNER_H */
