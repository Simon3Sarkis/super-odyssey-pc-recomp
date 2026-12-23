#!/usr/bin/env python3
"""A `perf record` of the game by function, and the hottest instructions of each. On the Deck:

  deck-perf.py <perf.data> [--exe <program>] [--comm render] [--top 25] [--insns <function>[,<function>...]]

perf itself prints only addresses for the program. --exe: the program as it was then (default: "exe" beside the
recording, else the current build). Copy it when recording: the copy perf keeps under ~/.debug is a hard link to the
build's file, which the next build overwrites. --insns: the function's instructions that got samples, with the
disassembly around the hottest ones. --shift: added to the addresses (a build that moved the code as a whole).
"""
import argparse
import bisect
import collections
import os
import subprocess

ap = argparse.ArgumentParser()
ap.add_argument('data')
ap.add_argument('--exe')
ap.add_argument('--shift', type=lambda v: int(v, 0), default=0)
ap.add_argument('--comm', default='render')
ap.add_argument('--top', type=int, default=25)
ap.add_argument('--insns', default='')
a = ap.parse_args()
run = lambda *c: subprocess.run(c, capture_output=True, text=True).stdout

exe = a.exe or os.path.join(os.path.dirname(os.path.abspath(a.data)), 'exe')
if not os.path.exists(exe):
    exe = os.path.expanduser('~/sopr/build/linux/x86_64/AppDir/usr/bin/SuperOdysseyRecomp')
syms = []
for line in run('nm', '-n', exe).splitlines():
    p = line.split()
    if len(p) == 3 and p[1] in 'tT':
        syms.append((int(p[0], 16), p[2]))
at = [s[0] for s in syms]
delta = 0  # (file offset -> address, of the segment with the code)
for line in run('readelf', '-lW', exe).splitlines():
    p = line.split()
    if p and p[0] == 'LOAD' and 'E' in p[6:8]:
        delta = int(p[2], 16) - int(p[1], 16) + a.shift

# (by thread, not by name: several threads are called "render")
hits, libs, tids = collections.defaultdict(collections.Counter), collections.defaultdict(collections.Counter), collections.Counter()
for line in run('perf', 'script', '-i', a.data, '-F', 'comm,tid,ip,sym,symoff,dso', '--show-mmap-events', '-G').splitlines():
    if 'PERF_RECORD_MMAP' in line:
        if line.rstrip().endswith('/SuperOdysseyRecomp') and 'r-xp' in line:
            r = line[line.index('[') + 1:line.index(']')]        # [0xstart(0xlen) @ off maj:min ...]
            start, rest = r.split('(', 1)
            size, off = rest.split(')', 1)[0], rest.split('@')[1].split()[0]
            text = (int(start, 16), int(size, 16), int(off, 16))
        continue
    p = line.split()
    if len(p) < 4 or not line.lstrip().startswith(a.comm):
        continue
    i = next((k for k in range(1, len(p)) if p[k].isdigit()), None)
    if i is None or ' '.join(p[:i]) != a.comm:
        continue
    tid, ip, dso = int(p[i]), int(p[i + 1], 16), p[-1].strip('()')
    tids[tid] += 1
    if dso.endswith('/SuperOdysseyRecomp'):
        v = ip - text[0] + text[2] + delta
        k = bisect.bisect_right(at, v) - 1
        hits[tid][(syms[k][1] if k >= 0 else '?', v)] += 1
    else:
        libs[tid][os.path.basename(dso)] += 1
tid, total = tids.most_common(1)[0]
code = set()
for line in run('objdump', '-d', '--no-show-raw-insn', exe).splitlines():
    head, sep, _ = line.partition(':\t')
    if sep:
        code.add(int(head, 16))
own = sum(hits[tid].values())
fits = sum(n for (_, v), n in hits[tid].items() if v in code)
if fits < 0.99 * own:
    print('only %.0f %% of the samples are at an instruction of this program: not the one that was recorded' % (100 * fits / max(own, 1)))
fn = collections.Counter()
for (f, v), n in hits[tid].items():
    fn[f] += n
for f, n in libs[tid].items():
    fn['(' + f + ')'] += n
print(f'thread {tid} ({a.comm}): {total} samples')
for f, n in fn.most_common(a.top):
    print('%6.2f %%  %s' % (100 * n / total, f))
for want in [w for w in a.insns.split(',') if w]:
    ins = {v: n for (f, v), n in hits[tid].items() if f == want}
    if not ins:
        continue
    start = next(s for s, f in syms if f == want)
    end = at[bisect.bisect_right(at, max(ins))] if max(ins) < at[-1] else max(ins) + 64
    dis = run('objdump', '-d', '--no-show-raw-insn', '-M', 'intel', f'--start-address={start}', f'--stop-address={end}', exe).splitlines()
    rows = []
    for d in dis:
        head = d.split(':', 1)[0].strip()
        try:
            v = int(head, 16)
        except ValueError:
            continue
        rows.append((v, d.split(':', 1)[1].strip()))
    show = set()
    for k, (v, _) in enumerate(rows):
        if ins.get(v, 0) * 1000 >= total:  # 0.1 % and up
            show.update(range(max(0, k - 4), k + 2))
    print(f'\n== {want}: {100 * sum(ins.values()) / total:.2f} %')
    last = -1
    for k in sorted(show):
        if k != last + 1:
            print('        ...')
        last = k
        v, t = rows[k]
        print('%6.2f %%  %x: %s' % (100 * ins.get(v, 0) / total, v, t) if v in ins else '          %x: %s' % (v, t))
