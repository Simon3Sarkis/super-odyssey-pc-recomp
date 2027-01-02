// Frame rate 120 or 90 (menu, Performance; ODYSSEY_NATIVE_120=1 / 90 / 0 sets it at start): a 120 or 90 Hz native draw
// loop with a 60 Hz simulation.
// 90: three draws for every two gameplay ticks, each showing the scene at its own point in time: Mario's pose and
// position go a fraction of a tick past the last tick (runtime/hle/odyssey_pose.c), the camera half a tick behind that,
// between the last two ticks' cameras (as at 120, where the draw-only frame shows Mario half a tick on and the camera
// at the last tick, the gameplay frame Mario at the tick and the camera half way back).
// The hooks are always in; the menu switches between it and the stock 60 FPS loop while the game runs.
// Keep the full framework update and draw path, including graphics housekeeping and the
// HUD, and run GameSystem::movement at 60 Hz. In VRR mode use elapsed time for
// stage motion, sharing the variable-rate camera and pose samplers.
#include <math.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include "../hle.h"
#include "../rt.h"
#include "../platform.h"
#include "../odyssey_pose.h"
#include "../odyssey_ride.h"
#include "../odyssey_stereo.h"
#include "../settings.h"
#include "../gameplay_clock.h"
#include "../vrr_clock.h"
#include "../ui/menu.h"
#include "../nvn/nvn.h"
#include "../nvn/rqueue.h"

static bool hooks_ok, trace, extra_draw;
uint64_t renderer_present_count(void);
// (proc_draw) a scene prepared for extra draws drew in this frame / did in the last gameplay frame (odyssey_native_hz)
static bool prepared_scene_drew, last_draw_known;
static bool title_drew, title_on_show;  // (the same for the title screen's scene)
static bool safe_scene_load = true;
#define enabled odyssey_native_120_enabled()
static GuestFn original_game_movement, original_draw, original_movement, original_stage_draw, original_flight_draw;
static GuestFn original_demo_draw;
static GuestFn original_boot_intro, original_framework_calc, original_controller_calc;
static uint64_t texture_allocator, texture_calc, prepare_graphics;
static uint64_t last_logic_slot, logic_ticks, controller_ticks, draws, trace_ns;
static uint64_t simulation_tick, camera_matrix;
static uint64_t camera_matrix_any;  // (sead::LookAtCamera::doUpdateMatrix, for stereo 3D whatever the motion setting)
static int stereo_eye;              // (framework_calc) the eye this loop draws for: 0 left, 1 right (stereo pairs)
static bool stereo_pair_loop;        // (framework_calc) this loop is one of a stereo pair
static float draw_lead;  // (90) this draw shows Mario this many ticks past the last tick: -1/6, 1/6 or 1/2
static float lead_shift;  // (ODYSSEY_LEAD_SHIFT, tests: added to every draw's lead - -0.5: Mario at the camera's own time)
static float player_step[3];  // (the last tick's movement, for ODYSSEY_LOG_CAMERA: where Mario is drawn between ticks)
static uint64_t stage_draw_ns;
static GameplayClock recovery_clock;
// The simulation owns the phase and the renderer owns its deadline.
// Only the on/off decision crosses threads.
static VrrClock vrr;
static int vrr_override = -1;
static _Atomic bool vrr_frame;
bool odyssey_vrr_active(void) {
    return atomic_load_explicit(&vrr_frame, memory_order_relaxed);
}
static bool recover_60;
uint64_t vi_vsync_count(void);
uint64_t nvn_frame_count(void), nvn_frame_time(void);  // (the same, ahead of the display by the frame reserve: nvn/objects.c)
uint64_t vi_vsync_time(uint64_t count);
uint64_t vi_wait_vsync(uint64_t target);
void input_native_tick_begin(void);
void input_native_tick_end(void);

bool odyssey_native_120_enabled(void) {
    // (stereo 3D: the frame drawn twice - the second is an extra draw - at the 60 FPS setting too)
    if (!hooks_ok || (settings_game_hz() <= 60 && !odyssey_stereo_on())) return false;
    // 1.4.1's asynchronous scene setup expects one framework draw per gameplay
    // tick. Extra loading draws can leave the first stage draw without a valid
    // temporary texture block (TextureDataEx::reset). Keep setup at the stock
    // cadence until the scene's first frames have been drawn (odyssey_scene_starting,
    // hle/odyssey_warp.c). This also covers stage changes which reuse the same
    // StageScene address.
    extern bool odyssey_scene_starting(void);
    // The title screen before the first stage isn't held: no stage is being set up yet, and its draw is prepared
    // (title_draw). From the first StageScene::init on the hold is as after any other scene.
    extern int odyssey_first_scene_warmup(void);
    bool title = !odyssey_stereo_on() && __atomic_load_n(&title_on_show, __ATOMIC_RELAXED) && !odyssey_first_scene_warmup();
    if (safe_scene_load && !title && loader_main_is_v141() && odyssey_scene_starting()) return false;
    return true;
}
// Extra draws only in the scenes whose draw is prepared for them (the hooks below: a stage, the kingdom flight, the
// title screen, the opening). Any other scene - the painting warp's WorldWarpHoleScene faulted in its depth shadow
// map's texture allocation above 60 FPS (#72 follow-up: 1.0.0 at 165; #85: 1.4.1 at 240) - runs at the game's own 60
// while it shows: the timer and the cadence follow this rate, so it's the 60 FPS setting's path for those frames.
// ODYSSEY_EXTRA_DRAW_SCENES=all: every scene, as before.
static bool unprepared_scene(void) {
    static int known_only = -1;
    if (known_only < 0) { const char *e = getenv("ODYSSEY_EXTRA_DRAW_SCENES"); known_only = !(e && !strcmp(e, "all")); }
    return known_only && hooks_ok && !__atomic_load_n(&last_draw_known, __ATOMIC_RELAXED);
}
// The rate the scene on show is meant to be drawn at: the setting, or 60 where the game runs at its own 60 (loading, a
// scene without extra draws). Not the rates a slow PC is held at (odyssey_native_hz): the dynamic resolution
// (nvn/output_scale.c) lowers the picture to get back to the setting.
int odyssey_wanted_hz(void) {
    int want = settings_game_hz();
    return want > 60 && (!odyssey_native_120_enabled() || unprepared_scene()) ? 60 : want;
}
// The rate the pictures are shown at (the visual rate: at 60 or above with extra draws)
static int native_hz_mono(void) {
    int want = settings_game_hz();
    if (want < 60) return want;  // 30 / 40 / 45 FPS caps (#244): VI paces at cap, GameplayClock catches up 60 Hz logic
    if (!odyssey_native_120_enabled()) return 60;
    if (unprepared_scene()) return 60;
#ifndef __APPLE__
    extern bool vk_native_brake(void);  // (vulkan/device.c: frames missing their time above 60 - a few seconds at 60)
    if (vk_native_brake()) return 60;
    extern int vk_rate_limit(void);  // (the adaptive frame rate's current step, 0: none)
    int limit = vk_rate_limit(), set = settings_fps_hz(g_settings.frame_rate);
    return limit && limit < set ? limit : set;
#else
    return settings_fps_hz(g_settings.frame_rate);
#endif
}
// Stereo 3D draws the frame twice (hle/odyssey_stereo.c): the eyes alternate loop by loop and the VI vsync runs at
// twice the visual rate (vi.c: odyssey_native_hz), the window shown once per pair (vulkan/device.c). Pairs only
// where extra draws are safe (a prepared scene) and at 60 FPS or more; elsewhere the frame is drawn once and shown
// flat (the renderer sees eye 2).
bool odyssey_stereo_pairs(void) {
    return odyssey_stereo_on() && hooks_ok && settings_game_hz() >= 60 && odyssey_native_120_enabled() && !unprepared_scene();
}
// The draw loops a second with pairs. A pair is two scene draws, and the game's draw code and the renderer's
// translation of it are what a busy view is limited by (the Sand Kingdom's town at 4K: ~3,000 draws an eye, ~450,000 a
// second all told), so a pair costs what two 2D frames do. At the frame rate itself in pairs - 165 pairs, 330 draws -
// the rate held only in light views and swung between 75 and 165 while walking and turning (2026-12-19: "major
// FPS drops"), where 2D held 165 throughout. So by default the eyes share the frame rate's draws: one loop a frame of
// the chosen rate, an eye each, a pair every second one (165: 82.5 pairs a second, each shown for two refreshes) - the
// same draws a second as 2D - and never under 120 loops (60 pairs: the game's own rate). Display > "3D at the full
// frame rate" (stereo_full_rate): a pair a frame, as before.
static int stereo_loops_hz(int mono) {
    if (g_settings.stereo_full_rate) return mono * 2;
    return mono < 120 ? 120 : mono;
}
int odyssey_present_hz(void) { return native_hz_mono(); }  // (the frame rate in effect - with pairs, see the next one)
// (vulkan/device.c: the frame brake, the adaptive frame rate) how many of the frame rate's periods one window frame
// takes: 1, or with pairs 2 x the rate / the loops a second (165 shared: 2)
double odyssey_present_periods(void) {
    int mono = native_hz_mono();
    return odyssey_stereo_pairs() && mono > 0 ? 2.0 * mono / stereo_loops_hz(mono) : 1.0;
}
int odyssey_native_hz(void) {
    int mono = native_hz_mono();
    return odyssey_stereo_pairs() ? stereo_loops_hz(mono) : mono;
}

bool odyssey_skip_extra_particle_update(void) { return enabled && extra_draw; }

bool odyssey_motion_enabled(void) {
    static int motion = -1;
    if (motion < 0) {
        const char *mode = getenv("ODYSSEY_MOTION_120");
        motion = !mode || !strcmp(mode, "1");
    }
    return motion != 0;
}

// The camera between ticks only where Mario is drawn between ticks too (his pose sampled: odyssey_pose.c - 1.0.0, and
// 1.4.1 since 2026-11-21). Moving the camera alone (1.4.1 before its CalculateWorldMtx was found) put Mario at a
// different place against the camera every other frame - a doubled Mario (owner, 2026-11-20, 120 FPS: "he looks like
// he's doubling"; an orbit-only camera still moved him ~0.15 deg back and forth on screen). Without sampling
// (ODYSSEY_POSE_120=0) the camera stays on the tick, as at 60. ODYSSEY_CAMERA_INBETWEEN=0/1 overrides (tests).
static bool camera_inbetween(void) {
    static int on = -1;
    if (on < 0) {
        const char *e = getenv("ODYSSEY_CAMERA_INBETWEEN");
        on = e && *e ? atoi(e) != 0 : odyssey_pose_enabled();
    }
    return on;
}

// A long move of the camera in one tick that is a sweep, not a cut: it moved about as far, the same way, the tick
// before (the move's change under half of the move). The arrival in a kingdom flies the camera ~4,600 units a tick:
// taken for cuts, those frames showed the camera at the tick and every model half a tick back.
static bool camera_sweep(const float *now, const float *old, const float *older, float travel) {
    float change = 0.0f;
    for (unsigned i = 0; i < 6; i++) {
        float d = (now[i] - old[i]) - (old[i] - older[i]);
        change += d * d;
    }
    return change <= 0.25f * travel;
}

// 90: the camera between the last two ticks' (draw_lead + 1/2 ticks back from the last; the draw-only frames: none)
static bool camera_draw_90(Cpu *c, uint64_t cam, uint64_t draw_scene, uint64_t source, float *pose) {
    static __thread uint64_t scene, camera, tick;  // the last tick's camera (last) and the one before (before)
    static __thread float last[9], before[9], before2[9];
    static __thread bool paired, paired2;  // before: the tick before's, the same scene and camera (before2: one more)
    if (!extra_draw) {
        paired2 = paired;
        paired = draw_scene == scene && source == camera && simulation_tick == tick + 1;
        paired2 = paired2 && paired;
        memcpy(before2, before, sizeof before2);
        memcpy(before, last, sizeof before);
        memcpy(last, pose, sizeof last);
        scene = draw_scene;
        camera = source;
        tick = simulation_tick;
    } else if (draw_scene != scene || source != camera || simulation_tick != tick) return false;
    float back = 0.5f - (draw_lead - lead_shift);
    if (!paired || back <= 0.001f) return false;
    if (back > 1.0f) back = 1.0f;
    float travel = 0.0f, turn = 0.0f, alignment = 0.0f, length = 0.0f, next_length = 0.0f;
    for (unsigned i = 0; i < 3; i++) {
        float eye_delta = pose[i] - before[i], target_delta = pose[i + 3] - before[i + 3];
        float roll_delta = pose[i + 6] - before[i + 6];
        travel += eye_delta * eye_delta + target_delta * target_delta;
        turn += roll_delta * roll_delta;
        float direction = pose[i + 3] - pose[i];
        float next_direction = before[i + 3] - before[i];
        alignment += direction * next_direction;
        length += direction * direction;
        next_length += next_direction * next_direction;
    }
    // (the limits at 120, for a whole tick instead of half of one)
    if (!((travel <= 400.0f * 400.0f || (paired2 && camera_sweep(last, before, before2, travel))) && turn <= 0.16f * 0.16f &&
          (travel > 0.0f || turn > 0.0f))) return false;
    if (!(alignment > 0.0f && alignment * alignment >= 0.95f * length * next_length)) return false;
    for (unsigned i = 0; i < 9; i++) pose[i] += back * (before[i] - pose[i]);
    Cpu draw = *c;
    draw.x[0] = cam;
    draw.x[1] = cam + 8;
    guest_call(&draw, camera_matrix);
    return true;
}

