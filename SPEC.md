# Console platform spec (v0.1, draft)

**The platform is a contract plus an SDK, not a board.** Any hardware that meets the contract runs any game written for it.

## Reference build (cheap, common parts, no soldering)
- Raspberry Pi Pico 2 (RP2350) at stock 150 MHz, no overclock
- Generic 2.4" 240x320 SPI LCD (ST7789 or ILI9341), landscape
- 6-8 tactile buttons, breadboard, dupont wires, USB cable
- Cost: roughly 20-25 EUR (my estimate, not verified against current prices)

## Contract
| Item | Value |
|---|---|
| Screen | 320x240, RGB565 |
| Target | 30 fps (33.3 ms/frame) |
| RAM | 400 KB total for the game, framebuffer (150 KB) included |
| Display link | 40 MHz SPI; full-screen push = 30.7 ms (92% of a frame) |
| Input | 8 buttons: D-pad, A, B, START, SELECT. Sticks build: + X, Y, L, R and 2 analog sticks (thumbsticks + ADS1115, or a Bluetooth gamepad on a Pico 2 W) |
| Rendering rule | **Dirty rects mandatory.** The game reports changed rectangles per frame; only those are sent. |
| Sound | 16-bit at 22,050 Hz, `AUDIO_PER_FRAME` samples pulled per frame (PWM or I2S DAC on the board). Mono by default; a game can ask for stereo (below) |
| Mouse and keyboard (optional) | `input_t` carries raw mouse counts, the wheel, 5 buttons and a held-key bitmap (below). A host without them sends zeros |
| Network (optional, `include/svc_net.h`) | UDP over WiFi: join, open a port, send, receive, broadcast, own IP, link status. A host may offer none |
| Services (optional, `include/services.h`) | Clock (days since 2000) and 4 save slots, file-like (littlefs on the board's flash). A host may offer none. `svc_flash_ready()` says how many erased sectors a write may take without waiting for an erase (~40 ms on the board); a write that can wait asks first. On the board a sector write is staged in RAM and programmed 2 pages (512 B) a frame by `svc_flash_tick`, header page last; `svc_flash_busy()` says one is staged (`svc_flash_ready()` is 0 meanwhile) and `svc_flash_drain()` finishes it now. |

## Game API (`include/game.h`)
`game_init`, `game_update(const input_t *in)` (buttons held/pressed + sticks), `game_render(fb, dirty)`, `game_render_full(fb)` (reference render used by the selftest), `game_audio(out, n)`, `game_suspend()` (host closing: save now; a board with its own screen then keeps running with no input, so the game leaves a wallpaper up), `game_state_bytes`, `game_name`, `game_wants_text()` (a text field is open: a host with a keyboard sends typed letters in `input_t.text` and keeps the letter keys off the buttons; a host without one ignores it).

### Mouse and keyboard (`input_t`)
- `mx`, `my`: raw mouse counts since the last frame (int16). None are lost or scaled: a big move is handed out over more frames. `wheel`: notches (int8). `mbtn`: bits `MB_LEFT`, `MB_RIGHT`, `MB_MIDDLE`, `MB_BACK`, `MB_FWD`.
- `key[16]`: one bit per held key. Test with `input_key_held(in, KEY_W)`. The key numbers are the USB HID usage numbers (A is 4, Enter 40, Space 44); the 8 modifiers (Ctrl, Shift, Alt, Gui) are 102..109. `text` still carries typed letters.
- Old games do not change: the buttons and the sticks work as before. On the Mac (SDL) a click grabs the mouse and gives raw counts; Esc or losing focus lets it go.
- On the board: USB host with a boot-protocol mouse and keyboard (PICO.md, "Mouse and keyboard").

### Stereo sound
A game that wants stereo defines `const uint8_t game_audio_channels = 2;` and `game_audio_stereo(int16_t *out, int n)`, which writes `n` frames as interleaved left, right. It still defines `game_audio` (a mono mix). A mono game changes nothing and plays on both ears. `build/stereo` plays a left-only and a right-only tone and proves each stays in its ear.

### Network (`include/svc_net.h`)
`svc_net_join()`, `svc_net_status()` (`NET_OFF`, `NET_JOINING`, `NET_UP`, `NET_FAILED`; `svc_net_why()` says why), `svc_net_poll()`, `svc_net_ip()`, `svc_net_open(port)`, `svc_net_send(ip, port, data, n)`, `svc_net_broadcast(port, data, n)`, `svc_net_recv(buf, max, &ip, &port)` (0 when empty). Packets are up to 512 bytes; 12 wait in a ring and the oldest is dropped when it is full (`svc_net_dropped()`). The WiFi name and password come from the build environment, never from git. The Mac host uses BSD sockets (`build/netloop` echoes 100 packets on the loopback). `svc_net_ram()` is counted in the RAM report: about 24 KB on the board.

## What the Mac simulation can and cannot tell you
- **Deterministic, trustworthy:** display bus time per frame, RAM use, logic and dirty-rect correctness (the simulated LCD only changes where rects were sent, and is compared with a full render every frame), pixel and cube work counters.
- **Not a prediction:** CPU time. Host microseconds are printed only to show they are not comparable. Pico 2 fps is unknown until the same counters are measured on a real board or on an emulator calibrated against known firmware.
- Tier limit: this is a GBA/SNES-class machine. 2D games (Clash Royale-style), small isometric or voxel worlds are plausible; modern Call of Duty is not.

## Measured on the demo (iso-demo, 3000 random frames, 3 seeds)
Avg display bus 0.16 ms/frame, worst 30.7 ms (the first full frame only), 0 frames over budget; RAM 154 KB of 400 KB; avg 1,706 pixels written per frame; selftest mismatches 0. Deliberately broken dirty rects are caught (2,733 mismatches), so the test is not vacuous.

## Decision still open
The first proof game: the isometric demo (current default) or a Clash Royale-style 2D game.
