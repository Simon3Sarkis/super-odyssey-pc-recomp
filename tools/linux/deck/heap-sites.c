// Says which places in the program hold the PC side's memory (malloc), and which of them hold more and more. A test tool
// for Linux, never part of the game:
//   cc -O2 -shared -fPIC -o heap-sites.so heap-sites.c -lpthread
//   LD_PRELOAD=heap-sites.so <game>     (deck-bench.sh: GAME_ENV=LD_PRELOAD=...)
// Every HEAPSITES_EVERY seconds (60) a list goes to HEAPSITES_OUT (/tmp/heap-sites) + ".<seconds>": per place the bytes and
// blocks in use, and the calls that led there (file+offset; heap-sites.py names them and compares two lists).
#define _GNU_SOURCE
#include <dlfcn.h>
#include <execinfo.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>

extern void *__libc_malloc(size_t), *__libc_calloc(size_t, size_t), *__libc_realloc(void *, size_t), *__libc_memalign(size_t, size_t);
extern void __libc_free(void *);

#define DEPTH 9
#define NSITE (1u << 17)
#define NPTR (1u << 24)  // (blocks in use at once: well below half of it)
typedef struct { void *pc[DEPTH]; uint64_t bytes, count; } Site;
typedef struct { void *p; uint32_t kb16, site; } Live;  // (kb16: the size in 16 byte steps)
static Site *sites;
static Live *live;
static pthread_mutex_t mx = PTHREAD_MUTEX_INITIALIZER;
static _Atomic int on;
static __thread int busy __attribute__((tls_model("initial-exec")));
static uint64_t dropped;

static uint32_t hp(void *p) { return (uint32_t)(((uintptr_t)p >> 4) * 0x9E3779B97F4A7C15ull >> 40); }
static void add(void *p, size_t n) {
    if (!p || busy || !atomic_load_explicit(&on, memory_order_acquire)) return;
    busy = 1;
    void *bt[DEPTH + 2] = {0};
    backtrace(bt, DEPTH + 2);
    void **pc = bt + 2;  // (this function and the malloc below)
    uint64_t h = 14695981039346656037ull;
    for (int i = 0; i < DEPTH; i++) h = (h ^ (uintptr_t)pc[i]) * 1099511628211ull;
    uint32_t s = (uint32_t)(h >> 40) & (NSITE - 1), i = hp(p);
    pthread_mutex_lock(&mx);
    for (uint32_t t = 0; t < NSITE; t++, s = (s + 1) & (NSITE - 1)) {
        if (!sites[s].pc[0]) memcpy(sites[s].pc, pc, sizeof sites[s].pc);
        if (!memcmp(sites[s].pc, pc, sizeof sites[s].pc)) break;
    }
    uint32_t k = (uint32_t)((n + 15) >> 4);
    int t = 0;
    for (; t < 4096 && live[i].p; t++) i = (i + 1) & (NPTR - 1);
    if (t < 4096) live[i] = (Live){p, k, s}, sites[s].bytes += (uint64_t)k << 4, sites[s].count++;
    else dropped++;
    pthread_mutex_unlock(&mx);
    busy = 0;
}
static void del(void *p) {
    if (!p || !atomic_load_explicit(&on, memory_order_acquire)) return;
    pthread_mutex_lock(&mx);
    uint32_t i = hp(p);
    while (live[i].p && live[i].p != p) i = (i + 1) & (NPTR - 1);
    if (live[i].p) {
        Site *s = &sites[live[i].site];
        s->bytes -= (uint64_t)live[i].kb16 << 4, s->count--;
        for (uint32_t j = i;;) {  // (the ones behind it move up: no gaps in a chain)
            live[i].p = NULL;
            for (;;) {
                j = (j + 1) & (NPTR - 1);
                if (!live[j].p) goto done;
                uint32_t home = hp(live[j].p);
                if (i <= j ? (home <= i || home > j) : (home <= i && home > j)) break;
            }
            live[i] = live[j];
            i = j;
        }
    }
done:
    pthread_mutex_unlock(&mx);
}

void *malloc(size_t n) { void *p = __libc_malloc(n); add(p, n); return p; }
void *calloc(size_t a, size_t b) { void *p = __libc_calloc(a, b); add(p, a * b); return p; }
void *memalign(size_t a, size_t n) { void *p = __libc_memalign(a, n); add(p, n); return p; }
void *aligned_alloc(size_t a, size_t n) { void *p = __libc_memalign(a, n); add(p, n); return p; }
int posix_memalign(void **o, size_t a, size_t n) {
    void *p = __libc_memalign(a, n);
    if (!p) return ENOMEM;
    add(p, n);
    *o = p;
    return 0;
}
void *realloc(void *o, size_t n) { del(o); void *p = __libc_realloc(o, n); add(p, n); return p; }
void free(void *p) { del(p); __libc_free(p); }

static void *lists(void *arg) {
    (void)arg;
    busy = 1;  // (its own memory isn't counted)
    const char *e = getenv("HEAPSITES_EVERY"), *out = getenv("HEAPSITES_OUT");
    int every = e && atoi(e) > 0 ? atoi(e) : 60;
    Site *copy = __libc_malloc(NSITE * sizeof *copy);
    for (int at = every; copy; at += every) {
        sleep((unsigned)every);
        pthread_mutex_lock(&mx);
        memcpy(copy, sites, NSITE * sizeof *copy);
        uint64_t lost = dropped;
        pthread_mutex_unlock(&mx);
        char name[512];
        snprintf(name, sizeof name, "%s.%05d", out && *out ? out : "/tmp/heap-sites", at);
        FILE *f = fopen(name, "w");
        if (!f) continue;
        fprintf(f, "# %d s, %llu blocks not counted\n", at, (unsigned long long)lost);
        for (uint32_t i = 0; i < NSITE; i++) {
            if (copy[i].bytes < 65536) continue;
            fprintf(f, "%llu %llu", (unsigned long long)copy[i].bytes, (unsigned long long)copy[i].count);
            for (int k = 0; k < DEPTH && copy[i].pc[k]; k++) {
                Dl_info d;
                if (dladdr(copy[i].pc[k], &d) && d.dli_fname)
                    fprintf(f, " %s+%lx", d.dli_fname, (unsigned long)((uintptr_t)copy[i].pc[k] - (uintptr_t)d.dli_fbase));
                else fprintf(f, " ?+%lx", (unsigned long)(uintptr_t)copy[i].pc[k]);
            }
            fputc('\n', f);
        }
        fclose(f);
    }
    return NULL;
}
__attribute__((constructor)) static void start(void) {
    char me[256] = "";
    if (readlink("/proc/self/exe", me, sizeof me - 1) < 0 || !strstr(me, "SuperOdyssey")) return;  // (not the shells around it)
    busy = 1;
    void *warm[4];
    backtrace(warm, 4);  // (loads its helper library, which itself asks for memory)
    sites = __libc_calloc(NSITE, sizeof *sites);
    live = __libc_calloc(NPTR, sizeof *live);
    pthread_t t;
    if (sites && live && !pthread_create(&t, NULL, lists, NULL)) atomic_store_explicit(&on, 1, memory_order_release);
    busy = 0;
}
