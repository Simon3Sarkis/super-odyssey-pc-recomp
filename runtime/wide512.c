// AVX-512 paths for hot loops in the runtime: see wide512.h.
#include "wide512.h"

#if defined(__x86_64__)
#include <immintrin.h>
#include <stdlib.h>
#include <string.h>

#include "rt.h"

int g_wide512 = -1;

bool wide512_init(void) {
    __builtin_cpu_init();
    // (__builtin_cpu_supports answers no for AVX-512 when the OS doesn't save the zmm and mask registers)
    bool cpu = __builtin_cpu_supports("avx512f") && __builtin_cpu_supports("avx512bw") && __builtin_cpu_supports("avx512dq") &&
               __builtin_cpu_supports("avx512vl") && __builtin_cpu_supports("bmi2");
    const char *e = getenv("ODYSSEY_AVX512");
    bool on = cpu && !(e && *e && atoi(e) == 0);
    LOG("[cpu] AVX-512 paths: %s\n", on ? "on" : cpu ? "off (ODYSSEY_AVX512=0)" : "off (no AVX-512 F/BW/DQ/VL)");
    g_wide512 = on;
    return on;
}

#define T512 __attribute__((target("avx512f,avx512bw,avx512dq,avx512vl,bmi2"), noinline))

// (splitmix64 of 0x5EED0D155E7: [0, 23) the stripes' keys - stripe s reads 8 words from word s, [24, 32) the last
// stripe's and the scramble's, [32, 48) the two foldings', [48, 56) the accumulators' start)
static const uint64_t K[56] __attribute__((aligned(64))) = {
    0x8e19d33c59735028ull, 0x746d292b82dacf9eull, 0xb4edec564301af83ull, 0x6035eadf6fe3e6c0ull,
    0xad5753de8236dcd3ull, 0xb77cf1f3da6e4e77ull, 0x34fc29b631f41fc5ull, 0x26efe2f0f1f4c6c0ull,
    0x4becd8f4938653d5ull, 0x971ef90f964aaf35ull, 0x6469b819a0268096ull, 0xf87dcff124976d28ull,
    0x500aa766315cb116ull, 0xa82fdb5559ef1ed7ull, 0xf7bb7da2f6835420ull, 0xd2338908f1215c46ull,
    0x64937d40609b3fb8ull, 0x7d24e9c467a3731dull, 0x3d28f26a55597818ull, 0x60382abe6e78c3e5ull,
    0x5d36acb8c7e324cbull, 0xd25203ff40616bbbull, 0x4c4bc9e7b4cbddbbull, 0xc271b52e90738037ull,
    0xb9b71b202aa9ff7cull, 0xb76991f05e443a0bull, 0x9ec9534c93df7d1aull, 0x800760b6e5503d9dull,
    0xbe521a56025ae852ull, 0x5c7c18aa7a8490e6ull, 0xb471bcc603b6c9bbull, 0x7a749489e297bff4ull,
    0xc62e7ab4e7214410ull, 0x71a1024ee1070a44ull, 0xadbd40348fdb3af1ull, 0xac4a0c47a2281ca8ull,
    0xabdd1f8d37fda301ull, 0x171c200d13e0b3b6ull, 0xe657abedfd3e6474ull, 0x277b1a9d72ec793eull,
    0x4dd5ee6400dcef85ull, 0x489c5c4f81a793d1ull, 0x7168cb3bfe0ff3e9ull, 0xba6de3f21ad98b3cull,
    0x5fd540a1a1324f45ull, 0x837e66d2787cbe72ull, 0x21c1f0497ee1b2e3ull, 0xb6ab8b28d6769d4bull,
    0x73eb846d7c91f39full, 0xcccbed794879abe2ull, 0x697906abc74beb4eull, 0xbe6f5b2e8da4688dull,
    0xb1f357cb742c2b58ull, 0xae1ed07a9dbf6e16ull, 0xd3455f2de8e5912aull, 0x2a7260845a1cfe78ull,
};

// One 64-byte stripe into the eight accumulators, as XXH3's: each 64-bit lane takes its neighbour's data word and the
// product of the two halves of its own keyed word (a 32 x 32 -> 64 multiply: one cheap instruction a stripe).
#define STRIPE(d, key) do {                                                                  \
        __m512i k_ = _mm512_xor_si512((d), (key));                                           \
        acc = _mm512_add_epi64(acc, _mm512_shuffle_epi32((d), (_MM_PERM_ENUM)0x4E));         \
        acc = _mm512_add_epi64(acc, _mm512_mul_epu32(k_, _mm512_srli_epi64(k_, 32)));        \
    } while (0)

static inline __attribute__((always_inline)) uint64_t fold(uint64_t a, uint64_t b) {
    unsigned __int128 m = (unsigned __int128)a * b;
    return (uint64_t)m ^ (uint64_t)(m >> 64);
}
static inline __attribute__((always_inline)) uint64_t avalanche(uint64_t h) {
    h ^= h >> 37;
    h *= 0x165667919E3779F9ull;
    return h ^ (h >> 32);
}

T512 Wide128 wide512_hash_avx512(const void *p, size_t n, uint64_t seed) {
    const uint8_t *b = p;
    __m512i acc = _mm512_xor_si512(_mm512_load_si512(K + 48), _mm512_set1_epi64((long long)seed));
    size_t left = n;
    for (unsigned s = 0; left > 64; left -= 64, b += 64) {
        STRIPE(_mm512_loadu_si512(b), _mm512_loadu_si512(K + s));
        if (++s == 16) {  // (the keys are used up: mix the accumulators before they repeat)
            s = 0;
            acc = _mm512_xor_si512(_mm512_xor_si512(acc, _mm512_srli_epi64(acc, 47)), _mm512_load_si512(K + 24));
            acc = _mm512_mullo_epi64(acc, _mm512_set1_epi64(0x9E3779B1));
        }
    }
    if (left) {  // (the last 1 to 64 bytes, the rest of the register zero: a masked load reads nothing past the end)
        __mmask64 m = left == 64 ? ~(__mmask64)0 : ((__mmask64)1 << left) - 1;
        STRIPE(_mm512_maskz_loadu_epi8(m, b), _mm512_load_si512(K + 24));
    }
    uint64_t a[8] __attribute__((aligned(64)));
    _mm512_store_si512(a, acc);
    Wide128 r = {(uint64_t)n * 0x9E3779B185EBCA87ull + seed, ~((uint64_t)n * 0xC2B2AE3D27D4EB4Full) ^ seed};
    for (int i = 0; i < 8; i += 2) {
        r.lo += fold(a[i] ^ K[32 + i], a[i + 1] ^ K[33 + i]);
        r.hi += fold(a[i] ^ K[40 + i], a[i + 1] ^ K[41 + i]);
    }
    r.lo = avalanche(r.lo);
    r.hi = avalanche(r.hi);
    return r;
}

T512 int wide512_range_find_avx512(const uint64_t *lo, const uint64_t *hi, unsigned n, uint64_t a, uint64_t b) {
    __m512i va = _mm512_set1_epi64((long long)a), vb = _mm512_set1_epi64((long long)b);
    for (unsigned i = 0; i < n; i += 8) {
        __mmask8 m = _mm512_cmple_epu64_mask(_mm512_loadu_si512(lo + i), va) & _mm512_cmpge_epu64_mask(_mm512_loadu_si512(hi + i), vb);
        if (m) return (int)i + __builtin_ctz(m);
    }
    return -1;
}
#endif
