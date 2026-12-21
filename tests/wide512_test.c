// runtime/wide512.c against plain C versions of the same functions: the hash for every length 0..1500 with the data
// ending right before a page that can't be read (the last stripe's masked load must not touch it) and at every
// alignment, each byte's and the length's and the seed's effect, and the range search against a loop. Skips (exit 0)
// on a CPU without AVX-512.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "wide512.h"

#if !defined(__x86_64__)
int main(void) { printf("wide512: not x86-64, skipped\n"); return 0; }
#else
#ifdef _WIN32
#include <windows.h>
static uint8_t *guarded(size_t bytes) {  // (bytes: whole pages) -> the end of them, the next page unreadable
    uint8_t *p = VirtualAlloc(NULL, bytes + 4096, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    DWORD old;
    if (!p || !VirtualProtect(p + bytes, 4096, PAGE_NOACCESS, &old)) exit(2);
    return p + bytes;
}
#else
#include <sys/mman.h>
static uint8_t *guarded(size_t bytes) {
    uint8_t *p = mmap(NULL, bytes + 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (p == MAP_FAILED || mprotect(p + bytes, 4096, PROT_NONE)) exit(2);
    return p + bytes;
}
#endif

// (the table of runtime/wide512.c, made the same way)
static uint64_t K[56];
static void make_k(void) {
    uint64_t x = 0x5EED0D155E7ull;
    for (int i = 0; i < 56; i++) {
        uint64_t z = (x += 0x9E3779B97F4A7C15ull);
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        K[i] = z ^ (z >> 31);
    }
}
static void stripe(uint64_t acc[8], const uint8_t *d, const uint64_t *key) {
    uint64_t w[8];
    memcpy(w, d, 64);
    for (int i = 0; i < 8; i++) {
        uint64_t k = w[i] ^ key[i];
        acc[i] += w[i ^ 1] + (k & 0xFFFFFFFFull) * (k >> 32);
    }
}
static uint64_t fold(uint64_t a, uint64_t b) {
    unsigned __int128 m = (unsigned __int128)a * b;
    return (uint64_t)m ^ (uint64_t)(m >> 64);
}
static uint64_t avalanche(uint64_t h) {
    h ^= h >> 37;
    h *= 0x165667919E3779F9ull;
    return h ^ (h >> 32);
}
static Wide128 ref_hash(const void *p, size_t n, uint64_t seed) {
    const uint8_t *b = p;
    uint64_t acc[8];
    for (int i = 0; i < 8; i++) acc[i] = K[48 + i] ^ seed;
    size_t left = n;
    for (unsigned s = 0; left > 64; left -= 64, b += 64) {
        stripe(acc, b, K + s);
        if (++s == 16) {
            s = 0;
            for (int i = 0; i < 8; i++) acc[i] = (acc[i] ^ (acc[i] >> 47) ^ K[24 + i]) * 0x9E3779B1ull;
        }
    }
    if (left) {
        uint8_t last[64] = {0};
        memcpy(last, b, left);
        stripe(acc, last, K + 24);
    }
    Wide128 r = {(uint64_t)n * 0x9E3779B185EBCA87ull + seed, ~((uint64_t)n * 0xC2B2AE3D27D4EB4Full) ^ seed};
    for (int i = 0; i < 8; i += 2) {
        r.lo += fold(acc[i] ^ K[32 + i], acc[i + 1] ^ K[33 + i]);
        r.hi += fold(acc[i] ^ K[40 + i], acc[i + 1] ^ K[41 + i]);
    }
    r.lo = avalanche(r.lo);
    r.hi = avalanche(r.hi);
    return r;
}
static int ref_find(const uint64_t *lo, const uint64_t *hi, unsigned n, uint64_t a, uint64_t b) {
    for (unsigned i = 0; i < n; i++)
        if (lo[i] <= a && b <= hi[i]) return (int)i;
    return -1;
}

static uint64_t rng = 0x243F6A8885A308D3ull;
static uint64_t rnd(void) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return rng; }

int main(void) {
    if (!wide512_on()) { printf("wide512: no AVX-512 on this CPU, skipped\n"); return 0; }
    make_k();
    enum { MAXN = 1500 };
    uint8_t *end = guarded(8192);
    int bad = 0;
    for (size_t n = 0; n <= MAXN && !bad; n++) {
        uint8_t *p = end - n;  // (ends at the unreadable page; n covers every alignment)
        for (size_t i = 0; i < n; i++) p[i] = (uint8_t)rnd();
        uint64_t seed = n % 3 ? rnd() : n % 2;
        Wide128 a = wide512_hash_avx512(p, n, seed), b = ref_hash(p, n, seed);
        if (a.lo != b.lo || a.hi != b.hi) { printf("hash differs from the C version at %zu bytes\n", n); bad++; break; }
        Wide128 s = wide512_hash_avx512(p, n, seed + 1);
        if (s.lo == a.lo || s.hi == a.hi) { printf("the seed doesn't reach the hash at %zu bytes\n", n); bad++; }
        if (n) {
            Wide128 shorter = wide512_hash_avx512(p, n - 1, seed);
            if (shorter.lo == a.lo || shorter.hi == a.hi) { printf("length %zu and %zu hash alike\n", n - 1, n); bad++; }
            for (int t = 0; t < 8 && !bad; t++) {  // one bit flipped anywhere changes both halves
                size_t at = t < 2 ? (t ? n - 1 : 0) : rnd() % n;
                uint8_t bit = (uint8_t)(1u << (rnd() & 7));
                p[at] ^= bit;
                Wide128 c = wide512_hash_avx512(p, n, seed);
                p[at] ^= bit;
                if (c.lo == a.lo || c.hi == a.hi) { printf("a flipped bit at %zu of %zu doesn't change the hash\n", at, n); bad++; }
            }
        }
    }
    // a zero word next to its neighbour: the keyed multiply alone would lose a word whose keyed half is 0
    {
        uint64_t w[16] = {0}, seen[64][2];
        int ns = 0;
        for (int i = 0; i < 16 && !bad; i++)
            for (int v = 0; v < 4 && !bad; v++) {
                memset(w, 0, sizeof w);
                w[i] = v == 0 ? 1 : v == 1 ? 1ull << 32 : v == 2 ? K[i] : K[i] & 0xFFFFFFFFull;  // (K[i]: the first stripe's key)
                Wide128 h = wide512_hash_avx512(w, sizeof w, 0);
                for (int j = 0; j < ns; j++)
                    if (seen[j][0] == h.lo || seen[j][1] == h.hi) { printf("two sparse blocks hash alike (%d, %d)\n", i, v); bad++; }
                seen[ns][0] = h.lo, seen[ns][1] = h.hi, ns++;
            }
    }
    // the range search: empty slots (lo all ones, hi 0), touching and overlapping ranges, every position of the hit
    for (int round = 0; round < 20000 && !bad; round++) {
        uint64_t lo[64], hi[64];
        unsigned n = 8 * (1 + (unsigned)(rnd() % 8));
        for (unsigned i = 0; i < n; i++) {
            if (rnd() % 3 == 0) { lo[i] = UINT64_MAX, hi[i] = 0; continue; }
            lo[i] = 0x7200000000ull + rnd() % 4096 * 64;
            hi[i] = lo[i] + rnd() % 2048;
        }
        unsigned pick = (unsigned)(rnd() % n);
        uint64_t a = rnd() % 2 && hi[pick] ? lo[pick] + rnd() % (hi[pick] - lo[pick] + 1) : 0x7200000000ull + rnd() % (4096 * 64 + 4096);
        uint64_t b = a + rnd() % 64;
        if (round % 97 == 0) a = b = UINT64_MAX;
        if (round % 89 == 0) a = b = 0;
        int x = wide512_range_find_avx512(lo, hi, n, a, b), y = ref_find(lo, hi, n, a, b);
        if (x != y) { printf("range search: %d, the loop says %d (round %d)\n", x, y, round); bad++; }
    }
    printf(bad ? "wide512: FAILED\n" : "wide512: ok (hash 0..%d bytes against the C version, range search)\n", MAXN);
    return bad != 0;
}
#endif
