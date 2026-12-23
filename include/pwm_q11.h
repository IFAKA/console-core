/*
 * pwm_q11.h - 16-bit samples to the board's 11-bit PWM level (0..2047, 1024 the middle).
 *
 * Plain truncation (s >> 5) turns a quiet tail or a fade into distortion locked to the signal. This adds
 * triangular dither of one step and first-order error feedback: the error is uncorrelated hiss, pushed up
 * towards 11 kHz where the little speaker rolls off and away from 1-4 kHz where the ear is keenest.
 * Exact silence stays exact (no hiss when nothing plays). build/sound checks it against truncation.
 */
#ifndef PWM_Q11_H
#define PWM_Q11_H
#include <stdint.h>

typedef struct { int32_t err; uint32_t rng; } pwm_q11_t;

static inline uint16_t pwm_q11(pwm_q11_t *q, int16_t s)
{
    if (s == 0 && q->err > -32 && q->err < 32) { q->err = 0; return 1024; }
    q->rng = q->rng * 1664525u + 1013904223u;
    int32_t d = (int32_t)(q->rng >> 27) + (int32_t)(q->rng >> 11 & 31) - 31;   /* TPDF, one step (32) each way */
    int32_t v = (int32_t)s - q->err;
    int32_t l = (v + d + 16) >> 5;
    if (l > 1023) l = 1023;
    if (l < -1024) l = -1024;
    q->err = (l << 5) - v;                         /* fed back, shaped by 1 - z^-1 */
    if (q->err > 2048) q->err = 2048;              /* clipped: do not wind up */
    if (q->err < -2048) q->err = -2048;
    return (uint16_t)(l + 1024);
}
#endif
