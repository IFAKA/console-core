#!/bin/sh
# One command for the first real-board test: build the benchmark, wait for the Pico in BOOTSEL mode, flash it,
# read the numbers over USB, say PASS or FAIL. Log: build/log/pico-bench.log. Run from anywhere.
#   pico/bench.sh            build + flash + read       pico/bench.sh --build   build only
#   pico/bench.sh --sample   the same, plus where the chip spends its time
#   pico/bench.sh --read     only read (board already running the bench; replug it first)
# Steps for you: hold the white BOOTSEL button, plug the USB cable in, release. Then wait about 30 s.
set -eu
ROOT=${GAME:-$(cd "$(dirname "$0")/.." && pwd)}   # GAME=dir: a game repo with its own pico/CMakeLists.txt (see board.cmake)
export PICO_SDK_PATH=${PICO_SDK_PATH:-$HOME/pico-sdk}
TC=${PICO_TOOLCHAIN_PATH:-$(ls -d "$HOME"/opt/arm-gnu-toolchain-*-arm-none-eabi 2>/dev/null | head -1)}
export PICO_TOOLCHAIN_PATH=$TC
export PATH="$TC/bin:$PATH"
LOG=$ROOT/build/log/pico-bench.log; mkdir -p "$ROOT/build/log"
B=$ROOT/build-pico
mode=${1:-all}
SAMPLE=OFF
if [ "$mode" = --sample ]; then SAMPLE=ON; mode=${2:-all}; fi
[ "$SAMPLE" = ON ] && { LOG=$ROOT/build/log/pico-sample.log; B=$ROOT/build-pico/sample; }
if [ "$mode" != --read ]; then
  echo "building the benchmark..."
  cmake -S "$ROOT/pico" -B "$B" -G Ninja -DBENCH_SAMPLE=$SAMPLE -DCONSOLE="${CONSOLE:-$(cd "$(dirname "$0")/.." && pwd)}" >"$LOG.build" 2>&1 && cmake --build "$B" --target lightkeep_bench >>"$LOG.build" 2>&1 \
    || { echo "BUILD FAILED, see $LOG.build"; exit 1; }
  echo "built: $B/lightkeep_bench.uf2"
  [ "$mode" = --build ] && exit 0
  echo ">>> Hold the white BOOTSEL button on the Pico, plug in the USB cable, then let go. Waiting..."
  while :; do
    d=$(ls -d /Volumes/RP2350 /Volumes/RPI-RP2 2>/dev/null | head -1 || true)
    [ -n "$d" ] && break; sleep 1
  done
  cp "$B/lightkeep_bench.uf2" "$d/" && echo "flashed. The Pico restarts by itself."
  sleep 3
fi
echo "waiting for the Pico's serial port (the test runs about 20-60 s)..."
while :; do p=$(ls /dev/cu.usbmodem* 2>/dev/null | head -1 || true); [ -n "$p" ] && break; sleep 1; done
stty -f "$p" 115200 raw -echo
: >"$LOG"
# read until the done line (a silent board blocks the read; a watchdog ends it after 180 s)
( sleep 180; kill $$ 2>/dev/null ) & W=$!
while IFS= read -r l; do echo "$l" >>"$LOG"; echo "$l"; case $l in *"=== done ==="*) break;; esac; done <"$p"     # no cat: it would wait for a line after the last
kill $W 2>/dev/null || true
over=$(sed -n 's/.*frames over 33.3 ms *: \([0-9]*\) of \([0-9]*\).*/\1 \2/p' "$LOG" | head -1)
worst=$(sed -n 's/.*frame time.*worst \([0-9]*\) us.*/\1/p' "$LOG" | head -1)
[ -n "$over" ] && [ -n "$worst" ] || { echo "NO RESULT (see $LOG)"; exit 1; }
set -- $over
if [ "$SAMPLE" = ON ]; then python3 "$(dirname "$0")/samples.py" "$B/lightkeep_bench.elf" "$LOG"; exit; fi
if [ "$worst" -le 66600 ] && [ $(( $1 * 100 )) -le "$2" ]; then v=PASS; else v=FAIL; fi
echo "$v: $1 of $2 frames over 33.3 ms, worst $worst us (band: <=1% over, none over 66.6 ms). Log: $LOG"
[ "$v" = PASS ]
