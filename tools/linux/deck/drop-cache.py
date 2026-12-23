#!/usr/bin/env python3
"""drop-cache.py <folder>...: takes the folders' files out of the system's file cache (no root needed), so that the next run
reads them from the disk or SD card, as after the Deck was switched on. A run right after another finds everything in
memory and shows none of the waits for it. Prints how much of them is still in memory (files a program has open or mapped)."""
import ctypes, mmap, os, sys
libc = ctypes.CDLL(None, use_errno=True)
libc.mmap.restype = ctypes.c_void_p
libc.mmap.argtypes = [ctypes.c_void_p, ctypes.c_size_t, ctypes.c_int, ctypes.c_int, ctypes.c_int, ctypes.c_long]
libc.munmap.argtypes = [ctypes.c_void_p, ctypes.c_size_t]
libc.mincore.argtypes = [ctypes.c_void_p, ctypes.c_size_t, ctypes.c_char_p]
os.sync()
n = size = left = 0
for root in sys.argv[1:]:
    for d, _, files in os.walk(root, followlinks=True):
        for f in files:
            p = os.path.join(d, f)
            try: fd = os.open(p, os.O_RDONLY)
            except OSError: continue
            s = os.fstat(fd).st_size
            os.posix_fadvise(fd, 0, 0, os.POSIX_FADV_DONTNEED)
            n += 1; size += s
            if s >= 1 << 20:  # (the small ones aren't worth the look)
                a = libc.mmap(None, s, mmap.PROT_READ, mmap.MAP_SHARED, fd, 0)
                if a and a != ctypes.c_void_p(-1).value:
                    v = ctypes.create_string_buffer((s + 4095) // 4096)
                    if libc.mincore(a, s, v) == 0: left += sum(b & 1 for b in v.raw) * 4096
                    libc.munmap(a, s)
            os.close(fd)
print(f"{n} files, {size >> 20} MB; still in memory: {left >> 20} MB")