static bool camera_draw_inner(Cpu *c, uint64_t cam, uint64_t draw_scene, uint64_t source, float *pose) {
    // StageScene::drawMain's private copy of the current LookAtCamera.
    // Rebuild the view with sead's evaluator before the world and DLAA consume it.
    static __thread uint64_t scene, camera, tick;
    static __thread float previous[9], older[9];
    static __thread bool half_drawn, was_continuous;
    // (any rate but 120; and every pair of a stereo 3D frame: its two draws must get the one camera, by the lead -
    // the 120 way below gives a tick's first draw the half step and leaves an extra draw - the right eye - at the tick)
    if (vrr_frame || stereo_pair_loop || odyssey_present_hz() != 120) return camera_draw_90(c, cam, draw_scene, source, pose);
    if (extra_draw) {
        half_drawn = draw_scene == scene && source == camera && tick == simulation_tick;
        return false;
    }
    // (the tick before's camera is all it takes. Until 2026-11-25 the in-between draw of that tick had to have been
    // drawn too: after a skipped one - a late frame - the camera was drawn at the tick while every model is drawn
    // half a tick back: 716 of 4,428 gameplay frames with a moving camera in a logged ride, a jitter of the view)
    bool continuous = draw_scene == scene && source == camera && simulation_tick == tick + 1;
    (void)half_drawn;
    half_drawn = false;
    scene = draw_scene;
    camera = source;
    tick = simulation_tick;
    float old[9], older_now[9];
    bool have_older = was_continuous && continuous;
    memcpy(older_now, older, sizeof older_now);
    memcpy(old, previous, sizeof old);
    memcpy(older, previous, sizeof older);
    memcpy(previous, pose, sizeof previous);
    was_continuous = continuous;
    if (!continuous) return false;
    float travel = 0.0f, turn = 0.0f, alignment = 0.0f, length = 0.0f, next_length = 0.0f;
    for (unsigned i = 0; i < 3; i++) {
        float eye_delta = pose[i] - old[i], target_delta = pose[i + 3] - old[i + 3];
        float roll_delta = pose[i + 6] - old[i + 6];
        travel += eye_delta * eye_delta + target_delta * target_delta;
        turn += roll_delta * roll_delta;
        float direction = pose[i + 3] - pose[i];
        float next_direction = old[i + 3] - old[i];
        alignment += direction * next_direction;
        length += direction * direction;
        next_length += next_direction * next_direction;
    }
    // Skip cuts, abrupt changes in roll, and half steps that would reverse the view.
    // (travel: 80 until 2026-11-25 - a quick orbit moves the eye further in a tick, 107 frames in the same ride; a cut
    // to a view within 400 units looking the same way is drawn half way for one frame)
    if (!((travel <= 400.0f * 400.0f || (have_older && camera_sweep(pose, old, older_now, travel))) && turn <= 0.08f * 0.08f &&
          (travel > 0.0f || turn > 0.0f))) return false;
    if (!(alignment > 0.0f && alignment * alignment >= 0.95f * length * next_length)) return false;
    for (unsigned i = 0; i < 9; i++) pose[i] += 0.5f * (old[i] - pose[i]);
    Cpu draw = *c;
    draw.x[0] = cam;
    draw.x[1] = cam + 8;
    guest_call(&draw, camera_matrix);
    return true;
}

// The hook in StageScene::drawMain, where its private copy of the LookAtCamera (sead::Camera: view matrix at +8, eye /
// target / up at +0x38) is made. 1.0.0: the copy at x23, the scene x19, the camera it copies x25. 1.4.1: the copy is on
// the stack at x29 - 0xf0, the scene x19, the camera x0 - and the hook runs one store early: the eye's x and y are
// still in x8 (stur x8, [x29, #-0xb8] comes next), so they are placed in the copy first and handed back through x8.
// (Until 2026-11-20 1.4.1 read 1.0.0's registers - garbage, rejected. With the right ones its camera moved between
// ticks while Mario, then not sampled on 1.4.1, didn't: a doubled Mario. camera_inbetween: the camera moves only where
// the pose is sampled - 1.4.1 too since 2026-11-21.)
// ODYSSEY_LOG_CAMERA=1 (frame pacing tests): each stage draw's camera as drawn - time, extra draw, Mario's lead, tick,
// eye and target, then the same as the game made them (raw: without the in-between camera) ("[camera] ...")
static uint64_t look_at_camera;  // al::getLookAtCamera(const al::IUseCamera *, int)
static bool g_pre_eye;  // (stage_draw) the scene's camera already holds this draw's eye: the copy made from it is done
void odyssey_camera_draw(Cpu *c) {
    if (g_pre_eye) return;
    static int v141 = -1, lg = -1;
    if (v141 < 0) v141 = loader_main_is_v141();
    if (lg < 0) lg = getenv("ODYSSEY_LOG_CAMERA") != NULL;
    bool motion = enabled && odyssey_motion_enabled() && camera_matrix;
    bool stereo = stereo_pair_loop && camera_matrix_any;
    if (!motion && !stereo) return;
    uint64_t cam = v141 ? c->x[29] - 0xf0 : c->x[23];
    uint64_t draw_scene = c->x[19], source = v141 ? c->x[0] : c->x[25];
    if (cam < GUEST_LO || cam >= GUEST_HI - 0x60) return;
    float *pose = (float *)(uintptr_t)(cam + 0x38);
    if (v141) memcpy(pose, &c->x[8], 8);
    float raw[6];
    memcpy(raw, pose, sizeof raw);
    bool changed = motion && camera_inbetween() && camera_draw_inner(c, cam, draw_scene, source, pose);
    // (stereo 3D: this eye's camera - after the in-between camera, so both eyes get the same base pose)
    if (stereo) { odyssey_stereo_camera(c, draw_scene, cam, camera_matrix_any, pose, stereo_eye); changed = true; }
    if (changed && v141) memcpy(&c->x[8], pose, 8);
    if (lg) {  // (and where Mario is drawn: his last tick's position, moved by the lead where his pose is sampled)
        extern bool odyssey_player_position(float p[3]);
        float m[3] = {0, 0, 0};
        if (odyssey_player_position(m) && odyssey_pose_enabled())
            for (int i = 0; i < 3; i++) m[i] += draw_lead * player_step[i];
        LOG("[camera] %.3f %d %.3f %llu %.3f %.3f %.3f %.3f %.3f %.3f raw %.3f %.3f %.3f %.3f %.3f %.3f mario %.3f %.3f %.3f\n",
            plat_now_ns() / 1e6, extra_draw, draw_lead, (unsigned long long)simulation_tick, pose[0], pose[1], pose[2], pose[3],
            pose[4], pose[5], raw[0], raw[1], raw[2], raw[3], raw[4], raw[5], m[0], m[1], m[2]);
    }
}

static void quality_reduce_off(Cpu *c) { (void)c; }  // (dynamic resolution off: the Reduce nerve does nothing)
// ODYSSEY_LOG_QUALITY=1 (dynamic resolution on): each second with Reduce steps, how many - when the game lowers it
static GuestFn original_quality_reduce;

// Mouse camera, direct (#52): CameraPoserFollowLimit::update (the game's usual follow camera; vtable slot 5) adds its
// turn speed for this frame to its horizontal angle. The stick's speed comes eased (an accumulator that hands out half
// of itself each frame: the camera keeps turning after the stick is let go); the mouse's movement is added to that
// frame's speed as it is - the camera turns exactly as far as the mouse moved, at once. Vertically the stick moves a
// target the angle eases to (the holder at +0x150 / 1.4.1 +0x158: angle +0xc0, target +0xc4); the mouse moves both,
// within the stick's own limits (-35..85 degrees, measured: the game clamps only what the stick does).
// (input.c input_mouse_direct; ODYSSEY_MOUSE_DIRECT=0: through the stick as before; ODYSSEY_LOG_FOLLOW=1: the angles)
// The first-person view facing the way Mario looks (Controls: "First-person view starts", #118). The game starts
// al::CameraPoserSubjective looking the way the camera did (start: the last camera's look direction as its angle),
// unless a start angle was set for it (al::setSubjectiveCameraStartAngleH: a flag and the angle in degrees, 1.0.0
// +0x180 / +0x184, 1.4.1 +0x188 / +0x18c). Here that angle is Mario's own facing - his pose keeper's rotation
// (player_movement keeps the actor) - for the posers nothing else set one for.
static GuestFn original_subjective_start;
static uint32_t subjective_flag_off;  // (the angle: 4 bytes after)
static _Atomic uint64_t g_player_actor;
uint64_t odyssey_test_player_actor(void) { return atomic_load(&g_player_actor); }
static void subjective_start(Cpu *c) {
    uint64_t self = c->x[0], actor = atomic_load(&g_player_actor);
    static uint64_t ours[8];
    static int nours;
    bool mine = false;
    for (int i = 0; i < nours; i++) mine |= ours[i] == self;
    uint8_t *flag = (uint8_t *)(uintptr_t)(self + subjective_flag_off);
    if (g_settings.first_person_mario && actor >= GUEST_LO && actor < GUEST_HI - 0x58 && (mine || !*flag)) {
        uint64_t keeper = *(uint64_t *)(uintptr_t)(actor + 0x50);
        if (keeper >= GUEST_LO && keeper < GUEST_HI - 0x40) {
            const float *q = (const float *)(uintptr_t)(keeper + 0x14);  // (sead::Quatf x y z w)
            float n = q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3];
            if (n > 0.9f && n < 1.1f) {
                // his front: the rotation's +Z
                float fx = 2 * (q[0] * q[2] + q[3] * q[1]), fz = 1 - 2 * (q[0] * q[0] + q[1] * q[1]);
                float deg = atan2f(fx, fz) * 57.29578f;
                *flag = 1;
                memcpy(flag + 4, &deg, 4);
                if (!mine && nours < 8) ours[nours++] = self;
                static int nlog;
                if (nlog++ < 8) LOG("[camera] first-person view starts at Mario's facing: %.1f degrees\n", deg);
            }
        }
    } else if (mine && !g_settings.first_person_mario) *flag = 0;  // (the option turned off: as the game)
    original_subjective_start(c);
}

// The pause menu's Mario and Cappy at 16:10 / 4:3 with "Narrow picture view" Full width (#112): the menu places their
// model where a HUD position (310, -960: far below the screen's bottom edge) lies in the 3D view
// (StageSceneStatePauseMenu::updatePlayerPose -> al::calcWorldPosFromLayoutPos, both called directly: not hookable
// here). That view is taller there (its field of view widened: odyssey_wide.c), so the same position lay lower and the
// model sank and shrank. While the pause menu is up (its state's appear .. kill, virtual: hookable) the view is not
// widened (odyssey_wide_camera asks odyssey_pause_menu_open): the menu looks as with Cropped sides, where the model is
// in its place.
//
// Up means its state is being updated, not just "appeared and not killed": a save loaded from the menu's Options takes
// the whole scene down with the menu still up, without its kill, and the next scene counted as paused - its sides cut,
// through all of a new game's opening (#289).
static GuestFn original_pause_appear, original_pause_kill, original_state_update;
static _Atomic uint64_t pause_menu_state, pause_menu_seen_ns;  // (the open menu's state, and its last update)
bool odyssey_pause_menu_open(void) {
    return atomic_load(&pause_menu_state) && plat_now_ns() - atomic_load(&pause_menu_seen_ns) < 250000000ull;
}
static void pause_appear(Cpu *c) {
    atomic_store(&pause_menu_seen_ns, plat_now_ns());
    atomic_store(&pause_menu_state, c->x[0]);
    original_pause_appear(c);
}
static void pause_kill(Cpu *c) { atomic_store(&pause_menu_state, 0); original_pause_kill(c); }
static void state_update(Cpu *c) {  // al::NerveStateBase::update: every state's
    if (c->x[0] == atomic_load_explicit(&pause_menu_state, memory_order_relaxed)) atomic_store(&pause_menu_seen_ns, plat_now_ns());
    original_state_update(c);
}
void odyssey_pause_menu_forget(void) { atomic_store(&pause_menu_state, 0); }  // (odyssey_warp.c: a new scene's init)

