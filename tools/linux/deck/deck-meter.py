#!/usr/bin/env python3
"""What the Deck spends while the game runs: 4 samples a second of the chip's power (the figure its TDP limit applies
to), the GPU's clock and load, the CPU cores' clock, the game's CPU time and the chip's temperature, each with the
frame the game was at. One small process and no forks: deck-threads.sh and deck-gpu.sh start hundreds of programs a
second, which shows in the power they measure.

  deck-meter.py <out.csv> <the game's log>        ends with the game; deck-report.py makes the table
"""
import glob
import os
import re
import sys
import time

out, log = sys.argv[1], sys.argv[2]
NAME = 'SuperOdysseyRec'  # (the kernel's 15 characters)


def read(path, default='0'):
    try:
        with open(path) as f:
            return f.read().strip()
    except OSError:
        return default


def game():
    for p in glob.glob('/proc/[0-9]*/comm'):
        if read(p, '') == NAME:
            return p.split('/')[2]
    return None


hw = next(h for h in glob.glob('/sys/class/hwmon/hwmon*') if read(h + '/name') == 'amdgpu')
clocks = sorted(glob.glob('/sys/devices/system/cpu/cpu[0-9]*/cpufreq/scaling_cur_freq'))
tick = os.sysconf('SC_CLK_TCK')
pid = None
for _ in range(240):
    pid = game()
    if pid:
        break
    time.sleep(0.5)
if not pid:
    sys.exit('the game did not start')
frame = re.compile(rb'\[slow\] frame (\d+):')
pos, last, at = 0, 0, 0.0
with open(out, 'w') as f:
    f.write('t,frame,power_avg_w,power_now_w,gpu_mhz,gpu_busy,cpu_mhz_mean,cpu_mhz_max,cpu_ms_per_s,temp_c\n')
    t0 = prev_t = time.monotonic()
    prev_cpu = None
    while os.path.exists(f'/proc/{pid}'):
        time.sleep(0.25)
        try:
            with open(log, 'rb') as g:
                size = os.fstat(g.fileno()).st_size
                g.seek(pos if pos <= size else 0)
                data = g.read()
                pos = g.tell()
            m = frame.findall(data)
            if m:
                last = int(m[-1])
        except OSError:
            pass
        now = time.monotonic()
        s = read(f'/proc/{pid}/stat', '')
        if not s:
            break
        v = s.rsplit(')', 1)[1].split()
        cpu = (int(v[11]) + int(v[12])) * 1000 / tick
        mhz = [int(read(c)) / 1000 for c in clocks]
        if prev_cpu is not None:
            f.write(f'{now - t0:.2f},{last},{int(read(hw + "/power1_average")) / 1e6:.2f},'
                    f'{int(read(hw + "/power1_input")) / 1e6:.2f},{int(read(hw + "/freq1_input")) / 1e6:.0f},'
                    f'{read(hw + "/device/gpu_busy_percent")},{sum(mhz) / len(mhz):.0f},{max(mhz):.0f},'
                    f'{(cpu - prev_cpu) / (now - prev_t):.0f},{int(read(hw + "/temp1_input")) / 1000:.0f}\n')
            f.flush()
        prev_cpu, prev_t = cpu, now
