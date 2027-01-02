// Draw distance (Graphics tab "Draw distance": Switch / High / Very high). The game hides and stops the actors (enemies,
// coins, moons, NPCs, many map parts) beyond a far clipping distance, switches models to their simpler level of detail
// by distance, and fades some far objects out (al::FarDistanceDitherAnimator). The recompiler multiplies those
// distances by odyssey_draw_distance() right where the game reads them (tools/odyssey_patches.py DRAW_SITES, 1.0.0 and
// 1.4.1):
//   - al::ClippingJudge::update: the far clipping distance (al::ClippingFarAreaObserver's, 7000 by default, a stage's
//     or a ClippingFarArea's own) handed to every view's al::FrustumRadar - the far limit of every actor's clipping;
//   - al::ModelLodCtrl::update: the camera distance the level of detail is chosen by (model, shadow and material
//     levels), divided by the factor: the detailed models reach that much farther;
//   - al::FarDistanceDitherAnimator::update: the distance its object fades out at;
//   - al::ActorDitherAnimator's far fade (dither_update below, no change to the game's code).
// The camera's own far plane is left as it is. Read every game frame: a change applies at once.
// Not 1:1 with the Switch above 1: actors farther away keep moving (they are frozen while clipped on the Switch), and
// the CPU and GPU do more.
#include <stdatomic.h>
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
// far end of the sun's shadow map, times the factor; s0-s2 are the cascades' split distances (left as they are). s10 and
// s9 are the distances the shadows fade out between when the picture is lit (al::DepthShadowParam's FarFadeStart and
// FarFadeEnd, New Donk City by day: 6000 and 8000), stored right after the call: times the factor too, or the map reached
// farther than any shadow was seen. ODYSSEY_SHADOW_FADE=0: those two as they were.
// ODYSSEY_LOG_SHADOW_FAR=1 logs them when they change.
#include <math.h>
#include <string.h>
static float sreg(Cpu *c, int n) { float f; memcpy(&f, &c->v[n], 4); return f; }
// The map laid over what the picture shows instead of the whole way to the shadows' end (nvn/vulkan/shadow_fit.c). It
// grows quickly (to twice as far in 3 ticks), shrinks slowly and stays as it is while what is seen changes little: its
// texels would wander over the ground otherwise. While the camera zooms it follows at once: the whole picture changes then
// anyway, and the shadows of distant people went on turning from a blot to sharp after the zoom had ended. Only where the
// game uses a single map (+0x240 of the agl::sdw::DepthShadow at the drawer's +0x20, the same in 1.0.0 and 1.4.1; New Donk
// City does): s0 is its near end then.
static _Atomic float shadow_reach = 1.0f;  // (the map's far end in the game's own)
float odyssey_shadow_reach(void) { float r = atomic_load(&shadow_reach); return r > 1.0f ? r : 1.0f; }
static float follow(float now, float want, float spare, bool zoomed, bool *moving) {  // (want: at least that much; both ends as reaches)
    if (now < want) { *moving = false; return fminf(want * spare, now * 1.25f); }
    if (zoomed && now > want * spare) { *moving = false; return want * spare; }
    if (now > want * spare * spare) *moving = true;
    if (*moving) now += (want * spare - now) * 0.1f;
    if (now < want * spare * 1.02f) *moving = false;
    return now;
}
static void shadow_fit(uint64_t drawer, float *near_z, float *far_z) {
#ifndef __APPLE__
    extern bool vk_shadow_fit_range(float limit, float *near_z, float *far_z, bool *zoomed);
    static float now_far, now_near;
    static bool far_moves, near_moves;
    bool zoomed = false;
    uint64_t shadow = drawer ? *(uint64_t *)(uintptr_t)(drawer + 0x20) : 0;
    float n = *near_z, f = *far_z;
    if (!shadow || *(int32_t *)(uintptr_t)(shadow + 0x240) != 1 || !vk_shadow_fit_range(*far_z, &n, &f, &zoomed)) { now_far = 0; return; }
    if (now_far <= 0) now_far = *far_z, now_near = 1.0f / *near_z;
    now_far = follow(now_far, fmaxf(f + 100.0f, 1000.0f), 1.15f, zoomed, &far_moves);
    now_near = follow(now_near, 1.0f / fmaxf(n, *near_z), 1.15f, zoomed, &near_moves);  // (as 1 / distance: nearer is more)
    if (now_far < *far_z) *far_z = now_far;
    if (1.0f / now_near > *near_z) *near_z = 1.0f / now_near;
#endif
}
void odyssey_shadow_far(Cpu *c) {
    float f = odyssey_shadow_distance(), v[4] = {sreg(c, 0), sreg(c, 1), sreg(c, 2), sreg(c, 3)};
    float fade[2] = {sreg(c, 10), sreg(c, 9)};
    static int lg = -1, fade_on = 1;
    static float last[6];
    if (lg < 0) {
        const char *e = getenv("ODYSSEY_SHADOW_FADE");
        fade_on = !e || atoi(e) != 0;
        lg = getenv("ODYSSEY_LOG_SHADOW_FAR") != NULL;
    }
    float k = fade_on ? f : 1.0f, now[6] = {v[0], v[1], v[2], v[3], fade[0], fade[1]};
    if (lg && memcmp(now, last, sizeof now)) {
        memcpy(last, now, sizeof now);
        LOG("[shadow] splits %.0f %.0f %.0f, far %.0f -> %.0f, fade %.0f .. %.0f -> %.0f .. %.0f (x%g)\n", v[0], v[1], v[2],
            v[3], v[3] * f, fade[0], fade[1], fade[0] * k, fade[1] * k, f);
    }
    float own = v[3];
    v[3] *= f, fade[0] *= k, fade[1] *= k;
    shadow_fit(c->x[0], &v[0], &v[3]);
    if (lg) {
        static float was;
        if (fabsf(v[3] - was) > was * 0.1f) LOG("[shadow] map from %.0f to %.0f\n", v[0], was = v[3]);
    }
    atomic_store(&shadow_reach, own > 0 ? v[3] / own : 1.0f);
    memcpy(&c->v[0], &v[0], 4);
    memcpy(&c->v[3], &v[3], 4);  // (s3: an argument; its upper lanes aren't read)
    memcpy(&c->v[10], &fade[0], 4);
    memcpy(&c->v[9], &fade[1], 4);
}

