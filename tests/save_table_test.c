// runtime/hle/odyssey_save.c against the game's own way (al::ByamlWriterStringTable, written out here from its
// behaviour): the same list, node by node, the same answers. No game files needed.
#include <assert.h>
#include <stdio.h>

#include "../runtime/hle/odyssey_save.c"

static bool v141;
bool loader_main_is_v141(void) { return v141; }
_Noreturn void rt_fatal_trace(void) { abort(); }

static unsigned calls_new, calls_original;
void guest_call(Cpu *c, uint64_t addr) {
    assert(addr == (v141 ? 0x700093e870 : 0x700072cc38) || addr == (v141 ? 0x700093e810 : 0x700072cbd8));
    calls_new++;
    c->x[0] = (uintptr_t)malloc(c->x[0]);
}

// The game's: a walk over the list from its start
static void game_try_add(Cpu *c) {
    calls_original++;
    Table *t = (Table *)(uintptr_t)c->x[0];
    const char *s = (const char *)(uintptr_t)c->x[1];
    uint64_t head = c->x[0] + offsetof(Table, last), a = t->first;
    for (; a != head; a = NODE(a)->next) {
        int d = strcmp(s, TEXT(a));
        if (!d) { c->x[0] = NODE(a)->text; return; }
        if (d < 0) break;
    }
    Node *n = malloc(sizeof *n);
    *n = (Node){NODE(a)->prev, a, (uintptr_t)strdup(s), head};
    NODE(n->prev)->next = (uintptr_t)n;
    NODE(a)->prev = (uintptr_t)n;
    t->count++;
    c->x[0] = n->text;
}
static void game_calc_index(Cpu *c) {
    calls_original++;
    const Table *t = (const Table *)(uintptr_t)c->x[0];
    uint64_t head = c->x[0] + offsetof(Table, last);
    int i = 0;
    for (uint64_t a = t->first; a != head; a = NODE(a)->next, i++)
        if (!strcmp((const char *)(uintptr_t)c->x[1], TEXT(a))) { c->x[0] = (uint32_t)i; return; }
    c->x[0] = (uint32_t)-1;
}

static void clear(Table *t) {
    uint64_t head = (uintptr_t)t + offsetof(Table, last);
    if (t->first)
        for (uint64_t a = t->first, next; a != head; a = next)
            next = NODE(a)->next, free((void *)(uintptr_t)NODE(a)->text), free(NODE(a));
    *t = (Table){.last = head, .first = head};
}
static void same(const Table *a, const Table *b) {
    assert(a->count == b->count);
    uint64_t ha = (uintptr_t)a + offsetof(Table, last), hb = (uintptr_t)b + offsetof(Table, last);
    uint64_t x = a->first, y = b->first, px = ha, py = hb;
    for (; x != ha && y != hb; px = x, py = y, x = NODE(x)->next, y = NODE(y)->next) {
        assert(!strcmp(TEXT(x), TEXT(y)));
        assert(NODE(x)->prev == px && NODE(y)->prev == py && NODE(x)->list == ha && NODE(y)->list == hb);
    }
    assert(x == ha && y == hb && a->last == px && b->last == py);
}
static uint64_t call(void (*fn)(Cpu *, GuestFn), GuestFn game, Table *t, const char *s) {
    static Cpu c;
    c.x[0] = (uintptr_t)t, c.x[1] = (uintptr_t)s;
    if (fn) fn(&c, game);
    else game(&c);
    return c.x[0];
}

int main(void) {
    static Table a[6], b[6];  // (more lists at once than the index keeps: they are read again)
    unsigned seed = 1, checks = 0;
    for (int round = 0; round < 60; round++) {
        v141 = round & 1;
        int n = round % 5 == 0 ? round / 5 : 400;
        for (int i = 0; i < 6; i++) clear(&a[i]), clear(&b[i]);  // (the same addresses, empty again)
        for (int i = 0; i < n * 3; i++) {
            char s[40];
            seed = seed * 1103515245 + 12345;
            unsigned r = seed >> 8;
            // names as the game's, an empty one, and bytes above 0x7f (strcmp compares them unsigned)
            if (r % 97 == 0) s[0] = 0;
            else snprintf(s, sizeof s, r % 5 ? "%sObj%u" : "\xe3\x81\x82%s%u", r % 3 ? "Stage" : "", r / 97 % (unsigned)n);
            int k = round % 3 ? (int)(r / 7 % 2) : (int)(r / 7 % 6);
            const char *x = (const char *)(uintptr_t)call(odyssey_save_try_add, game_try_add, &a[k], s);
            const char *y = (const char *)(uintptr_t)call(NULL, game_try_add, &b[k], s);
            assert(!strcmp(x, s) && !strcmp(y, s) && x != s);
            assert(x == (const char *)(uintptr_t)call(odyssey_save_try_add, game_try_add, &a[k], s));
            snprintf(s, sizeof s, "StageObj%u", r % 900);  // (some that aren't in it)
            assert(call(odyssey_save_calc_index, game_calc_index, &a[k], s) == call(NULL, game_calc_index, &b[k], s));
            checks++;
        }
        for (int i = 0; i < 6; i++) same(&a[i], &b[i]);
        // the game adds one itself: the index has to notice
        call(NULL, game_try_add, &a[0], "Mario"), call(NULL, game_try_add, &b[0], "Mario");
        assert(call(odyssey_save_calc_index, game_calc_index, &a[0], "Mario") == call(NULL, game_calc_index, &b[0], "Mario"));
    }
    for (int i = 0; i < 6; i++) clear(&a[i]), clear(&b[i]);
    pthread_mutex_lock(&g_lock);  // (a restart in the middle of a save: the next one must not wait for that thread)
    save_reset();
    call(odyssey_save_try_add, game_try_add, &a[0], "Mario"), call(NULL, game_try_add, &b[0], "Mario");
    same(&a[0], &b[0]);
    clear(&a[0]), clear(&b[0]);
    for (int i = 0; i < 4; i++) free(g_index[i].node);
    assert(calls_new);
    printf("save table: %u additions, lists and numbers as the game's\n", checks);
    return 0;
}
