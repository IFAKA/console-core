# console-core

Shared game core and hosts for the console platform. See SPEC.md.

## Build LIGHTKEEP with it
This repo is the platform; the game is https://github.com/IFAKA/lightkeep. Clone both side by side. In the `lightkeep` folder, `make sdl-lk && build/sdl-lk` runs it on a Mac; for the board see PICO.md.

## Run it on your Mac (exact steps)
1. Install the compiler tools if you don't have them: `xcode-select --install`
2. Install SDL2: `brew install sdl2` (needs Homebrew: https://brew.sh)
3. Test: `make check` (flash storage, the demos if present).

## CPU estimate and the Pico 2's speed
Each game repo builds its own images (`make cpu-NAME`, `scenes.sh`, `prof.sh`; needs `brew install qemu sdl2` and the Arm GNU toolchain, pass `ARMCC=`). The model and its options: PICO.md.

## Layout
- Docs: SPEC.md (the contract), PICO.md (board), WEB.md (browser build).
- `include/` the contract (platform.h, game.h, services.h: clock and save storage)
- `core/` drawing helpers, budget meter, frame runner (portable C, same code goes on the Pico)
- `hal/` hosts: headless test, SDL window (with sound and save files), QEMU estimate, Pico-speed player, flash simulator.
  The Pico host is in `pico/` (PICO.md: parts, wiring, build, benchmark).
- `console.mk`, `runchecks.sh`, `prof.sh`, `scenes.sh`, `picdiff.sh`: the build rules and runners every game repo uses.

## Support

If this project helps you, you can support it on Ko-fi: https://ko-fi.com/zfaka