// Field of view (Display: "Field of view", 70-150%): al::CameraPoseUpdater::update, the scene projection's vertical
// field of view in radians (tools/odyssey_patches.py FOV_SITES), widened in tan space - the picture's height at a
// given distance times the setting, as a wider lens. Every camera; read each frame. ODYSSEY_FOV=<percent> for tests.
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

// Characters near the camera (Graphics: "Characters fade near the camera", #372). An actor with a
// al::ActorDitherAnimator (its InitDitherAnim file) dissolves by its distance: near ones when the byte at +0x29
// (IsValidNearClip) is set, over the distances at +0x2c .. +0x38 (150 to 75 by default, 50 to 25 while the camera is the
// player's), far ones before they are clipped (below). Off: the near part is left out for the game's characters - the far part,
// Mario (who fades too, or he would fill the picture against a wall) and the map's own parts stay as they are. A
// character: an actor whose class has "Npc" or "CapMan" / "BandMan" in its name (TalkNpc is most of them, New Donk
// City's citizens among them), read from the RTTI both builds of the game keep. ODYSSEY_NPC_FADE=0/1; ODYSSEY_LOG_NPC_FADE=1.
static GuestFn original_dither_update;
static bool is_character(uint64_t actor) {
    static _Atomic uint64_t seen[256];  // (the class's vtable, its low bit the answer)
    uint64_t vt = actor ? *(uint64_t *)(uintptr_t)actor : 0;
    if (vt < MAIN_BASE) return false;
    unsigned at = (unsigned)(vt >> 3) % 256;
    uint64_t was = atomic_load_explicit(&seen[at], memory_order_relaxed);
    if ((was & ~1ull) != vt) {
        uint64_t info = *(uint64_t *)(uintptr_t)(vt - 8);
        const char *name = info > MAIN_BASE ? *(const char **)(uintptr_t)(info + 8) : NULL;
        was = vt | (name && (strstr(name, "Npc") || strstr(name, "CapMan") || strstr(name, "BandMan")));
        atomic_store_explicit(&seen[at], was, memory_order_relaxed);
        if (getenv("ODYSSEY_LOG_NPC_FADE")) LOG("[npc-fade] %s: %s\n", name ? name : "?", was & 1 ? "a character" : "left as it is");
    }
    return was & 1;
}
// The far part and the draw distance: the fade ends at the game's own far clipping distance (alActorFunction::
// getFarClipDistance: the scene's al::ClippingFarAreaObserver, 7000 by default) and starts 500 before it, whatever
// "Draw distance" is. Above 1 the actor then went on to its new clipping distance as an invisible model: shadows without
// anything to cast them in New Donk City (its citizens, power lines, traffic lights). The fade goes by the distance of the
// actor's al::ClippingActorInfo (the animator's +0x60) minus its radius (+0x10), so for the length of the call the
// animator gets a copy of it whose radius is larger by what the draw distance adds. (Not the observer's own distance
// scaled for the call: actors of other threads and the clipping read that meanwhile.) An info with a box (+0x20 .. +0x37)
// goes by its radius too then. The fields are the same in 1.0.0 and 1.4.1. ODYSSEY_FAR_FADE=0: as it was.
static float far_clip_distance(uint64_t actor) {
    uint64_t scene = actor ? *(uint64_t *)(uintptr_t)(actor + 0xf8) : 0;           // al::LiveActor::getSceneInfo
    uint64_t director = scene ? *(uint64_t *)(uintptr_t)(scene + 0x10) : 0;        // al::ClippingDirector
    uint64_t observer = director ? *(uint64_t *)(uintptr_t)(director + 0x10) : 0;  // al::ClippingFarAreaObserver
    return observer ? *(float *)(uintptr_t)(observer + 0x20) : 0.0f;
}
// Staying visible needs a second thing (#372: with the fade off they vanished in one step instead): the clipping drops an
// actor as soon as its sphere is nearer to the camera than its al::ClippingActorInfo's near distance (+0x38, 300 by
// default: a person's disappears about a metre before the camera reaches it). 0 while the option keeps characters visible:
// then only what is behind the camera is dropped. The game's own value is kept for when the option is turned back on.
#define NEAR_SLOTS 1024
static _Atomic uint64_t near_slot[NEAR_SLOTS];  // (the info's low 32 bits << 32 | the distance's bits)
static void near_clip(uint64_t info, bool visible) {
    _Atomic uint64_t *slot = &near_slot[(info >> 4) * 0x9E3779B97F4A7C15ull >> 54];
    uint32_t *near_at = (uint32_t *)(uintptr_t)(info + 0x38), bits = *near_at, tag = (uint32_t)info;
    if (visible) {
        if (!bits) return;
        atomic_store_explicit(slot, (uint64_t)tag << 32 | bits, memory_order_relaxed);
        *near_at = 0;
    } else if (!bits) {  // (0 only from us: another character in the same slot gets the default)
        uint64_t was = atomic_load_explicit(slot, memory_order_relaxed);
        *near_at = was >> 32 == tag ? (uint32_t)was : 0x43960000u;
    }
}
static void dither_update(Cpu *c) {
    static int env = -2, far_fade = 1;
    if (env == -2) {
        const char *f = getenv("ODYSSEY_FAR_FADE");
        far_fade = !f || atoi(f) != 0;
        const char *e = getenv("ODYSSEY_NPC_FADE");
        env = e && *e ? atoi(e) != 0 : -1;
    }
    uint64_t self = c->x[0], actor = *(uint64_t *)(uintptr_t)(self + 0x10);
    uint8_t *near_on = (uint8_t *)(uintptr_t)(self + 0x29), near_was = *near_on;
    bool visible = !(env >= 0 ? env : g_settings.npc_fade);
    static _Atomic bool ever;  // (the option used: nothing to put back before that)
    uint64_t *info = (uint64_t *)(uintptr_t)(self + 0x60), info_was = *info;
    if (visible) atomic_store_explicit(&ever, true, memory_order_relaxed);
    if (near_was && (visible || atomic_load_explicit(&ever, memory_order_relaxed)) && is_character(actor)) {
        if (visible) *near_on = 0;
        if (info_was) near_clip(info_was, visible);
    }
    float k = far_fade && info_was && *(uint8_t *)(uintptr_t)(self + 0x28) ? odyssey_draw_distance() : 1.0f;
    _Alignas(16) uint8_t copy[0x70];  // (its whole size)
    if (k != 1.0f) {
        memcpy(copy, (const void *)(uintptr_t)info_was, sizeof copy);
        *(float *)(copy + 0x10) += (k - 1.0f) * far_clip_distance(actor);
        *(float *)(copy + 0x20) = 1.0f, *(float *)(copy + 0x2c) = -1.0f;  // (min x > max x: no box)
        *info = (uint64_t)(uintptr_t)copy;
    }
    original_dither_update(c);
    *info = info_was;
    *near_on = near_was;
}
// The Lost Kingdom's Wigglers have their own (ImomuDitherAnimator), the only other user of that distance: by the nearest of
// their joints, without the radius. Here the actor's own scene info (each actor has one) points for the length of the call
// to a director (+0x10) whose observer (+0x10) has the longer distance (+0x20); the function reads nothing else of them.
static GuestFn original_wiggler_dither;
static void wiggler_dither_update(Cpu *c) {
    static int on = -1;
    if (on < 0) { const char *e = getenv("ODYSSEY_FAR_FADE"); on = !e || atoi(e) != 0; }
    uint64_t actor = *(uint64_t *)(uintptr_t)(c->x[0] + 0x10);
    float k = on ? odyssey_draw_distance() : 1.0f, far_clip = far_clip_distance(actor);
    if (k == 1.0f || far_clip == 0.0f) {
        original_wiggler_dither(c);
        return;
    }
    uint64_t *director = (uint64_t *)(uintptr_t)(*(uint64_t *)(uintptr_t)(actor + 0xf8) + 0x10), was = *director;
    float observer[9] = {[8] = far_clip * k};
    uint64_t longer[3] = {[2] = (uint64_t)(uintptr_t)observer};
    *director = (uint64_t)(uintptr_t)longer;
    original_wiggler_dither(c);
    *director = was;
}
void odyssey_near_fade_install(uint64_t update, uint64_t wiggler_update) {
    if ((original_dither_update = dispatch_lookup(update)))
        hle_override(update, dither_update, "Odyssey characters near the camera: can stay visible");
    if ((original_wiggler_dither = dispatch_lookup(wiggler_update)))
        hle_override(wiggler_update, wiggler_dither_update, "Odyssey draw distance: the Wigglers' far fade");
}

