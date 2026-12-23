// al::HitSensorDirector::execute() natively (Odyssey 1.0.0: runtime/hle/hle_symbols.txt; 1.4.1: the same code and
// layout, tools/odyssey_patches.py HLE_141). Every game frame the game tests which hit sensors (the spheres actors touch each
// other with: Mario, enemies, coins, water...) overlap, pair by pair: 8 groups, each against itself or the others in a
// fixed order, and each overlap appends the other sensor to a sensor's list (al::HitSensor::addHitSensor, while its
// list has room). With many sensors in reach - Seaside Kingdom's coast, ~330,000 pairs a frame - the lifted loops took
// 3.4-3.9 ms a frame, a third of the game thread, and the game thread limited the frame rate there. Here the same test
// runs as host code over packed copies of the groups: the same pairs in the same order, the same float arithmetic (no
// fused multiply-add) and the same result for NaN, so every list ends up as the game's. 0.5 ms there; Seaside coast,
// standing, 4K internal: 72 -> 104 FPS (Linux, Ryzen 7 7800X3D + RX 9070 XT, switched back and forth in one session),
// and =2 found no list different from the game's in 21,000 frames of play there.
// ODYSSEY_HITSENSOR=0: the game's own loops (its lifted functions, called as execute calls them); =2: both every frame,
// the lists compared (differences logged) and both timed.
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "../rt.h"

#pragma clang fp contract(off)  // (the game's separate fmul and fadd: a fused multiply-add rounds once, not twice)

typedef struct {
    uint8_t _0[8];
    uint32_t type;       // 0x08: 0 and 5 never get other sensors in their list
    float x, y, z;       // 0x0c: the sphere's centre, world space
    float radius;        // 0x18
    uint16_t max, count; // 0x1c: the list's room, its entries
    uint64_t list;       // 0x20: HitSensor *[max]
    uint8_t _28[0x18];
    uint64_t host;       // 0x40: its actor (sensors of one actor never test each other)
} HitSensor;
_Static_assert(offsetof(HitSensor, type) == 0x08 && offsetof(HitSensor, x) == 0x0c &&
               offsetof(HitSensor, radius) == 0x18 && offsetof(HitSensor, max) == 0x1c &&
               offsetof(HitSensor, count) == 0x1e && offsetof(HitSensor, list) == 0x20 &&
               offsetof(HitSensor, host) == 0x40,
               "al::HitSensor layout (1.0.0)");

typedef struct { int32_t _0, n; uint64_t sensors; } HitGroup;  // al::SensorHitGroup: 0x04 count, 0x08 HitSensor *[]
#define NGROUPS 8  // HitSensorDirector: the groups at 0x08 .. 0x40

// The group pairs in execute()'s order (A, B: for each of A's sensors, each of B's). -1: the group against itself.
static const int8_t ORDER[][2] = {
    {0, -1}, {0, 1}, {0, 7}, {0, 6}, {0, 2}, {0, 5}, {0, 3}, {1, 7}, {1, 6}, {1, 2}, {1, 5}, {1, 4}, {2, 7}, {2, 6},
    {2, 5}, {2, 3}, {3, 7}, {3, 6}, {3, 5}, {3, 4}, {7, 6}, {7, -1}};

// A group packed: what the test reads, one array each, so the inner loop runs over contiguous memory.
typedef struct { int n, cap; float *x, *y, *z, *r; uint64_t *host; uint32_t *type; HitSensor **s; } Packed;
static Packed g_packed[NGROUPS];

static bool pack(Packed *p, const HitGroup *g) {
    int n = g->n > 0 ? g->n : 0;
    if (n > p->cap) {
        int cap = n + n / 2 + 64;
        float *x = realloc(p->x, cap * sizeof *x), *y = realloc(p->y, cap * sizeof *y);
        float *z = realloc(p->z, cap * sizeof *z), *r = realloc(p->r, cap * sizeof *r);
        uint64_t *host = realloc(p->host, cap * sizeof *host);
        uint32_t *type = realloc(p->type, cap * sizeof *type);
        HitSensor **s = realloc(p->s, cap * sizeof *s);
        if (x) p->x = x;
        if (y) p->y = y;
        if (z) p->z = z;
        if (r) p->r = r;
        if (host) p->host = host;
        if (type) p->type = type;
        if (s) p->s = s;
        if (!x || !y || !z || !r || !host || !type || !s) return false;
        p->cap = cap;
    }
    const uint64_t *arr = (const uint64_t *)(uintptr_t)g->sensors;
    for (int i = 0; i < n; i++) {
        HitSensor *s = (HitSensor *)(uintptr_t)arr[i];
        p->s[i] = s, p->x[i] = s->x, p->y[i] = s->y, p->z[i] = s->z, p->r[i] = s->radius;
        p->host[i] = s->host, p->type[i] = s->type;
    }
    p->n = n;
    return true;
}

