#!/usr/bin/env python3
"""prof_split.py - turns one ./prof.sh run (hal/qemu/prof_plugin.c's files) into a number line and a function split.

usage: prof_split.py NAME PREFIX SKIP ELF NM ADDR2LINE LOGFILE
  PREFIX.frames  the draw instructions of every frame      PREFIX.pc  how often each block ran (frames from SKIP on)
Prints ONE line on stdout: "NAME draw min/median/p95/max M insns, N frames" (frames SKIP and later).
Writes LOGFILE: the same line, then the split per function by symbol (nm) and inline-aware (addr2line -i: "self"
is the innermost inlined function, "incl" counts everything inlined into it, so the incl rows overlap), and the
top source lines. All numbers are instructions per frame, summed over the measured frames and divided by their count.
"""
import bisect
import collections
import subprocess
import sys

TOP = int(__import__("os").environ.get("PROF_TOP", "30"))


def pct(sorted_list, q):
    return sorted_list[min(len(sorted_list) - 1, int(len(sorted_list) * q))]


def table(title, rows, nframes, total):
    out = [f"\n{title}", "| function | insns/frame | % |", "|---|---|---|"]
    for k, v in rows:
        out.append(f"| {k} | {v / nframes:,.0f} | {100.0 * v / total:.1f} |")
    return "\n".join(out)


def main():
    name, prefix, skip, elf, nm, a2l, logfile = sys.argv[1:8]
    skip = int(skip)
    frames = sorted(int(l) for l in list(open(prefix + ".frames"))[skip:] if l.strip())
    if not frames:
        print(f"{name} no frames measured (skip {skip})")
        return 1
    n = len(frames)
    mn = lambda v: v / 1e6
    line = "%s draw %.2f/%.2f/%.2f/%.2f M insns, %d frames" % (
        name, mn(frames[0]), mn(pct(frames, .5)), mn(pct(frames, .95)), mn(frames[-1]), n)

    per_addr = collections.Counter()
    for l in open(prefix + ".pc"):
        p = l.split()
        c = int(p[0])
        for a in p[1:]:
            per_addr[int(a, 16)] += c
    total = sum(per_addr.values())

    syms = []
    for l in subprocess.run([nm, "-n", "--defined-only", elf], capture_output=True, text=True).stdout.splitlines():
        p = l.split()
        if len(p) == 3 and p[1] in "tTwW":
            syms.append((int(p[0], 16), p[2]))
    addrs = [a for a, _ in syms]
    by_sym = collections.Counter()
    for a, c in per_addr.items():
        i = bisect.bisect_right(addrs, a) - 1
        by_sym[syms[i][1] if i >= 0 else "?"] += c

    keys = sorted(per_addr)
    res = subprocess.run([a2l, "-a", "-f", "-i", "-C", "-e", elf], input="\n".join(hex(a) for a in keys) + "\n",
                         capture_output=True, text=True).stdout.split("\n")
    chain = {}
    cur = None
    i = 0
    while i < len(res):
        l = res[i]
        if l.startswith("0x"):
            cur = int(l, 16)
            chain[cur] = []
            i += 1
        elif l == "":
            i += 1
        else:
            chain[cur].append((l, res[i + 1] if i + 1 < len(res) else "?"))
            i += 2
    self_c, incl_c, line_c = collections.Counter(), collections.Counter(), collections.Counter()
    for a, c in per_addr.items():
        ch = chain.get(a) or [("?", "?")]
        self_c[ch[0][0]] += c
        line_c[ch[0][1].rsplit("/", 1)[-1]] += c
        for f in set(x[0] for x in ch):
            incl_c[f] += c

    out = [line, f"measured frames {skip}.. ({n}); per-frame total from the blocks: {total / n:,.0f} insns"]
    out.append(table("per function (symbol level; a function inlined into another counts in that one)", by_sym.most_common(TOP), n, total))
    out.append(table("inline-aware, self (innermost inlined function)", self_c.most_common(TOP), n, total))
    out.append(table("inline-aware, inclusive (with everything inlined into it; rows overlap)", incl_c.most_common(TOP), n, total))
    out.append(table("top source lines (file:line)", line_c.most_common(TOP), n, total))
    open(logfile, "w").write("\n".join(out) + "\n")
    print(line)
    return 0


if __name__ == "__main__":
    sys.exit(main())