// Pauline, Peach and Bowser at the church have a small shadow map of their own: the shade on their body and a sharp
// shadow on the ground. Each tick the game compares their way to the camera with a fixed 2000 (20 m;
// rs::trySwitchDepthToSelfShadow): farther away they are drawn into the sun's map only, both gone at once - the camera
// raised a little over Pauline is enough. Here: with a longer Shadow distance that is as many times farther. The game
// calls the function directly, so the map is told to be hidden already during the character's own tick and the game leaves
// it alone (hidden and shown again each tick it is never drawn: a map just shown waits for the next frame).
// Over the last 10 m of the longer distance the map fades in (+0x5c, ShadowDensity: 0 in the game's files, 1 no shadow), and
// the character stays in the sun's map until it is fully there. ODYSSEY_SELF_SHADOW=0: 2000 always.
enum { SELF_SHADOWED = 6 };
static GuestFn original_self_shadowed[SELF_SHADOWED];
static struct { uint64_t map, show, on_model, off_model, camera, trans; } self_shadow_fn;
static uint64_t ask(Cpu *c, uint64_t fn, uint64_t x0) {
    c->x[0] = x0, c->x[1] = 0;
    guest_call(c, fn);
    return c->x[0];
}
// Pauline's map (al::DepthShadowMapInfo; +0x2c: the box around her that it covers, min and max) ends about a metre to each
// side of her, but the bag she holds out reaches farther: its shadow was cut off in a straight line. 1.6 m with
// Shadow quality High and up, where its texels are still finer than the Switch's.
static void whole_bag(uint64_t info) {
    static const float game[6] = {-106, -8, -98, 110, 282, 82}, whole[6] = {-160, -8, -160, 160, 282, 160};
    bool finer = g_settings.shadow_quality == 1 || g_settings.shadow_quality == 2;
    if (finer && !memcmp((void *)(uintptr_t)(info + 0x2c), game, sizeof game)) memcpy((void *)(uintptr_t)(info + 0x2c), whole, sizeof whole);
}
static void self_shadowed_tick(Cpu *c, GuestFn original) {
    uint64_t actor = c->x[0], shadows = *(uint64_t *)(uintptr_t)(actor + 0xd0);  // (al::ShadowKeeper; +8: its DepthShadowMapCtrl)
    uint64_t maps = shadows ? *(uint64_t *)(uintptr_t)(shadows + 8) : 0;
    static const float FADE = 1000;
    uint64_t info = maps ? ask(c, self_shadow_fn.map, maps) : 0;
    if (!info) {
        c->x[0] = actor;
        original(c);
        return;
    }
    uint8_t *hidden = (uint8_t *)(uintptr_t)(info + 0x80);
    float *density = (float *)(uintptr_t)(info + 0x5c), k = odyssey_shadow_distance(), was = *density, faint = 0;
    bool ours = false, in_reach = false;
    whole_bag(info);
    if (k > 1.0f || was > 0) {
        const float *eye = (const float *)(uintptr_t)ask(c, self_shadow_fn.camera, actor + 0x30);  // (al::IUseCamera)
        const float *at = (const float *)(uintptr_t)ask(c, self_shadow_fn.trans, actor);
        float x = eye[0] - at[0], y = eye[1] - at[1], z = eye[2] - at[2], d = sqrtf(x * x + y * y + z * z);
        in_reach = d < 2000.0f * k, ours = in_reach && d >= 2000.0f;
        if (ours) faint = fmaxf(0, 1 - (2000.0f * k - d) / FADE);
    }
    bool held = ours && !*hidden;
    if (held) *hidden = 1;
    c->x[0] = actor;
    original(c);
    if (!in_reach) return;
    bool appears = ours && !held;
    if (held) *hidden = 0;
    else if (appears) ask(c, self_shadow_fn.show, actor);
    if (faint > 0 ? !appears && was == 0 : appears || was > 0) ask(c, faint > 0 ? self_shadow_fn.on_model : self_shadow_fn.off_model, actor);
    *density = faint;
}
#define SELF_SHADOWED_TICK(n) static void self_shadowed_##n(Cpu *c) { self_shadowed_tick(c, original_self_shadowed[n]); }
SELF_SHADOWED_TICK(0) SELF_SHADOWED_TICK(1) SELF_SHADOWED_TICK(2) SELF_SHADOWED_TICK(3) SELF_SHADOWED_TICK(4) SELF_SHADOWED_TICK(5)
void odyssey_self_shadow_install(uint64_t base, bool v141) {
    const char *e = getenv("ODYSSEY_SELF_SHADOW");
    if (e && !atoi(e)) return;
    // TalkNpc, SessionMayorNpc::movement; TokimekiMayorNpc, Peach, WorldTravelingPeach, KoopaChurch::control
    static const uint32_t ticks[2][SELF_SHADOWED] = {{0x3ddb38, 0x3c0a74, 0x3e95a4, 0x3ad5c4, 0x3eff4c, 0x8baf8},
                                                     {0x388040, 0x36f2b0, 0x390680, 0x35da80, 0x396130, 0x81470}};
    static const HostFn with[SELF_SHADOWED] = {self_shadowed_0, self_shadowed_1, self_shadowed_2, self_shadowed_3, self_shadowed_4, self_shadowed_5};
    // al::DepthShadowMapCtrl::getDepthShadowMapInfo; al::showDepthShadowMap (by index), onDepthShadowModel, offDepthShadowModel, getCameraPos, getTrans
    self_shadow_fn.map = base + (v141 ? 0x796450 : 0xa17658);
    self_shadow_fn.show = base + (v141 ? 0x793110 : 0xa13560), self_shadow_fn.off_model = base + (v141 ? 0x794390 : 0xa1500c);
    self_shadow_fn.on_model = base + (v141 ? 0x794370 : 0xa14ff8);
    self_shadow_fn.camera = base + (v141 ? 0x5b3e60 : 0x83bbe4), self_shadow_fn.trans = base + (v141 ? 0x66d810 : 0x8ee66c);
    for (int i = 0; i < SELF_SHADOWED; i++) {
        uint64_t at = base + ticks[v141][i];
        if ((original_self_shadowed[i] = dispatch_lookup(at))) hle_override(at, with[i], "Odyssey characters' own shadow maps: as far as Shadow distance");
    }
}