static GuestFn original_follow_update;
static uint32_t follow_speed_off, follow_angle_off, follow_vholder_off;  // (1.0.0: 0x1e4 / 0x1b8 / 0x150; 1.4.1: +8)
extern bool input_mouse_direct(float *dh, float *dv);
extern float input_stick_boost(void);  // (input.c: Stick speed above 100%, past the stick's full tilt)
static float follow_boost = 1;         // eased, as the game eases the stick's own speed
static float follow_mouse_dh, follow_mouse_dv;  // what the mouse turned since follow_movement last looked
static void follow_update(Cpu *c) {
    uint64_t self = c->x[0];
    float dh = 0, dv = 0;
    float *speed = (float *)(uintptr_t)(self + follow_speed_off), speed_own = *speed, speed_given = speed_own;
    bool mouse = input_mouse_direct(&dh, &dv);
    extern bool input_mouse_has_camera(void);
    bool hold = g_settings.mouse_no_recenter && input_mouse_has_camera();
    {   // (a recording being made or replayed: odyssey_ride.c)
        uint64_t vh = *(uint64_t *)(uintptr_t)(self + follow_vholder_off);
        float *v = vh > 0x7000000000ull ? (float *)(uintptr_t)(vh + 0xc0) : NULL;
        odyssey_ride_camera((float *)(uintptr_t)(self + follow_angle_off), speed, v, v ? v + 1 : NULL);
        speed_own = speed_given = *speed;
        odyssey_ride_mouse(&mouse, &dh, &dv, &hold);
    }
    follow_boost += (input_stick_boost() - follow_boost) * 0.5f;
    if (follow_boost > 1.01f) *speed = speed_given = speed_own * follow_boost;
    if (mouse) {
        *speed = speed_given = speed_given + dh;
        uint64_t holder = *(uint64_t *)(uintptr_t)(self + follow_vholder_off);
        if (dv != 0 && holder > 0x7000000000ull) {
            float *angle = (float *)(uintptr_t)(holder + 0xc0), *target = (float *)(uintptr_t)(holder + 0xc4);
            const float lo = -35, hi = 85;
            float t = *target + dv;
            if (dv < 0 && t < lo) t = *target < lo ? *target : lo;  // (never further out than it already is)
            if (dv > 0 && t > hi) t = *target > hi ? *target : hi;
            *angle += t - *target;
            follow_mouse_dv += t - *target;
            *target = t;
        }
        follow_mouse_dh += dh;
    }
    static int lg = -1;
    if (lg < 0) lg = getenv("ODYSSEY_LOG_FOLLOW") != NULL;
    if (lg) {
        static unsigned n;
        uint64_t holder = *(uint64_t *)(uintptr_t)(self + follow_vholder_off);
        if (n++ % 10 == 0 && holder > 0x7000000000ull)
            LOG("[follow] angle H %.2f (speed %.3f), V %.2f (target %.2f), mouse %.3f %.3f\n",
                *(float *)(uintptr_t)(self + follow_angle_off), *(float *)(uintptr_t)(self + follow_speed_off),
                *(float *)(uintptr_t)(holder + 0xc0), *(float *)(uintptr_t)(holder + 0xc4), dh, dv);
    }
    // No auto-centring with the mouse (Controls: "Mouse camera stays where you put it", #88): while the mouse has the
    // camera and the right stick is at rest, the follow camera turns only as far as the mouse moved - its own turning
    // behind Mario as he walks (updateInputOrSubTargetTurnH) and its return to a level view are undone each update.
    uint64_t holder = hold ? *(uint64_t *)(uintptr_t)(self + follow_vholder_off) : 0;
    float h0 = 0, v0 = 0, vt0 = 0;
    if (hold) {
        h0 = *(float *)(uintptr_t)(self + follow_angle_off);
        if (holder > 0x7000000000ull) v0 = *(float *)(uintptr_t)(holder + 0xc0), vt0 = *(float *)(uintptr_t)(holder + 0xc4);
    }
    original_follow_update(c);
    // The mouse's part was for this update only: the speed goes back to the game's own. Most of the poser's modes work
    // it out anew each time, but the one that follows a track (exeFollowRail: the Bound Bowl race) eases it from the
    // last one, so the mouse's movements added up there - a second of normal movement spun the camera at 80 degrees a
    // frame for 6 s (#283).
    if (speed_given != speed_own && *speed == speed_given) *speed = speed_own;  // (the stick's boost likewise)
    if (hold) {
        *(float *)(uintptr_t)(self + follow_angle_off) = h0 + dh;
        *(float *)(uintptr_t)(self + follow_speed_off) = 0;
        if (holder > 0x7000000000ull) *(float *)(uintptr_t)(holder + 0xc0) = v0, *(float *)(uintptr_t)(holder + 0xc4) = vt0;
    }
}
// ... and around the poser's whole movement (its nerves turn and level the camera outside update: exeFollow's turn behind
// Mario, exeResetAngle): the angles are put back to where they were, plus what the mouse turned meanwhile
static GuestFn original_follow_movement;
static void follow_movement(Cpu *c) {
    extern bool input_mouse_has_camera(void);
    uint64_t self = c->x[0];
    bool hold = g_settings.mouse_no_recenter && input_mouse_has_camera();
    odyssey_ride_hold(&hold);
    // (the stick's boost up and down: the game moved the target, here it goes the rest of the way. Only while the target
    // keeps moving the same way: at the game's own limit it is put back, and that isn't the stick)
    bool fast = !hold && follow_boost > 1.01f;
    static float last_dv;
    uint64_t holder = hold || fast ? *(uint64_t *)(uintptr_t)(self + follow_vholder_off) : 0;
    float *target = fast && holder > 0x7000000000ull ? (float *)(uintptr_t)(holder + 0xc4) : NULL, target_was = target ? *target : 0;
    float h0 = 0, v0 = 0, vt0 = 0;
    if (hold) {
        h0 = *(float *)(uintptr_t)(self + follow_angle_off);
        if (holder > 0x7000000000ull) v0 = *(float *)(uintptr_t)(holder + 0xc0), vt0 = *(float *)(uintptr_t)(holder + 0xc4);
    }
    follow_mouse_dh = follow_mouse_dv = 0;
    original_follow_movement(c);
    float dv = target ? *target - target_was : 0;
    if (dv * last_dv > 0 && fabsf(dv) < 6) {  // (degrees a tick: more is a snap to another view)
        const float lo = -35, hi = 85;  // (the stick's own limits: follow_update)
        float t = *target + dv * (follow_boost - 1);
        *target = dv < 0 ? (t < lo ? fminf(*target, lo) : t) : (t > hi ? fmaxf(*target, hi) : t);
    }
    last_dv = dv;
    if (hold) {
        *(float *)(uintptr_t)(self + follow_angle_off) = h0 + follow_mouse_dh;
        if (holder > 0x7000000000ull)
            *(float *)(uintptr_t)(holder + 0xc0) = v0 + follow_mouse_dv, *(float *)(uintptr_t)(holder + 0xc4) = vt0 + follow_mouse_dv;
    }
}
// The HUD at the output resolution (nvn/vulkan/exec.c "HUD layer"): nn::ui2d::Layout::Draw(DrawInfo&, gfx::CommandBuffer&)
// draws one layout - the HUD, menus, wipes - into the command buffer (the gfx one holds its NVNcommandBuffer* at +0xb8,
// both builds); its draws are marked there, so the renderer can draw them at the window's resolution after the scene
// was upscaled (DLSS / FSR / XeSS, a lower internal resolution) instead of upscaling them with it.
// ODYSSEY_HUD_MARKS=0: not marked.
static GuestFn original_layout_draw;
static _Atomic uint64_t boot_layout_ns;  // (boot_intro, Skip the start-up controller screen) its last call
static uint64_t boot_layout;             // the controller screen's layout (BootLoading, drawn while it runs)
static void layout_draw(Cpu *c) {
    {   // Skip the start-up controller screen: not drawn at all (black until the title) - the timer skip alone left it
        // up for as long as the first load takes (owner 2026-11-16: a second or more)
        uint64_t b = atomic_load(&boot_layout_ns), lay = c->x[0];
        if (b && plat_now_ns() - b < 3000000000ull && lay) {
            const char *name = *(const char **)(uintptr_t)(lay + 0x30);
            if (!boot_layout && name && (uintptr_t)name > 0x7000000000ull && !strcmp(name, "BootLoading")) boot_layout = lay;
            if (lay == boot_layout) return;
        }
    }
    if (g_settings.snapshot_clean && c->x[0]) {  // Clean Snapshot Mode: its frame and button guide not drawn (#243, kertel1991)
        const char *name = *(const char **)(uintptr_t)(c->x[0] + 0x30);
        if (name && (uintptr_t)name > 0x7000000000ull && !strncmp(name, "ControllerGuideSnapShot", 23)) return;
    }
    if (!g_settings.tutorial_videos && c->x[0]) {  // Tutorial videos (Display, #335): not drawn, as the play guide's text stays
        const char *name = *(const char **)(uintptr_t)(c->x[0] + 0x30);
        if (name && (uintptr_t)name > 0x7000000000ull && !strncmp(name, "PlayGuideMovie", 14)) return;
    }
    extern void odyssey_wide_layout(uint64_t di);
    if (c->x[1]) odyssey_wide_layout(c->x[1]);
    static _Thread_local int depth;
    uint64_t ncb = c->x[2] ? *(uint64_t *)(uintptr_t)(c->x[2] + 0xb8) : 0;
    static int lg = -1;
    if (lg < 0) lg = getenv("ODYSSEY_LOG_LAYOUTS") != NULL;
    if (lg) {  // (probe) the layout, its root pane's fields and the strings its pointers lead to
        static uint64_t seen[256]; static int ns; static unsigned calls;
        uint64_t lay = c->x[0];
        bool known = false;
        for (int i = 0; i < ns; i++) known |= seen[i] == lay;
        if (!known && ns < 256) {
            seen[ns++] = lay;
            uint64_t root = *(uint64_t *)(uintptr_t)(lay + 0x18);
            char line[1024]; int n = snprintf(line, sizeof line, "[layout] %llx root %llx di %llx (y scale %g):", (unsigned long long)lay,
                                              (unsigned long long)root, (unsigned long long)c->x[1],
                                              c->x[1] ? *(float *)(uintptr_t)(c->x[1] + 0x14 + 16) : 0.0f);
            for (int o = 0x20; o < 0x70 && root; o += 4) n += snprintf(line + n, sizeof line - n, " %g", *(float *)(uintptr_t)(root + o));
            for (int o = 0; o < 0x80 && n < 900; o += 8) {
                uint64_t q = *(uint64_t *)(uintptr_t)(lay + o);
                if (q > 0x7000000000ull && q < 0x7fffffffffull) {
                    const char *str = (const char *)(uintptr_t)q; int k = 0;
                    while (k < 40 && str[k] >= 32 && str[k] < 127) k++;
                    if (k >= 4 && !str[k]) n += snprintf(line + n, sizeof line - n, " +%x'%s'", o, str);
                }
            }
            for (int o = 0x80; o < 0xa0 && root; o++) if (*(char *)(uintptr_t)(root + o) >= 'A') { n += snprintf(line + n, sizeof line - n, " pane@%x'%.24s'", o, (char *)(uintptr_t)(root + o)); break; }
            LOG("%s\n", line);
        }
        (void)calls;
    }
    // Anchored to the screen (the HUD: its counters, gauges, guides; a menu or message too - it covers the middle, the
    // renderer leaves it): the root pane (Layout +0x18) untranslated (+0x30) and the screen's size (+0x50) - not those
    // that follow something in the world (BalloonIcon: the root pane moved to it). The mini map's player marker
    // (MapMiniPlayer, a layout of its own placed on the map) goes with the map. Name: Layout +0x30.
    uint64_t lay = c->x[0], anchored = 0;
    uint64_t root = lay ? *(uint64_t *)(uintptr_t)(lay + 0x18) : 0;
    if (root) {
        const float *rp = (const float *)(uintptr_t)root;
        const char *name = *(const char **)(uintptr_t)(lay + 0x30);
        // (only the HUD's own layouts, by name: a menu's (the title's "Menu") sat on one side too, and moved away
        // from a logo another layout draws under it - the logo twice; owner 2026-11-16)
        bool named = name && (uintptr_t)name > 0x7000000000ull;
        bool map = named && !strncmp(name, "MapMini", 7);
        bool hud = named && (!strncmp(name, "Counter", 7) || !strncmp(name, "PlayGuide", 9) || !strncmp(name, "SaveMessage", 11));
        if (map || (hud && rp[12] == 0 && rp[13] == 0)) anchored = map ? 1 : lay;  // (the map's pieces: one id)
        (void)rp;
    }
    if (!depth++) nvn_ui_mark(c, ncb, 1, anchored);
    original_layout_draw(c);
    if (!--depth) nvn_ui_mark(c, ncb, 0, 0);
}
static void quality_reduce_log(Cpu *c) {
    static uint64_t window, n;
    uint64_t now = plat_now_ns();
    if (now - window > 1000000000ull) {
        if (n) LOG("[quality] %llu Reduce steps in the last second\n", (unsigned long long)n);
        window = now, n = 0;
    }
    n++;
    original_quality_reduce(c);
}

static void boot_intro(Cpu *c) {
    // HakoniwaStateBootLoadData::exeBootLayout starts controller setup on step zero.
    // Its transition requires both step > 540 and the asynchronous loader to be ready.
    int32_t *step = (int32_t *)(uintptr_t)(c->x[1] + 0x18);  // al::NerveKeeper::mStep
    bool first = *step == 0;
    atomic_store(&boot_layout_ns, plat_now_ns());  // (layout_draw: its screen not drawn)
    original_boot_intro(c);
    if (first && *step == 0) {
        *step = 540;  // NerveKeeper::update increments after this callback returns.
        LOG("[boot] skipped the controller instructions timer\n");
    }
}

// The gameplay tick (60 Hz) a vsync (90 or 120 Hz) falls in: a loop in the same one as the last draws only. A loop that
// comes two or three ticks on (a late frame) runs the next tick only, and the loops after it catch up the rest, so a
// device that can't hold the draw rate keeps gameplay at its 60 (the Steam Deck at 90 in Cap Kingdom, ~80 draws a
// second: 111-115 ticks in 2 s without this - the game itself 5% slow). Further behind (a load, a stall): dropped.
static uint64_t gameplay_slot(uint64_t vsync, uint64_t hz) {
    uint64_t slot = vsync * 60 / hz;
    if (last_logic_slot != UINT64_MAX && slot > last_logic_slot + 1 && slot <= last_logic_slot + 3) slot = last_logic_slot + 1;
    return slot;
}

