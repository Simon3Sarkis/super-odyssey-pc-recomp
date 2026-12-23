// "Skip arrival flights" (`skip_arrivals`, #309): the camera's flight over a kingdom on arrival, left out where the game
// itself offers Skip without asking - every visit but the first, which plays as always.
//
// The game's own skip is used, wipe and all: on a later visit it shows its "Skip" guide by itself, and one press of
// Pause then skips (StageSceneStateSkipDemo::tryStartSkipDemo). rs::isTriggerDemoCancel - "was it pressed?" - comes
// through here by a wrapper (tools/odyssey_patches.py ORIGINAL_WRAPPERS_BY_BUILD) and answers yes while the scene the
// game would skip is an arrival flight (StageSceneStateWorldIntroCamera, told by its own isFirstDemo in its table).
// Every other scene that can be skipped waits for the player.
#include <stdint.h>
#include <stdlib.h>

#include "../hle.h"
#include "../rt.h"
#include "../settings.h"

uint64_t renderer_present_count(void);

#define U64(a) (*(const uint64_t *)(uintptr_t)(a))

static bool wanted(void) {
    static int env = -2;  // ODYSSEY_SKIP_ARRIVALS=0/1 (tests)
    if (env == -2) { const char *e = getenv("ODYSSEY_SKIP_ARRIVALS"); env = e && *e ? atoi(e) != 0 : -1; }
    return env >= 0 ? env : g_settings.skip_arrivals;
}

// x0: the scene as an al::IUseSceneObjHolder (the scene + 0x20)
void odyssey_demo_cancel(Cpu *c, GuestFn original_function) {
    uint64_t holder = c->x[0];
    original_function(c);
    if ((c->x[0] & 1) || !holder || !wanted()) return;
    uint64_t scene = holder - 0x20;
    // (as rs::isFirstDemo reads it: the scene's live objects, their demo director, the demo that can be skipped)
    uint64_t kit = U64(scene + 0x90), director = kit ? U64(kit + 0xd0) : 0, demo = director ? U64(director + 0x88) : 0;
    uint64_t table = demo ? U64(demo) : 0, is_first = table ? U64(table) : 0;
    if (is_first != (loader_main_is_v141() ? 0x70004a0a40ull : 0x70004ffae0ull)) return;
    Cpu saved = *c;
    c->x[0] = demo;
    guest_call(c, is_first);
    bool first = c->x[0] & 1;
    *c = saved;
    if (first) return;
    static uint64_t told;  // (asked again every frame until the picture has faded in and the game takes it)
    uint64_t now = renderer_present_count();
    if (!told || now - told > 60) LOG("[arrival] skipping the flight (frame %llu)\n", (unsigned long long)now);
    told = now;
    c->x[0] = 1;
}
