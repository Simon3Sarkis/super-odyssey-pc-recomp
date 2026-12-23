#!/usr/bin/env python3
"""What grew between two lists of heap-sites.so, with the functions' names.

  heap-sites.py <first list> <last list> [--exe <the program of that run>] [--top 25] [--all]

--exe: the program file as it was in that run (names come from its symbols; a later build has other addresses).
--all: every place's memory in the last list, not only what grew."""
import argparse, bisect, os, subprocess
a = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
a.add_argument("first"); a.add_argument("last"); a.add_argument("--exe"); a.add_argument("--top", type=int, default=25); a.add_argument("--all", action="store_true")
a = a.parse_args()

def read(p):
    d = {}
    for l in open(p):
        if l[0] == "#": continue
        f = l.split()
        d[tuple(f[2:])] = (int(f[0]), int(f[1]))
    return d
tables = {}
def name(at):
    path, off = at.rsplit("+", 1); off = int(off, 16)
    base = os.path.basename(path)
    if a.exe and base.startswith("SuperOdyssey"): path = a.exe
    if path not in tables:
        t = []
        for dyn in ([], ["-D"]):
            try: out = subprocess.run(["nm", "-C", "--defined-only", *dyn, path], capture_output=True, text=True).stdout
            except OSError: out = ""
            t += [(int(x[0], 16), x[2]) for x in (l.split(" ", 2) for l in out.splitlines()) if len(x) == 3 and x[1] in "tTwW"]
            if t: break
        tables[path] = sorted(t)
    t = tables[path]
    i = bisect.bisect_right(t, (off, "~")) - 1
    return t[i][1][:60] if i >= 0 and off - t[i][0] < 0x40000 and not base.startswith("libvulkan_") else f"{base}+{off:x}"
one, two = ({} if a.all else read(a.first)), read(a.last)
print(f"in all: {sum(v[0] for v in read(a.first).values()) / 2**20:.1f} -> {sum(v[0] for v in two.values()) / 2**20:.1f} MB")
rows = sorted(((v[0] - one.get(k, (0, 0))[0], v[1] - one.get(k, (0, 0))[1], v[0], k) for k, v in two.items()), reverse=True)
for grew, blocks, now, k in rows[:a.top]:
    print(f"{grew / 2**20:8.1f} MB {blocks:+8d} blocks (now {now / 2**20:.1f} MB): " + " < ".join(name(x) for x in k))