static void framework_calc(Cpu *c) {
    // The method tree polls controllers before GameSystem::movement. Decide the tick
    // before either runs, so a draw-only iteration cannot consume a button edge.
    // ODYSSEY_NATIVE_120_STRICT=1 (tests): gameplay ticks and extra draws strictly alternate, whatever the time -
    // a frame series saved to disk (seconds per frame) shows each extra draw next to its gameplay frame
    static int strict = -1;
    if (strict < 0) strict = getenv("ODYSSEY_NATIVE_120_STRICT") != NULL;
    // A loop's own work (its time minus what it spent blocked: the present's vsync wait) - what an extra draw costs
    extern __thread uint64_t g_blocked_ns;
    static uint64_t prev_ns, prev_blocked, work_ns;
    uint64_t now = plat_now_ns(), blocked = g_blocked_ns;
    if (prev_ns && now - prev_ns < 100000000ull) {
        uint64_t w = now - prev_ns - (blocked - prev_blocked < now - prev_ns ? blocked - prev_blocked : 0);
        work_ns = work_ns ? (w > work_ns ? w : (work_ns * 7 + w) / 8) : w;  // (rises at once, falls slowly)
#ifndef __APPLE__  // (the adaptive frame rate's input: vulkan/device.c - the Metal renderer has none)
        extern _Atomic uint64_t g_native_work_ns;
        atomic_store(&g_native_work_ns, work_ns);
#endif
    }
    uint64_t hz = (uint64_t)odyssey_native_hz(), vsync = nvn_frame_count();
    static uint64_t previous_hz;
    if (hz != previous_hz) {
        // Counts are still monotonic when VI changes period; their mapping to
        // gameplay slots is not. A rate change starts a fresh cadence pair.
        last_logic_slot = UINT64_MAX;
        extra_draw = false;
        if (trace) LOG("[native-120] effective cadence %llu Hz\n", (unsigned long long)hz);
        previous_hz = hz;
    }
    // (stereo 3D: two loops a picture, one per eye; slots and leads go by the left eye's loop - its vsync, at the
    // loops' own rate, which needn't be even: 165 loops are 82.5 pairs. The second loop of a pair is always an extra
    // draw; a tick comes with the first of a new picture.)
    stereo_pair_loop = odyssey_stereo_pairs() && hz >= 120;
    // The eyes alternate strictly, loop by loop: a pair is never broken by a slow loop (one that misses a vsync - a
    // GPU-bound frame - would otherwise leave a left eye without its right and the frame shows flat, every other frame
    // at 8K). A slow PC shows fewer pairs a second instead, as a 2D frame rate drops. The right eye's loop is always an
    // extra draw of its left's visual frame (the same tick, slot and lead); the gameplay tick comes with a left eye
    // whose vsync pair is a new one.
    static int last_eye = 1;
    static uint64_t pair_vis;
    stereo_eye = stereo_pair_loop ? (last_eye == 1 ? 0 : 1) : 0;
    last_eye = stereo_pair_loop ? stereo_eye : 1;
    uint64_t vis = vsync, vhz = hz;
    if (stereo_pair_loop && stereo_eye == 1) vis = pair_vis;
    else pair_vis = vis;
    uint64_t slot = stereo_pair_loop && stereo_eye == 1 ? last_logic_slot : gameplay_slot(vis, vhz);
    static bool vis_extra;  // this visual frame is an extra one (no gameplay tick in it): decided at its first draw
    if (!(stereo_pair_loop && stereo_eye == 1)) vis_extra = slot == last_logic_slot;
    extra_draw = enabled && (strict && !stereo_pair_loop ? !extra_draw : vis_extra || stereo_eye == 1);
    // A scene whose draw isn't prepared for extra draws (unprepared_scene) never gets one. Its rate is the game's own 60,
    // but two loops can still fall into one vsync's count - the one after a late frame - and the second was drawn as an
    // extra one: the last draw's temporary textures still handed out, the next one refused, and the game reads it all the
    // same: the ending's rare crash above 60 FPS (EndingScene::drawMain, 0x20: #358, #410), forced with
    // ODYSSEY_NATIVE_120_STRICT=1. Such a loop is a whole one, as in the game itself. ODYSSEY_EXTRA_GUARD=0: as before.
    static int guard = -1;
    if (guard < 0) { const char *e = getenv("ODYSSEY_EXTRA_GUARD"); guard = !e || atoi(e) != 0; }
    if (guard && extra_draw && !stereo_pair_loop && unprepared_scene()) {
        static unsigned kept;
        if (kept++ < 5) LOG("[native-120] no extra draw in a scene that isn't prepared for one (draw %llu)\n", (unsigned long long)draws);
        extra_draw = false;
    }
    // Normal play only. Preserve the game's scene warm-up, 60 Hz fallbacks,
    // explicit test cadences, stereo pairs and the original lower-rate modes.
    static int adapt = -1;
    if (adapt < 0) {
        const char *e = getenv("ODYSSEY_NATIVE_120_ADAPT");
        adapt = e && atoi(e) != 0;  // (off unless asked: measured at 4K without it, the Cascade Kingdom held 119-120 FPS;
        // with it the busy parts ran at 95-110)
    }
    bool requested = vrr_override < 0 ? g_settings.vrr_pacing : vrr_override != 0;
    bool use_vrr = requested && hz == 120 && !strict && !adapt && !odyssey_stereo_on() &&
                   g_settings.frame_gen == FG_OFF && !g_settings.adaptive_fps && stage_draw_ns &&
                   now - stage_draw_ns < 100000000 && !menu_is_open();
    if (use_vrr != vrr_frame) {
        LOG("[vrr] %s at draw %llu\n", use_vrr ? "continuous pacing, 120 FPS ceiling" : "original pacing",
            (unsigned long long)draws);
        vrr_frame = use_vrr;
    }
    float vrr_lead = 0;
    if (use_vrr) extra_draw = !vrr_sample(&vrr, now, &vrr_lead);
    else vrr = (VrrClock){0};
    // An extra draw only when it ends before the next gameplay tick is due: one that runs past it delays that tick's
    // frame, and in busy scenes (4K at the Cascade waterfall: ~13 ms a loop) gameplay frames then came 13 / 26 ms
    // apart - uneven motion. Then the loop waits for the tick instead (steady 60 there, 120 wherever it fits).
    // ODYSSEY_NATIVE_120_ADAPT=1 turns this on.
    if (extra_draw && !strict && adapt && !stereo_pair_loop && last_logic_slot != UINT64_MAX) {
        uint64_t tick = ((last_logic_slot + 1) * hz + 59) / 60;  // (the first vsync of the next tick)
        uint64_t due = vi_vsync_time(tick);
        if (now + work_ns + work_ns / 8 + 500000 > due) {
            static uint64_t waits;
            if (trace && !(waits++ % 120)) LOG("[native-120] gameplay tick due in %.1f ms, a loop takes %.1f: waiting (%llu)\n",
                                                (double)(due > now ? due - now : 0) / 1e6, work_ns / 1e6, (unsigned long long)waits);
            uint64_t t0 = plat_now_ns();
            kernel_block_begin();  // (the core's other threads run meanwhile)
            vi_wait_vsync(tick);
            kernel_gate_reenter();  // (guest code runs next, from this hook)
            g_blocked_ns += plat_now_ns() - t0;
            vsync = nvn_frame_count();
            slot = gameplay_slot(vsync, hz);
            extra_draw = slot == last_logic_slot;
            blocked = g_blocked_ns;
            now = plat_now_ns();
        }
    }
    prev_ns = now, prev_blocked = blocked;
    last_logic_slot = slot;
    // 90: how far this loop's vsync is past its tick (0, 1/3 or 2/3; more when catching up), less 1/6: Mario 1/6 of a
    // tick behind that, the camera 2/3 - so that Mario never goes more than half a tick past the last tick, nor the
    // camera past it
    // Any other rate (72 .. 240) the same way: this vsync's fraction of a tick less (the largest fraction - 1/2), so
    // the leads run evenly from below the last tick up to half a tick past it, a vsync's time apart (240: -1/4, 0,
    // 1/4, 1/2; 144: -5/12 .. 1/2 in twelfths; 72: -1/3 .. 1/2), the camera always half a tick behind Mario
    // (pairs: a picture every second loop - the fractions are steps of gcd(hz, 120) / hz, and 240 loops are 120's case)
    if (use_vrr) draw_lead = vrr_lead + 0.5f;  // before the common camera/pose shift below
    else if (vhz != (stereo_pair_loop ? 240u : 120u) && !strict) {
        uint64_t g = vhz, b = stereo_pair_loop ? 120 : 60;
        while (b) { uint64_t t = g % b; g = b; b = t; }  // (gcd: the fractions are steps of g / hz)
        float past = (float)(vis * 60 / vhz - slot) + (float)(vis * 60 % vhz) / (float)vhz;
        float c0 = (float)(vhz - g) / (float)vhz - 0.5f;
        draw_lead = past - c0 > 0.5f ? 0.5f : past - c0;
    } else draw_lead = (stereo_pair_loop ? vis_extra : extra_draw) ? 0.5f : 0.0f;
    if (stereo_pair_loop && vhz == 120) draw_lead = 0.5f;  // (the pair at the tick: 0 after the shift below, as at 60)
    {
        static int got;
        // (-1/2 since 2026-11-25: every draw shows Mario and the other characters at the camera's own time, between
        // the last two ticks - interpolated (odyssey_pose.c blend), never ahead of the last tick. Before, they were
        // drawn half a tick ahead of the camera by prediction. ODYSSEY_LEAD_SHIFT=0: as before.)
        if (!got) { got = 1; const char *e = getenv("ODYSSEY_LEAD_SHIFT"); lead_shift = e ? (float)atof(e) : -0.5f; }
        if (enabled) draw_lead += lead_shift;
    }
    if (ENV_ON("ODYSSEY_TIMING_LOG"))
        LOG("[drawtime] %.3f %d %d %lld %.6f %llu\n", now / 1e6, vrr_frame, extra_draw, (long long)vrr.phase,
            draw_lead, (unsigned long long)simulation_tick);
    // Private timing experiment, separate from the 90/120 rendering mode.
    // Repeat complete fixed updates, never a larger physics timestep. Keep
    // loading, non-stage scenes and the host settings menu on stock timing.
    extern bool odyssey_scene_cadence_warming(void);
    int cap_hz = settings_game_hz();
    bool low_cap = cap_hz < 60;
    bool active = (low_cap || (recover_60 && cap_hz == 60)) && stage_draw_ns && now - stage_draw_ns < 200000000ull &&
                  !menu_is_open() && !odyssey_scene_cadence_warming();
    unsigned steps = gameplay_clock_steps(&recovery_clock, nvn_frame_time(), active);
    uint64_t framework = c->x[0];
    for (unsigned i = 0; i < steps; i++) {
        c->x[0] = framework;
        if (steps > 1 && i == 0) input_native_tick_begin();
        original_framework_calc(c);
        if (steps > 1 && i == 0) input_native_tick_end();
    }
}

static void controller_calc(Cpu *c) {
    if (enabled && extra_draw) return;
    if (!enabled) { if (recover_60) controller_ticks++; original_controller_calc(c); return; }
    controller_ticks++;
    input_native_tick_begin();
    original_controller_calc(c);
    input_native_tick_end();
}

static void game_movement(Cpu *c) {
    if (enabled && extra_draw) return;
    logic_ticks++;
    simulation_tick++;
    bool sample = enabled && odyssey_pose_enabled();
    if (sample) odyssey_pose_begin();
    else odyssey_pose_forget();
    original_game_movement(c);
    if (sample) odyssey_pose_end(simulation_tick);
}

// A second draw needs its own graphics preparation even when gameplay has not advanced: without it the dynamic
// texture allocator still holds the last draw's allocations and the depth shadow map's alloc faults (a stage, and
// the Odyssey's flight between kingdoms: DemoChangeWorldScene, DepthShadowMapDirector::drawToMask).
// (The allocator is reset for every extra draw, whatever scene draws: proc_draw. The title screen's TitleMenuScene,
// which draws the kingdom behind its menu, had no reset and faulted there - #72, 1.0.0 at 180 FPS. The scene hooks
// add the scene's own preparation.)
static void allocator_extra_draw(Cpu *c) {
    uint64_t allocator = *(const uint64_t *)(uintptr_t)texture_allocator;
    if (!allocator || !texture_calc) return;
    Cpu graphics = *c;
    graphics.x[0] = allocator;
    guest_call(&graphics, texture_calc);
}
static void prepare_extra_draw(Cpu *c, const char *what, bool *logged) {
    Cpu graphics = *c;
    graphics.x[0] = c->x[0];
    guest_call(&graphics, prepare_graphics);
    if (trace && !*logged) {
        LOG("[native-120] prepared graphics for an extra %s draw\n", what);
        *logged = true;
    }
}

// Stereo 3D in a stage: the scene's own camera is placed for the draw's eye BEFORE the game's graphics preparation
// (al::updateGraphicsPrev), and that preparation runs for both eyes - the tick's own run of it saw the game's camera.
// Some of what a stage draws takes its view from there instead of from the draw's camera: the water's surface has a
// view-projection of its own (its uniform block 13, filled by the preparation from the scene's camera), so with the
// eye placed in StageScene::drawMain's copy alone (the hook, odyssey_camera_draw - how it was until 2026-12-19) the
// whole surface was drawn from the one camera for both eyes: its waves stood at the same place on the screen in each,
// at the screen's depth, in front of the lake they belong to ("jarring" in the Lake Kingdom). Measured there,
// blocks of fine detail with no disparity where the picture has depth, right after the water's pass: 17-19 before, 1-3.
// In order: the in-between camera (as the hook did it, on the same camera object), the eye, the preparation, the
// shadow director's camera (after the preparation: its update would overwrite it), the draw - whose copy of the
// camera is then the eye's already - and the camera as the game made it back.
// ODYSSEY_STEREO_PRE=0 (tests): the eye in the copy, as before.
static void stage_eye_begin(Cpu *c, uint64_t *cam_out, uint8_t was[0x54], uint8_t view[0x54]) {
    *cam_out = 0;
    static int on = -1;
    if (on < 0) { const char *e = getenv("ODYSSEY_STEREO_PRE"); on = !(e && !atoi(e)); }
    if (!on || !stereo_pair_loop || !camera_matrix_any || !look_at_camera) return;
    uint64_t scene = c->x[0];
    if (scene < GUEST_LO || scene >= GUEST_HI - 0x100) return;
    Cpu probe = *c;
    probe.x[0] = scene + 0x18;  // (the Scene's IUseCamera subobject, view zero)
    probe.x[1] = 0;
    guest_call(&probe, look_at_camera);
    uint64_t cam = probe.x[0];
    if (cam < GUEST_LO || cam >= GUEST_HI - 0x60 || (cam & 3)) return;
    memcpy(was, (const void *)(uintptr_t)(cam + 8), 0x54);
    float *pose = (float *)(uintptr_t)(cam + 0x38);
    if (enabled && odyssey_motion_enabled() && camera_matrix && camera_inbetween()) camera_draw_inner(c, cam, scene, cam, pose);
    memcpy(view, (const void *)(uintptr_t)(cam + 8), 0x54);  // (this picture's camera, both eyes': the shadow map's)
    odyssey_stereo_menu(c, scene);
    odyssey_stereo_camera_only(c, scene, cam, camera_matrix_any, pose, stereo_eye);
    *cam_out = cam;
    g_pre_eye = true;
}

