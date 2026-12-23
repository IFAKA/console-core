#!/bin/bash
# build.sh [--flash] : build the WiFi echo firmware (needs WIFI_SSID, WIFI_PASS in the environment).
# Also builds the no-WiFi variant into build/nowifi and prints both RAM sizes. One line out, log in build/build.log.
set -e
cd "$(dirname "$0")"; HERE=$PWD
[ -n "$WIFI_SSID" ] || { echo "set WIFI_SSID (and WIFI_PASS) first" >&2; exit 1; }
export PICO_SDK_PATH=${PICO_SDK_PATH:-$HOME/pico-sdk}
export PICO_TOOLCHAIN_PATH=${PICO_TOOLCHAIN_PATH:-$HOME/.local/armgnu/arm-gnu-toolchain-14.2.rel1-darwin-arm64-arm-none-eabi/bin}
export PATH=$PICO_TOOLCHAIN_PATH:$PATH
mkdir -p build
{ cmake -S . -B build/wifi -DPICO_BOARD=pico2_w && cmake --build build/wifi -j8; } > build/build.log 2>&1 || { tail -20 build/build.log; exit 1; }
UF2=$HERE/build/wifi/netping.uf2
echo "$UF2 $(stat -f %z "$UF2") bytes"
if [ "$1" = "--nowifi" ]; then
  { cmake -S . -B build/nowifi -DPICO_BOARD=pico2_w -DNETPING_NOWIFI=ON && cmake --build build/nowifi -j8; } >> build/build.log 2>&1
  arm-none-eabi-size build/wifi/netping.elf build/nowifi/netping.elf
fi
if [ "$1" = "--flash" ]; then
  echo "Hold BOOTSEL, plug in the Pico..."
  while [ ! -d /Volumes/RP2350 ]; do sleep 1; done
  cp "$UF2" /Volumes/RP2350/ && echo "flashed"
fi