static inline void add(HitSensor *to, HitSensor *other) {  // al::HitSensor::addHitSensor
    if (to->count < to->max) ((uint64_t *)(uintptr_t)to->list)[to->count++] = (uint64_t)(uintptr_t)other;
}

// The game's test for sensors i of A and j of B, operation for operation (AArch64 fsub/fmul/fadd, single precision,
// each rounded); "b.ge" skips, so a NaN distance counts as an overlap as on the console.
static inline void test(const Packed *A, int i, const Packed *B, int j) {
    if (A->host[i] == B->host[j]) return;
    float dy = A->y[i] - B->y[j], dx = A->x[i] - B->x[j], dz = A->z[i] - B->z[j];
    float yy = dy * dy, xx = dx * dx, rr = A->r[i] + B->r[j];
    float d = xx + yy;
    float zz = dz * dz;
    float r2 = rr * rr;
    d = d + zz;
    if (d >= r2) return;
    if (B->type[j] != 0 && B->type[j] != 5) add(A->s[i], B->s[j]);
    if (A->type[i] != 0 && A->type[i] != 5) add(B->s[j], A->s[i]);
}

static bool native_execute(uint64_t self) {
    const uint64_t *groups = (const uint64_t *)(uintptr_t)(self + 8);
    for (int g = 0; g < NGROUPS; g++)
        if (!pack(&g_packed[g], (const HitGroup *)(uintptr_t)groups[g])) return false;
    for (int g = 0; g < NGROUPS; g++)  // al::SensorHitGroup::clear
        for (int i = 0; i < g_packed[g].n; i++) g_packed[g].s[i]->count = 0;
    for (size_t k = 0; k < sizeof ORDER / sizeof *ORDER; k++) {
        const Packed *A = &g_packed[ORDER[k][0]];
        if (ORDER[k][1] < 0) {
            for (int i = 0; i < A->n; i++)
                for (int j = i + 1; j < A->n; j++) test(A, i, A, j);  // (j == i: one host, skipped by the game too)
        } else {
            const Packed *B = &g_packed[ORDER[k][1]];
            for (int i = 0; i < A->n; i++)
                for (int j = 0; j < B->n; j++) test(A, i, B, j);
        }
    }
    return true;
}

// The game's own execute(), through its lifted functions (ODYSSEY_HITSENSOR=0, and the reference for =2)
static void game_execute(Cpu *c, uint64_t self) {
    static uint64_t f_clear, f_same, f_pair;
    if (!f_clear) {
        f_clear = guest_sym("_ZNK2al14SensorHitGroup5clearEv");
        f_same = guest_sym("_ZNK2al17HitSensorDirector26executeHitCheckInSameGroupEPNS_14SensorHitGroupE");
        f_pair = guest_sym("_ZNK2al17HitSensorDirector20executeHitCheckGroupEPNS_14SensorHitGroupES2_");
    }
    const uint64_t *groups = (const uint64_t *)(uintptr_t)(self + 8);
    for (int g = 0; g < NGROUPS; g++) c->x[0] = groups[g], guest_call(c, f_clear);
    for (size_t k = 0; k < sizeof ORDER / sizeof *ORDER; k++) {
        c->x[0] = self, c->x[1] = groups[ORDER[k][0]];
        if (ORDER[k][1] < 0) {
            guest_call(c, f_same);
        } else {
            c->x[2] = groups[ORDER[k][1]];
            guest_call(c, f_pair);
        }
    }
}

// =2: the game's lists, kept to compare the native ones with
typedef struct { HitSensor *s; uint16_t count; uint32_t at; } Kept;
static Kept *g_kept;
static uint64_t *g_kept_list;
static size_t g_kept_cap, g_kept_list_cap;

