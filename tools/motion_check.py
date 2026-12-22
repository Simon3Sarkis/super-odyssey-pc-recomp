#!/usr/bin/env python3
"""How well the upscalers' motion vectors fit (ODYSSEY_OM_SAVE=<frame>:<n>, runtime/nvn/vulkan/object_motion.c).

For every pixel the object pass changed, the last frame's colour at p + motion is compared with this frame's at p:
with the camera's motion alone, and with the objects'. Lower is better. --png <out>: motion and errors as pictures.
usage: motion_check.py <build folder> [--png out.png]"""
import glob, os, re, sys
import numpy as np

d = sys.argv[1]
png = sys.argv[sys.argv.index('--png') + 1] if '--png' in sys.argv else None


def load(i, what):
    f = glob.glob(os.path.join(d, 'om_%02d_%s_*.raw' % (i, what)))
    if not f:
        return None
    w, h, b = map(int, re.search(r'_(\d+)x(\d+)_(\d+)\.raw', f[0]).groups())
    if what != 'color':
        return np.fromfile(f[0], np.float16).reshape(h, w, 2).astype(np.float32)
    return np.fromfile(f[0], np.float16).reshape(h, w, 4)[..., :3].astype(np.float32) if b == 8 else \
        np.fromfile(f[0], np.uint8).reshape(h, w, 4)[..., :3].astype(np.float32) / 255


def sample(im, x, y):
    h, w = im.shape[:2]
    x, y = np.clip(x, 0, w - 1.001), np.clip(y, 0, h - 1.001)
    x0, y0 = x.astype(int), y.astype(int)
    fx, fy = (x - x0)[..., None], (y - y0)[..., None]
    return (im[y0, x0] * (1 - fx) + im[y0, x0 + 1] * fx) * (1 - fy) + (im[y0 + 1, x0] * (1 - fx) + im[y0 + 1, x0 + 1] * fx) * fy


tot = np.zeros(3)
i = 1
while True:
    cur, last, cam, obj = load(i, 'color'), load(i - 1, 'color'), load(i, 'cam'), load(i, 'obj')
    if cur is None or obj is None:
        break
    h, w = cur.shape[:2]
    yy, xx = np.mgrid[0:h, 0:w].astype(np.float32)
    diff = np.hypot(*(obj - cam).transpose(2, 0, 1))
    m = diff > 0.5
    e = [np.abs(sample(last, xx + v[..., 0], yy + v[..., 1]) - cur).mean(2) for v in (cam, obj)]
    if m.any():
        print('frame +%d: %6d pixels moved by objects (median %.1f px, most %.1f); error there: camera %.4f, objects %.4f'
              % (i, m.sum(), np.median(diff[m]), diff[m].max(), e[0][m].mean(), e[1][m].mean()))
        tot += [m.sum(), e[0][m].sum(), e[1][m].sum()]
    else:
        print('frame +%d: nothing moved' % i)
    if png and i == 1:
        from PIL import Image
        mv = np.clip(128 + (obj - cam) * 6, 0, 255)
        v = [cur * 255, np.dstack([mv, np.full((h, w, 1), 128)]), np.repeat(e[0][..., None], 3, 2) * 1000, np.repeat(e[1][..., None], 3, 2) * 1000]
        v = [np.clip(x, 0, 255).astype(np.uint8) for x in v]
        Image.fromarray(np.vstack([np.hstack(v[:2]), np.hstack(v[2:])])).save(png)
    i += 1
if tot[0]:
    print('all: camera %.4f, objects %.4f (%.0f%% of it)' % (tot[1] / tot[0], tot[2] / tot[0], 100 * tot[2] / tot[1]))
