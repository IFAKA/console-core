# netping: can WiFi carry a 30 Hz shooter?

Pass rule: over 10 minutes at 30 packets/s of 200 bytes, round trip p95 under 30 ms and loss under 1%.
The Pico 2 W joins your WiFi and echoes every UDP packet (port 9000). The Mac sends packets and times the echoes.
Not run on a real board yet (built only).

## Run
    WIFI_SSID=yourwifi WIFI_PASS=yourpass pico/netping/build.sh --flash   # build, wait for BOOTSEL drive, copy
    python3 pico/netping/ping.py --find                                   # reads the Pico's IP from USB serial
    python3 pico/netping/ping.py 192.168.1.50                             # or give the IP; 10 min by default

Hold BOOTSEL while plugging in for the flash. The LED blinks once joined. Mac and Pico must be on the same WiFi.
Try `--secs 20` first. Use the same Mac WiFi (not Ethernet) if you want the worst case.

## Read the line
`sent 18000 lost 0.05% rtt ms min/p50/p95/p99/max 2.1/4.0/9.5/20.1/80.3 jitter 3.2 worst-1s-p95 25.0 PASS`
- lost: packets with no echo in time (sent or echoed packet dropped).
- p95: 95 of 100 round trips were faster than this. This is the PASS number.
- jitter: standard deviation of the round trip.
- worst-1s-p95: p95 of the worst single second (shows short stalls the 10-minute p95 hides).
- Every rtt is in a CSV (`/tmp/netping-*.csv`, or `--log`). Ctrl-C prints the summary so far.

## Design notes
- Library: `pico_cyw43_arch_lwip_threadsafe_background`. lwIP runs in the background, so echo has no
  polling delay and the main loop is only print and blink.
- Power save is off (`CYW43_NONE_PM`); a sleeping radio adds tens of ms.
- WiFi name and password are compile-time definitions from the environment; they are in the .uf2, never in a tracked file.

## RAM cost of WiFi (measured, arm-none-eabi-size, same program with and without the stack)
| | .data+.bss | 
|---|---|
| no WiFi (`-DNETPING_NOWIFI`, `build.sh --nowifi` builds both) | 5,580 B |
| with WiFi (cyw43 + lwIP, UDP only) | 31,412 B |
| **WiFi stack cost** | **25,832 B = about 25 KB** |

Inside that: lwIP packet pool 16 KB (16 x 1000 B, `lwipopts.h`; could shrink to about 6 KB for 200 B packets),
lwIP heap 4 KB (`MEM_SIZE`, in .bss, not malloc), cyw43 driver state about 2.5 KB, rest is small buffers.
Flash also grows by about 270 KB (mostly the 225 KB WiFi chip firmware blob), and the 4 KB of stack use is extra at run time.
Both builds keep the SDK's 2 KB heap. Real-use shrinking should reach about 15 KB.
