# LIGHTKEEP on the Raspberry Pi Pico 2: parts, wiring, building, measuring

Status: the firmware (`pico/`) compiles and links with the Pico SDK 2.x and the Arm GNU toolchain 14.3, and
everything it rests on that can run on a Mac does (see "What is tested"). **It has never run on a board.**
The first thing to do with a board is `lightkeep_bench` (below): it prints what the real chip takes, which the
QEMU estimate in HISTORY.md could only guess (1.2-1.8 cycles per instruction).

## Parts

Cheapest generic parts, bought as modules. Prices are my estimates for one-off orders from the usual
marketplaces, in EUR, not checked against today's listings; shipping and your local tax come on top.

| # | Part | What to ask for | Qty | EUR (low-typical) |
|---|---|---|---|---|
| 1 | Raspberry Pi **Pico 2** (RP2350, 4 MB flash, no PSRAM) | "Raspberry Pi Pico 2", not the W (the W's radio is not used) | 1 | 5-7 |
| 2 | **2.4" 320x240 SPI TFT** | "2.4 inch TFT LCD 240x320 SPI ILI9341", the red board with a card slot and touch pins on it; an ST7789 one also works (`-DLCD_DRIVER=ST7789`). 4-wire SPI, not the 8/16-bit parallel one | 1 | 4-8 |
| 3 | Tactile buttons 6x6 mm | 15 (D-pad 4, A, B, X, Y, L, R, LT, RT, START, SELECT, HOME). A pack of 20-100 is the cheapest way | 12 | 1-3 |
| 4 | **Thumbsticks** (the PS2-style XY modules, 5 pins) | 2 | 2 | 1.5-3 |
| 5 | **ADS1115** 16-bit ADC module (I2C) | The Pico has 3 usable analog pins, two sticks need 4 | 1 | 2-4 |
| 6 | Amplifier **PAM8403** module (or any small class-D board) | "PAM8403 amplifier module 5V" | 1 | 0.7-1.5 |
| 7 | Speaker 8 ohm, 28-40 mm | | 1 | 0.7-1.5 |
| 8 | Breadboard (or perfboard), jumper wires | A half-size breadboard and a pack of dupont wires | | 3-6 |
| 9 | USB cable and a 5 V supply (a phone charger or a power bank) | You have them | | 0 |
| | **Total, the full controller** | | | **about 20-35** |
| 10 | *Optional:* **DS3231** RTC module with its battery | Gives the game the date: crops that ripen on real days, the daily race, the parents' play limit. Without it the game still plays, those just do not count | 1 | 1.5-3 |
| 11 | *Optional:* 1 uF capacitor and 1 kOhm resistor | Filter between the PWM pin and the amplifier (see wiring) | | 0.1 |
| 12 | *Optional:* LiPo 1000 mAh + TP4056 charger + switch | Portable: the Pico's VSYS takes 1.8-5.5 V | | 4-7 |

The minimum that runs the game for a quick test is parts 1, 2 and 3 (8 buttons), about 12-18 EUR; the game
needs the sticks for looking around (the right stick is the mouse), so the full set is the real build.
The 3.3 V regulator of the Pico feeds the screen, the ADC and the clock (about 100 mA with the backlight on).

## A breadboard with the SPI screen, keys from the Mac

`cmake -S pico -B build/pico-screen -DPICO_BOARD=pico2 -DSCREEN=spi -DKEYS_USB=ON`, flash `lightkeep`, then `./play-mac.sh pico`
in the game repo. The picture is on the module; the Mac window stays black and only sends the keys and mouse. The title
shows on the module before any window connects. No pads, no sound. LED of the module goes to 3V3 (no backlight pin).
`-DLCD_DRIVER=ST7789` or `-DLCD_MADCTL=0xE8` if the picture is wrong. Ran on a Pico 2 W on a breadboard (2026-12-16). Benchmark (`lightkeep_bench`, 600 frames), as the boards asked for it (the real rate was never logged then; since 2026-12-19 the game prints a `clock:` line at boot, at frame 150 and on the USB command `clock`): 25 MHz 15.4 fps; 62.5 MHz 29.9 fps average, 226 of 599 frames over 33.3 ms, worst 150 ms. **Clock options**: the board build runs clk_sys at `CPU_MHZ` (250), and the SPI is clk_sys over an even divider, rounded down: 250 MHz gives 62.5 MHz (full screen 19.7 ms), 200 gives 50 (24.6 ms), 150 gives 37.5 (32.8 ms). cmake prints the rate it will get; `-DCPU_MHZ=200 -DLCD_SPI_HZ=50000000` etc. build the others. One flash, several rates: the USB command `spi 50000000` re-sets the rate while the DMA is idle (the answer is a new `clock:` line). The ILI9341 is rated 10 MHz for writing (100 ns a cycle); 62.5 and 50 are 5-6 times over that: a garbled or striped picture at the top of the screen is the sign, then drop to 41.7 / 31.25 / 25 MHz. The RP2350 is rated 150 MHz; 250 at 1.10 V is an overclock (the SDK examples do it; the datasheet does not guarantee it). Power off: close the window, wait 5 s (the game saves and restarts), unplug. The GPIOs are
`PIN_SPI_LCD_*` in pins.h; the wiring table below is the SPI one for the screen's pins only.

## Wiring

Every number is in `pico/pins.h`; change it there. GPIO numbers, not the pin numbers on the board's edge.

| Pico GPIO | Goes to | Notes |
|---|---|---|
| GP18 | LCD SCK (CLK) | SPI0 clock |
| GP19 | LCD SDI (MOSI, DIN) | SPI0 TX. The LCD's SDO (MISO) stays unconnected |
| GP17 | LCD CS | |
| GP20 | LCD DC (RS) | |
| GP21 | LCD RESET (RST) | |
| GP22 | LCD LED (BL) | backlight; or wire the module's LED pin to 3V3 and leave GP22 free |
| 3V3 | LCD VCC | the red modules accept 3.3 V (they have a regulator for 5 V too) |
| GND | LCD GND | the touch and card pins are not used |
| GP4 / GP5 | SDA / SCL of the ADS1115, and of the DS3231 if you have one | I2C0, 400 kHz; modules have their own pull-ups, the Pico's are also on |
| 3V3, GND | ADS1115 VDD, GND; DS3231 VCC, GND | ADS1115 ADDR to GND (address 0x48) |
| ADS1115 A0 / A1 | left stick X / Y | the stick's +5V pin to **3V3**, not 5 V |
| ADS1115 A2 / A3 | right stick X / Y | |
| GP14 | amplifier input (through 1 uF in series, and 1 kOhm + 10 nF to GND if you have them) | PWM sound, 22 kHz mono, 11 bits |
| VBUS (5 V), GND | amplifier power | the speaker goes on the amplifier's output |
| GP0 | UP | all buttons: one leg to the GPIO, the other to GND |
| GP1 | DOWN | |
| GP2 | LEFT | |
| GP3 | RIGHT | |
| GP6 | A | jump / confirm |
| GP7 | B | back |
| GP8 | START | pause |
| GP9 | SELECT | inventory and crafting |
| GP10 | X | hotbar left |
| GP11 | Y | hotbar right |
| GP12 | L | place / use (the right mouse button on the Mac) |
| GP13 | R | break / attack (the left mouse button) |
| GP15 | LT | second shoulder, behind L: acts as X (hotbar left) |
| GP16 | RT | second shoulder, behind R: acts as Y (hotbar right) |
| GP26 | L3 | left stick's push (the module's SW pin): sneak |
| GP27 | R3 | right stick's push (SW pin): wired and read, no action yet |
| GP28 | HOME | centre button below the screen: pause, same as START |

