#include "budget.h"

static struct {
    uint32_t frames;
    uint64_t px_sum, steps_sum, rects_sum, bus_sum, host_sum;
    uint32_t px_max, steps_max, rects_max, bus_max, host_max;
    uint32_t over_bus;   /* frames whose display transfer alone exceeds the frame budget */
    uint32_t last_bus, last_px;
} B;

uint32_t budget_bus_us(rect_t r)
{
    if (r.w <= 0 || r.h <= 0) return 0;
    uint64_t bits = (uint64_t)r.w * (uint64_t)r.h * 16u;
    return (uint32_t)((bits * 1000000ull) / SPI_HZ) + SPI_RECT_OVERHEAD_US;
}

void budget_record(uint32_t px, uint32_t steps, uint32_t rects, uint32_t bus_us, uint32_t host_us)
{
    B.frames++;
    B.last_bus = bus_us;
    B.last_px = px;
    B.px_sum += px;       if (px > B.px_max) B.px_max = px;
    B.steps_sum += steps; if (steps > B.steps_max) B.steps_max = steps;
    B.rects_sum += rects; if (rects > B.rects_max) B.rects_max = rects;
    B.bus_sum += bus_us;  if (bus_us > B.bus_max) B.bus_max = bus_us;
    B.host_sum += host_us; if (host_us > B.host_max) B.host_max = host_us;
    if (bus_us > FRAME_BUDGET_US) B.over_bus++;
}

void budget_last(uint32_t *frames, uint32_t *bus_us, uint32_t *px)
{
    *frames = B.frames;
    *bus_us = B.last_bus;
    *px = B.last_px;
}

void budget_report(FILE *out, const char *game, size_t ram)
{
    uint32_t n = B.frames ? B.frames : 1;
    rect_t full = {0, 0, SCREEN_W, SCREEN_H};

    fprintf(out, "\n=== budget report: %s, %u frames ===\n", game, B.frames);

    fprintf(out, "\n[HARD CHECKS - deterministic, do not depend on the CPU]\n");
    fprintf(out, "  frame budget            : %.1f ms (%d fps)\n",
            FRAME_BUDGET_US / 1000.0, TARGET_FPS);
    fprintf(out, "  full-screen redraw cost : %.1f ms of display bus at %u MHz SPI  -> %s\n",
            budget_bus_us(full) / 1000.0, SPI_HZ / 1000000u,
            budget_bus_us(full) > FRAME_BUDGET_US * 85 / 100
                ? "too close to the whole frame; dirty rects are mandatory"
                : "affordable");
    fprintf(out, "  display bus per frame   : avg %.2f ms, worst %.2f ms  -> %s\n",
            B.bus_sum / (double)n / 1000.0, B.bus_max / 1000.0,
            B.over_bus ? "FAIL (some frames cannot be sent in time)" : "PASS");
    fprintf(out, "  frames over bus budget  : %u of %u\n", B.over_bus, B.frames);
    fprintf(out, "  RAM (game + video)      : %zu B of %d B  -> %s\n",
            ram, RAM_BUDGET_BYTES, ram <= RAM_BUDGET_BYTES ? "PASS" : "FAIL");

    fprintf(out, "\n[WORK COUNTERS - same code on the board gives the same numbers]\n");
    fprintf(out, "  pixels written / frame  : avg %.0f, worst %u (overdraw included)\n",
            B.px_sum / (double)n, B.px_max);
    if (B.steps_max)
        fprintf(out, "  ray-march steps / frame : avg %.0f, worst %u\n",
                B.steps_sum / (double)n, B.steps_max);
    fprintf(out, "  LCD rects / frame       : avg %.2f, worst %u\n",
            B.rects_sum / (double)n, B.rects_max);

    fprintf(out, "\n[CPU - NOT A PREDICTION]\n");
    fprintf(out, "  host time / frame       : avg %.0f us, worst %u us (on THIS computer)\n",
            B.host_sum / (double)n, B.host_max);
    fprintf(out, "  Pico 2 time per frame is unknown until the same counters are measured\n");
    fprintf(out, "  once on a real board or on an emulator calibrated against known firmware.\n\n");
}