static void stage_draw(Cpu *c) {
    stage_draw_ns=plat_now_ns();
    prepared_scene_drew = true;
    static bool logged;
    static uint64_t last_stage;
    uint64_t eye_cam;
    uint8_t cam_was[0x54], cam_view[0x54];
    stage_eye_begin(c, &eye_cam, cam_was, cam_view);
    if (enabled && extra_draw) {
        if (c->x[0] == last_stage && odyssey_pose_enabled() && draw_lead != 0.0f) odyssey_pose_draw(c, draw_lead);
        prepare_extra_draw(c, "stage", &logged);
    } else {
        last_stage = enabled ? c->x[0] : 0;
        if (last_stage && odyssey_pose_enabled()) odyssey_pose_effects(last_stage);
        // (90: the gameplay frames are between ticks too)
        if (last_stage && draw_lead != 0.0f && odyssey_pose_enabled()) odyssey_pose_draw(c, draw_lead);
        if (eye_cam) {
            // (This preparation is one more than the game makes in a tick, and the game keeps what a preparation
            // writes for the draw - the water surface's view-projection block - in two buffers, written in turn. The
            // tick's own preparation took one; this one takes the other - the one the previous picture's right eye
            // was drawn from, and the render thread may still be a draw behind (rq_present_throttle: one frame at
            // most): the right eye's water then came out with the left eye's matrices in some frames, a shimmer on
            // every water surface in the right eye - 4 to 8 of 40 consecutive frames at the Seaside Kingdom's sea.
            // So: the lists queued so far are run first. The tick's logic has just run meanwhile; there is seldom
            // anything to wait for.)
            if (rq_enabled()) rq_drain();
            static bool logged_left;
            prepare_extra_draw(c, "stage (the left eye's)", &logged_left);
        }
    }
    if (eye_cam) odyssey_stereo_shadow_fit(c->x[0], eye_cam, cam_view), odyssey_stereo_mirror(c, c->x[0]);
    original_stage_draw(c);
    if (eye_cam) memcpy((void *)(uintptr_t)(eye_cam + 8), cam_was, sizeof cam_was);
    g_pre_eye = false;
}

// Stereo 3D in the scenes that hand their own camera straight to the view renderer (the Odyssey's flight between
// kingdoms: DemoChangeWorldScene; the opening: DemoScene - al::getLookAtCamera(scene, 0) goes to
// al::ViewRenderer::drawView as it is, in both game versions): no copy of the camera to place for an eye, and no hook
// inside. The scene's own camera is placed for this draw's eye before the draw and put back after it - its matrix and
// its eye / target / up (sead::LookAtCamera +8 .. +0x5c). (Until 2026-12-19 these scenes were drawn twice from the one
// camera: pairs, and no depth - "the 3D effect isn't showing up" in the flight to the Lake Kingdom.)
typedef struct { uint64_t cam; uint8_t was[0x54]; } LiveEye;
static void live_eye_begin(Cpu *c, LiveEye *le) {
    le->cam = 0;
    if (!stereo_pair_loop || !camera_matrix_any || !look_at_camera) return;
    uint64_t scene = c->x[0];
    if (scene < GUEST_LO || scene >= GUEST_HI - 0x100) return;
    Cpu probe = *c;
    probe.x[0] = scene + 0x18;  // (the Scene's IUseCamera subobject, view zero)
    probe.x[1] = 0;
    guest_call(&probe, look_at_camera);
    uint64_t cam = probe.x[0];
    if (cam < GUEST_LO || cam >= GUEST_HI - 0x60 || (cam & 3)) return;
    memcpy(le->was, (const void *)(uintptr_t)(cam + 8), sizeof le->was);
    le->cam = cam;
    odyssey_stereo_camera(c, scene, cam, camera_matrix_any, (float *)(uintptr_t)(cam + 0x38), stereo_eye);
    odyssey_stereo_mirror(c, scene);
}
static void live_eye_end(LiveEye *le) {
    if (le->cam) memcpy((void *)(uintptr_t)(le->cam + 8), le->was, sizeof le->was);
}

static void flight_draw(Cpu *c) {
    static bool logged;
    prepared_scene_drew = true;
    if (enabled && extra_draw) prepare_extra_draw(c, "kingdom flight", &logged);
    LiveEye le;
    live_eye_begin(c, &le);
    original_flight_draw(c);
    live_eye_end(&le);
}

static GuestFn original_title_draw;
static void title_draw(Cpu *c) {  // (the title screen's scene: the kingdom drawn behind the menu)
    static bool logged;
    prepared_scene_drew = title_drew = true;
    if (enabled && extra_draw) prepare_extra_draw(c, "title screen", &logged);
    original_title_draw(c);
}

static void demo_draw(Cpu *c) {
    static bool logged;
    // The new-game opening has its own Scene, rather than StageScene. Its extra
    // draw needs the same temporary graphics resources as stages and flights.
    prepared_scene_drew = true;
    if (enabled && extra_draw) prepare_extra_draw(c, "opening cutscene", &logged);
    LiveEye le;
    live_eye_begin(c, &le);
    original_demo_draw(c);
    live_eye_end(&le);
}

// The game's temporary textures (1.4.1: DynamicTextureAllocator, its entries of 0x1d0 bytes at +0xa58, their number at
// +0xa50; an entry's byte 0x191 bit 0: handed out, +0x128 its block of the allocator's 100 MB: place at +8, size at
// +0x18). Without room an entry gets no block and the game reads it all the same: the fault at 0x20 of #358.
// ODYSSEY_LOG_DYNTEX=1 logs the least room left and what stays handed out. Measured 2026-12-21: the whole ending keeps
// 27.5 MB free, at 60 and 120 FPS, with the game's dynamic resolution or without; kingdom changes leave nothing behind.
static bool guest_ok(uint64_t p, uint64_t n) { return p >= GUEST_LO && p < GUEST_HI - n; }
// The four contexts (threads) hand out the same memory: textures for one draw from its start, those kept from one frame
// to the next (context 3) from its end. The game gives up (a null texture: #358) when the two meet, so what counts is
// the room between them.
static void *dyntex_thread(void *a) {
    (void)a;
    extern uint64_t renderer_present_count(void);
    typedef struct { uint64_t pool, size, desc; uint32_t off; } Tex;
    static Tex live[256], again[256];
    static int64_t least = INT64_MAX, recent = INT64_MAX;
    static char recent_what[900];
    static uint64_t recent_frame, said;
    for (;; plat_sleep_until_ns(plat_now_ns() + 30000)) {
        uint64_t al = *(const volatile uint64_t *)(uintptr_t)texture_allocator;
        if (!guest_ok(al, 0x1000)) continue;
        uint64_t kept = *(const volatile uint64_t *)(uintptr_t)(al + 0x30 + 3 * 0x288 + 8);  // (context 3's)
        uint32_t cnt = *(const volatile uint32_t *)(uintptr_t)(al + 0xa50);
        uint64_t e = *(const volatile uint64_t *)(uintptr_t)(al + 0xa58);
        if (cnt > 256 || !guest_ok(e, cnt * 0x1d0ull)) continue;
        // (read twice: a list that changed in between is left out)
        for (int pass = 0; pass < 2; pass++)
            for (uint32_t i = 0; i < cnt; i++) {
                uint64_t t = e + i * 0x1d0ull;
                uint64_t b = (*(const volatile uint8_t *)(uintptr_t)(t + 0x191) & 1) ? *(const volatile uint64_t *)(uintptr_t)(t + 0x128) : 0;
                Tex *x = pass ? &again[i] : &live[i];
                memset(x, 0, sizeof *x);
                if (!guest_ok(b, 0x40)) continue;
                uint64_t ctx = *(const volatile uint64_t *)(uintptr_t)(t + 0x150);
                x->pool = guest_ok(ctx, 16) ? *(const volatile uint64_t *)(uintptr_t)(ctx + 8) : 0;
                x->size = *(const volatile uint64_t *)(uintptr_t)(b + 0x18);
                x->off = *(const volatile uint32_t *)(uintptr_t)(b + 8);
                x->desc = *(const volatile uint64_t *)(uintptr_t)(t + 0x30);
            }
        if (memcmp(live, again, cnt * sizeof live[0])) continue;
        int64_t end = 0, start = 100 << 20;
        bool odd = false;
        for (uint32_t i = 0; i < cnt; i++) {
            if (!live[i].pool) continue;
            if (live[i].size > 20 << 20) odd = true;  // (being cut from the free part just now)
            if (live[i].pool == kept) { if (live[i].off < start) start = live[i].off; }
            else if ((int64_t)(live[i].off + live[i].size) > end) end = (int64_t)(live[i].off + live[i].size);
        }
        uint64_t frame = renderer_present_count();
        if (!odd && start - end < recent) {
            recent = start - end, recent_frame = frame;
            size_t n = 0;
            for (uint32_t i = 0; i < cnt && n < sizeof recent_what - 60; i++)
                if (live[i].pool && live[i].size >= 256 << 10)
                    n += (size_t)snprintf(recent_what + n, sizeof recent_what - n, " %s%ux%u@%.1f+%.1f", live[i].pool == kept ? "kept " : "",
                                          (unsigned)(live[i].desc & 0xffff), (unsigned)(live[i].desc >> 16 & 0xffff),
                                          live[i].off / 1048576.0, live[i].size / 1048576.0);
        }
        if (recent != INT64_MAX && (recent < least - (64 << 10) || frame / 1200 != said)) {
            bool low = recent < least;
            if (low) least = recent;
            LOG("[dyntex] frame %llu: least room %.2f MB%s%s\n", (unsigned long long)recent_frame, recent / 1048576.0,
                low ? " (new low):" : "", low ? recent_what : "");
            if (frame / 1200 != said) said = frame / 1200, recent = INT64_MAX;
        }
    }
    return NULL;
}

// (the same variable: what stays handed out over 60 draws and more, at a draw's start)
static void dyntex_left(void) {
    static int on = -1;
    if (on < 0) on = getenv("ODYSSEY_LOG_DYNTEX") != NULL && texture_allocator;
    uint64_t al = on ? *(const uint64_t *)(uintptr_t)texture_allocator : 0;
    if (!guest_ok(al, 0x1000)) return;
    uint32_t n = *(const uint32_t *)(uintptr_t)(al + 0xa50);
    uint64_t e = *(const uint64_t *)(uintptr_t)(al + 0xa58);
    if (n > 256 || !guest_ok(e, n * 0x1d0ull)) return;
    static struct { uint64_t block; int draws; } held[256];
    extern uint64_t renderer_present_count(void);
    int out = 0;
    bool news = false;
    for (uint32_t i = 0; i < n; i++) {
        const uint8_t *t = (const uint8_t *)(uintptr_t)(e + i * 0x1d0ull);
        uint64_t b = (t[0x191] & 1) ? *(const uint64_t *)(t + 0x128) : 0;
        out += b != 0;
        held[i].draws = b && b == held[i].block ? held[i].draws + 1 : 0;
        held[i].block = b;
        if (held[i].draws != 60) continue;
        news = true;
        uint64_t np = *(const uint64_t *)(t + 0x160);
        LOG("[dyntex] frame %llu entry %u HELD for 60 draws: %u x %u, format %u, name %.40s\n",
            (unsigned long long)renderer_present_count(), i, *(const uint16_t *)(t + 0x30), *(const uint16_t *)(t + 0x32),
            *(const uint16_t *)(t + 0x3a), guest_ok(np, 64) ? (const char *)(uintptr_t)np : "?");
    }
    static int most;
    if (news || out > most) LOG("[dyntex] frame %llu: %d out at a draw's start (%s)\n", (unsigned long long)renderer_present_count(), out, extra_draw ? "extra" : "game's own");
    if (out > most) most = out;
}
static void proc_draw(Cpu *c) {
    if (enabled && extra_draw) allocator_extra_draw(c);
    dyntex_left();
    if (!extra_draw) prepared_scene_drew = title_drew = false;
    // (the renderer is told which of the tick's draws this is, whatever scene draws: vulkan/exec.c renderer_extra_frame)
    if (rq_enabled()) rq_push(RQ_EXTRA_FRAME, NULL, enabled && extra_draw);
    {   // (stereo 3D: which eye this draw is for - 2: a flat draw, shown to both eyes; vulkan/exec.c renderer_stereo_eye)
        extern void renderer_stereo_eye(int eye);
        int eye = stereo_pair_loop ? stereo_eye : 2;
        if (rq_enabled()) rq_push(RQ_STEREO_EYE, NULL, (uint64_t)eye);
        else renderer_stereo_eye(eye);
    }
    original_draw(c);
    odyssey_stereo_draw_end();
    if (!extra_draw) __atomic_store_n(&title_on_show, title_drew, __ATOMIC_RELAXED);
    if (!extra_draw && prepared_scene_drew != last_draw_known) {
        static int nlog;
        if (enabled && nlog++ < 40)
            LOG("[native-120] %s (frame %llu)\n", prepared_scene_drew ? "a prepared scene again: extra draws on" :
                "a scene without extra-draw preparation: its own 60 FPS while it shows", (unsigned long long)renderer_present_count());
        __atomic_store_n(&last_draw_known, prepared_scene_drew, __ATOMIC_RELAXED);
    }
    draws++;
    if (!trace) return;
    uint64_t now = plat_now_ns();
    if (!trace_ns) trace_ns = now;
    if (now - trace_ns < 2000000000ull) return;
    LOG("[native-120] %.3fs, %llu simulation ticks, %llu native draws, %llu controller updates\n", (now - trace_ns) / 1e9,
        (unsigned long long)logic_ticks, (unsigned long long)draws, (unsigned long long)controller_ticks);
    trace_ns = now;
    draws = logic_ticks = controller_ticks = 0;
}

