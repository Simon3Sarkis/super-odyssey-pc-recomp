// Finds damage to the PC side's own heap (malloc) while the game runs: writes past the end of a block and writes to a
// block that was already freed. The C library notices such damage much later and somewhere else (#304), without saying
// whose block it was; this says who allocated and who freed it. A test tool for Linux, never part of the game:
//   cc -O2 -shared -fPIC -o heap-watch.so heap-watch.c -lpthread
//   LD_PRELOAD=heap-watch.so <game>     (deck-bench.sh: GAME_ENV=LD_PRELOAD=...)
// Freed blocks up to 4 KB are filled with 0xDB and kept for a while (HEAPWATCH_MB, 256) before malloc gets them back; a
// thread looks through them every second and once more as each leaves. Each block carries its size and its caller behind
// its last byte. Findings: "[heapwatch] ..." on stderr, each place once. The addresses: addr2line -e <file> <offset>.
#define _GNU_SOURCE
#include <dlfcn.h>
#include <malloc.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <errno.h>

extern void *__libc_malloc(size_t), *__libc_calloc(size_t, size_t), *__libc_memalign(size_t, size_t);
extern void __libc_free(void *);
static size_t (*real_usable)(void *);  // (malloc_usable_size is replaced below: callers may use what it says)

#define MAGIC 0x6865617077617463ull
#define DEAD 0xDB
#define KEEP_MAX 4096
typedef struct { uint64_t key, from; } Tail;  // the block's last 16 bytes: MAGIC ^ size ^ address, who allocated it
typedef struct { unsigned char *p; uint32_t len, size; void *from, *freed; uint64_t at; } Kept;
#define RING (1u << 20)
static Kept *ring;
static uint64_t head, tail, bytes, limit;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static _Atomic uint64_t n_malloc, n_kept, n_found;

static uint64_t now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000 + (uint64_t)t.tv_nsec / 1000000; }
static size_t usable(void *p) {
    if (!real_usable) real_usable = (size_t (*)(void *))dlsym(RTLD_NEXT, "malloc_usable_size");
    return real_usable(p);
}
static const char *where(void *pc, char *b, size_t n) {
    Dl_info d;
    if (!dladdr(pc, &d) || !d.dli_fname) { snprintf(b, n, "%p", pc); return b; }
    const char *s = strrchr(d.dli_fname, '/');
    snprintf(b, n, "%s+%#lx%s%s", s ? s + 1 : d.dli_fname, (unsigned long)((char *)pc - (char *)d.dli_fbase),
             d.dli_sname ? " " : "", d.dli_sname ? d.dli_sname : "");
    return b;
}
static void say(const char *what, void *p, size_t size, size_t off, const unsigned char *bytes16, void *from, void *freed, uint64_t ago) {
    static struct { void *a, *f; size_t o; } seen[256];
    static _Atomic int nseen;
    int n = atomic_load(&nseen);
    for (int i = 0; i < n && i < 256; i++) if (seen[i].a == from && seen[i].f == freed && seen[i].o == off) return;
    if (n < 256) { seen[n].a = from, seen[n].f = freed, seen[n].o = off; atomic_store(&nseen, n + 1); }
    char a[300], f[300], line[1000];
    int l = snprintf(line, sizeof line, "[heapwatch] %s: block %p of %zu bytes, at +%zu:", what, p, size, off);
    for (int i = 0; i < 16; i++) l += snprintf(line + l, sizeof line - (size_t)l, " %02x", bytes16[i]);
    l += snprintf(line + l, sizeof line - (size_t)l, "\n[heapwatch]   allocated by %s\n[heapwatch]   %s %s, %llu ms before\n",
                  where(from, a, sizeof a), freed ? "freed by" : "found by", freed ? where(freed, f, sizeof f) : "its free", (unsigned long long)ago);
    if (write(2, line, (size_t)l) < 0) return;
    atomic_fetch_add(&n_found, 1);
}

static void *stamp(void *p, size_t n, void *from) {
    if (!p) return NULL;
    size_t u = usable(p);
    Tail t = {MAGIC ^ n ^ (uintptr_t)p, (uintptr_t)from};
    memset((char *)p + n, 0xAC, u - sizeof t - n);
    memcpy((char *)p + u - sizeof t, &t, sizeof t);
    atomic_fetch_add_explicit(&n_malloc, 1, memory_order_relaxed);
    return p;
}
static bool stamped(void *p, size_t u, size_t *n, void **from) {
    Tail t;
    if (u < sizeof t) return false;
    memcpy(&t, (char *)p + u - sizeof t, sizeof t);
    *n = (size_t)(t.key ^ MAGIC ^ (uintptr_t)p), *from = (void *)(uintptr_t)t.from;
    return *n <= u - sizeof t;
}
static void look(Kept *k) {
    for (uint32_t i = 0; i < k->len; i++)
        if (k->p[i] != DEAD) {
            unsigned char b[16];
            uint32_t s = i & ~7u;
            for (uint32_t j = 0; j < 16; j++) b[j] = s + j < k->len ? k->p[s + j] : 0;
            say("written after it was freed", k->p, k->size, i, b, k->from, k->freed, now_ms() - k->at);
            memset(k->p, DEAD, k->len);
            return;
        }
}
static void *watch(void *a) {
    (void)a;
    for (int round = 0;; round++) {
        sleep(1);
        for (uint64_t i = tail;; i++) {
            pthread_mutex_lock(&lock);
            if (i < tail) i = tail;
            for (int k = 0; k < 256 && i < head; k++, i++) look(&ring[i % RING]);
            bool end = i >= head;
            pthread_mutex_unlock(&lock);
            if (end) break;
            i--;
        }
        if (round % 30 == 0) {
            char l[200];
            int n = snprintf(l, sizeof l, "[heapwatch] %llu blocks given, %llu freed ones watched so far, %llu held now, %llu findings\n",
                             (unsigned long long)n_malloc, (unsigned long long)n_kept, (unsigned long long)(head - tail), (unsigned long long)n_found);
            if (write(2, l, (size_t)n) < 0) return NULL;
        }
    }
}
__attribute__((constructor)) static void start(void) {
    const char *e = getenv("HEAPWATCH_MB"), *l = getenv("LD_PRELOAD");
    extern char *program_invocation_short_name;
    if (!l || strncmp(program_invocation_short_name, "SuperOdyssey", 12)) return;  // (the scripts around the game: untouched)
    limit = (e ? strtoull(e, NULL, 10) : 256) << 20;
    Kept *r = __libc_calloc(RING, sizeof *r);
    pthread_t t;
    if (r && pthread_create(&t, NULL, watch, NULL) == 0) { pthread_detach(t); __atomic_store_n(&ring, r, __ATOMIC_RELEASE); }
}

