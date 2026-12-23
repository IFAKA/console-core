# sdl-lk in the browser (Emscripten)

Same SDL2 HAL as `make sdl-lk`, compiled to WebAssembly. Needs Emscripten (`brew install emscripten`).

## Build and play

```sh
make web-lk
cd build-web && python3 -m http.server 8000
```

Open http://localhost:8000 and click the canvas (that starts audio and captures the mouse). Esc frees the mouse. Controls are the same as the native build.

## Running the latest version

After any code change, rebuild with `make web-lk`. If the server is already running it serves the new files straight away; if not, start it with the `http.server` command above. Then **hard-reload the page (Cmd+Shift+R)**: the browser caches `index.js` and `index.wasm`, so a normal reload can keep running the old build (for example, without the speed limit the game runs at the screen's refresh rate and menus scroll too fast).

Check the tab title: it shows the live fps, which should be about 30.

Browsers will not load `.wasm` from `file://`, so it has to be served over HTTP.

## How it differs from the native build

- `hal/hal_sdl.c` runs one frame per `requestAnimationFrame` (`emscripten_set_main_loop`) instead of a blocking `while` loop with `SDL_Delay`. The native build still uses the loop.
- `./saves` is an IndexedDB-backed filesystem (IDBFS). It is loaded before the game starts and synced every ~2 s, so saves survive a reload. A world saved in the last couple of seconds before closing the tab may be lost.
- The native-only `--ram-check` step is skipped.
- Built with `-std=gnu11` (EM_ASM needs it).

## Status

Builds and serves. Steps are held to `SIM_FPS` (the target fps) on top of the display refresh. Not yet checked by playing in a browser.
