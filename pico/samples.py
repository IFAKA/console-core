#!/usr/bin/env python3
"""samples.py game.elf log [N]: the sample counts of pico/bench.sh --sample as the N functions the chip spent most time in.
A 64-byte count is shared between the functions in it by the bytes each has there. samples.py --self-test"""
import bisect, re, shutil, subprocess, sys

BUCKET = 64

def attribute(syms, counts):
    """syms: sorted (start, size, name). counts: {bucket address: samples}. -> {(name, where): samples}"""
    starts = [s[0] for s in syms]
    out = {}
    for at, n in counts.items():
        where = "ram" if at >> 28 == 2 else "flash"
        i, parts = max(bisect.bisect_right(starts, at) - 1, 0), []
        while i < len(syms) and syms[i][0] < at + BUCKET:
            start, size, name = syms[i]
            over = min(start + size, at + BUCKET) - max(start, at)
            if over > 0:
                parts.append((name, over))
            i += 1
        total = sum(o for _, o in parts)
        for name, over in parts or [("?", 1)]:
            key = (name, where)
            out[key] = out.get(key, 0) + n * over / (total or 1)
    return out

def symbols(elf):
    nm = shutil.which("arm-none-eabi-nm")
    if not nm:
        import glob, os
        found = glob.glob(os.path.expanduser("~/opt/arm-gnu-toolchain-*/bin/arm-none-eabi-nm"))
        if not found:
            sys.exit("arm-none-eabi-nm not found")
        nm = found[-1]
    text = subprocess.run([nm, "-n", "--print-size", elf], capture_output=True, text=True, check=True).stdout
    rows = (line.split() for line in text.splitlines())
    return [(int(r[0], 16) & ~1, int(r[1], 16), r[3]) for r in rows if len(r) == 4 and r[2] in "tTwW"]

def self_test():
    syms = [(0x10000000, 32, "a"), (0x10000020, 96, "b"), (0x20000000, 64, "c")]
    got = attribute(syms, {0x10000000: 100, 0x10000040: 10, 0x20000000: 7, 0x10001000: 3})
    assert got == {("a", "flash"): 50, ("b", "flash"): 60, ("c", "ram"): 7, ("?", "flash"): 3}, got
    print("samples.py self-test: ok")

def main():
    if sys.argv[1:] == ["--self-test"]:
        return self_test()
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    log = open(sys.argv[2], errors="replace").read()
    counts = {int(a, 16): int(n) for a, n in re.findall(r"^@([0-9a-f]+) (\d+)", log, re.M)}
    if not counts:
        sys.exit("no samples in " + sys.argv[2])
    rest = dict((k, int(a) + int(b)) for k, a, b in re.findall(r"^!(\w+) (\d+) (\d+)", log, re.M))
    by = attribute(symbols(sys.argv[1]), counts)
    total = sum(by.values()) + rest.get("other", 0) + rest.get("full", 0)
    print(f"{total:.0f} samples (both cores); ROM or elsewhere {rest.get('other', 0)}, lost to a full counter {rest.get('full', 0)}")
    print(" share  in     function (waiting loops are time a core had nothing to do)")
    for (name, where), n in sorted(by.items(), key=lambda kv: -kv[1])[: int(sys.argv[3]) if len(sys.argv) > 3 else 30]:
        print(f"{100 * n / total:5.1f}%  {where:5}  {name}")

main()
