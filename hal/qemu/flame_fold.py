#!/usr/bin/env python3
"""flame_fold.py - turns the heat camera's files (hal/qemu/prof_plugin.c, flame=1) into a folded-stack file, one summary
line and a log. Method and limits: PICO.md, "The heat camera".

usage: flame_fold.py NAME PREFIX SKIP ELF NM FOLDED LOG MODE [unacc_max_pct]
  PREFIX.nodes/.flame/.cyc/.frames  from the plugin       MODE  text for the log ("hot code in SRAM" / "all in flash")
FOLDED: "draw;caller;callee;leaf CYCLES" per distinct stack (cycles summed over the measured frames).
Prints ONE line; exit 1 if a check fails (sum of weights != the plugin's cycles, instructions differ from the plain
count by over 0.1 %, unaccounted over the limit).
"""
import bisect
import collections
import statistics
import subprocess
import sys

REF = ("gem5 (PICO.md, 10 redrawn frames at a spot): all in flash 99.2 M cycles, 23.40 M insns, CPI 4.2; "
       "hot code in SRAM 34.1-35.7 M cycles, CPI 1.5")


def main():
    name, prefix, skip, elf, nm, folded, logfile, mode = sys.argv[1:9]
    skip = int(skip)
    umax = float(sys.argv[9]) if len(sys.argv) > 9 else 5.0
    syms = []
    for l in subprocess.run([nm, "-n", "--defined-only", elf], capture_output=True, text=True).stdout.splitlines():
        p = l.split()
        if len(p) == 3 and p[1] in "tTwW":
            syms.append((int(p[0], 16) & ~1, p[2]))
    syms.sort()
    addrs = [a for a, _ in syms]

    def sym(a):
        i = bisect.bisect_right(addrs, a) - 1
        return syms[i][1] if i >= 0 else None

    node = {}
    for l in open(prefix + ".nodes"):
        i, par, tgt = l.split()
        node[int(i)] = (int(par), int(tgt, 16))
    names = {0: ("draw",), 1: ("draw", "[unattributed]")}

    def path(i):
        if i not in names:
            par, tgt = node[i]
            names[i] = path(par) + (sym(tgt) or "?%x" % tgt,)
        return names[i]

    stacks = collections.Counter()
    ins = collections.Counter()
    selfc = collections.Counter()
    inclc = collections.Counter()
    unresolved = tot = totins = stall = 0
    hdr = None
    for l in open(prefix + ".flame"):
        if l.startswith("#"):
            hdr = l.split()
            continue
        n, a, c, i, s = l.split()
        n, a, c, i, s = int(n), int(a, 16), int(c), int(i), int(s)
        st = path(n)
        f = sym(a)
        if f is None:
            unresolved += c
            f = "?%x" % a
        if n != 1 and f != st[-1]:
            st = st + (f,)               # a tail call or a veneer: the block runs in another function than the frame's
        stacks[";".join(st)] += c
        ins[";".join(st)] += i
        tot += c; totins += i; stall += s
        selfc[st[-1]] += c
        for fn in set(st):
            inclc[fn] += c
    unattr = int(hdr[4]) if hdr else 0
    resyncs = int(hdr[2]) if hdr else 0
    with open(folded, "w") as o:
        for k in sorted(stacks):
            o.write("%s %d\n" % (k, stacks[k]))

    cyc = [tuple(int(x) for x in l.split()) for l in open(prefix + ".cyc")][skip:]
    plain = sum(int(l) for l in list(open(prefix + ".frames"))[skip:] if l.strip())
    nf = len(cyc)
    if not nf:
        print("%s flame: no frames measured (skip %d)" % (name, skip))
        return 1
    plugin_cyc = sum(c[0] for c in cyc)
    unacc = 100.0 * (unattr + unresolved) / tot if tot else 100.0
    bad = []
    if tot != plugin_cyc:
        bad.append("sum of weights %d != plugin cycles %d" % (tot, plugin_cyc))
    if abs(totins - plain) > plain / 1000.0:
        bad.append("insns %d vs plain count %d" % (totins, plain))
    if unacc > umax:
        bad.append("unaccounted %.1f%% > %.1f%%" % (unacc, umax))
    med = statistics.median(c[0] for c in cyc)
    open(prefix + ".med", "w").write("%d\n" % med)
    top = selfc.most_common(3)
    line = "%s flame: %.2f Mcycles/frame (%.2f Minsns, CPI %.1f), flash-miss stall %.0f%%, unaccounted %.1f%%, top: %s" % (
        name, tot / nf / 1e6, totins / nf / 1e6, tot / totins, 100.0 * stall / tot, unacc,
        " ".join("%s %.0f%%" % (k, 100.0 * v / tot) for k, v in top))
    if bad:
        line += " FAIL: " + "; ".join(bad)

    def table(title, c):
        rows = ["", title, "| function | Mcycles/frame | % |", "|---|---|---|"]
        rows += ["| %s | %.3f | %.1f |" % (k, v / nf / 1e6, 100.0 * v / tot) for k, v in c.most_common(25)]
        return rows

    out = [line, "mode: " + mode, "frames measured: %d (from %d); median frame %.2f Mcycles" % (nf, skip, med / 1e6)]
    out += table("top 25 by self cycles", selfc)
    out += table("top 25 by inclusive cycles (rows overlap)", inclc)
    out += ["", "checks",
            "a. sum of folded weights %d, plugin cycles %d: %s" % (tot, plugin_cyc, "equal" if tot == plugin_cyc else "DIFFERENT"),
            "b. unaccounted %.2f%% (unattributed after %d resyncs %d cycles, unresolved addresses %d cycles), limit %.1f%%" % (
                unacc, resyncs, unattr, unresolved, umax),
            "c. insns in the folded data %d, plain count %d (diff %.4f%%)" % (totins, plain, 100.0 * abs(totins - plain) / max(plain, 1)),
            "calibration: model %.2f Mcycles/frame, %.2f Minsns/frame, CPI %.2f" % (tot / nf / 1e6, totins / nf / 1e6, tot / totins),
            "reference: " + REF]
    open(logfile, "w").write("\n".join(out) + "\n")
    print(line)
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
