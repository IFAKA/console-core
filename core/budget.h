/* budget.h - the meters. Deterministic checks first, estimates clearly marked. */
#ifndef BUDGET_H
#define BUDGET_H

#include <stdio.h>
#include "platform.h"

/* Time to push rect r to the LCD over SPI at SPI_HZ (microseconds). */
uint32_t budget_bus_us(rect_t r);

void budget_record(uint32_t px, uint32_t steps, uint32_t rects, uint32_t bus_us, uint32_t host_us);
void budget_report(FILE *out, const char *game, size_t ram_bytes);   /* ram: game + framebuffer */

/* Live view for interactive hosts: frames so far, last frame's bus time and pixels. */
void budget_last(uint32_t *frames, uint32_t *bus_us, uint32_t *px);

#endif /* BUDGET_H */
