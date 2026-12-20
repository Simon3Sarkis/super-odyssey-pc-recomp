// AVX-512 paths for hot loops in the runtime (runtime/wide512.c). The exe itself is built for baseline x86-64, so each
// of these is a function compiled for AVX-512 on its own (a target attribute, its name ending in _avx512 -
// tools/check_cpu_baseline.py lets those through) and reached only after wide512_on(): a CPU with AVX-512 F / BW / DQ /
// VL (x86-64-v4: Intel Skylake-X, Ice Lake and later with it switched on, AMD Zen 4 and later) whose registers the OS
// saves. Every caller keeps its old code for the other CPUs, and ODYSSEY_AVX512=0 takes that code on any CPU.
// Nothing made here is written to a file or compared with a stored value: the hash differs from hash_words by design.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct { uint64_t lo, hi; } Wide128;

#if defined(__x86_64__)
extern int g_wide512;  // -1: not looked at yet, 0: off, 1: on
bool wide512_init(void);
static inline bool wide512_on(void) { return g_wide512 > 0 || (g_wide512 < 0 && wide512_init()); }

// 128 bits over n bytes (any n, any alignment; nothing past p + n is read): 64 bytes a step.
Wide128 wide512_hash_avx512(const void *p, size_t n, uint64_t seed);
// The first i < n with lo[i] <= a and b <= hi[i], or -1. n: a multiple of 8.
int wide512_range_find_avx512(const uint64_t *lo, const uint64_t *hi, unsigned n, uint64_t a, uint64_t b);
#else
static inline bool wide512_on(void) { return false; }
static inline Wide128 wide512_hash_avx512(const void *p, size_t n, uint64_t seed) { (void)p; (void)n; return (Wide128){seed, 0}; }
static inline int wide512_range_find_avx512(const uint64_t *lo, const uint64_t *hi, unsigned n, uint64_t a, uint64_t b) {
    (void)lo; (void)hi; (void)n; (void)a; (void)b;
    return -1;
}
#endif