// Mario's shadow on the ground below him, in the air: the game casts it straight down, as far as he is high and at most
// 40 m (PlayerConst's ShadowDropLengthMax). Falling from higher up it was there all at once. With a longer Shadow distance
// it reaches 10 m farther and fades in over those, by the map's own fade towards its far end (al::DepthShadowMapInfo's
// bottom gradation: +0x14 the length, +0x78 on, +0x7c how long), which the game leaves off while he is in the air.
// PlayerActorHakoniwa::updateModelShadowDropLength; its fields are the same in 1.0.0 and 1.4.1. ODYSSEY_HIGH_SHADOW=0: as before.
static GuestFn original_drop_length;
static struct { uint64_t name, find; bool v141; } drop_length_fn;
static void drop_length(Cpu *c) {
    static const float FADE = 1000;
    static struct { uint64_t info; float length, fade; uint8_t on; } game;  // (what the game had set, where it was changed)
    uint64_t player = c->x[0], model = *(uint64_t *)(uintptr_t)(*(uint64_t *)(uintptr_t)(*(uint64_t *)(uintptr_t)(player + 0x158) + 0x10) + 0x98);
    uint64_t constants = *(uint64_t *)(uintptr_t)(player + 0x130), shadows = *(uint64_t *)(uintptr_t)(model + 0xd0);
    uint64_t maps = shadows ? *(uint64_t *)(uintptr_t)(shadows + 8) : 0, info = 0;
    if (maps) {
        guest_call(c, drop_length_fn.name);
        c->x[1] = c->x[0], c->x[0] = maps;
        guest_call(c, drop_length_fn.find);
        info = c->x[0];
    }
    float *length = (float *)(uintptr_t)(info + 0x14), *fade = (float *)(uintptr_t)(info + 0x7c);
    uint8_t *on = (uint8_t *)(uintptr_t)(info + 0x78);
    if (info && game.info == info) *length = game.length, *fade = game.fade, *on = game.on;
    game.info = 0;
    c->x[0] = player;
    original_drop_length(c);
    if (!info || odyssey_shadow_distance() <= 1.0f) return;
    int slot = (drop_length_fn.v141 ? 0x110 : 0x108) + (*(uint8_t *)(uintptr_t)(player + 0x2d0) ? 8 : 0);  // (the longest it may be)
    c->x[0] = constants;
    guest_call(c, *(uint64_t *)(uintptr_t)(*(uint64_t *)(uintptr_t)constants + slot));
    if (*length < sreg(c, 0) || *on) return;
    game.info = info, game.length = *length, game.fade = *fade, game.on = *on;
    *length += FADE, *fade = FADE, *on = 1;
}
void odyssey_drop_length_install(uint64_t base, bool v141) {
    const char *e = getenv("ODYSSEY_HIGH_SHADOW");
    uint64_t at = base + (v141 ? 0x3bfe00 : 0x41d4e8);
    // PlayerFunction::getPlayerDepthGroundShadowName, al::DepthShadowMapCtrl::tryFindDepthShadowMapInfo
    drop_length_fn.name = base + (v141 ? 0x3ea590 : 0x447ed0), drop_length_fn.find = base + (v141 ? 0x7963e0 : 0xa175f0), drop_length_fn.v141 = v141;
    if ((!e || atoi(e)) && (original_drop_length = dispatch_lookup(at)))
        hle_override(at, drop_length, "Odyssey Mario's shadow on the ground: fades in from high up");
}

