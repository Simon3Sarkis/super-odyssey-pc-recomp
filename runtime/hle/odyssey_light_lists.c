// The display lists of a scene when its light changes (1.0.0 and 1.4.1, the same code in both). The game keeps what its
// models draw in display lists, three of each (one per draw buffer), and records one again only when it changed. When
// Mario enters an area with another light preset (al::GraphicsPresetDirector), and again halfway through the fade to it,
// al::ModelDisplayListController::update throws away every list of the scene three ticks in a row, each time all three
// of each. No frame of those ticks and the two after them finds a list that is still good: five frames that record the
// whole scene. On the power line into New Donk City (~560 groups, ~7,000 lists) they took 25-30 ms instead of 12, always
// at the same places (Ryzen 7 7800X3D).
//
// What the first two of the three times record is thrown away again (in the first tick the lists still get the previous
// light's textures). So here only the third happens, and a part of the models each tick instead of all in one. Until its
// turn a model draws with the lists it had: there, ~98% of them were recorded again exactly as they had been. A texture
// that does change does so up to SPREAD + 2 ticks later than in the game, within a fade of 60.
//
// The game's other reasons to throw all lists away stay as they are: its quality steps, a new cube map, occlusion
// culling switched on or off (old lists would go by queries nobody updates). ODYSSEY_LIGHT_LISTS=0: the game's own.
#include <stdint.h>
#include <stdlib.h>

#include "../rt.h"

#define P(a) (*(uint64_t *)(uintptr_t)(a))
#define I(a) (*(int32_t *)(uintptr_t)(a))
#define SPREAD 12  // (ticks the rebuild takes)

static bool ok(uint64_t p) { return p >= GUEST_LO && p < GUEST_HI && !(p & 7); }

// (StageScene::control's end; al::Scene::movement calls the controller's update next)
void odyssey_light_lists(Cpu *c, uint64_t scene) {
    static int on = -1;
    if (on < 0) { const char *e = getenv("ODYSSEY_LIGHT_LISTS"); on = !e || !*e || atoi(e) != 0; }
    if (!on) return;
    bool v141 = loader_main_is_v141();
    // the controller: 0 its models (count +8, table +0x10), 8 GraphicsSystemInfo, 0x18 the preset the lists are for,
    // 0x20 how many more ticks it throws them away, 0x24 the fade's ticks left
    uint64_t kit = P(scene + 0x90), ctl = ok(kit) ? P(kit + 0x60) : 0, sys = ok(ctl) ? P(ctl + 8) : 0;
    uint64_t presets = ok(sys) ? P(sys + (v141 ? 0x90 : 0x88)) : 0, models = ok(ctl) ? P(ctl) : 0;
    static uint64_t known;
    static int fade_left, wait, at, count;  // (ticks until the rebuild starts; the next model, of how many)
    if (!ok(presets) || !ok(models) || !P(ctl + 0x18)) { known = 0; return; }  // (a scene's first preset: the game's)
    if (ctl != known) known = ctl, fade_left = I(ctl + 0x24), wait = at = count = 0;

    uint64_t preset = P(presets + 0x20);
    int fade = I(presets + 0x130);
    bool change = preset != P(ctl + 0x18);
    if (change) P(ctl + 0x18) = preset, fade_left = fade;  // (the update sees no change)
    I(ctl + 0x24) = 0;                                      // (... and no fade)
    if (fade_left > 0 && --fade_left == fade / 2) change = true;
    if (change) wait = 3, at = count = 0;
    if (wait && !--wait) count = I(models + 8);
    if (at >= count) return;
    if (I(models + 8) != count) {  // (models came or went meanwhile, the places moved: all of them, by the update)
        if (I(ctl + 0x20) < 1) I(ctl + 0x20) = 1;
        at = count = 0;
        return;
    }
    for (int end = at + (count + SPREAD - 1) / SPREAD; at < end && at < count; at++) {
        c->x[0] = P(P(P(models + 0x10) + 8 * (uint64_t)at) + 0x10);
        guest_call(c, MAIN_BASE + (v141 ? 0x6ac680 : 0x940184));  // al::ModelCtrl::recreateDisplayList
    }
}
