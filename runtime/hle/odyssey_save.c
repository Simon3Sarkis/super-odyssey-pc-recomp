// The autosave's stutter: the game's save writer keeps every text of the save once, in a sorted linked list, and looks
// each one up from the list's start with strcmp - once when it is added and again when its number is written. A save far
// into the game has thousands of them, so the autosave (after an arrival, at a Power Moon, a checkpoint ...) held the
// game's main thread for ~30 ms on a Steam Deck: one frame of 32-48 ms each time (2026-12-22).
//
// al::ByamlWriterStringTable::tryAdd / calcIndex, natively: a table of the list's nodes in their order beside it, so a
// text is found by halving. The game's own list stays exactly as the game builds it (its other functions read it), its
// nodes and copies come from the game's allocator, and the file is the same byte for byte.
// Called from the game code by wrappers (tools/odyssey_patches.py ORIGINAL_WRAPPERS_BY_BUILD) with the game's own
// function. ODYSSEY_SAVE_TABLE=0: the game's own; =2: both, compared (differences logged).
#include <pthread.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "../hle.h"
#include "../rt.h"

typedef struct { uint64_t prev, next, text, list; } Node;                 // sead::TListNode<char *>, 0x20 bytes
typedef struct { uint64_t vtable; uint64_t last, first; uint32_t count; } Table;  // (the list's head is &last: {prev, next})
#define NODE(a) ((Node *)(uintptr_t)(a))
#define TEXT(a) ((const char *)(uintptr_t)NODE(a)->text)

// The lists seen last (a writer has two: names and texts), each with its nodes in order. One set for all threads, under
// a lock: every list starts empty and gets every text through here, so an index can't be an older list's at its address.
typedef struct { uint64_t table; uint32_t n, cap; uint64_t *node, used; } Index;
static Index g_index[4];
static uint64_t g_uses;
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
RT_ON_RESET(save_reset) {  // (a restart in place can stop a thread in guest_call below: the lock it held is made anew)
    pthread_mutex_init(&g_lock, NULL);
    for (int i = 0; i < 4; i++) g_index[i].table = 0, g_index[i].n = 0;
}

static int mode(void) {
    static int m = -1;
    if (m < 0) { const char *e = getenv("ODYSSEY_SAVE_TABLE"); m = e && *e ? atoi(e) : 1; }
    return m;
}

static bool room(Index *x, uint32_t n) {
    if (n <= x->cap) return true;
    uint32_t cap = n + n / 2 + 256;
    uint64_t *p = realloc(x->node, cap * sizeof *p);
    if (!p) return false;
    x->node = p, x->cap = cap;
    return true;
}

// The index of table t, read again from the list when it isn't this list's (another writer at the same address starts
// empty, and every text it gets comes through here). NULL: the game's own function then.
static Index *index_of(uint64_t t) {
    const Table *tb = (const Table *)(uintptr_t)t;
    uint64_t head = t + offsetof(Table, last);
    Index *x = NULL, *old = g_index;
    for (int i = 0; i < 4; i++) {
        if (g_index[i].table == t) x = &g_index[i];
        if (g_index[i].used < old->used) old = &g_index[i];
    }
    if (!x) x = old, x->table = t, x->n = ~0u;
    x->used = ++g_uses;
    if (x->n == tb->count && (!x->n || (x->node[0] == tb->first && x->node[x->n - 1] == tb->last))) return x;
    x->n = 0;
    if (!room(x, tb->count)) { x->table = 0; return NULL; }
    for (uint64_t a = tb->first; a != head; a = NODE(a)->next) {
        if (x->n >= tb->count) { x->table = 0; return NULL; }  // (more nodes than it says: not a list to rely on)
        x->node[x->n++] = a;
    }
    if (x->n != tb->count) { x->table = 0; return NULL; }
    return x;
}

// The place of s: found, or the first node after it
static uint32_t find(const Index *x, const char *s, bool *found) {
    uint32_t lo = 0, hi = x->n;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        int d = strcmp(s, TEXT(x->node[mid]));
        if (!d) { *found = true; return mid; }
        if (d < 0) hi = mid;
        else lo = mid + 1;
    }
    *found = false;
    return lo;
}

static uint64_t guest_new(Cpu *c, bool array, uint64_t size) {
    bool v141 = loader_main_is_v141();
    c->x[0] = size;
    guest_call(c, array ? (v141 ? 0x700093e870 : 0x700072cc38) : (v141 ? 0x700093e810 : 0x700072cbd8));
    return c->x[0];
}

// const char *tryAdd(const char *s): the list's own copy of s, added in order when it isn't there yet
static void try_add(Cpu *c, GuestFn original_function) {
    uint64_t t = c->x[0], head = t + offsetof(Table, last);
    const char *s = (const char *)(uintptr_t)c->x[1];
    Index *x = mode() ? index_of(t) : NULL;
    if (!x) { original_function(c); return; }
    bool found;
    uint32_t at = find(x, s, &found);
    if (mode() == 2) {
        uint64_t want = found ? NODE(x->node[at])->text : 0;
        uint32_t n = x->n;
        Table *tb = (Table *)(uintptr_t)t;
        x->table = 0;  // (read again next time)
        original_function(c);
        static int nlog;
        bool same = found ? c->x[0] == want && tb->count == n : tb->count == n + 1;
        Index *y = same ? index_of(t) : NULL;
        if ((!y || (!found && NODE(y->node[at])->text != c->x[0])) && nlog++ < 20) LOG("[save] check: '%s' added elsewhere by the game\n", s);
        return;
    }
    if (found) { c->x[0] = NODE(x->node[at])->text; return; }
    size_t len = strlen(s) + 1;
    uint64_t text = guest_new(c, true, len), a = text ? guest_new(c, false, sizeof(Node)) : 0;
    if (!a) FATAL("[save] the game has no memory left for the save\n");
    memcpy((void *)(uintptr_t)text, s, len);
    Node *node = NODE(a);
    uint64_t after = at < x->n ? x->node[at] : head;  // (in front of this one: sead::ListNode::insertFront_)
    *node = (Node){NODE(after)->prev, after, text, head};
    NODE(node->prev)->next = a;
    NODE(after)->prev = a;
    ((Table *)(uintptr_t)t)->count++;
    if (room(x, x->n + 1)) {
        memmove(x->node + at + 1, x->node + at, (x->n - at) * sizeof *x->node);
        x->node[at] = a, x->n++;
    } else x->table = 0;
    c->x[0] = text;
}

// int calcIndex(const char *s): its place in the list, -1 when it isn't there
static void calc_index(Cpu *c, GuestFn original_function) {
    Index *x = mode() ? index_of(c->x[0]) : NULL;
    if (!x) { original_function(c); return; }
    const char *s = (const char *)(uintptr_t)c->x[1];
    bool found;
    uint32_t at = find(x, s, &found);
    int32_t r = found ? (int32_t)at : -1;
    if (mode() == 2) {
        static int nlog;
        original_function(c);
        if ((int32_t)c->x[0] != r && nlog++ < 20) LOG("[save] check: '%s' is number %d for the game, %d here\n", s, (int32_t)c->x[0], r);
        return;
    }
    c->x[0] = (uint32_t)r;
}

void odyssey_save_try_add(Cpu *c, GuestFn original_function) {
    pthread_mutex_lock(&g_lock);
    try_add(c, original_function);
    pthread_mutex_unlock(&g_lock);
}

void odyssey_save_calc_index(Cpu *c, GuestFn original_function) {
    pthread_mutex_lock(&g_lock);
    calc_index(c, original_function);
    pthread_mutex_unlock(&g_lock);
}
