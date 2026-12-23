/* hal_pico.h - what the Pico host's files share. */
#ifndef HAL_PICO_H
#define HAL_PICO_H

#include <stdbool.h>
#include <stdint.h>

void hal_before_flash(void);                       /* top up the sound before flash stops the chip for a while */
void svc_pico_init(void);                          /* checks the program leaves the save area alone */
bool svc_pico_set_date(int year, int month, int day, int hour, int minute);

#endif
