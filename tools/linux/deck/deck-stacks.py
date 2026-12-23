#!/usr/bin/env python3
"""Names for the stacks of build/slow_stacks.txt (ODYSSEY_SAMPLE_SLOW): each frame's samples, the game code's addresses
as the game's own function addresses (from odyssey_game.so's table), the runtime's as its functions. On the Deck:

  deck-stacks.py <slow_stacks.txt> <odyssey_game.so> <SuperOdysseyRecomp> [--depth 12] [--names <file: "address name" lines>]
"""
import argparse
import bisect
import collections
import re
import struct
import subprocess

ap = argparse.ArgumentParser()
ap.add_argument('stacks')
ap.add_argument('so')
ap.add_argument('exe')
ap.add_argument('--depth', type=int, default=12)
ap.add_argument('--names')
a = ap.parse_args()


def game_table(path):
    """[(offset in the library, guest address)], sorted: the addresses' table and the relocated pointers beside it"""
    d = open(path, 'rb').read()
    shoff, = struct.unpack_from('<Q', d, 0x28)
    n, = struct.unpack_from('<H', d, 0x3c)
    sec = [struct.unpack_from('<IIQQQQIIQQ', d, shoff + 64 * i) for i in range(n)]
    ptr = {}
    for s in sec:
        if s[1] == 4:  # RELA
            for off, info, add in struct.iter_unpack('<QqQ', d[s[4]:s[4] + s[5]]):
                if info & 0xffffffff == 8:
                    ptr[off] = add
        elif s[1] == 19:  # RELR: the addends are in place
            where = 0
            at = lambda v: next((struct.unpack_from('<Q', d, x[4] + v - x[3])[0] for x in alloc if x[3] <= v < x[3] + x[5]), 0)
            alloc = [x for x in sec if x[2] & 2 and x[1] != 8]
            for e, in struct.iter_unpack('<Q', d[s[4]:s[4] + s[5]]):
                if not e & 1:
                    ptr[e] = at(e)
                    where = e + 8
                else:
                    for i in range(63):
                        if e >> (i + 1) & 1:
                            ptr[where + 8 * i] = at(where + 8 * i)
                    where += 63 * 8
    # a run of relocated pointers as long as a run of rising guest addresses (0x70........)
    out = []
    runs, start, prev = [], None, None
    for o in sorted(ptr):
        if prev is None or o != prev + 8:
            if start is not None and prev - start > 8000:
                runs.append((start, (prev - start) // 8 + 1))
            start = o
        prev = o
    if start is not None and prev - start > 8000:
        runs.append((start, (prev - start) // 8 + 1))
    tables = []
    for x in sec:
        if x[2] & 2 and x[1] == 1 and not x[2] & 4:
            v = memoryview(d)[x[4]:x[4] + x[5] // 8 * 8].cast('Q')
            i = 0
            while i < len(v):
                if 0x7000000000 <= v[i] < 0x7010000000:
                    j = i + 1
                    while j < len(v) and v[i] < 0x7010000000 and v[j - 1] < v[j] < 0x7010000000:
                        j += 1
                    if j - i > 1000:
                        tables.append(list(v[i:j]))
                    i = j
                else:
                    i += 1
    for t in tables:
        for s, c in runs:
            # (the pointers of several modules may lie side by side: take them where the count fits)
            if c >= len(t):
                used = [r for r in out if r[0] == s]
                off = s + 8 * sum(r[1] for r in used)
                if off + 8 * len(t) <= s + 8 * c + 8:
                    out.append((s, len(t), [(ptr[off + 8 * i], t[i]) for i in range(len(t)) if off + 8 * i in ptr]))
                    break
    return sorted(p for r in out for p in r[2])


table = game_table(a.so)
offs = [t[0] for t in table]
names = {}
if a.names:
    for line in open(a.names):
        p = line.split(None, 1)
        if len(p) == 2:
            names[int(p[0], 16)] = p[1].strip()
syms = []
for line in subprocess.run(['nm', '-n', a.exe], capture_output=True, text=True).stdout.splitlines():
    p = line.split()
    if len(p) == 3 and p[1] in 'tT':
        syms.append((int(p[0], 16), p[2]))
soffs = [s[0] for s in syms]


def name(f):
    m, _, o = f.partition('+')
    o = int(o, 16)
    if m == 'odyssey_game.so' and offs:
        i = bisect.bisect_right(offs, o) - 1
        if i >= 0:
            g = table[i][1]
            return names.get(g, 'f_%x' % g)
    if m.startswith('SuperOdyssey') and syms:
        i = bisect.bisect_right(soffs, o) - 1
        if i >= 0:
            return '[%s]' % syms[i][1]
    return f if not m.startswith('libc') else 'libc'


print(f'{len(table)} game functions, {len(syms)} of the runtime')
frame, stacks = None, collections.Counter()


def show():
    if frame:
        print('\n' + frame)
        for s, n in stacks.most_common(8):
            print('  %4d  %s' % (n, ' < '.join(s)))


for line in open(a.stacks):
    if line.startswith('frame '):
        show()
        frame, stacks = line.strip(), collections.Counter()
    elif re.match(r'\d+ ', line):
        p = line.split()
        s = []
        for f in p[1:]:
            v = name(f)
            if v == 'libc' and s and s[-1] == 'libc':
                continue
            s.append(v)
        stacks[tuple(s[:a.depth])] += int(p[0])
show()