// New Donk City's traffic lights with a block on them (CityBlockQuestion): the block hangs 3 m above the ground, its
// shadow box starts 2.7 m below it, and it is left out as soon as a ball of 1.5 m around it is out of the picture - its
// shadow was gone from the ground with it, well inside the picture when looking down. BlockQuestion::init does make that
// ball larger by the shadow's length, but not by where the shadow starts. With Shadow distance above Switch, from the
// next area loaded. ODYSSEY_BLOCK_SHADOWS=0: as before.
static GuestFn original_block_init;
static uint64_t expand_clipping;  // al::expandClippingRadiusByShadowLength(actor, a centre of its own or NULL, length)
static void block_init(Cpu *c) {
    uint64_t actor = c->x[0];
    original_block_init(c);
    if (odyssey_shadow_distance() <= 1.0f) return;
    uint64_t shadows = *(uint64_t *)(uintptr_t)(actor + 0xd0), masks = shadows ? *(uint64_t *)(uintptr_t)shadows : 0;  // (al::ShadowMaskCtrl)
    if (!masks || *(int32_t *)(uintptr_t)masks < 1) return;
    const uint8_t *mask = **(const uint8_t ***)(uintptr_t)(masks + 8);
    float below = -*(const float *)(mask + 0x1c), length = below + *(const float *)(mask + 0x40);  // (its offset's y, its drop length)
    if (below <= 0) return;
    memcpy(&c->v[0], &length, 4);
    c->x[0] = actor, c->x[1] = 0;
    guest_call(c, expand_clipping);
}
void odyssey_block_shadow_install(uint64_t base, bool v141) {
    const char *e = getenv("ODYSSEY_BLOCK_SHADOWS");
    uint64_t init = base + (v141 ? 0x1f68c0 : 0x21e0e0);
    expand_clipping = base + (v141 ? 0x65a6e0 : 0x8d73dc);
    if ((!e || atoi(e)) && (original_block_init = dispatch_lookup(init)))
        hle_override(init, block_init, "Odyssey blocks: in the picture as long as their shadow is");
}