The sticks' signs: push up must read positive on Y. If the camera looks the wrong way, flip it in
`pico/pins.h` (`STICK_FLIP_*`). If the picture is mirrored or turned, change the orientation byte
(`-DLCD_MADCTL=0x68`, `0xE8`, `0x28`, `0x48`... the usual ILI9341 values). Washed out colours on an ST7789:
it needs inversion on (the code does that); on an ILI9341 with swapped red and blue, flip bit 3 of the byte.

## Build and flash

```
git clone --recurse-submodules https://github.com/raspberrypi/pico-sdk ~/pico-sdk     # SDK 2.x
brew install cmake                       # the Arm GNU toolchain from developer.arm.com (Homebrew's lacks newlib):
export PICO_TOOLCHAIN_PATH=/path/to/arm-gnu-toolchain-14.3.rel1-.../bin
export PICO_SDK_PATH=~/pico-sdk
cmake -S pico -B build-pico              # -DLCD_DRIVER=ST7789, -DLCD_MADCTL=0x68, -DCPU_MHZ=300 ... (pico/CMakeLists.txt)
cmake --build build-pico -j8
```

Hold BOOTSEL, plug in the USB, copy `build-pico/lightkeep.uf2` (the game) or `build-pico/lightkeep_bench.uf2` to the
`RP2350` drive. USB serial (`screen /dev/cu.usbmodem* 115200`): `stats` prints the last frame's times and the
save store; `date 2026-10-19 18:30` sets the DS3231 (the time of day is for the play diary; without it, 00:00);
`blob 16` prints the play diary as hex: save it to a file and run `build/report --hex file` on the Mac.

Size of what the build made: code 759 KB of flash (the saves have the last 3 MB; measured on the real firmware 2026-10-22, 286 KB was an early build), RAM 451 KB of the 520 KB
(the game's 388 KB, four 10 KB strip buffers, 16 KB for the game's stack, 8 KB for core 1's, the save store's
~14 KB, SDK and USB).

## Hot code in SRAM

The code is in flash behind a 16 KB 2-way XIP cache with 8-byte lines; the view's hot code (about 47 KB run in a frame,
13 KB for 90 % of the instructions) does not fit it, so 60 % of a frame was cache misses. `LK_HOT` (lightkeep.h; the
Pico build defines `LK_HOT_SRAM`, cmake option `LK_HOT_SRAM`, default ON) puts a function in the SDK's
`.time_critical.*` section, which crt0 copies to SRAM at boot. Marked: render_rows, trace_n, shade_n, march, tinted,
color_at, look_mix, the eight walk_n, box_hit, light_at_hot, mob_px, vis_at, plot, plot_part, view_fade, vnoise2,
vnoise2f, river_field, ui_fill: 26 KB. To make that small, render.c's cold paths are functions of their own, in flash
(`LK_SPLIT`, on with `LK_HOT_SRAM`): the map's copy of the view, glass panes, a bed's light, a wild plant, the water's
mirror and what shows through water, the mixture reads of one colour; render_rows had 90 KB.

Measured on arcsim-gem5 (`make cpu-lk-gem5`'s build with the pico map, hot code linked into SRAM, 10 frames, seed 1,
cycles per redrawn frame, instructions from the QEMU build of the same code):

| Variant | cycles / frame | instructions / frame | code in SRAM |
|---|---|---|---|
| A. all in flash | 99.2 M | 23.40 M | 0 |
| B. the hot functions, render_rows whole (90 KB) | does not link in the model: 38 KB over its SRAM | | 112 KB |
| B-lite. the same without render_rows | 39.5 M | about 23.4 M | 25.7 KB |
| C. the split (above), -O2 | 34.1 M (2.9x) | 23.32 M | 43 KB |
| E3. C with more cold paths split out (committed) | 35.7 M (2.8x) | 23.54 M | 26.1 KB |
| D. C with render.c, render_tex.c at -Os | 46.0 M | not run | 25.8 KB |

E3 is 4.2 cycles per instruction down to 1.5. -Os costs 35 % over -O2, so it is not the way to make the code fit. The board
build's RAM: the SDK linker script has 512 KB for data; before 34.5 KB was free (PICO.md above counted 520 KB with the two 4 KB
stack banks), with E3 9.9 KB. So each hot byte added costs a byte of that. A model, not a board: the real copy at boot, the
cost of the veneers (flash and SRAM are 256 MB apart, a call between them is a 2-instruction trampoline) and the second core's
fetches from the same SRAM bank as its data are as the model has them.

