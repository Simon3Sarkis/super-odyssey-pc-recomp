// runtime/hle/smoo_heap.c: the packets SMOO-Plus makes while it isn't connected are freed, and nothing else is (#288).
// A stand-in for the mod's module (classes with their type information), its heap and the socket service; no game files.
//   make test-smoo-heap
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../runtime/hle/smoo_heap.c"

static uint64_t now_ns = 5000000000ull, connects;
static bool offline = true;
static GuestFn o_alloc, o_free;
static int live, fails;

uint64_t plat_now_ns(void) { return now_ns; }
bool bsd_offline(uint64_t *n) { *n = connects; return offline; }
static bool v141;
bool loader_main_is_v141(void) { return v141; }
void rt_log(const char *f, ...) { (void)f; }

static uint64_t mod[512] __attribute__((aligned(64)));
static Module module = {.name = "subsdk4"};
Module *loader_module(const char *name) { return strcmp(name, "subsdk4") ? NULL : &module; }

static void real_alloc(Cpu *c) { live++; c->x[0] = (uint64_t)(uintptr_t)calloc(1, c->x[1]); }
static void real_free(Cpu *c) { live--; c->x[0] = 0; }  // (kept readable)
GuestFn dispatch_lookup(uint64_t a) { return a == TRY_ALLOC ? real_alloc : a == HEAP_FREE ? real_free : NULL; }
void hle_override(uint64_t a, HostFn f, const char *n) { (void)n; if (a == TRY_ALLOC) o_alloc = f; else o_free = f; }

static uint64_t class_make(int slot, const char *name) {  // -> the vtable's address
    uint64_t *p = &mod[64 + slot * 16];
    strcpy((char *)&p[8], name);
    p[1] = (uint64_t)(uintptr_t)&p[8];       // type_info: [vtable of type_info, name]
    p[2] = (uint64_t)(uintptr_t)&p[0];       // vtable[-1]
    return (uint64_t)(uintptr_t)&p[3];
}

static uint64_t heap_mod[16], heap_game[16];
static uint64_t make(uint64_t *heap, uint64_t vtable) {
    Cpu *c = calloc(1, sizeof *c);
    c->x[0] = (uint64_t)(uintptr_t)heap, c->x[1] = 0x58, c->x[2] = 8, c->x[30] = 0x1234;
    o_alloc(c);
    uint64_t p = c->x[0];
    if (c->x[30] != 0x1234) { puts("FAIL: the return address"); fails++; }
    ST64(p, vtable);
    free(c);
    return p;
}
static void drop(uint64_t *heap, uint64_t p) {
    Cpu *c = calloc(1, sizeof *c);
    c->x[0] = (uint64_t)(uintptr_t)heap, c->x[1] = p;
    o_free(c);
    free(c);
}
static void check(const char *what, int got, int want) {
    printf("%s  %s: %d\n", got == want ? "ok  " : "FAIL", what, got);
    if (got != want) { printf("      (expected %d)\n", want); fails++; }
}

static uint64_t v_player;
static void *other_thread(void *a) { (void)a; make(heap_mod, v_player); return NULL; }

int main(int argc, char **argv) {
    v141 = argc > 1 && !strcmp(argv[1], "1.4.1");
    module.base = (uint64_t)(uintptr_t)mod, module.size = sizeof mod;
    heap_mod[5] = (uint64_t)(uintptr_t)"SMOOPlusHeap", heap_game[5] = (uint64_t)(uintptr_t)"SceneHeap";
    v_player = class_make(0, "9PlayerInf");
    uint64_t v_tag = class_make(4, "6TagInf");
    uint64_t v_cap = class_make(1, "10HackCapInf"), v_connect = class_make(2, "13PlayerConnect"), v_other = class_make(3, "10PuppetInfo");
    smoo_heap_boot();
    if (!o_alloc || !o_free) { puts("FAIL: no overrides"); return 1; }

    // Not connected: ten minutes at 60 steps a second, a packet each, none freed by the mod
    for (int i = 0; i < 36000; i++) { make(heap_mod, i % 4 == 0 ? v_cap : i % 4 == 1 ? v_tag : v_player); now_ns += 16666667; }
    check("not connected, 10 minutes of packets: still allocated (about a second's)", live <= 64 && live >= 55, 1);

    // Other things the mod allocates meanwhile stay, whatever their age
    int packets = live;
    uint64_t keep = make(heap_mod, v_other);
    make(heap_mod, v_connect), make(heap_mod, 0), make(heap_mod, 0x7000000000ull), make(heap_mod, (uint64_t)(uintptr_t)mod);
    now_ns += 2000000000ull;
    uint64_t first = make(heap_mod, v_player);
    check("other blocks stay", live, 5 + 1);
    (void)packets;

    // A packet the mod frees itself isn't freed twice, nor its successor at the same address taken for it
    drop(heap_mod, first);
    now_ns += 2000000000ull;
    make(heap_mod, v_other);
    check("one the mod freed isn't freed again", live, 5 + 1);
    drop(heap_mod, keep);

    // Made just before a connection: the queue may have it
    int before = live;
    make(heap_mod, v_player);
    connects++, offline = false;
    now_ns += 2000000000ull;
    for (int i = 0; i < 100; i++) { make(heap_mod, v_player); now_ns += 16666667; }
    check("connected: none are touched", live, before + 101);
    offline = true;
    now_ns += 5000000000ull;
    make(heap_mod, v_player);
    check("disconnected again: those from before and during the connection aren't either", live, before + 102);
    now_ns += 2000000000ull;
    make(heap_mod, v_other);
    check("the ones made since are", live, before + 102);

    // Another thread's packet isn't this thread's to free
    before = live;
    pthread_t t;
    pthread_create(&t, NULL, other_thread, NULL), pthread_join(t, NULL);
    now_ns += 2000000000ull;
    make(heap_mod, v_other);
    check("another thread's packet stays", live, before + 2);

    // The game's own heaps
    before = live;
    for (int i = 0; i < 100; i++) make(heap_game, v_player);
    now_ns += 2000000000ull;
    make(heap_game, v_player), make(heap_mod, v_other);
    check("the game's heaps are left alone", live, before + 102);
    puts(fails ? "smoo heap test: FAILED" : "smoo heap test: PASS");
    return fails != 0;
}
