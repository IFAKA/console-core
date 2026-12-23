#!/bin/sh
# picdiff.sh - how far apart two pictures are, in one line.
#
# usage: ./picdiff.sh A.ppm B.ppm [--side OUT.ppm]     two PPMs (P6)
#        ./picdiff.sh DIR_A DIR_B [--side OUTDIR]      every NAME.ppm that both directories have (same size), summed
#        ./picdiff.sh --list DIR_A DIR_B               the same, one line per file (worst first) before the total
# Output (one line): "N pixels, X% differ, Y% by a visible step (any channel over 24 of 255), worst 8x8 block F@x,y (Z of 64
# pixels over, largest step S)". The worst block is the 8x8 (aligned) block with most pixels over a visible step.
# --side writes A | B | marks (white = over a visible step, grey = any difference) side by side, to look at.
# Exit 0 always (it measures; it does not judge).
exec python3 -I - "$@" <<'PY'
import sys, os

def read(p):
    d = open(p, 'rb').read()
    f = d.split(None, 4)
    assert f[0] == b'P6', p
    w, h = int(f[1]), int(f[2])
    off = len(d) - w * h * 3
    return w, h, d[off:]

args = sys.argv[1:]; side = None; lst = False
if '--side' in args:
    i = args.index('--side'); side = args[i + 1]; del args[i:i + 2]
if '--list' in args:
    args.remove('--list'); lst = True
if len(args) != 2:
    sys.exit('usage: picdiff.sh A B [--side OUT]')
a, b = args
if os.path.isdir(a):
    names = sorted(n for n in os.listdir(a) if n.endswith('.ppm') and os.path.exists(os.path.join(b, n)))
    pairs = [(n, os.path.join(a, n), os.path.join(b, n)) for n in names]
    if side: os.makedirs(side, exist_ok=True)
else:
    pairs = [(os.path.basename(a), a, b)]

T = 24
tot = diff = big = 0
best = None                                 # (over, step, file, x, y)
rows = []
for name, pa, pb in pairs:
    wa, ha, da = read(pa); wb, hb, db = read(pb)
    if (wa, ha) != (wb, hb): continue
    n = wa * ha; tot += n
    d = fd = fb = 0
    blk = {}; blkmax = {}
    marks = bytearray(n * 3) if side else None
    if da != db:
        for p in range(n):
            o = p * 3
            if da[o:o + 3] == db[o:o + 3]: continue
            m = max(abs(da[o] - db[o]), abs(da[o + 1] - db[o + 1]), abs(da[o + 2] - db[o + 2]))
            fd += 1
            if side: marks[o:o + 3] = b'\x60\x60\x60'
            if m > T:
                fb += 1
                k = ((p // wa) >> 3) * 1000 + ((p % wa) >> 3)
                blk[k] = blk.get(k, 0) + 1
                if m > blkmax.get(k, 0): blkmax[k] = m
                if side: marks[o:o + 3] = b'\xff\xff\xff'
    diff += fd; big += fb
    if blk:
        k = max(blk, key=blk.get)
        c = (blk[k], blkmax[k], name, (k % 1000) * 8, (k // 1000) * 8)
        rows.append((fb, name, fd))
        if best is None or c[0] > best[0] or (c[0] == best[0] and c[1] > best[1]): best = c
    else:
        rows.append((fb, name, fd))
    if side:
        out = side if not os.path.isdir(a) else os.path.join(side, name)
        if os.path.isdir(a) and not (fb or fd): continue
        w3 = wa * 3
        lines = [da[y * w3:(y + 1) * w3] + db[y * w3:(y + 1) * w3] + bytes(marks[y * w3:(y + 1) * w3]) for y in range(ha)]
        open(out, 'wb').write(b'P6\n%d %d\n255\n' % (wa * 3, ha) + b''.join(lines))
if lst:
    for fb, name, fd in sorted(rows, reverse=True):
        print('%-40s %6d differ, %6d over' % (name, fd, fb))
if tot == 0:
    print('no pictures compared'); sys.exit(0)
w = ('worst 8x8 block %s@%d,%d (%d of 64 pixels over, largest step %d)' % (best[2], best[3], best[4], best[0], best[1])) if best else 'worst 8x8 block none over a visible step'
print('%d pixels, %.3f%% differ, %.3f%% by a visible step, %s' % (tot, 100.0 * diff / tot, 100.0 * big / tot, w))
PY