static void verify(Cpu *c, uint64_t self) {
    static uint64_t frames, bad_frames, ns_game, ns_native, pairs;
    uint64_t t0 = plat_now_ns();
    game_execute(c, self);
    uint64_t t1 = plat_now_ns();
    const uint64_t *groups = (const uint64_t *)(uintptr_t)(self + 8);
    size_t n = 0, entries = 0;
    for (int g = 0; g < NGROUPS; g++) {
        const HitGroup *hg = (const HitGroup *)(uintptr_t)groups[g];
        for (int i = 0; i < hg->n; i++) {
            HitSensor *s = (HitSensor *)(uintptr_t)((const uint64_t *)(uintptr_t)hg->sensors)[i];
            if (n == g_kept_cap) {
                size_t cap = g_kept_cap * 2 + 256;
                Kept *k = realloc(g_kept, cap * sizeof *k);
                if (!k) return;
                g_kept = k, g_kept_cap = cap;
            }
            if (entries + s->count > g_kept_list_cap) {
                size_t cap = (entries + s->count) * 2 + 1024;
                uint64_t *l = realloc(g_kept_list, cap * sizeof *l);
                if (!l) return;
                g_kept_list = l, g_kept_list_cap = cap;
            }
            g_kept[n++] = (Kept){s, s->count, (uint32_t)entries};
            memcpy(g_kept_list + entries, (const void *)(uintptr_t)s->list, s->count * sizeof(uint64_t));
            entries += s->count;
        }
    }
    uint64_t t2 = plat_now_ns();
    bool ok = native_execute(self);
    ns_game += t1 - t0, ns_native += plat_now_ns() - t2;
    for (size_t k = 0; k < sizeof ORDER / sizeof *ORDER; k++) {
        int a = g_packed[ORDER[k][0]].n, b = ORDER[k][1] < 0 ? (a - 1) / 2 : g_packed[ORDER[k][1]].n;
        pairs += (uint64_t)a * (uint64_t)b;
    }
    if (!ok) {
        LOG("[hitsensor] out of memory: the game's lists kept\n");
        game_execute(c, self);
        return;
    }
    size_t differ = 0;
    for (size_t i = 0; i < n; i++) {
        const HitSensor *s = g_kept[i].s;
        if (s->count != g_kept[i].count ||
            memcmp((const void *)(uintptr_t)s->list, g_kept_list + g_kept[i].at, s->count * sizeof(uint64_t)))
            differ++;
    }
    frames++;
    if (differ && bad_frames++ < 20)
        LOG("[hitsensor] check: frame %llu, %zu of %zu sensors' lists differ from the game's\n",
            (unsigned long long)frames, differ, n);
    if (frames % 600 == 0) {
        LOG("[hitsensor] check: %llu frames, %llu with a difference (%zu sensors, %zu list entries now); per frame: "
            "%.0f pairs, the game's %.3f ms, native %.3f ms\n", (unsigned long long)frames,
            (unsigned long long)bad_frames, n, entries, pairs / 600.0, ns_game / 600.0 / 1e6, ns_native / 600.0 / 1e6);
        ns_game = ns_native = pairs = 0;
    }
}

void hle__ZN2al17HitSensorDirector7executeEv(Cpu *c) {
    static int mode = -1;
    if (mode < 0) {
        const char *e = getenv("ODYSSEY_HITSENSOR");
        mode = e && *e == '0' ? 0 : e && *e == '2' ? 2 : 1;
        LOG("[hitsensor] hit sensor test: %s\n",
            mode == 0 ? "the game's" : mode == 2 ? "native, checked against the game's" : "native");
    }
    // ODYSSEY_HITSENSOR_FILE=<path> (measurements): its first character, 0 or 1, read every 60 calls, switches the mode
    // while the game runs - the same spot measured both ways without a restart
    static const char *file;
    static bool file_read;
    static unsigned calls;
    if (!file_read) file = getenv("ODYSSEY_HITSENSOR_FILE"), file_read = true;
    if (file && *file && calls++ % 60 == 0) {
        FILE *f = fopen(file, "rb");
        int ch = f ? fgetc(f) : EOF;
        if (f) fclose(f);
        if ((ch == '0' || ch == '1') && ch - '0' != mode) {
            mode = ch - '0';
            LOG("[hitsensor] switched: %s\n", mode ? "native" : "the game's");
        }
    }
    uint64_t self = c->x[0];
    if (mode == 2) verify(c, self);
    else if (mode == 0 || !native_execute(self)) game_execute(c, self);
}