static void give_back(void *p, void *freed) {
    size_t u = usable(p), n;
    void *from;
    if (!stamped(p, u, &n, &from)) {  // (a block from before, or its tail overwritten: told apart by the size it claims)
        static _Atomic int said;
        char b[300], s[400];
        if (atomic_fetch_add(&said, 1) < 20) {
            int l = snprintf(s, sizeof s, "[heapwatch] no tail on a freed block %p (%zu usable), freed by %s\n", p, u, where(freed, b, sizeof b));
            if (write(2, s, (size_t)l) < 0) return;
        }
        __libc_free(p);
        return;
    }
    unsigned char *c = p;
    for (size_t i = n; i < u - sizeof(Tail); i++)
        if (c[i] != 0xAC) {
            unsigned char b[16] = {0};
            for (size_t j = 0; j < 16 && i + j < u; j++) b[j] = c[i + j];
            say("written past its end", p, n, i, b, from, NULL, 0);
            break;
        }
    Kept *r = __atomic_load_n(&ring, __ATOMIC_ACQUIRE);
    if (!r || u > KEEP_MAX) { memset(c + u - sizeof(Tail), 0, sizeof(Tail)); __libc_free(p); return; }
    memset(p, DEAD, u);
    void *out[64];
    int nout = 0;
    pthread_mutex_lock(&lock);
    r[head++ % RING] = (Kept){p, (uint32_t)u, (uint32_t)n, from, freed, now_ms()};
    bytes += u + 16;
    while ((bytes > limit || head - tail > RING - 2) && nout < 64) {
        Kept *k = &r[tail++ % RING];
        look(k);
        bytes -= k->len + 16;
        out[nout++] = k->p;
    }
    pthread_mutex_unlock(&lock);
    atomic_fetch_add_explicit(&n_kept, 1, memory_order_relaxed);
    for (int i = 0; i < nout; i++) __libc_free(out[i]);
}

#define FROM __builtin_return_address(0)
void *malloc(size_t n) { return n > (1ull << 46) ? NULL : stamp(__libc_malloc(n + sizeof(Tail)), n, FROM); }
void free(void *p) { int e = errno; if (p) give_back(p, FROM); errno = e; }
void *calloc(size_t a, size_t b) {
    size_t n;
    if (__builtin_mul_overflow(a, b, &n) || n > (1ull << 46)) { errno = ENOMEM; return NULL; }
    return stamp(__libc_calloc(1, n + sizeof(Tail)), n, FROM);
}
static void *aligned(size_t al, size_t n, void *from) { return stamp(__libc_memalign(al, n + sizeof(Tail)), n, from); }
void *memalign(size_t al, size_t n) { return aligned(al, n, FROM); }
void *aligned_alloc(size_t al, size_t n) { return aligned(al, n, FROM); }
void *valloc(size_t n) { return aligned(4096, n, FROM); }
int posix_memalign(void **out, size_t al, size_t n) { void *p = aligned(al, n, FROM); if (!p) return ENOMEM; *out = p; return 0; }
size_t malloc_usable_size(void *p) {
    size_t n; void *f;
    if (!p) return 0;
    size_t u = usable(p);
    return stamped(p, u, &n, &f) ? n : u;
}
void *realloc(void *p, size_t n) {
    if (!p) return n > (1ull << 46) ? NULL : stamp(__libc_malloc(n + sizeof(Tail)), n, FROM);
    if (!n) { give_back(p, FROM); return NULL; }
    void *q = stamp(__libc_malloc(n + sizeof(Tail)), n, FROM);
    if (!q) return NULL;
    size_t old = malloc_usable_size(p);
    memcpy(q, p, old < n ? old : n);
    give_back(p, FROM);
    return q;
}
void *reallocarray(void *p, size_t a, size_t b) {
    size_t n;
    if (__builtin_mul_overflow(a, b, &n)) { errno = ENOMEM; return NULL; }
    return realloc(p, n);
}
