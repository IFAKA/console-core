# Measuring the game on a real Pico 2

Every CPU number in HISTORY.md is an instruction count under QEMU. This is the procedure that turns
it into wall-clock time on a board. First run: 2026-11-11 (below).

## Why it matters (Pico3D's thesis, Strobl 2022, RP2040 at 250 MHz)

- Frame time is quantised: one frame that finishes late waits for the next refresh. Of 5,087 benchmark
  frames, 3,123 made 25 ms (40 fps) and 1,964 needed 50 ms (20 fps). The worst frames decide the feel,
  not the average.
- Our worst frames are about 10 M instructions against 6.5 M on average (`make cpu-lk`).
- Their lessons: keep hot data in SRAM (ours is: vox, edits, tex, colhd, strips), and code in flash
  shares a 16 KB XIP cache between the cores.

## Procedure

1. Install the Pico SDK **2.2.0 or newer** (2.1.1 fails to build) with `lib/tinyusb`, and Arm's full `arm-none-eabi` toolchain (Homebrew's lacks newlib: `nosys.specs` missing). `export PICO_SDK_PATH=~/pico-sdk`. Built once with SDK 2.2.0 and gcc 14.3.rel1: both UF2s link, text 355 KB, bss 465 KB.
2. Build the bench target in `pico/` (`lightkeep_bench`, `-DBENCH`): it runs the same scripted frames as
   the QEMU estimate and prints real times over USB (`t_update`, `t_plan`, `t_draw`, `t_frame`).
3. Flash it to a Pico 2 and read the serial output.
4. Record per scene (day, night, walking, looking at a wall, water): average, worst, and the share of
   frames over 33.3 ms.

## Bands

- Pass: no more than 1% of frames over 33.3 ms, none over 66.6 ms.
- If it fails: first check core balance (`build/cores` models the strip split), then try the A/B below.

## A/B: render_rows in RAM

`render_rows` is 6.8 KB of code and runs from flash. Only 8.6 KB of RAM is free, so moving it with
`__not_in_flash_func` leaves about 1.8 KB. The thesis saw a RAM-placed rasteriser run slower at first
because of call veneers, so do not assume a gain: build both, run the same bench, keep the faster one.
Their `PICO_DIVIDER_IN_RAM` fix is an RP2040 flag; do not assume it applies to the RP2350.

## Record the result

Put the measured table in HISTORY.md under "Still open" and replace the QEMU-only claim.

## First real run (2026-11-11, a Pico 2 over USB only, no screen)
`lightkeep_bench`, 2 cores, 250 MHz, LIGHTKEEP master at dcdf0dd (with the far-land work): 599 scripted frames at full speed.
- Frame time: avg 28.9 ms, worst 41.2 ms (frame 149). **45 of 599 frames (7.5%) over 33.3 ms**, none over 66.6 ms. Against the bands above: **FAIL** (no more than 1% over).
- Histogram (ms): <25 54, <30 333, <33 167, <40 43, <50 2. Update 3.0 ms, draw 19.2 ms on average. game_init 0.66 s. A save: 16.8 ms.
- QEMU said 6.32 M instructions a frame; the board shows 2.29 cycles per instruction.
- The bench has no governor in the loop, which in real play lowers detail on heavy frames; so this is the full-detail cost. A play run with the governor on is not measured yet.
- The first run found a real bug: lcd8080's state machine started at `single`, and `lcd_idle()` waits for the pixel loop's pc, so the very first screen command waited forever (the board printed nothing). Fixed: it starts at the pixel loop.
- Not tested: the screen itself (no display was connected), audio, input, WiFi.

