#!/usr/bin/env python3
"""i2s_sim.py - check pico/i2s_out.pio without a board: run the program's instructions (out, jmp x--, set x, side-set) on a tiny
model of one PIO state machine fed with 32-bit words (high half = right, low half = left), then decode the BCK / LRCK / DATA
wires like an I2S receiver (data sampled on the BCK rising edge, one clock after LRCK changes) and compare with the samples.
usage: python3 pico/i2s_sim.py     exit 1 on a failure. Prints one line."""
import os, re, sys, random

def load(path):
    prog, labels, wrap = [], {}, None
    inside = False
    for line in open(path):
        line = line.split(';')[0].strip()
        if line.startswith('.program'): inside = True; continue
        if line.startswith('%'): break
        if not inside or not line or line.startswith('.side_set'): continue
        m = re.match(r'(public\s+)?(\w+):$', line)
        if m: labels[m.group(2)] = len(prog); continue
        m = re.match(r'(out pins, 1|jmp x--, (\w+)|set x, (\d+))\s+side (0b[01]+)$', line)
        if not m: sys.exit('i2s_sim: cannot read: ' + line)
        side = int(m.group(4), 2)
        if m.group(1).startswith('out'): prog.append(('out', 1, side))
        elif m.group(1).startswith('jmp'): prog.append(('jmp', m.group(2), side))
        else: prog.append(('set', int(m.group(3)), side))
    return prog, labels

def run(prog, labels, words, start):
    pc, x, osr, osr_bits, wi = labels[start], 0, 0, 0, 0
    wires = []                                    # (lrck, bck, data) after each instruction (each takes one PIO cycle)
    data = 0
    for _ in range(len(words) * 64 + 8):
        op, arg, side = prog[pc]
        if op == 'out':
            if osr_bits == 0:                      # autopull
                if wi >= len(words): break
                osr, osr_bits, wi = words[wi], 32, wi + 1
            data = (osr >> 31) & 1; osr = (osr << 1) & 0xFFFFFFFF; osr_bits -= 1
            pc += 1
        elif op == 'jmp':
            take = x != 0; x = (x - 1) & 0xFFFFFFFF
            pc = labels[arg] if take else pc + 1
        else:
            x = arg; pc += 1
        wires.append(((side >> 1) & 1, side & 1, data))
        if pc >= len(prog): pc = 0                 # wrap
    return wires

def decode(wires):
    # BCK = 2 cycles per clock; sample on rising edge; the word of a channel starts one BCK after LRCK changes
    out = {0: [], 1: []}
    prev_l, prev_b, cur, bits, ch = None, 0, 0, 0, None
    for l, b, d in wires:
        if b and not prev_b:                       # rising edge
            if prev_l is not None and l != prev_l:  # LRCK changed: the previous channel's word ends with this very bit
                cur = (cur << 1) | d; bits += 1    # (its last bit is still on the wire)
                if ch is not None and bits == 16: out[ch].append(cur)
                cur, bits, ch = 0, 0, l
            else:
                cur = (cur << 1) | d; bits += 1
        if b and not prev_b: prev_l = l
        prev_b = b
    return out

def main():
    here = os.path.dirname(os.path.abspath(__file__))
    prog, labels = load(os.path.join(here, 'i2s_out.pio'))
    random.seed(1)
    L = [random.randrange(65536) for _ in range(40)]
    R = [random.randrange(65536) for _ in range(40)]
    words = [(r << 16) | l for l, r in zip(L, R)]
    out = decode(run(prog, labels, words, 'entry_point'))
    gl, gr = out[0], out[1]                        # LRCK low = left
    n = min(len(gl), len(gr)) - 2
    ok = n >= 30
    # the stream starts with a frame's right half, which the receiver (it syncs on the first LRCK change) misses: left i is L[i], right i is R[i + 1]
    ok = ok and gl[:n] == L[:n] and gr[:n] == R[1:n + 1]
    print('i2s_sim: %d frames decoded, left word = the low half, right = the high half, LRCK low = left: %s' % (n, 'PASS' if ok else 'FAIL'))
    sys.exit(0 if ok else 1)
main()
