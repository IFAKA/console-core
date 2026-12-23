#!/usr/bin/env python3
"""ping.py HOST [--rate 30] [--size 200] [--secs 600] [--log FILE] | --find
UDP round-trip test against the Pico echo (port 9000). Prints one final line. Stdlib only."""
import argparse, glob, math, os, re, select, socket, struct, sys, time

def find_ip():
    ports = glob.glob('/dev/cu.usbmodem*')
    if not ports: sys.exit('no /dev/cu.usbmodem* port')
    os.system('stty -f %s 115200 raw -echo' % ports[0])
    end = time.time() + 15
    with open(ports[0], 'rb', buffering=0) as f:
        buf = b''
        while time.time() < end:
            if select.select([f], [], [], 1)[0]:
                buf += os.read(f.fileno(), 256)
                m = re.search(rb'IP (\d+\.\d+\.\d+\.\d+)', buf)
                if m and m.group(1) != b'0.0.0.0': return m.group(1).decode()
    sys.exit('no IP seen on serial in 15 s')

def pct(s, q):
    return s[min(len(s) - 1, int(math.ceil(q * len(s))) - 1)] if s else float('nan')

def main():
    a = argparse.ArgumentParser()
    a.add_argument('host', nargs='?'); a.add_argument('--rate', type=float, default=30)
    a.add_argument('--size', type=int, default=200); a.add_argument('--secs', type=float, default=600)
    a.add_argument('--port', type=int, default=9000); a.add_argument('--log')
    a.add_argument('--find', action='store_true', help='read the IP from the Pico USB serial')
    o = a.parse_args()
    host = o.host or (find_ip() if o.find else None)
    if not host: a.error('give HOST or --find')
    if o.find and not o.host: print('Pico at', host, file=sys.stderr)
    size = max(o.size, 16)
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM); s.setblocking(False)
    s.connect((host, o.port))
    log = o.log or '/tmp/netping-%d.csv' % int(time.time())
    sent = 0; rtt = {}; t0 = time.perf_counter(); dt = 1.0 / o.rate; pad = bytes(size - 12)
    def drain():
        while True:
            try: d = s.recv(2048)
            except (BlockingIOError, ConnectionRefusedError): return
            if len(d) < 12: continue
            seq, ts = struct.unpack('!Iq', d[:12])
            if seq not in rtt: rtt[seq] = (time.perf_counter_ns() - ts) / 1e6
    try:
        while True:
            due = t0 + sent * dt
            if due - t0 >= o.secs: break
            now = time.perf_counter()
            if now >= due:
                try: s.send(struct.pack('!Iq', sent, time.perf_counter_ns()) + pad)
                except OSError: pass
                sent += 1
            else:
                select.select([s], [], [], min(due - now, 0.002)); drain()
        end = time.perf_counter() + 1.0
        while time.perf_counter() < end: select.select([s], [], [], 0.05); drain()
    except KeyboardInterrupt: pass
    with open(log, 'w') as f:
        f.write('seq,rtt_ms\n')
        for q in range(sent): f.write('%d,%s\n' % (q, '%.3f' % rtt[q] if q in rtt else ''))
    v = sorted(rtt.values()); n = len(v)
    if not sent or not n: print('sent %d, nothing came back (FAIL)' % sent); sys.exit(1)
    loss = 100.0 * (sent - n) / sent
    mean = sum(v) / n; jit = math.sqrt(sum((x - mean) ** 2 for x in v) / n)
    win = {}
    for q, r in rtt.items(): win.setdefault(int(q / o.rate), []).append(r)
    w95 = max(pct(sorted(x), 0.95) for x in win.values() if len(x) >= 5) if any(len(x) >= 5 for x in win.values()) else float('nan')
    p95 = pct(v, 0.95); ok = p95 < 30 and loss < 1
    print('sent %d lost %.2f%% rtt ms min/p50/p95/p99/max %.1f/%.1f/%.1f/%.1f/%.1f jitter %.1f worst-1s-p95 %.1f %s (log %s)' % (
        sent, loss, v[0], pct(v, .5), p95, pct(v, .99), v[-1], jit, w95, 'PASS' if ok else 'FAIL', log))
    sys.exit(0 if ok else 1)
main()
