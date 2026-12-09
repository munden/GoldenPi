#!/usr/bin/env python3
"""cgsplit.py - split a callgrind output file into game / fast3d / audio / other.

usage: cgsplit.py [-n TOP] [-f FRAMES] callgrind.out[.N] [...]

Sums SELF instruction counts (Ir) per bucket, so llvmpipe/Mesa/libc time never
leaks into the game buckets, and prints the top functions by self and by
inclusive Ir for the own-code buckets. Several files (one per thread,
`--separate-threads=yes`) are summed; each is also reported on its own.
-f divides everything by the number of profiled frames.
Buckets are chosen by source file (fl/fi/fe), falling back to the object (ob):
  fast3d : port/fast3d/*           (display list interpreter, T&L, textures, GL glue)
  audio  : port/src/audio.c mixer.c, src/audi.c snd.c, src/libultra*/audio, music
  game   : everything else under src/ and port/src/ (game logic, scheduler, input)
  libgl  : Mesa / llvmpipe / libGL / LLVM / DRI objects (not representative of a Pi)
  libc   : libc/libm/libstdc++ (memcpy, math, malloc, ...)
  sdl    : libSDL2 and friends
"""
import sys, re, argparse, collections


def bucket(fl, ob):
    f = fl or ''
    o = ob or ''
    if 'port/fast3d/' in f:
        return 'fast3d'
    if re.search(r'port/src/(audio|mixer)\.c|src/(audi|snd)\.c|libultra[a-z]*/audio/|/seq|/mus', f):
        return 'audio'
    if re.search(r'(/src/|/port/src/|/port/include/)', f) and 'ge007' in o:
        return 'game'
    if re.search(r'libGL|libEGL|libgallium|dri|llvm|libLLVM|swrast|libdrm|libxcb|libX11|libGLX|mesa', o):
        return 'libgl'
    if re.search(r'libc\.|libm\.|libstdc|libgcc|ld-linux|libpthread', o):
        return 'libc'
    if 'SDL' in o:
        return 'sdl'
    if 'ge007' in o:
        return 'game'
    return 'other'


def parse(path):
    names = {'fl': {}, 'fn': {}, 'ob': {}}
    ob = fl = fn = None
    cur_file = None
    selfc = collections.Counter()      # (bucket, fn) -> self Ir
    incl = collections.Counter()       # fn -> inclusive (self + callees)
    bsum = collections.Counter()
    pending_call = None
    last_sub = 0
    pos_is_line = True

    def nm(kind, tok):
        m = re.match(r'\((\d+)\)\s*(.*)', tok)
        if not m:
            return tok
        i, rest = m.group(1), m.group(2)
        if rest:
            names[kind][i] = rest
            return rest
        return names[kind].get(i, '?' + i)

    with open(path, errors='replace') as fh:
        for line in fh:
            line = line.rstrip('\n')
            if not line:
                continue
            c = line[0]
            if c.isdigit() or c in '+-*':
                tok = line.split()
                if len(tok) < 2:
                    continue
                cost = int(tok[1])
                if pending_call is not None:
                    incl[fn] += cost
                    pending_call = None
                else:
                    b = bucket(cur_file, ob)
                    selfc[(b, fn)] += cost
                    incl[fn] += cost
                    bsum[b] += cost
                continue
            if line.startswith('fl='):
                fl = nm('fl', line[3:]); cur_file = fl
            elif line.startswith('fi=') or line.startswith('fe='):
                cur_file = nm('fl', line[3:])
            elif line.startswith('fn='):
                fn = nm('fn', line[3:]); cur_file = fl
            elif line.startswith('ob='):
                ob = nm('ob', line[3:])
            elif line.startswith('cfi=') or line.startswith('cfl='):
                nm('fl', line[4:])
            elif line.startswith('cfn='):
                nm('fn', line[4:])
            elif line.startswith('cob='):
                nm('ob', line[4:])
            elif line.startswith('calls='):
                pending_call = True
    return bsum, selfc, incl


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('-n', type=int, default=25)
    ap.add_argument('-f', type=float, default=1.0, help='frames profiled (divisor)')
    ap.add_argument('files', nargs='+')
    a = ap.parse_args()
    tot = collections.Counter()
    sc = collections.Counter()
    inc = collections.Counter()
    for p in a.files:
        b, s, i = parse(p)
        print('%-60s %s' % (p, '  '.join('%s=%.0f' % (k, v / a.f) for k, v in sorted(b.items(), key=lambda x: -x[1]))))
        tot.update(b); sc.update(s); inc.update(i)
    print('\nTOTAL self Ir per frame:')
    for k, v in sorted(tot.items(), key=lambda x: -x[1]):
        print('  %-8s %14.0f' % (k, v / a.f))
    own = ('game', 'fast3d', 'audio')
    print('  own-code (game+fast3d+audio): %.0f' % (sum(tot[k] for k in own) / a.f))
    print('\nTop self Ir (own buckets):')
    for (b, f), v in sc.most_common(400):
        if b in own:
            print('  %-7s %12.0f  %s' % (b, v / a.f, f))
            a.n -= 1
            if a.n <= 0:
                break


if __name__ == '__main__':
    main()
