// Draw distance (Graphics tab "Draw distance": Switch / High / Very high). The game hides and stops the actors (enemies,
// coins, moons, NPCs, many map parts) beyond a far clipping distance, switches models to their simpler level of detail
// by distance, and fades some far objects out (al::FarDistanceDitherAnimator). The recompiler multiplies those
// distances by odyssey_draw_distance() right where the game reads them (tools/odyssey_patches.py DRAW_SITES, 1.0.0 and
// 1.4.1):
//   - al::ClippingJudge::update: the far clipping distance (al::ClippingFarAreaObserver's, 7000 by default, a stage's
//     or a ClippingFarArea's own) handed to every view's al::FrustumRadar - the far limit of every actor's clipping;
//   - al::ModelLodCtrl::update: the camera distance the level of detail is chosen by (model, shadow and material
//     levels), divided by the factor: the detailed models reach that much farther;
//   - al::FarDistanceDitherAnimator::update: the distance its object fades out at.
// The camera's own far plane is left as it is. Read every game frame: a change applies at once.
// Not 1:1 with the Switch above 1: actors farther away keep moving (they are frozen while clipped on the Switch), and
// the CPU and GPU do more.
#include <stdlib.h>

#include "../hle.h"
#include "../settings.h"

float odyssey_draw_distance(void) {
    static float env = -1.0f;
    if (env < 0.0f) {
        const char *e = getenv("ODYSSEY_DRAW_DISTANCE");
        float v = e && *e ? (float)atof(e) : 0.0f;
        env = v >= 0.25f && v <= 64.0f ? v : 0.0f;
    }
    if (env > 0.0f) return env;
    static const float k[] = {1.0f, 2.0f, 4.0f};
    int q = g_settings.draw_distance;
    return k[q < 0 ? 0 : q > 2 ? 2 : q];
}

// Shadow distance (Graphics: "Shadow distance": Switch / High / Very high; #123): how far from the camera the sun's
// shadows are drawn (al::ShadowDirector::getCurrentFar, tools/odyssey_patches.py SHADOW_SITES), times 1 / 2 / 4. The
// shadow map then covers more ground with the same texels: softer shadows near Mario unless Shadow quality is raised
// with it. ODYSSEY_SHADOW_DISTANCE=<factor> for tests.
float odyssey_shadow_distance(void) {
    static float env = -1.0f;
    if (env < 0.0f) {
        const char *e = getenv("ODYSSEY_SHADOW_DISTANCE");
        float v = e && *e ? (float)atof(e) : 0.0f;
        env = v >= 0.25f && v <= 16.0f ? v : 0.0f;
    }
    if (env > 0.0f) return env;
    static const float k[] = {1.0f, 2.0f, 4.0f};
    int q = g_settings.shadow_distance;
    return k[q < 0 ? 0 : q > 2 ? 2 : q];
}

// al::ShadowDirector::update, before al::DepthShadowDrawer::setNearFar (tools/odyssey_patches.py SHADOW_SITES): s3, the
// far end of the sun's shadow map, times the factor; s0-s2 are the cascades' split distances (left as they are).
// ODYSSEY_LOG_SHADOW_FAR=1 logs them when they change.
#include <string.h>
static float sreg(Cpu *c, int n) { float f; memcpy(&f, &c->v[n], 4); return f; }
void odyssey_shadow_far(Cpu *c) {
    float f = odyssey_shadow_distance(), v[4] = {sreg(c, 0), sreg(c, 1), sreg(c, 2), sreg(c, 3)};
    static int lg = -1;
    static float last[4];
    if (lg < 0) lg = getenv("ODYSSEY_LOG_SHADOW_FAR") != NULL;
    if (lg && memcmp(v, last, sizeof v)) {
        memcpy(last, v, sizeof v);
        LOG("[shadow] splits %.0f %.0f %.0f, far %.0f -> %.0f (x%g)\n", v[0], v[1], v[2], v[3], v[3] * f, f);
    }
    v[3] *= f;
    memcpy(&c->v[3], &v[3], 4);  // (s3: an argument; its upper lanes aren't read)
}

// Field of view (Display: "Field of view", 70-150%): al::CameraPoseUpdater::update, the scene projection's vertical
// field of view in radians (tools/odyssey_patches.py FOV_SITES), widened in tan space - the picture's height at a
// given distance times the setting, as a wider lens. Every camera; read each frame. ODYSSEY_FOV=<percent> for tests.
#include <math.h>
float odyssey_fov(float fovy) {
    static int env = -1;
    if (env < 0) { const char *e = getenv("ODYSSEY_FOV"); env = e && *e ? atoi(e) : 0; }
    int pct = env >= 50 && env <= 200 ? env : g_settings.fov;
    if (pct == 100 || pct < 50 || pct > 200 || !(fovy > 0.0f && fovy < 3.0f)) return fovy;
    float w = 2.0f * atanf(tanf(fovy * 0.5f) * (float)pct / 100.0f);
    return w < 3.0f ? w : 3.0f;  // (under 172 degrees)
}