// Mario's position for the performance overlay (runtime/ui/menu.mm): al::LiveActor's pose keeper (+0x50), its
// translation (+8), kept as the floats' bits
static _Atomic uint32_t player_pos[3];
static _Atomic uint64_t player_pos_ns;
bool odyssey_player_position(float p[3]) {
    uint64_t at = atomic_load(&player_pos_ns);
    if (!at || plat_now_ns() - at > 500000000ull) return false;
    for (int i = 0; i < 3; i++) { uint32_t v = atomic_load(&player_pos[i]); memcpy(&p[i], &v, 4); }
    return true;
}

static void player_movement(Cpu *c) {
    static uint64_t updates;
    uint64_t actor = c->x[0];
    odyssey_pose_player(actor);
    atomic_store(&g_player_actor, actor);
    {   // ODYSSEY_TEST_PLACE=<frame>:<x>:<y>:<z>[;...] (tests, any build): from that frame Mario's translation is set
        // there for three ticks, in order - a test's way to a spot far from a stage's start
        static int n = -1, cur, left;
        static struct { unsigned long long frame; float p[3]; } pl[64];
        if (n < 0) {
            n = 0;
            for (const char *q = getenv("ODYSSEY_TEST_PLACE"); q && *q && n < 64; ) {
                if (sscanf(q, "%llu:%f:%f:%f", &pl[n].frame, &pl[n].p[0], &pl[n].p[1], &pl[n].p[2]) == 4) n++;
                q = strchr(q, ';');
                if (q) q++;
            }
        }
        extern uint64_t renderer_present_count(void);
        if (cur < n && !left && renderer_present_count() >= pl[cur].frame) left = 3;
        if (left && actor >= GUEST_LO && actor < GUEST_HI - 0x58) {
            uint64_t keeper = *(const uint64_t *)(uintptr_t)(actor + 0x50);
            if (keeper >= GUEST_LO && keeper < GUEST_HI - 0x14) memcpy((void *)(uintptr_t)(keeper + 8), pl[cur].p, 12);
            if (!--left) { LOG("[test-place] frame %llu: Mario at %.0f %.0f %.0f\n", pl[cur].frame, pl[cur].p[0], pl[cur].p[1], pl[cur].p[2]); cur++; }
        }
    }
    if (actor >= GUEST_LO && actor < GUEST_HI - 0x58) {  // (a recording being made or replayed: odyssey_ride.c)
        uint64_t keeper = *(const uint64_t *)(uintptr_t)(actor + 0x50);
        if (keeper >= GUEST_LO && keeper < GUEST_HI - 0x48) odyssey_ride_player((uint8_t *)(uintptr_t)keeper);
    }
    original_movement(c);
    if (actor >= GUEST_LO && actor < GUEST_HI - 0x58) {
        uint64_t keeper = *(const uint64_t *)(uintptr_t)(actor + 0x50);
        if (keeper >= GUEST_LO && keeper < GUEST_HI - 0x14) {
            for (int i = 0; i < 3; i++) {
                float last, now;
                uint32_t bits = atomic_load(&player_pos[i]);
                memcpy(&last, &bits, 4);
                memcpy(&now, (const void *)(uintptr_t)(keeper + 8 + 4 * i), 4);
                player_step[i] = now - last;
                atomic_store(&player_pos[i], *(const uint32_t *)(uintptr_t)(keeper + 8 + 4 * i));
            }
            atomic_store(&player_pos_ns, plat_now_ns());
        }
    }
    // Private diagnostic placement, enabled only by an explicit test variable.
    // Keep it confined to the verified 1.0.0 pose layout.
    static bool placed;
    extern uint64_t renderer_present_count(void);
    const char *place = getenv("ODYSSEY_TEST_PLAYER_POS");
    if (!placed && place) {
        unsigned long long frame;
        float p[3];
        const Module *main = loader_module("main");
        static const uint8_t v100[8] = {0x3c, 0xa1, 0x2d, 0xfa, 0xaf, 0x9c, 0x82, 0xda};
        if (main && !memcmp(main->build_id, v100, sizeof v100) &&
            sscanf(place, "%llu:%f:%f:%f", &frame, &p[0], &p[1], &p[2]) == 4 && renderer_present_count() >= frame) {
            uint64_t pose = *(const uint64_t *)(uintptr_t)(actor + 0x50);
            if (pose >= GUEST_LO && pose < GUEST_HI - 20) {
                Cpu saved = *c;
                c->x[0] = actor;
                c->sp = (c->sp - 0x400) & ~0xFull;
                uint64_t get = loader_find_symbol("_ZN19PlayerActorHakoniwa15getPlayerPuppetEv");
                uint64_t reset = loader_find_symbol("_ZN12PlayerPuppet13resetPositionERKN4sead7Vector3IfEE");
                if (get && reset) {
                    guest_call(c, get);
                    if (c->x[0]) {
                        c->x[1] = c->sp + 0x200;
                        memcpy((void *)(uintptr_t)c->x[1], p, sizeof p);
                        guest_call(c, reset);
                        placed = true;
                    }
                }
                *c = saved;
                if (placed) LOG("[test-place] frame %llu position %.3f %.3f %.3f\n", frame, p[0], p[1], p[2]);
            }
        }
    }
    if (!trace || ++updates % 15) return;
    // 1.0.0 LiveActor::mPoseKeeper and al::getTrans; read the simulation position after movement.
    uint64_t pose = *(const uint64_t *)(uintptr_t)(actor + 0x50);
    if (!pose) return;
    const float *pos = (const float *)(uintptr_t)(pose + 8);
    LOG("[native-120] player %.3fs tick %llu position %.3f %.3f %.3f\n", plat_now_ns() / 1e9,
        (unsigned long long)updates, pos[0], pos[1], pos[2]);
}

// ---- sead::SZSDecompressor::streamDecomp, native (the game's Yaz0 / SZS decoder)
// The kingdoms' archives are SZS files decoded a chunk at a time by this function - in the recompiled code a byte-by-
// byte state machine several times slower than native. As a kingdom streams in (its first seconds, turning the camera
// to new things) a decoder thread was busy ~96% of the time while the game's main thread waited for it: frames of
// 30-50 ms (the owner's profile, 2026-11-20). The same function in C, from sead's (open-ead/sead
// modules/src/resource/seadSZSDecompressor.cpp: readHeader_, streamDecomp, DecompContext::doCopy), on the same context
// in game memory. ODYSSEY_SZS_NATIVE=0: the recompiled one; ODYSSEY_SZS_VERIFY=1: both, on copies, compared (tests).
typedef struct {
    uint64_t destp;
    int32_t destCount, forceDestCount;
    uint8_t flagMask, flags, packHigh, pad_;
    int32_t step;  // (0 normal, 1 short, 2 long)
    uint16_t lzOffset;
    uint8_t headerSize, pad2_[5];
} SzsCtx;
_Static_assert(sizeof(SzsCtx) == 0x20 && offsetof(SzsCtx, step) == 0x14 && offsetof(SzsCtx, lzOffset) == 0x18 &&
               offsetof(SzsCtx, headerSize) == 0x1a, "sead::SZSDecompressor::DecompContext");
static inline void szs_copy_bytes(uint8_t *d, uint32_t off, uint32_t n) {
    if (off >= n) {
        memcpy(d, d - off, n);
    } else if (off == 1) {
        memset(d, d[-1], n);
    } else if (off >= 8) {
        while (n >= 8) {
            uint64_t tmp;
            memcpy(&tmp, d - off, 8);
            memcpy(d, &tmp, 8);
            d += 8;
            n -= 8;
        }
        while (n--) { *d = *(d - off); d++; }
    } else {
        do { *d = *(d - off); d++; } while (--n != 0);
    }
}
static bool szs_copy(SzsCtx *cx, uint32_t n) {  // (DecompContext::doCopy)
    if ((uint32_t)cx->destCount < n) {
        if (cx->forceDestCount == 0) return false;
        n = (uint32_t)cx->destCount & 0xFFFF;
    }
    cx->destCount -= (int32_t)n;
    uint8_t *d = (uint8_t *)(uintptr_t)cx->destp;
    if (n) { szs_copy_bytes(d, cx->lzOffset, n); d += n; }
    cx->destp = (uint64_t)(uintptr_t)d;
    cx->step = 0;
    return true;
}
static int32_t szs_header(SzsCtx *cx, const uint8_t *src, uint32_t n) {  // (readHeader_)
    int32_t len = 0;
    while (cx->headerSize != 0) {
        cx->headerSize -= 1;
        if (cx->headerSize == 0xF) { if (*src != 0x59) return -1; }
        else if (cx->headerSize == 0xE) { if (*src != 0x61) return -1; }
        else if (cx->headerSize == 0xD) { if (*src != 0x7A) return -1; }
        else if (cx->headerSize == 0xC) { if (*src != 0x30) return -1; }
        else if (7 < cx->headerSize) cx->destCount |= (int32_t)((uint32_t)*src << (cx->headerSize - 8) * 8);
        src++;
        len += 1;
        if (--n == 0 && cx->headerSize != 0) return len;
    }
    if (cx->forceDestCount < 1) return len;
    if (cx->destCount <= cx->forceDestCount) return len;
    cx->destCount = cx->forceDestCount;
    return len;
}
static int32_t szs_stream(SzsCtx *cx, const uint8_t *src, uint32_t n) {  // (streamDecomp)
    if (cx->headerSize != 0) {
        int32_t len = szs_header(cx, src, n);
        if (len < 0) return len;
        n -= (uint32_t)len;
        src += len;
        if (n == 0) return cx->headerSize == 0 ? cx->destCount : -1;
    }
    uint8_t *d = (uint8_t *)(uintptr_t)cx->destp;
    int32_t dc = cx->destCount;
    int32_t fdc = cx->forceDestCount;
    uint8_t mask = cx->flagMask, flags = cx->flags, ph = cx->packHigh;
    int32_t step = cx->step;
    uint16_t lzoff = cx->lzOffset;
    const uint8_t *src_end = src + n;

    // Fast path: process full 8-flag Yaz0 groups in registers while plenty of input & output remain
    // (8 groups * max 273 bytes = 2184 bytes output, max 1 + 8*3 = 25 bytes input).
    // Keep flags/ph/lzoff updated so SzsCtx matches sead::SZSDecompressor bit-for-bit on chunk boundaries.
    while (step == 0 && mask == 0 && dc >= 2184 && (size_t)(src_end - src) >= 26) {
        uint8_t f = *src++;
        flags = f;
        if (f == 0xFF) {
            memcpy(d, src, 8);
            d += 8; src += 8; dc -= 8;
            continue;
        }
        for (int b = 0; b < 8; b++, f <<= 1) {
            if (f & 0x80) {
                *d++ = *src++;
                dc--;
            } else {
                uint8_t b0 = *src++, b1 = *src++;
                ph = b0;
                uint32_t off = (uint32_t)(((b0 & 0x0F) << 8) | b1) + 1;
                lzoff = (uint16_t)off;
                uint32_t k = b0 >> 4;
                uint32_t len = k ? (k + 2) : ((uint32_t)(*src++) + 0x12);
                szs_copy_bytes(d, off, len);
                d += len;
                dc -= (int32_t)len;
            }
        }
    }

    n = (uint32_t)(src_end - src);
    while (dc > 0 && n > 0) {
        if (step == 2) {
            uint32_t len = (uint32_t)*src + 0x12;
            if ((uint32_t)dc < len) {
                if (fdc == 0) { cx->destp = (uint64_t)(uintptr_t)d; cx->destCount = dc; cx->flagMask = mask; cx->flags = flags; cx->packHigh = ph; cx->step = step; cx->lzOffset = lzoff; return -2; }
                len = (uint32_t)dc & 0xFFFF;
            }
            dc -= (int32_t)len;
            if (len) { szs_copy_bytes(d, lzoff, len); d += len; }
            step = 0;
        } else if (step == 1) {
            lzoff = (uint16_t)((((ph << 8) & 0xf00) | *src) + 1);
            uint32_t k = ph >> 4;
            if (k != 0) {
                uint32_t len = k + 2;
                if ((uint32_t)dc < len) {
                    if (fdc == 0) { cx->destp = (uint64_t)(uintptr_t)d; cx->destCount = dc; cx->flagMask = mask; cx->flags = flags; cx->packHigh = ph; cx->step = step; cx->lzOffset = lzoff; return -2; }
                    len = (uint32_t)dc & 0xFFFF;
                }
                dc -= (int32_t)len;
                if (len) { szs_copy_bytes(d, lzoff, len); d += len; }
                step = 0;
            } else step = 2;
        } else {
            if (mask == 0) {
                flags = *src++;
                mask = 0x80;
                if (--n == 0) break;
            }
            if ((flags & mask) == 0) {
                ph = *src;
                step = 1;
            } else {
                *d++ = *src;
                dc -= 1;
            }
            mask >>= 1;
        }
        if (--n == 0) break;
        src++;
    }
    cx->destp = (uint64_t)(uintptr_t)d;
    cx->destCount = dc;
    cx->flagMask = mask;
    cx->flags = flags;
    cx->packHigh = ph;
    cx->step = step;
    cx->lzOffset = lzoff;
    if (dc == 0 && fdc == 0 && 0x20 < n) return -1;
    return dc;
}
// sead::ParallelSZSDecompressor::DecompThread::calc_(long) natively - the decoder threads' work (virtual: hooked; the
// streamDecomp it calls directly is not), 1.0.0 0xb628b4 / 1.4.1 0x97e420, the same 30 instructions in both
// (tools/dis141.py): stop once the context has failed (+0x190 < 0); decode the half of the double buffer this call is
// for (+0x180 the buffer, +0x18c a half's size, +0x188 the bytes read) into the context at +0x100; a finished (0) or
// failed (< 0, kept at +0x190) decode signals the event at +0x120; then always the one at +0x150 (the reader's). The
// decode runs off the core gate (as szs_calc), the signals in the game's own code. ODYSSEY_SZS_NATIVE=0: the
// recompiled calc_; ODYSSEY_SZS_VERIFY=1: the recompiled one runs, with the native decode checked against it.
static uint64_t szs_sum(const uint8_t *p, uint32_t n) {  // (ODYSSEY_SZS_STRESS)
    uint64_t h = n, v;
    for (; n >= 8; p += 8, n -= 8) memcpy(&v, p, 8), h = (h ^ v) * 0x100000001b3ull, h ^= h >> 29;
    return h;
}
static GuestFn original_szs_calc;
static GuestFn szs_stream_orig;  // (the recompiled streamDecomp: ODYSSEY_SZS_VERIFY)
static uint64_t szs_signal;  // (the event's signal: 1.0.0 0xb644b4, 1.4.1 0x979a50)
static void szs_calc_native(Cpu *c) {
    static int verify = -1;
    if (verify < 0) verify = getenv("ODYSSEY_SZS_VERIFY") && atoi(getenv("ODYSSEY_SZS_VERIFY"));
    static bool logged;
    if (!logged) { logged = true; LOG("[szs] SZS decoding runs natively%s\n", verify ? " (checked against the game's own)" : ""); }
    uint64_t self = c->x[0];
    if (*(const int32_t *)(uintptr_t)(self + 0x190) < 0) return;
    uint64_t buf = *(const uint64_t *)(uintptr_t)(self + 0x180);
    uint32_t half = *(const uint32_t *)(uintptr_t)(self + 0x18c), part = (uint32_t)c->x[1] - 1;
    uint32_t total = *(const uint32_t *)(uintptr_t)(self + 0x188), left = total - half * part;
    const uint8_t *src = (const uint8_t *)(uintptr_t)((part & 1) == 0 ? buf : buf + half);
    uint32_t n = half < left ? half : left;
    SzsCtx *cx = (SzsCtx *)(uintptr_t)(self + 0x100);
    if (verify) {
        // (tests) the game's own streamDecomp and the native one, each on a copy of the context and of the output
        // (with the 4 KB before it, the furthest a copy reaches back), compared - before the real decode, so nothing
        // has been signalled yet; then the game's own calc_ does the real one
        static _Atomic uint64_t calls, bad;
        uint64_t room = (uint64_t)n * 0x5b + 0x400;  // (the most a chunk can expand: 3 bytes for 0x111)
        uint8_t *ba = malloc(0x1000 + room), *bb = malloc(0x1000 + room);
        if (ba && bb && szs_stream_orig) {
            SzsCtx a = *cx, b = *cx;
            memcpy(ba, (const uint8_t *)(uintptr_t)cx->destp - 0x1000, 0x1000);
            memcpy(bb, ba, 0x1000);
            a.destp = (uint64_t)(uintptr_t)(ba + 0x1000), b.destp = (uint64_t)(uintptr_t)(bb + 0x1000);
            int32_t r = szs_stream(&a, src, n);
            Cpu t = *c;
            t.x[0] = (uint64_t)(uintptr_t)&b, t.x[1] = (uint64_t)(uintptr_t)src, t.x[2] = n;
            t.sp = (c->sp - 0x800) & ~0xFull;
            szs_stream_orig(&t);
            int32_t r0 = (int32_t)t.x[0];
            uint64_t wa = a.destp - (uint64_t)(uintptr_t)(ba + 0x1000), wb = b.destp - (uint64_t)(uintptr_t)(bb + 0x1000);
            bool same = r == r0 && wa == wb && a.destCount == b.destCount && a.flagMask == b.flagMask && a.flags == b.flags &&
                        a.packHigh == b.packHigh && a.step == b.step && a.lzOffset == b.lzOffset && a.headerSize == b.headerSize &&
                        wa <= room && !memcmp(ba + 0x1000, bb + 0x1000, wa);
            uint64_t k = atomic_fetch_add(&calls, 1) + 1;
            if (!same) {
                uint64_t e = atomic_fetch_add(&bad, 1) + 1;
                if (e <= 20) LOG("[szs] native decode DIFFERS: result %d / %d, wrote %llu / %llu, left %d / %d (n %u)\n", r, r0,
                                 (unsigned long long)wa, (unsigned long long)wb, a.destCount, b.destCount, n);
            }
            if (k % 100 == 0) LOG("[szs] verify: %llu chunks, %llu differ\n", (unsigned long long)k, (unsigned long long)atomic_load(&bad));
        }
        free(ba);
        free(bb);
        kernel_ungated_begin();
        original_szs_calc(c);
        kernel_ungated_end();
        return;
    }
    kernel_ungated_begin();  // (the core's other threads run meanwhile)
    // ODYSSEY_SZS_STRESS=<ms> (tests): the decode waits up to that long first, as on a loaded PC, and its input is
    // compared before and after - nobody may write to this half before the signal below (szs_parallel)
    static int stress = -1;
    if (stress < 0) stress = getenv("ODYSSEY_SZS_STRESS") ? atoi(getenv("ODYSSEY_SZS_STRESS")) : 0;
    uint64_t sum = stress > 0 ? szs_sum(src, n) : 0;
    if (stress > 0) {
        static _Atomic uint32_t seed;
        uint32_t k = (atomic_fetch_add(&seed, 1) * 2654435761u) >> 12;
        plat_sleep_until_ns(plat_now_ns() + (uint64_t)(k % ((uint32_t)stress * 1000)) * 1000);
    }
    int32_t r = szs_stream(cx, src, n);
    if (stress > 0) {
        static _Atomic uint32_t chunks, changed;
        if (szs_sum(src, n) != sum)
            LOG("[szs] stress: the input CHANGED while it was decoded (part %u, %u bytes; %u so far)\n", part, n,
                atomic_fetch_add(&changed, 1) + 1);
        uint32_t k = atomic_fetch_add(&chunks, 1) + 1;
        if (k % 100 == 0) LOG("[szs] stress: %u parts, %u changed\n", k, atomic_load(&changed));
    }
    kernel_ungated_end();
    if (r <= 0) {
        if (r < 0) *(int32_t *)(uintptr_t)(self + 0x190) = r;
        c->x[0] = self + 0x120;
        guest_call(c, szs_signal);
    }
    c->x[0] = self + 0x150;
    guest_call(c, szs_signal);
}