## What runs where

- **Screen.** SPI0 sends 16-bit words (the pixel's high byte goes first, no swapping in software) by DMA.
  The game draws in strips of 16 rows (`GAME_STRIPS`, no framebuffer; the panel keeps the picture). Each strip
  is a window of its own (CASET / RASET / RAMWR, 11 bytes), so strips may arrive in any order.
  **The SPI cannot be 40 MHz at a 150 MHz chip** (the board build runs 250 MHz, where it is 62.5, see "A breadboard with the SPI screen"): it divides the peripheral clock by an even number, so it is
  37.5 MHz (or 75 MHz, or 25 MHz). 37.5 MHz sends a whole screen in 32.8 ms of the 33.3 ms frame (the QEMU
  table assumed 30.7 ms at 40 MHz). The whole-screen frames of the game are therefore bus-bound at about
  29-30 fps whatever the CPU does. `-DLCD_SPI_HZ=75000000` halves that and is what an ST7789 (62-80 MHz
  parts) may take; an ILI9341 is rated 10 MHz for writing and is usually fine at 37.5, not at 75.
- **Two cores.** Core 0 runs the game (`game_update`, `game_plan`, audio, buttons), draws strips and feeds the
  DMA from its interrupt; core 1 only draws strips. `game.h` has the contract (`GAME_CORES`, `game_core`,
  `game_serial_rect`): the game keeps what drawing writes once per core, and menus (which build their lines as
  they draw) are drawn by core 0 alone. A frame's strips are shared by a split that moves one strip a frame
  towards the core that finished last. Strips are claimed through four buffers; a buffer is drawn into, queued,
  sent by DMA and given back.
- **Sound.** PWM, 22,050 Hz, one DMA channel paced by a DMA timer from a 2,048-sample ring. `game_audio` makes
  samples at any count, so the ring is topped up between strips and the sound does not follow the frame rate.
  Before a flash erase it is topped up to full (the chip stops for ~45 ms).
- **Saves.** `core/flashstore.c` on the last 3 MB of flash: sectors of 4 KB rewritten whole into a free
  sector, newest wins, a header written after the data (a power cut loses the write, never half of it), erased
  lazily, spread over all sectors. A save slot is one sector (a save is ~1.2 KB). Why not littlefs: see the
  header of `core/flashstore.h` (the album rewrites a 190 KB file's header after every photo).
  A write that spans two sectors is not all-or-nothing; the game's "header last" ordering takes care of that.
  A world's flash use is what it is made of: a large one (a full album, journal and edit logs) is up to
  about 1 MB, so three big worlds do not all fit in 3 MB; the game is told "no" by a full flash and says so.
  Regions: a world's changes to its terrain are keyed sectors (world, rx, rz; 32 x 32 columns) of delta-coded changes
  (`fs_region_*`, `core/rdelta.h`); a region write is 1-6 sectors that count only when all are there (the old version
  stays readable until then); a save of a few changes can instead write one **part** (`fs_part_*`, one sector for a range of the
  1,024 columns; it takes those columns from older pieces, an old whole chain counts as one piece of all columns): one sector a
  save for a region of any size, power-cut safe because the part's header is its one atomic commit. Index 9,984 B of RAM
  (keys 3,840 + piece links and column ranges 6,144), rebuilt from the headers at start-up (a boot scan paints the pieces newest
  first; an old image loads as it was).
- **Clock.** `svc_today()` reads a DS3231 once a second; without one it returns 0 (the game's "no clock").

## Benchmark: what to run first

`lightkeep_bench.uf2` starts a survival world at once and runs the 600 scripted frames of `make cpu-lk` (seed 1)
at full speed, each until its last pixel has left, then prints (open the serial port within 5 s of the start;
send `1` to run on one core only, so you get both numbers):

- frame time average and worst, fps (capped at 30), how many frames took over 33.3 ms, a histogram;
- update / draw split, `game_init`, the time a save takes, the save store's sector counts;
- the cycles per instruction the board really needs, from the QEMU instruction count (a play frame is 17-24 M instructions; the 6.32 M of the early QEMU run was a lighter frame).

What I expected from QEMU and an assumed 1.2-1.8 cycles each (13-30 fps) was too kind: the arcsim-gem5 model (below) says 4.4 cycles each, 2.3-3.9 fps in play. Only a board settles it. If the bench says 1.8 or worse, the
cheapest ways out are `-DCPU_MHZ=300` (not guaranteed, needs 1.3 V), the 240x160 view
(`make LK="-DLK_VIEW_W=240 -DLK_VIEW_H=160"` for the QEMU build; CMake: add the two defines), and a faster SPI.

**Where the time goes on the real chip:** `pico/bench.sh --sample` runs the same benchmark while each core notes the
address it is at 10,000 times a second (`BENCH_SAMPLE` in hal_pico.c), then `pico/samples.py` prints the functions by share.
It sees waits on flash, which the QEMU model under-counts. A core with nothing to do shows as the function it waits in.

## Play over USB (a Pico 2 with no screen)

The game runs on the real board; the Mac shows it and sends the keys. From the game's repo, with `PICO_SDK_PATH` set:

    cmake -S pico -B build/pico-link -DPICO_BOARD=pico2 -DLINK=ON
    cmake --build build/pico-link -j8
    picotool load -f -x build/pico-link/lightkeep.elf     # -f: reboots a running LINK build, no BOOTSEL button
    make build/pico-play
    build/pico-play --serial

Build both sides from the same console-core: the marks in the stream carry a format number (`UL_MAGIC`), so a window and a
board built apart report it instead of showing garbage. Measured on a Pico 2 (600 frames, `--script --seed 1`, save area
blank before each run so that runs compare): 28.5-28.9 fps, 29.3-30.0 ms a frame on average, 114-164 frames over 33.3 ms
(before 2026-12-13: 26.9 fps, 32.7 ms, 269-276), worst 163 ms (not explained yet). `--csv FILE` writes each frame's times.

The two cores take strips as they go (core 0 from the top, core 1 from the bottom), the packing runs from SRAM, and the
frame governor is told the real time of drawing, packing and sending, so a view that USB makes too dear loses a little
detail.

The window title has the board's own times (fps, ms a frame, update, draw and send, KB/s). Each strip is drawn, packed
(pieces already in it are copied, not sent again) and sent by the core that drew it (`core/usblink.h`, checked by `hal/usblinkcheck.c`). Saves keep to 512 KB from the
same start as a normal build (0x100000), so what lies above 0x180000 (a MicroPython filesystem) is not touched. The sound goes
to the Mac too (`UL_AUDIO`: the samples the board's ring made since the last frame, 22,050 a second, about 44 KB/s; mono builds only),
and the window plays it. Measured 2026-12-19: 22 k samples a second arrive, real sound in play. When the window closes, the board saves and restarts after 3 s.

## Play at the Pico's speed

`make pico-play-dev` is the window with the developer tooling (LK_DEV, `-DPP_DEV_ENV`): the window's LK_DEV_* variables reach the guest through an `env` file in the FIFO directory (the guest has no getenv), F3 arrives as bit 1 of `input_t.kbm`; `./dev.sh play --pico`. `make pico-play` (`PHOTOS=1`: the first slot's photo blobs in real storage, `-DPP_PHOTOS -DSMALLS=16`, 79 KB more RAM; without it a blob is 1 KB and no small picture fits) lets you play LIGHTKEEP on the Mac with the same machine code the Pico 2 runs (the game built for
the Cortex-M33, run under QEMU), in a window, as slowly as the Pico would show it. `hal/hal_picoplay.c` is the
board side: each frame it takes the keys, runs the game, counts the instructions, and sends back the strips it
drew and the sound. `hal/picoplay_view.c` is the window: it holds each picture back until the Pico would have
finished it, and never skips a frame to catch up, so you feel a slow frame. The window title (and
`build/log/pico-play.log`, once a second) shows the Pico's fps, ms per frame (cpu and lcd), the worst frame and
the instructions per frame.

The frame time is the one `hal_qemu.c` uses: instructions x cycles per instruction at the clock; the update and
sound on one core, the drawing split over two; the LCD transfer alongside; the longer of the two, never under
33 ms. Options: `--cpi X` (4.4), `--mhz N` (the clock the game was built for, 250 for the board: the guest reports its `LK_MHZ` in the hello and the window uses it; the status line shows it), `--cores 1|2` (2), `--free` (no waiting, to compare),
`--seed N --frames N --script` (the seeded test input instead of keys), `--headless` (no window),
`--ppm PATH` (the final screen). Keys are those of `make sdl-lk` (README.md). Saves live in RAM for the session.

Approximate: 4.4 cycles per instruction is one measurement on arcsim-gem5's Pico 2 model (flash cache, banked SRAM),
9 game frames, seed 1, 2026-10-22: 103.5 M cycles for 23.4 M instructions. The game's code runs from flash and the
hot drawing code is far bigger than the 16 KB cache (9.15 M misses, about 60 % of the time). Start-up code measured
1.67-1.8. One number stands for every frame, and a menu or a dark cave will differ. Split over two cores is assumed
even (the serial rect of `game_serial_rect` is not modelled).

### What drawing costs: `./prof.sh`

`./prof.sh` counts the instructions the drawing takes on the Cortex-M33, exactly. It runs five scenes on the
`-g` M33 binary under `build/pico-play --headless` with a QEMU plugin (`hal/qemu/prof_plugin.c`) that adds up the
instructions between the entry of `game_plan()` and the entry of `game_audio()` (that is "draw": the plan, the
strips, the writes, `game_drawn`; update and sound are left out). The scenes (all seed 1, 260 frames): `still`
(stand on open grass), `walk` (walk forward), `turn` (turn steadily), `tree` (face a canopy from 1-2 blocks),
`night` (still, clock set late; its own binary). One line each, `still draw min/median/p95/max M insns, N frames`
(the frames after the walk to the spot), and a last line with the worst p95. The split per function, by symbol
and inline-aware (`addr2line -i`), and the top source lines go to `build/log/prof-NAME.log`; the last frame to
`build/prof/NAME.ppm`. The scenes run in parallel, one per core (about 30 s the first time, 12 s after).

- `./prof.sh NAME...` runs only those scenes; `--elf PATH` (and `--elf-night PATH`) profiles a `-g` elf you built.
- The build uses the Makefile's own `picoplay-auto.elf` rule (read with `make -n`) plus `-g`, so the flags cannot drift.
- `./prof.sh --same BASE` proves a speed change left the picture alone. It builds git rev `BASE` (a temporary
  worktree in `build/prof/`, removed after) and this tree, runs each scene on both with `--hash` (the CRC of
  the whole screen after every frame) and exits 1, naming the scene and the first frame that differs, if any
  frame differs. Use `./prof.sh --same master` before a commit that is meant to change speed and nothing else.
- `pico-play` itself also takes `--keys "0-159:LY=127"` (frame ranges, sticks LX LY RX RY MX MY), `--plugin SPEC`
  (or env `PICOPLAY_PLUGIN`) and `--hash PATH`; the top of `hal/picoplay_view.c` lists them.
- Needs the Arm GNU toolchain (as `make cpu-lk`), `qemu-system-arm` and its `qemu-plugin.h` (brew's qemu), glib, python3.

### The heat camera: `./prof.sh --flame`

`./prof.sh --flame [NAME...]` is `./prof.sh` with cycles instead of instructions, and with call stacks. The plugin
(`flame=1`, `hal/qemu/prof_plugin.c`) runs a cycle model on every instruction QEMU executes (also outside the
drawing, so the update and the sound evict flash lines as they do on the board): 1 cycle an instruction, `taken`
(default 2) more for every translation block (a branch), and an instruction or a load fetched from flash
(0x10000000..) goes through a 16 KB 2-way XIP cache with 8-byte lines; a miss picks a random way and costs `miss` (default 110) cycles, or `seq`
(50) if the line follows the last one filled (the flash transfer is still open), charged to the function that waited. `--xip simple`
is the old model (LRU, flat 50). A shadow stack follows the calls and returns (BL, BLX; BX LR, POP {..PC}); a
return that lands where no frame expects it is a resync, and that block's cycles go to `[unattributed]`.
`hal/qemu/flame_fold.py` writes `build/prof/NAME.folded` (folded stacks, weight = cycles over the measured frames;
open it in https://www.speedscope.app, no flamegraph tool is installed), `build/log/flame-NAME.log` (top 25 by self
and by inclusive cycles, the checks) and one line: `NAME flame: C Mcycles/frame (I Minsns, CPI x.x), flash-miss stall
S%, unaccounted U%, top: ...`. It exits 1 if the folded weights differ from the plugin's cycles, the instructions
differ from the plain count by over 0.1 %, or unaccounted is over `--unacc-max` (5). `--det` runs a scene twice and
compares the folded files. The image has the hot code in SRAM as the board has it (`-DLK_HOT_SRAM`, linked by
`hal/qemu/link_hot.ld` into the RAM region, which the model counts as SRAM); `--flash` keeps everything in flash.
`--hot SCENE` prints the 10 hottest leaves (`self_pct path`) and `total` cycles a frame; `--measure` prints
`{"total": N, "scenes": {...}}` of median cycles a frame on all five scenes; `--calib` runs still and walk both ways.
A scene costs about 2x the plain plugin (6 s against 3 s for `still`).

What it does not see: the data banks and the second core's fetches from the same SRAM (no conflicts; core 1 has its own
cache-free work and QEMU runs one core, so the shared XIP cache is not modelled), DMA, branch prediction, loads and stores to
SRAM (1 cycle), and nothing of a real board.

Where the flash parameters come from. Verified in sources: the cache is 16 KB, two 8 KB banks interleaving 8-byte lines (RP2350
datasheet section 3.3, quoted in https://github.com/raspberrypi/pico-feedback/issues/404), 2-way with random way allocation
(datasheet 4.4.1.3, per https://forums.raspberrypi.com/viewtopic.php?t=378249). arcsim-gem5's `RP2350XIP` (https://github.com/cornell-brg/arcsim-gem5/pull/2,
commit texts only; I did not read the code) says a miss costs 110 cycles from a released chip select, 50 continuing the last
transfer, 120 after ending it, for a Pico 2 with the SDK's settings, and checks that against cycle counts from a board. Used here:
110 and 50, random way. Not used: the 120 case (its trigger is not in the text). Not found: the QMI clock divisor, the line
fill size, prefetch. Guessed: that "continuing" means the next line after the last fill. Nothing was fitted. Whether the gem5
run behind the table above used `RP2350XIP` or its generic fixed-delay cache is not recorded here.

Calibration (QEMU scenes draw 5 M instructions, gem5's redrawn frames 23 M; compare CPI): hot code in SRAM, CPI 1.5 for still and
walk (gem5 1.5; `taken` 2 is the gem5 value); all in flash, CPI 2.1 and 1.9, flash stall 39 % and 32 % (gem5: CPI 4.2, 60 %; the
old model: 1.8 and 1.7, 28 % and 22 %). So the real flash timing closes about a third of the gap and no more: the rest is
the miss count. The same code on gem5 behaves like a cache of about 6 KB (here `PROF_KB=8` gives CPI 3.7 and 3.1, 4 gives
more), and the penalty alone would need far more than 110. Likeliest causes, unchecked: gem5's frames run more code (23 M
instructions, the whole update and sound between draws) so more lines compete, and a speculative or data fetch filling the
cache that the plugin does not see. Read the camera for where the cycles go and which function waits, and for the order of two
changes; the flash share is still about 1.5x too low against gem5, so do not read it as a prediction of the board.

### The frame governor (`-DLK_GOV=1`, render.c)
Budget note (2026-10-23): the budget is computed by `gov_budget()` and saturates at 0 when the update alone fills the frame (it used to wrap to 4 G). `build/gov heavy` holds that.
Test hooks for scenes: `-DLK_AUTO_MODE`, `-DLK_AUTO_SEED=n`, `-DLK_AUTO_AT='{dx,y,dz}'` (start somewhere else, e.g. in a cave room), `-DLK_AUTO_CAVE` (start in the first cave room round the spawn), `-DLK_AUTO_ENTROPY`.

Real play, in numbers: `./scenes.sh` (`make scenes-lk`, needs qemu and the Arm toolchain) runs pico-play headless on the scenes walk, walk+turn, fly, fly+turn,
fly diagonal and the cave rooms of seeds 2 and 4 (fly, fly+turn), and prints the frames over 33.3 ms (after the first 60). `--check` holds walk+turn, fly+turn and
diagonal flight at 5 % or less. Column making is a job: the update only picks the columns of the streamed rows (`world_stream`); `game_job()` makes them
(`gen_column`) during the draw, on core 1 on the board (before its parts; the split moves parts to core 0 when it runs long), and the next update applies their tails
(`world_job_apply`: look, edits, heights, a finished row's light). The world is the same on every host (a host that never calls `game_job` makes the columns in the update).
pico-play charges the job at 4.4 cycles an instruction in a pool with the drawing (`job_insns` in the log), and the governor counts its columns (`LK_JOB_COL`).

The board build (pico/CMakeLists.txt) runs the core at 250 MHz (`CPU_MHZ`), the core voltage at 1.10 V (set in hal_pico.c by the clock) and the flash
clock at 250/4 = 62.5 MHz. The governor is ON for it. In the Mac builds it is off by default: the picture and cost are as without it
(`./prof.sh --same` proves it; `make gov` and `make gov-night` build the checks that turn it on).

On, `render_gov_step()` (called from `game_plan`) picks one of 14 levels (0-13) from what the last whole frame's rays cost, so the drawing fits the clock.
The budget (`LK_GOV_BUDGET`, from `LK_MHZ`) is what the two cores can do in 33.3 ms after the update: `(2 x 33.3 ms x MHz - 2 x update insns x 4.4) / 1.5`
instructions. The update's own count comes from the host (`svc_update_insns()`, the last `game_update`; pico-play and the board supply it; `svc_update_so_far()` is the same count so far in this update, read by the photo's recorder between slices); the
governor holds its peak and lets it fall over about 30 frames, because the world streaming (a row every 3.5 frames when walking at full speed,
0.6-0.8 M in a spike against 0.3 M on average) is not steady. The update counts twice because core 1 idles while it runs. At 250 MHz and a 0.3 M update
the budget is about 9.7 M; walking at full speed it falls to about 6 M.
The cost of a frame is modelled as 4.7 M plus the rays weighted by what they hit (a block 2019, leaves 1823, water 2970, a miss 0 instructions)
times a factor per level, plus the sun map's rebuild share (`gov_smr`). A finer level is tried one step at a time, with 3 margins of headroom;
a coarser one is held 3 frames, a finer 8, and a level seen too dear is not tried again for 150 frames. The "try one level finer" fall-back never goes from 13 to 12 (the model's step there is the scene's own, and it swung the walk scene between the two). Level 13 costs about 4.7 M whatever the scene (`gov_k[13]` is nearly flat), so the governor reaches the 30 fps budget (6.3 M walking) at the floor.
Measured correction (2026-10-24): where the host measures the draw (`svc_draw_insns`: pico-play), the governor keeps per level the error of its model against the real whole-frame cost (`gov_corr`, smoothed by 1/4, kept 900 frames after the level was last drawn, cleared on a new view by `far_reset` -> `render_gov_forget`). Predictions for other levels use that level's correction, or the current level's. Why: the title view costs about 2.5 M more than the model says at levels 0-4, so the governor sat at level 0 (10.4-12 M, over 33.3 ms). Frames over 33.3 ms, before -> after: title 5.7% -> 0.1%, titlesub 25.1% -> 0.1%, titlegal 0, walk 0, fly 0; cave2fly 0 -> 2 frames (36.1 ms). The Pico board host (pico/hal_pico.c) has no `svc_draw_insns` yet: there the governor is as before. The far-view redraw spikes of 44-63 ms did not reproduce at this commit (take scenes, seeds 2-7); the overs left are 1-8 ms governor misses and the recorder's first-frame update.

Spike flattening (2026-10-24): in walk+turn the world job is already even (200-700 k insns on nearly every frame: a row is made over about 4 frames, paced by the backlog, `world_stream`), and the walk+turn frames that went over sat at level 13, the floor, so a look-ahead in the governor has nothing to give (the budget already subtracts the planned job columns, `world_job_n`). The over frames were update spikes (400-600 k insns against 150-250 k) that met a row's finishing: the update's own spike split (`PICOPLAY_PLUGIN=...start=game_update,end=game_plan,skip=N` on one frame, then `hal/qemu/flame_fold.py`) found `dens_list` (a whole-window den sweep, 0.75 ms, every 8 frames when the window moved) in nearly all of them and `frog_k` (a climate read, 8-12 % of the update) in all, because the fish scan's eight passes each looked at the land's tadpole chance. Now the den sweep is made a row of grid squares a frame (dens.c `sweep_begin`/`sweep_slice`, the list published when the last row is in) and the fish scan reads the tadpole chance and the cave test once, on its first pass. Frames over 33.3 ms, before -> after (max cpu ms): walk+turn 6 -> 0 (35.7 -> 33.1), fly+turn 5 -> 1 (38.5 -> 34.6), fly diagonal 2 -> 0 (35.6 -> 33.3); p95 30.2/30.7/29.1 -> 29.9/29.5/28.2. Tried and not taken: a cap on the job's columns (nothing to flatten), the governor's look-ahead (at the floor).

Levels, lighting first, resolution last (mean M insns over the 5 scenes; visible = share of pixels with a channel off by more than 24 of 255,
`./picdiff.sh`, vs the governor off; levels 12 and 13 are not in the means: see below):

| level | drops | M insns | visible |
|---|---|---|---|
| 0 | nothing | 14.70 | 0 |
| 1 | ambient occlusion | 14.41 | 0.04 % |
| 2 | water's mirror and column mix | 14.10 | 0.04 % |
| 3 | look blend, cloud shadows | 13.43 | 0.04 % |
| 4 | water over 8 blocks away is opaque | 13.21 | 0.33 % |
| 5-7 | flat 4x4 at any distance; coarse edges on leaves; water, leaves, plants flat | 13.09 / 12.89 / 12.55 | 0.42 / 0.54 / 0.92 % |
| 8 | a sun shadow's edge does not split a cell | 12.29 | 1.49 % |
| 9-11 | flat wherever four depths are within 1/8, 1/4, 1/2 | 10.94 / 10.05 / 9.14 | 4.8 / 6.4 / 8.6 % |
| 12 | one sample per 2x2 pixels (flat cells only) | about 8 (p95 7.7 walk, 8.8 turn) | not measured |
| 13 | the same for a blended-light cell too; a split cell is four 2x2 quads from three new rays | about 5 (p95 5.5 walk, 5.1 turn, 5.1 tree, 4.5 night) | worst frame vs level 12: 5.5 % of pixels by a visible step (20 % differ in the turn), edges 1 pixel off |

The far view (LK_FAR) is part of the floor: levels move first, and the view is dropped only after 20 frames over budget by 0.5 M at the floor, back when the estimate plus its mean cost fits (30 frames of wait). Its cost is level-independent. On the Pico model it is on in 91-98% of scene frames; fog follows it (20 blocks off, 56 on, 1 block per 2 frames). See HISTORY.md, Far view.

The arrival of a world (rings of 24 columns a frame) is governed too: the budget counts 8 columns of it (`LK_LD_COL`), and `render_gov_cols` gives the arrival only as many columns as the slack leaves (8 to 24); its ring strips are done one a frame. Cave turns: 36/280 over 33.3 ms before, 6 after.

What the governor gives up: on a heavy frame (walking fast, a night's torch light, the sun map rebuilding) the picture goes coarser, down to flat 4x4
blocks with hard edges, for a few frames; when the frame is light again it comes back, one level at a time. At rest it stays at level 0.

pico-play (`build/pico-play`, headless) shows what a walker gets: `--skip N` leaves out the first N frames of the summary, `--csv PATH` writes every
frame's time, and the last line reads "frame time (frames N on): median .. ms (.. fps), worst 5% from .. ms, worst .. ms; K of N frames over 33.3 ms".
`build/gov` (Mac, in test-lk) holds the rule: at most 5% of frames over budget, none over by more than 10%, no oscillation; frames at level 12 that are
still over are counted apart (the draw cannot go lower; the update is the rest). pico-play, 300 frames, 60 skipped (median / worst 5% / over 33.3 ms / over 40 ms): walk 33.3 / 34.2 / 17 / 0 to 33.3 / 33.3 / 0 / 0; turn 33.3 / 33.3 / 11 (worst 40.0) to 0 / 0; night 33.3 / 33.3 / 1 to 0 / 0.

What the update costs per frame (spikes), measured with `./prof.sh --update [--spike N] SCENE` (game_update to game_plan; `PROF_KEYS` sets the keys; `build/gencost` times
a column on the Mac and its crc proves a speed-up changed no block): the budget above holds the update's peak, so a spike of the update is a coarser picture for 30 frames,
and a spike that the draw cannot make up is a frame over 33.3 ms. The spikes were the world's terrain noise (vnoise2, river_field, hash4 inside gen_column, 60-70 %):
the cost of a column fell by a third (the ground and its river's rim found once, the river's field samples sharing their lattice corners, a bit cache for the wet-ground
probes: `ground_at`, `river_at`, `land_high` in world.c), a season's remaking of the window (climate.c, 1.2-1.9 M for a row) is 12 columns a frame, and the cloud map
(1.3-1.7 M when the player crossed a cell or the half hour turned) is made over ten frames in a staging copy (1.5 KB) and swapped in whole. Worst update by scene, M insns
(median / p95 / max): walk 0.30 / 0.63 / 0.83 to 0.30 / 0.57 / 0.77; night 0.05 / 1.99 / 2.25 to 0.05 / 0.39 / 0.58. Left: streaming (12 columns a frame while a row comes,
about 0.4 M; 8 a frame would let the queue fill and flush a whole row, 2.3 M), the trees' planning in gen_column, and the draw itself (a frame of 8-10 M at level 12
is over budget whatever the update).

PHOTOS screen: `./scenes.sh photos photosship` (not in the default list; log `build/scenes/photos.txt`). 15 photos, then the grid with no thumbnails cached, reopened cached, a photo opened, stepped, closed; one line each (frames over 33.3 ms, worst ms, update M insns, show() frames). `photos` gives slot 1's blobs real room (`-DPP_PHOTOS`, `-DSMALLS=16`, hook `-DLK_AUTO_SLOT=1`); `photosship` is pico-play as it ships, whose blobs hold 1 KB (`SVC_BLOB_CAP` in hal_picoplay.c): a 3,844-byte thumbnail never fits, so tiles stay blank and a photo past the third is refused. Every show() is about 55-58 M insns in the update, about 1.0 s on the model, and the grid makes one per missing tile.

Sun shadows are not dropped before level 8: they are the most visible light (a sun map or a shorter march cost 0.7-1 % for under 0.3 M).
Tools: `-DLK_GOV_FIX=N` pins a level, `-DLK_GOV_CAL` prints `CAL cost level` for each frame to qemu's console.

## Mouse and keyboard, stereo sound and WiFi (for the shooter-class games)

These are build options in `pico/board.cmake`. All are off by default, so a game that sets none builds as before.
`cmake ... -DUSB_HOST=native|pio -DAUDIO_OUT=pwm2|i2s -DNET=ON -DPICO_BOARD=pico2_w`. None of the three was run on a board with the parts
(no mouse, hub or DAC at hand); what was run is listed at the end.

### Mouse and keyboard (`USB_HOST`)
TinyUSB host, HID boot protocol: the mouse report is 3-4 bytes and the keyboard report 8, so no descriptor is parsed. `core/hid_boot.c` adds
the counts in 32 bits and hands them out as int16 per frame, keeping the rest for the next frame: no count is lost or scaled. Left click is
`BTN_R` (fire) and right click `BTN_L` for games that read only buttons.
- **native (the default choice for a product).** The Pico's own USB port is the host. It needs an OTG cable and no pins, no PIO and almost no CPU, and it supports a hub (mouse, keyboard and a USB DAC on one powered hub). The board must give 5 V to the device: feed 5 V into VBUS (pin 40) or use a powered hub or an OTG-Y cable. The port is then not a serial console or a flash port (BOOTSEL still works).
- **pio (`-DUSB_HOST=pio -DPIO_USB_DIR=<Pico-PIO-USB>`).** Pico-PIO-USB runs a second USB port in software on GPIO26 (D+) and GPIO27 (D-), with a USB-A socket on those pins and 5 V to it. It costs one PIO block, two pins, about 14 KB of RAM more than native, a system clock that is a multiple of 12 MHz (240 MHz; the board runs 250), and a 1 ms interrupt on a core that is busy drawing. Use it only if the Pico's port must stay free.
- Why native: simpler, cheaper in CPU and RAM, and a hub works. In both modes the SDK switches the USB serial console off when TinyUSB host is linked.
- Latency added, by counting instructions (Cortex-M33, -O2, `arm-none-eabi-objdump` of `core/hid_boot.c`): mouse report 24, keyboard report 48 instructions (worst case about 110 with 6 keys and 8 modifiers), taking the counts for a frame 48. That is under 1 microsecond at 250 MHz. The wait is the frame: the report is read once per `game_update`, so a click is seen within one frame (33 ms at 30 fps) at most. TinyUSB's own parsing is not counted.
- Cost on the board: native links with the same RAM as the old USB console (data+bss 458,944 B against 459,432 B for LIGHTKEEP).

### Stereo (`AUDIO_OUT`)
- `pwm2`: one PWM slice, left on its even pin (channel A) and right on the next pin (channel B). One 32-bit DMA write sets both. Handheld Pico 2: GPIO22 (left) and GPIO23 (right). Pico 2 W: GPIO20 and GPIO21. Each goes through its own amplifier input.
- `i2s`: a PCM5102A on PIO1 (`pico/i2s_out.pio`): DATA GPIO12, BCK GPIO13, LRCK GPIO14, SCK of the module to GND, 3.3 V and GND. 16 bits per channel at 22,050 Hz. `pico/i2s_sim.py` runs the PIO program on a small model and checks the bit stream.
- Mono stays on GPIO22 (`PIN_AUDIO`). The ring is 2,048 frames in both: stereo takes 4 KB more RAM than mono.

### Pico 2 W and its pins
The radio uses GPIO23, 24, 25 and 29. The handheld's I2C (GPIO24/25: buttons expander, sticks, clock) cannot be used with WiFi, so a `pico2_w` build (`BOARD_W`) does not start I2C and does not read the pad GPIOs. A W game uses USB for its input and has no clock chip.

### The network service (`NET=ON`)
`pico/net_pico.c` on cyw43 and lwIP (threadsafe background mode). Power save is off (`CYW43_NONE_PM`), because it adds tens of ms. Joining retries by itself. The name and password are read from the environment at configure time and kept in the build folder's cache, never in git: `WIFI_SSID=... WIFI_PASS=... cmake ...`.
- RAM: about 24 KB (cyw43 state, the lwIP pools of 12 buffers of 640 bytes, the 12-slot receive ring). The platform RAM report counts it (`SVC_NET_RAM_BYTES`, `include/svc_net_ram.h`).
- Board test: `pico/netecho` is an echo on UDP port 9000. Run `python3 ping.py <IP> --secs 20` from the netping lane. Result on a home network (IP 192.168.1.159): `sent 600 lost 0.00% rtt ms min/p50/p95/p99/max 2.8/5.9/26.7/36.9/51.2 jitter 7.6 worst-1s-p95 41.8 PASS`. The p95 of 26 to 39 ms is mostly the router: the old netping firmware gave 26 to 29 ms on the same network. A run that started while the board was still joining lost 9.7%.

### Checked on the Mac
`make check`: `build/hid` (counts and keys through the report parser), `build/stereo` and `build/stereo_mono` (left-only and right-only tone), `build/netloop` (100 packets on the loopback). The Pico code was compiled and linked for LIGHTKEEP with each option (RAM overflows for stereo and PIO because LIGHTKEEP has no room left; a shooter must fit its own).
Not run on a board: the mouse, the keyboard, the hub, PWM stereo, I2S.

## What is tested without a board

`make test-pico` (and the games' own `make test-lk`):

| Test | What it proves |
|---|---|
| `build/cores` | The Pico's frame, on the Mac with two threads for two cores: `game_update`, `game_plan`, `game_serial_rect`, the parts (`core/strips.h`), each core drawing into a strip buffer of its own, the pixels packed and sent to a simulated panel through windows, `game_drawn`. Each frame the panel equals a full redraw, however the parts are shared out (random split, alternate parts, reversed); every strip buffer's neighbours stay untouched (canaries). Found two real bugs on the way: `menu_rect()` rebuilds the menu's text every call, and the water light cache is written while drawing |
| `build/flash` | The save store on a simulated NOR flash (erase to 0xFF, programming over unerased flash aborts): 400 rounds of random writes, syncs, erases, slot saves against a model, with a power-off and on every 7 rounds; 400 power cuts at random page programs and erases (half-done ones included): a slot is the old save or the new, a blob's sectors are as they were or as they would be, a cut erase is all or none; wear: 6,000 photo-sized writes, every sector erased 11-16 times; regions (keyed per-region change sectors, core/rdelta.c codec): codec round trip, bytes a change, random region writes and one-sector part saves against a model, power cuts inside both and world erases with no blank sector (each allocation erases first), wear at 360 region writes an hour. `--seeds N` runs seeds 1..N one process per core (`make check`: 8); `--seed S` one |
| `build/headless-lk-flash`, `build/shots-flash` | The game's own scripted sessions (photos, albums, journals, saves, the wrapped journal) on the flash store: same screens as on the RAM store |
| `make cpu-lk` | Instructions per frame under QEMU (Cortex-M33) |

Not tested: everything that touches the chip (the SPI, DMA and PWM setup, the ILI9341 / ST7789 start-up
sequences, the I2C reads, USB, `flash_safe_execute` with core 1 running, the interrupt on core 0 while core 1
draws), and the real speed. Expect bring-up trouble there. A first power-up checklist: the backlight comes
on, the screen shows noise or the title (if black: check `PIN_LCD_RST`, then `LCD_MADCTL`; if garbled: lower
`LCD_SPI_HZ` to 25000000), the title's picture moves (frames are drawn), a button moves the menu, a sound
plays, `stats` over USB prints, a world saves and loads after a power cycle.

## The paged program queue (core/flashstore.c, fs_async)
A sector program was 15 data pages plus the header page in one frame: 6-10 ms on the board (board run 15: 10 of 18 night frames over 33.3 ms were flash writes). With `fs_async(true)` (the board host turns it on) a store stages the whole sector image in RAM (+4 KB) and returns; `svc_flash_tick` programs at most 2 pages (512 B, ~1 ms) a frame, the data pages first and the header page last, which is the commit as before, so a cut at any page leaves the old state. One sector is staged at a time: the next write, an erase or a superblock write finishes it first (the old stall), so a caller that must not stall asks `svc_flash_busy()` and tries the next frame; `svc_flash_ready()` is 0 while one is staged. Reads see the stage. `svc_flash_drain()` finishes it (quit, forced save). Short programs skip `hal_before_flash`. Proof: `build/flash --async` (a tick never programs over 512 B; a cut after each page program of one sector; the model and the cut rounds with the queue on).