// Distant animation (Graphics: "Distant animation": Switch / Medium / Smooth). Characters with
// IsValidVariableFrameRateSkeletalAnim in their NpcParam (New Donk City's CityMan / CityManLow among them) animate by
// their distance from the camera: al::ActorVariableFrameRateSkeletalAnimator::preMovement (1.0.0 0x700090c0c8) picks a
// step from a table of six {distance, step} pairs (1.0.0 0x7001925c7c: 1600: 1, 2400: 2, 3200: 3, 4800: 4, 6000: 6,
// 8000: 8; farther: 15, a constant in the code) and runs the skeletal animation only on every step-th frame, that many
// frames at once (al::setSklAnimFrameRate 0 between, step on it) - faraway walkers show every 2nd .. 15th pose. The
// table is rewritten: Medium smooth to 3200, then steps of at most 4 (its last distance out of reach: the 15 never
// comes); Smooth the first distance out of reach, so every character gets step 1 (as the game does in demos and camera
// zooms). Every moving character's bones then go to the GPU each frame, yet no clear cost was measured in New Donk City
// (Draw distance Very high, the same spot: 59 FPS in steps, 58 Smooth). The table is found by its values in main's
// read-only data, used only where they stand exactly once (1.0.0: main+0x1925c7c, 1.4.1: main+0xf1010c; preMovement is
// the same code in both). Called each stage tick (odyssey_warp.c stage_scene_control); a change applies at once.
typedef struct { float dist; int32_t step; } FarAnimRow;
static FarAnimRow *far_anim_find(const FarAnimRow own[6], int *found) {
    const Module *m = loader_module("main");
    *found = 0;
    if (!m) return NULL;
    const uint8_t *p = (const uint8_t *)(uintptr_t)(m->base + m->ro_off);
    const uint8_t *end = p + m->ro_size;
    FarAnimRow *hit = NULL;
    for (; p + 6 * sizeof(FarAnimRow) <= end; p += 4)
        if (!memcmp(p, own, 6 * sizeof(FarAnimRow)) && (*found)++ == 0) hit = (FarAnimRow *)(uintptr_t)p;
    return *found == 1 ? hit : NULL;
}
void odyssey_far_anim_apply(void) {
    static const FarAnimRow modes[3][6] = {
        {{1600.0f, 1}, {2400.0f, 2}, {3200.0f, 3}, {4800.0f, 4}, {6000.0f, 6}, {8000.0f, 8}},  // the game's own
        {{3200.0f, 1}, {6400.0f, 2}, {9600.0f, 3}, {1.0e9f, 4}, {1.0e9f, 4}, {1.0e9f, 4}},
        {{1.0e9f, 1}, {1.0e9f, 1}, {1.0e9f, 1}, {1.0e9f, 1}, {1.0e9f, 1}, {1.0e9f, 1}},
    };
    static int state = -1;  // -1 not checked, 0 not this game build (left alone), 1 the table found
    static int applied = 0;
    static int env = -2;
    static FarAnimRow *table;
    if (state < 0) {
        state = 0;
        int found;
        table = far_anim_find(modes[0], &found);
        if (!table) {
            LOG("[far-anim] the distance table is in main's read-only data %d times, not once: left alone\n", found);
            return;
        }
        LOG("[far-anim] the distance table at main+%#llx (game %s)\n", (unsigned long long)((uintptr_t)table - MAIN_BASE),
            loader_main_is_v141() ? "1.4.1" : "1.0.0");
        state = 1;
        const char *e = getenv("ODYSSEY_FAR_ANIM");
        env = e && *e ? (atoi(e) < 0 ? 0 : atoi(e) > 2 ? 2 : atoi(e)) : -1;
    }
    if (state != 1) return;
    int want = env >= 0 ? env : g_settings.far_anim < 0 ? 0 : g_settings.far_anim > 2 ? 2 : g_settings.far_anim;
    if (want == applied) return;
    // (word by word while the game thread may read it: for a frame a character can get a step of either table)
    for (int i = 0; i < 6; i++) table[i] = modes[want][i];
    applied = want;
    static const char *names[] = {"in steps (as the game)", "medium", "every frame"};
    LOG("[far-anim] distant animation %s\n", names[want]);
}
