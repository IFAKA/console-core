# First run on a real Pico 2 (W), in plain steps

Nothing to install: the Pico SDK 2.2.0 and the Arm toolchain are on the Mac already.

1. In the terminal, in this repo: `pico/bench.sh`. It builds the test (about a minute the first time),
   then says "Hold the white BOOTSEL button...". Leave it running.
2. Hold the white **BOOTSEL** button on the Pico, plug the micro-USB cable into the Pico and the Mac, let go.
   A drive called RP2350 appears. The script copies the test onto it by itself; the Pico restarts.
3. Wait 20-60 s. The script reads the numbers over USB and ends with `PASS` or `FAIL` and a log path
   (`build/log/pico-bench.log`). Paste that last line (or the log) to Claude.

If nothing happens:
- No RP2350 drive: the cable is charge-only, or BOOTSEL was not held while plugging. Try again, or another cable.
- Drive appears but no serial port after 30 s: unplug, plug without BOOTSEL, run `pico/bench.sh --read`.
- Nothing on the screen is expected: the bench needs no display. The game itself (`lightkeep.uf2`) needs the screen.

Notes: the board has no screen wired, so only the CPU and the draw code are timed; the screen's SPI/8-bit bus speed is
modelled. Strip buffers are 3 (was 4): the game's statics grew and 4 no longer links (RAM over by 9.6 KB).
