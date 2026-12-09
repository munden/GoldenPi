#!/usr/bin/env python3
"""cmpmask.py REF_A REF_B CAND [CAND...]  (directories of frame_*.ppm)

REF_A and REF_B are two runs of the SAME baseline binary; pixels where they differ are run-to-run
noise (the port's sky/water scroll is wall-clock driven even under GE_DETERM). Each CAND directory
is compared with REF_A only outside that noise mask. Prints per frame: noise pixels, candidate
differences outside the mask (must be 0)."""
import sys, os

def rd(p):
    d = open(p, 'rb').read()
    parts = d.split(None, 4)
    w, h = int(parts[1]), int(parts[2])
    off = len(d) - w * h * 3
    return w, h, d[off:]

def px(b, i): return b[3 * i:3 * i + 3]

ra, rb = sys.argv[1], sys.argv[2]
bad = 0
for f in sorted(os.listdir(ra)):
    if not f.endswith('.ppm') or not os.path.exists(os.path.join(rb, f)):
        continue
    w, h, A = rd(os.path.join(ra, f)); _, _, B = rd(os.path.join(rb, f))
    n = w * h
    noise = bytearray(n)
    nn = 0
    for i in range(n):
        if px(A, i) != px(B, i):
            noise[i] = 1; nn += 1
    for c in sys.argv[3:]:
        cp = os.path.join(c, f)
        if not os.path.exists(cp):
            print(f, c, 'MISSING'); bad += 1; continue
        _, _, C = rd(cp)
        d = sum(1 for i in range(n) if not noise[i] and px(A, i) != px(C, i))
        print('%s noise=%d (%.1f%%) cand=%s outside-noise-diff=%d' % (f, nn, 100.0 * nn / n, os.path.basename(c.rstrip('/')), d))
        bad += d
sys.exit(1 if bad else 0)