static GuestFn original_szs_device;
static void szs_device(Cpu *c) {  // (sead::SZSDecompressor::tryDecompFromDevice: read + decode, off the core gate)
    static bool logged;
    if (!logged) { logged = true; LOG("[szs] file decompression runs off the core gate\n"); }
    kernel_ungated_begin();
    original_szs_device(c);
    kernel_ungated_end();
}

// One file at a time through the game's decompressor. al::SystemKit::createResourceSystem makes a single
// ParallelSZSDecompressor with one read buffer, and two threads load through it: the file loader's, and the main thread
// for a file nobody has requested yet (al::FileLoader::loadArchiveLocal). Its only guard is the decoder thread's
// "finished" event, and tryDecompFromDevice waits for that after it has read the file's first part into the buffer; a
// file smaller than a part (half the buffer) is decoded there without any wait. So two files at the same moment would
// overwrite each other's data - a third thread loads one too, as a scene starts (al::OccludedEffectDirector). Read in the
// game's code (2026-12-23), not seen to happen. While the game's one is busy, another thread's file goes through
// sead::SZSDecompressor::tryDecompFromDevice instead - the same work alone in the calling thread, of which only the
// buffer (+0x80) and its size (+0x78) are its object's - with a buffer of ours: nobody waits. Tests: ODYSSEY_SZS_SHARED=1
// both in the game's one, as before; ODYSSEY_SZS_OWN=1 every file with a buffer of ours.
enum { SZS_OWN = 3 };
typedef struct { uint8_t unused[0x78]; uint32_t size, pad; uint64_t buffer; } SzsOwn;
_Static_assert(offsetof(SzsOwn, size) == 0x78 && offsetof(SzsOwn, buffer) == 0x80, "sead::SZSDecompressor's buffer");
static _Atomic int szs_busy[1 + SZS_OWN];      // [0]: the game's one
static char szs_file[1 + SZS_OWN][96];         // (the log: what each is at)
static SzsOwn *szs_own[SZS_OWN];               // (guest-visible: the file reads go through the game's IPC)
RT_ON_RESET(szs_reset) {  // (a thread stopped in the middle of a file never gave its one back)
    for (int i = 0; i <= SZS_OWN; i++) atomic_store(&szs_busy[i], 0);
    memset(szs_own, 0, sizeof szs_own);
}

static int szs_take(void) {  // 0: the game's decompressor, 1 to SZS_OWN: one of ours
    static int first = -1;
    if (first < 0) first = original_szs_device && getenv("ODYSSEY_SZS_OWN") && atoi(getenv("ODYSSEY_SZS_OWN"));
    for (;;) {
        for (int i = first; i <= (original_szs_device ? SZS_OWN : 0); i++) {
            int idle = 0;
            if (atomic_compare_exchange_strong(&szs_busy[i], &idle, 1)) return i;
        }
        rt_unwind_point();  // (a reboot: this thread ends here)
        plat_sleep_until_ns(plat_now_ns() + 500000);  // (all in use: not seen, two threads load files)
    }
}

static GuestFn original_szs_parallel;
static void szs_parallel(Cpu *c) {  // (sead::ParallelSZSDecompressor::tryDecompFromDevice: off the core gate)
    static int shared = -1, trace_files;
    if (shared < 0) {
        LOG("[szs] parallel file decompression runs off the core gate\n");
        trace_files = getenv("ODYSSEY_SZS_TRACE") && atoi(getenv("ODYSSEY_SZS_TRACE"));  // (tests: every file, its time)
        shared = getenv("ODYSSEY_SZS_SHARED") && atoi(getenv("ODYSSEY_SZS_SHARED"));
    }
    const char *path = (const char *)(uintptr_t)*(const uint64_t *)(uintptr_t)(c->x[1] + 8);  // (LoadArg::path's string)
    kernel_ungated_begin();
    int i = szs_take();
    snprintf(szs_file[i], sizeof szs_file[i], "%s", path ? path : "?");
    if (i > 0) {
        static _Atomic int told;
        if (trace_files || atomic_fetch_add(&told, 1) < 20)
            LOG("[szs] %s: unpacked %s (the game's decompressor is at %s)\n", szs_file[i],
                shared ? "through the same buffer" : "with a buffer of its own", szs_file[0]);
    }
    uint64_t t0 = plat_now_ns();
    if (i == 0 || shared) original_szs_parallel(c);
    else {
        SzsOwn *o = szs_own[i - 1];
        if (!o) {
            o = szs_own[i - 1] = hle_alloc(sizeof *o);
            o->size = 1 << 20;
            o->buffer = (uint64_t)(uintptr_t)hle_alloc(o->size + 64);
        }
        c->x[0] = (uint64_t)(uintptr_t)o;
        original_szs_device(c);
    }
    if (trace_files)
        LOG("[szs] file %s: thread %x, decompressor %d, at %.1f ms for %.2f ms%s\n", szs_file[i], kernel_current_thread_handle(), i,
            (double)t0 / 1e6, (double)(plat_now_ns() - t0) / 1e6, c->x[0] ? "" : " (failed)");
    atomic_store(&szs_busy[i], 0);
    kernel_ungated_end();
}

static GuestFn original_szs_decoder;
static void szs_decoder(Cpu *c) {  // (1.4.1 0x97dae0: the decoder's virtual entry, off the core gate)
    static bool logged;
    if (!logged) { logged = true; LOG("[szs] the decoder's own entry runs off the core gate\n"); }
    kernel_ungated_begin();
    original_szs_decoder(c);
    kernel_ungated_end();
}

static void szs_calc(Cpu *c) {  // (ODYSSEY_SZS_NATIVE=0: the recompiled calc_, off the core gate)
    static bool logged;
    if (!logged) { logged = true; LOG("[szs] decompression runs off the core gate\n"); }
    kernel_ungated_begin();  // (the core's other threads run meanwhile)
    original_szs_calc(c);
    kernel_ungated_end();  // (guest code runs next)
}

