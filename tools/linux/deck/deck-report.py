#!/usr/bin/env python3
"""The table of a metered run (deck-bench.sh METER=1: meter.csv and game.log with one [slow] line a frame): for each
kingdom the frame rate, the slowest 1 %, the longest frames, watts, clocks and CPU time - from SKIP frames after the
arrival until the next warp. A place Mario was put at (ODYSSEY_TEST_PLACE, tools/deck_spots.sh) has a line of its own.

  deck-report.py <run folder>... [--skip 150] [--md]
"""
import argparse
import csv
import re

ap = argparse.ArgumentParser()
ap.add_argument('runs', nargs='+')
ap.add_argument('--skip', type=int, default=150, help='frames left out after the arrival')
ap.add_argument('--md', action='store_true', help='a Markdown table')
a = ap.parse_args()
SLOW = re.compile(rb'\[slow\] frame (\d+): ([\d.]+) ms')
HERE = re.compile(rb'\[warp\] stage scene \w+ running at frame (\d+) stage "([^"]+)"')
AWAY = re.compile(rb'\[warp\] frame (\d+): ')
PLACE = re.compile(rb'\[test-place\] frame (\d+): Mario at (-?\d+) (-?\d+) (-?\d+)')
HEAD = ['stage', 'frames', 'fps', '1% low', 'p99 ms', 'longest ms', '>25 ms', '>50 ms', 'watts', 'GPU MHz', 'GPU %', 'CPU MHz',
        'CPU ms/frame', 'temp']


def mean(v):
    return sum(v) / len(v) if v else 0


for run in a.runs:
    ms, windows, cur = {}, [], None
    for line in open(run + '/game.log', 'rb'):
        if m := SLOW.search(line):
            ms[int(m[1])] = float(m[2])
        elif m := HERE.search(line):
            if cur:
                windows.append((*cur, int(m[1])))
            cur = (m[2].decode(), int(m[1]) + a.skip)
        elif (m := PLACE.search(line)) and cur:
            windows.append((*cur, int(m[1])))
            cur = (cur[0].split(' ')[0] + f' {int(m[2])},{int(m[4])}', int(m[1]) + 60)
        elif (m := AWAY.search(line)) and cur:
            windows.append((*cur, int(m[1]) - 40))  # (the tour's screenshot is taken just before)
            cur = None
    if cur:
        windows.append((*cur, max(ms, default=0) - 40))
    meter = list(csv.DictReader(open(run + '/meter.csv')))
    rows = []
    for stage, lo, hi in windows:
        v = [ms[f] for f in range(lo, hi) if f in ms]
        if len(v) < 120:
            continue
        s = sorted(v, reverse=True)
        worst = s[:max(1, len(s) // 100)]
        p = [r for r in meter if lo + 60 <= int(r['frame']) < hi]
        g = lambda k: mean([float(r[k]) for r in p])
        fps = 1000 / mean(v)
        rows.append([stage, len(v), f'{fps:.1f}', f'{1000 / mean(worst):.1f}', f'{s[len(s) // 100]:.1f}',
                     ' '.join(f'{x:.0f}' for x in s[:3]), sum(x > 25 for x in v), sum(x > 50 for x in v), f'{g("power_avg_w"):.1f}',
                     f'{g("gpu_mhz"):.0f}', f'{g("gpu_busy"):.0f}', f'{g("cpu_mhz_mean"):.0f}', f'{g("cpu_ms_per_s") / fps:.1f}',
                     f'{g("temp_c"):.0f}'])
    print(('### ' if a.md else '== ') + run)
    if a.md:
        print('| ' + ' | '.join(HEAD) + ' |\n|' + '---|' * len(HEAD))
        for r in rows:
            print('| ' + ' | '.join(map(str, r)) + ' |')
        continue
    w = [max(len(str(x)) for x in c) for c in zip(HEAD, *rows)] if rows else [len(h) for h in HEAD]
    for r in [HEAD] + rows:
        print('  '.join(str(x).rjust(n) if i else str(x).ljust(n) for i, (x, n) in enumerate(zip(r, w))))