void odyssey_native_120_boot(void) {
    vrr = (VrrClock){0};
    vrr_frame = false;
#ifdef __linux__
    // A test override for one launch. Never change the saved menu value.
    const char *pacing = getenv("ODYSSEY_VRR_PACING");
    vrr_override = pacing && *pacing ? atoi(pacing) != 0 : -1;
    if (getenv("ODYSSEY_PRESENT_INTERVAL")) vrr_override = 0;
#else
    vrr_override = 0;
#endif
    stage_draw_ns=0;
    recovery_clock=(GameplayClock){0};
    const char *recovery=getenv("ODYSSEY_GAMEPLAY_CATCHUP");
    // On by default everywhere (ODYSSEY_GAMEPLAY_CATCHUP=0: off): below 60 FPS the game runs extra ticks so it keeps
    // real-time speed instead of slowing down. Windows, forced ~32 FPS (2026-11-15): 120 ticks per 2 s with it, 60
    // without (half speed - the slow motion of #13 and #42); Steam Deck likewise.
    recover_60=!recovery || atoi(recovery)!=0;
    static bool installed;
    if (installed) {
        last_logic_slot = UINT64_MAX;
        extra_draw = false;
        return;
    }
    // ODYSSEY_NATIVE_120=1 / 90 / 0 sets the initial frame rate for tests.
    settings_load();
    const char *mode = getenv("ODYSSEY_NATIVE_120");
    if (mode && *mode) {  // (0: 60; 1: 120; else frames per second)
        int want = !strcmp(mode, "0") ? 60 : !strcmp(mode, "1") ? 120 : atoi(mode);
        for (int i = 0; i < FPS_COUNT; i++) if (settings_fps_hz(i) == want) g_settings.frame_rate = i;
    }
    bool requested = true;  // (the hooks: always, the setting switches them)
    const char *skip = getenv("ODYSSEY_SKIP_CONTROLLER_INTRO");
    bool skip_intro = skip ? !strcmp(skip, "1") : g_settings.skip_intro;  // (the menu's Skip controller tips)
    trace = getenv("ODYSSEY_NATIVE_120_TRACE") != NULL;
    const char *safe_load = getenv("ODYSSEY_NATIVE_120_SAFE_LOAD");
    safe_scene_load = !safe_load || atoi(safe_load) != 0;
    if (!requested && !trace && !skip_intro) return;

    const Module *main = loader_module("main");
    const uint8_t build_id[] = {0x3c, 0xa1, 0x2d, 0xfa, 0xaf, 0x9c, 0x82, 0xda};
    bool v141 = loader_main_is_v141();
    if (!main || (memcmp(main->build_id, build_id, sizeof build_id) && !v141)) {
        LOG("[native-120] requires Odyssey 1.0.0 or 1.4.1\n");
        return;
    }
    if (skip_intro) {
        // virtual Nerve callback for exeBootLayout: slot 0 of (anonymous)::HostTypeNrvBootLayout's vtable (1.4.1: the
        // same two instructions there, tools/dis141.py)
        uint64_t callback = main->base + (v141 ? 0x4b7a30 : 0x5117bc);
        original_boot_intro = dispatch_lookup(callback);
        if (original_boot_intro) hle_override(callback, boot_intro, "Odyssey controller intro timer");
        else LOG("[boot] controller instructions callback unavailable\n");
    }
    if (v141) {
        // sead::ParallelSZSDecompressor::DecompThread::calc (its vtable, tools/match141.py): decodes a chunk of a
        // compressed file in a leaf function of its own buffers, then signals the reader. The thread (priority 46)
        // shares a core with game threads of a higher priority, which on the Switch preempt it at once; here a core
        // changes hands only at a function call, and the decode loop has none - a game thread waited ~20 ms for the
        // core whenever a model or effect loaded (hitting things, busy scenes): a late frame. The decode runs without
        // the core now (the signal after it takes the core back). ODYSSEY_SZS_UNGATED=0: as before.
        const char *e = getenv("ODYSSEY_SZS_UNGATED"), *nat = getenv("ODYSSEY_SZS_NATIVE");
        uint64_t decomp = main->base + 0x97e420;
        szs_signal = main->base + 0x979a50;
        szs_stream_orig = dispatch_lookup(main->base + 0x97cfd0);
        if ((!e || atoi(e) != 0) && (original_szs_calc = dispatch_lookup(decomp)))
            hle_override(decomp, nat && !atoi(nat) ? szs_calc : szs_calc_native,
                         nat && !atoi(nat) ? "SZS decompression off the core gate" : "SZS decompression (native)");
    } else {  // (1.0.0: DecompThread::calc_ by name, the native one only)
        const char *nat = getenv("ODYSSEY_SZS_NATIVE");
        uint64_t decomp = main->base + 0xb628b4;
        szs_signal = main->base + 0xb644b4;
        szs_stream_orig = dispatch_lookup(main->base + 0xb63808);
        if ((!nat || atoi(nat) != 0) && (original_szs_calc = dispatch_lookup(decomp)))
            hle_override(decomp, szs_calc_native, "SZS decompression (native)");
    }
    {   // sead::SZSDecompressor::tryDecompFromDevice (its vtable; 1.0.0 by name): a loading thread (priority 45) reads a
        // compressed file and decodes it in a loop without calls, holding its core - the game's main thread (44, on the
        // same core) waited 12-26 ms for it whenever something new loaded (a model, an effect): the stutters when new
        // things appear (Steam Deck, [gate] log). On the Switch the higher-priority thread would preempt it at once. It
        // runs off the core gate now, as the parallel decompressor's threads (above). ODYSSEY_SZS_UNGATED=0: as before.
        // The same for sead::ParallelSZSDecompressor::tryDecompFromDevice: the loading thread decodes parts of the file
        // itself next to the decompressor's threads - that was the one holding the core in the [gate] log (thread 83).
        const char *e = getenv("ODYSSEY_SZS_UNGATED");
        uint64_t dev = main->base + (v141 ? 0x97d5c0 : 0xb63d84), par = main->base + (v141 ? 0x97df50 : 0xb622bc);
        if ((!e || atoi(e) != 0) && (original_szs_device = dispatch_lookup(dev)))
            hle_override(dev, szs_device, "SZS file decompression off the core gate");
        if ((!e || atoi(e) != 0) && (original_szs_parallel = dispatch_lookup(par)))
            hle_override(par, szs_parallel, "Parallel SZS file decompression off the core gate");
        // ... and the decoder's own virtual entry (1.4.1: sead::Decompressor vtable slot 1, 4 bytes before the decode
        // loop it runs into): the [gate] log still showed thread 83 holding the core inside the decoder
        uint64_t dec = main->base + 0x97dae0;
        if (v141 && (!e || atoi(e) != 0) && (original_szs_decoder = dispatch_lookup(dec)))
            hle_override(dec, szs_decoder, "SZS decoder off the core gate");
    }
    {   // the HUD's draws marked (layout_draw)
        uint64_t ld = main->base + (v141 ? 0x903d60 : 0xb02b2c);
        const char *e = getenv("ODYSSEY_HUD_MARKS");
        if ((!e || atoi(e) != 0) && (original_layout_draw = dispatch_lookup(ld)))
            hle_override(ld, layout_draw, "Odyssey layouts: their draws marked (the HUD at the output resolution)");
    }
    {   // the pause menu open (pause_appear / pause_kill): its view not widened
        uint64_t pa = main->base + (v141 ? 0x495830 : 0x4ea240), pk = main->base + (v141 ? 0x4958b0 : 0x4ea2a8);
        uint64_t su = main->base + (v141 ? 0x6c7810 : 0x9597d4);
        if ((original_state_update = dispatch_lookup(su)) && (original_pause_appear = dispatch_lookup(pa)) &&
            (original_pause_kill = dispatch_lookup(pk))) {
            hle_override(su, state_update, "Odyssey pause menu: still up");
            hle_override(pa, pause_appear, "Odyssey pause menu: open");
            hle_override(pk, pause_kill, "Odyssey pause menu: closed");
        }
    }
    {   // characters stay visible close to the camera (odyssey_draw.c, an option)
        extern void odyssey_near_fade_install(uint64_t update, uint64_t wiggler_update);
        odyssey_near_fade_install(main->base + (v141 ? 0x6d0670 : 0x960e64), main->base + (v141 ? 0x10de70 : 0x123548));
    }
    {   // Pauline's and Peach's own shadow maps, as far as Shadow distance says (odyssey_draw.c)
        extern void odyssey_self_shadow_install(uint64_t base, bool v141);
        odyssey_self_shadow_install(main->base, v141);
    }
    {   // the shadows of New Donk City's blocks on traffic lights (odyssey_draw.c)
        extern void odyssey_block_shadow_install(uint64_t base, bool v141);
        odyssey_block_shadow_install(main->base, v141);
    }
    {   // Mario's shadow on the ground, from high up (odyssey_draw.c)
        extern void odyssey_drop_length_install(uint64_t base, bool v141);
        odyssey_drop_length_install(main->base, v141);
    }
    {   // the first-person view at Mario's facing (subjective_start)
        uint64_t st = main->base + (v141 ? 0x6e95b0 : 0x97be9c);
        subjective_flag_off = v141 ? 0x188 : 0x180;
        if ((original_subjective_start = dispatch_lookup(st)))
            hle_override(st, subjective_start, "Odyssey first-person view: can start at Mario's facing");
    }
    {   // the mouse camera, direct (follow_update)
        uint64_t upd = main->base + (v141 ? 0xbd2b0 : 0xca8b0);
        follow_speed_off = v141 ? 0x1ec : 0x1e4, follow_angle_off = v141 ? 0x1c0 : 0x1b8, follow_vholder_off = v141 ? 0x158 : 0x150;
        const char *e = getenv("ODYSSEY_MOUSE_DIRECT");
        if ((!e || atoi(e) != 0) && (original_follow_update = dispatch_lookup(upd)))
            hle_override(upd, follow_update, "Odyssey follow camera: mouse turns it directly");
        uint64_t mov = main->base + (v141 ? 0xbb740 : 0xc8e08);
        if ((!e || atoi(e) != 0) && (original_follow_movement = dispatch_lookup(mov)))
            hle_override(mov, follow_movement, "Odyssey follow camera: no turning by itself under the mouse (option)");
    }
    {   // Dynamic resolution off (setting game_dynres; ODYSSEY_GAME_DYNRES=0/1): al::GraphicsQualityController - the game's
        // own load-driven quality, a nerve machine Wait -> Reduce -> Recover - lowers the resolution when frames run
        // long (on a Steam Deck at 7-10 W down to 960x540 of 1600x900, or a smaller viewport in handheld: blurry). Its
        // Reduce nerve's execute (vtable slot 0 of (anonymous)::GraphicsQualityControllerNrvReduce, found from the RTTI
        // name in both builds) does nothing then: the quality never drops, so Recover has nothing to undo.
        uint64_t reduce = main->base + (v141 ? 0x5ef6d0 : 0xa57f58);
        if (!settings_game_dynres() && dispatch_lookup(reduce)) {
            hle_override(reduce, quality_reduce_off, "Odyssey dynamic resolution off");
            LOG("[quality] the game's dynamic resolution is off (full resolution)\n");
        } else if (getenv("ODYSSEY_LOG_QUALITY") && (original_quality_reduce = dispatch_lookup(reduce)))
            hle_override(reduce, quality_reduce_log, "Odyssey dynamic resolution log");
    }
    if (!requested && !trace) {
        installed = true;
        return;
    }
    uint64_t game_move = loader_find_symbol("_ZN10GameSystem8movementEv");
    uint64_t draw = loader_find_symbol("_ZN2al15GameFrameworkNx9procDraw_Ev");
    uint64_t movement = loader_find_symbol("_ZN19PlayerActorHakoniwa8movementEv");
    uint64_t stage = loader_find_symbol("_ZNK10StageScene8drawMainEv");
    uint64_t flight = loader_find_symbol("_ZNK20DemoChangeWorldScene8drawMainEv");
    uint64_t demo = loader_find_symbol("_ZNK9DemoScene8drawMainEv");
    uint64_t title = loader_find_symbol("_ZNK14TitleMenuScene8drawMainEv");
    uint64_t calc = loader_find_symbol("_ZN4sead15GameFrameworkNx9procCalc_Ev");
    uint64_t controller = loader_find_symbol("_ZN4sead13ControllerMgr4calcEv");
    look_at_camera = loader_find_symbol("_ZN2al15getLookAtCameraEPKNS_10IUseCameraEi");
    texture_allocator = loader_find_symbol("_ZN3agl3utl23DynamicTextureAllocator9sInstanceE");
    texture_calc = loader_find_symbol("_ZN3agl3utl23DynamicTextureAllocator4calcEv");
    prepare_graphics = loader_find_symbol("_ZN2al18updateGraphicsPrevEPNS_5SceneE");
    camera_matrix_any = loader_find_symbol("_ZNK4sead12LookAtCamera14doUpdateMatrixEPNS_8Matrix34IfEE");
    if (odyssey_motion_enabled()) camera_matrix = camera_matrix_any;
    original_game_movement = dispatch_lookup(game_move);
    original_draw = dispatch_lookup(draw);
    original_movement = dispatch_lookup(movement);
    original_stage_draw = dispatch_lookup(stage);
    original_flight_draw = flight ? dispatch_lookup(flight) : NULL;
    original_demo_draw = demo ? dispatch_lookup(demo) : NULL;
    original_title_draw = title ? dispatch_lookup(title) : NULL;
    original_framework_calc = dispatch_lookup(calc);
    original_controller_calc = dispatch_lookup(controller);
    // (1.4.1 has no DynamicTextureAllocator::calc - the game never called it and the build dropped it: the extra draws
    // go without it there; prepare_extra_draw skips it)
    if (v141 && !texture_calc) LOG("[native-120] 1.4.1: no DynamicTextureAllocator::calc; extra draws without it\n");
    if (!original_game_movement || !original_draw || (trace && !original_movement) ||
        (requested && (!original_stage_draw || !original_framework_calc || !original_controller_calc ||
                       !texture_allocator || (!texture_calc && !v141) || !prepare_graphics))) {
        LOG("[native-120] required game hooks are unavailable\n");
        return;
    }
    last_logic_slot = UINT64_MAX;
    hooks_ok = true;
    if (original_demo_draw) hle_override(demo, demo_draw, "Odyssey opening cutscene draw");
    else LOG("[native-120] opening cutscene draw hook unavailable\n");
    hle_override(game_move, game_movement, "Odyssey simulation cadence");
    {
        hle_override(calc, framework_calc, "Odyssey update cadence");
        hle_override(controller, controller_calc, "Odyssey controller cadence");
        hle_override(stage, stage_draw, "Odyssey extra draw graphics preparation");
        if (original_flight_draw) hle_override(flight, flight_draw, "Odyssey extra flight draw graphics preparation");
        else LOG("[native-120] kingdom flight draw hook unavailable\n");
        if (original_title_draw) hle_override(title, title_draw, "Odyssey extra title screen draw graphics preparation");
        else LOG("[native-120] title screen draw hook unavailable\n");
    }
    if (v141 && getenv("ODYSSEY_LOG_DYNTEX")) {
        pthread_t t;
        if (!pthread_create(&t, NULL, dyntex_thread, NULL)) pthread_detach(t);
    }
    hle_override(draw, proc_draw, "Odyssey extra draws: the texture allocator reset (and the native draw trace)");
    // (always: the performance overlay shows Mario's position)
    if (original_movement) hle_override(movement, player_movement, "Odyssey player movement observation");
    installed = true;
    if (settings_game_hz() != 60)
        LOG("[native-120] %d Hz selected, 60 Hz gameplay%s\n", settings_fps_hz(g_settings.frame_rate),
            v141 ? "; stock cadence during scene setup" : "");
    else LOG("[native-120] stock 60 FPS (switchable in the menu)\n");
}
