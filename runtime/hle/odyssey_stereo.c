// Stereoscopic 3D: the two eyes' cameras (runtime/odyssey_stereo.h says how). The draw cadence (two draws a frame) is
// runtime/hle/odyssey_120.c's; the pictures are put together in runtime/nvn/vulkan/exec.c (vk_present_draw_eyes).
//
// Units: the eyes' separation is given as the parallax of the far distance in percent of the picture's width (the
// setting stereo_depth; 1.5% is comfortable on a monitor at arm's length: 1 cm on a 27" screen, and the same share of a
// 65" TV is 2.2 cm, under the eyes' own 6.5 cm). From it and the convergence distance D (the screen plane) the eye's
// offset in the world is e = depth x D x tan(fovx / 2), and the shear k = -/+ depth x tan(fovx / 2) (right / left eye),
// so a point at D lands on the same column in both eyes and one at infinity `depth` of the width apart.
//
// Auto-convergence (stereo_auto_converge): the screen plane follows the camera's target - where the LookAtCamera looks:
// Mario in play, whatever a cutscene's camera frames - at stereo_converge_scale of its distance, eased with a time
// constant of about a third of a second so that a zoom or a dolly doesn't jerk the depth, and snapped at once at a cut
// (the target's distance jumps by more than half, or the eye moves over 400 units in a frame): a slow drift after a cut
// shows as the whole scene sliding in depth. Manual: stereo_convergence, in the game's units.
// ODYSSEY_LOG_STEREO=1: a line every 2 s - the convergence, the eye offset, the shear, the projection's P00.
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "../hle.h"
#include "../settings.h"
#include "../odyssey_stereo.h"

bool odyssey_stereo_on(void) {
#ifdef __APPLE__
    return false;  // (the Metal renderer has no stereo present)
#else
    int m = g_settings.stereo_mode;
    return m > STEREO_OFF && m < STEREO_COUNT;
#endif
}

static float g_fovy_note = 0.785398f, g_aspect_note = 16.0f / 9.0f;  // (the fallback: 45 degrees, 16:9)
void odyssey_stereo_projection_note(float fovy, float aspect) {
    if (fovy > 0.01f && fovy < 3.0f) g_fovy_note = fovy;
    if (aspect > 0.2f && aspect < 8.0f) g_aspect_note = aspect;
}

static float g_convergence = 1000.0f;  // the screen plane's distance in effect
float odyssey_stereo_convergence(void) { return g_convergence; }

static float sreg_f(const float *p) { return *p; }

// tan(fovx / 2) of the scene's projection: 1 / P00 of the game's own matrix this frame (al::getProjection on the
// scene's camera 0, then sead::Projection::getDeviceProjectionMatrix - lazy: this frame's values, the Field of view
// setting and the picture's shape included), or from the values noted at al::CameraPoseUpdater::update
static uint64_t g_get_matrix;  // sead::Projection::getDeviceProjectionMatrix (makes the matrices again when marked)
static uint64_t g_projection;  // (tan_half_fovx) the scene's sead::Projection this draw, its matrices up to date; 0: none
static float tan_half_fovx(Cpu *c, uint64_t scene) {
    g_projection = 0;
    static uint64_t get_projection, get_matrix;
    static int tried;
    if (!tried) {
        tried = 1;
        get_projection = loader_find_symbol("_ZN2al13getProjectionEPKNS_10IUseCameraEi");
        g_get_matrix = get_matrix = loader_find_symbol("_ZNK4sead10Projection25getDeviceProjectionMatrixEv");
    }
    static float last = 0.0f, last_p00;
    if (get_projection && get_matrix && scene >= GUEST_LO && scene < GUEST_HI - 0x40) {
        Cpu probe = *c;
        probe.x[0] = scene + 0x18;  // the Scene's IUseCamera subobject, view zero
        probe.x[1] = 0;
        guest_call(&probe, get_projection);
        uint64_t projection = probe.x[0];
        if (projection >= GUEST_LO && projection < GUEST_HI - 0x8c) {
            probe.x[0] = projection;
            guest_call(&probe, get_matrix);
            uint64_t matrix = probe.x[0];
            if (matrix >= GUEST_LO && matrix < GUEST_HI - 64) {
                float p00 = sreg_f((const float *)(uintptr_t)matrix);  // (sead::Matrix44f, row-major: the x scale)
#ifndef __APPLE__
                {   // (the depth's z terms, for the convergence taken from the picture: vulkan/exec.c)
                    extern void renderer_stereo_projection(float p10, float p11);
                    const float *pm = (const float *)(uintptr_t)matrix;
                    renderer_stereo_projection(pm[10], pm[11]);
                }
#endif
                if (p00 > 0.05f && p00 < 50.0f) {
                    if (matrix == projection + 0x4c) g_projection = projection;  // (the layout this file knows)
                    last = 1.0f / p00; last_p00 = p00; return last;
                }
            }
        }
    }
    if (last > 0.0f) return last;
    (void)last_p00;
    return g_aspect_note * tanf(g_fovy_note * 0.5f);
}

static float g_target_dist;  // (the log) the camera's own target distance
static bool g_from_depth;    // (the log) the convergence comes from the picture's depth
// The convergence for this frame: eased toward the target's distance (auto), or the setting (manual).
// The picture's own depth (vulkan/exec.c stereo_depth_sample: the nearer quartile of the finished scene's depth over
// the middle of the picture, a frame or two old) stands in where the camera's target says nothing or the wrong thing:
//   - a camera without a target - one that looks at a point just ahead of itself, as cutscene cameras do (the
//     Odyssey's cabin in the flight between kingdoms: 1 unit; everything in the room sat at the far parallax, flat):
//     the screen plane at that depth;
//   - a target well behind what fills the picture (a close-up of the Odyssey's hull in the same flight, the target
//     nearly twice as far as the hull: it came 1.5% of the width out of the screen): the plane at that depth once it
//     is under 0.7 of the target's distance, blended in from 0.9. In play the two agree - 0.98 to 1.15 of the target's
//     distance in the Sand Kingdom, 1.27 to 1.55 at the Lake Kingdom's arrival - so this doesn't touch it.
// A cut (the camera's own jump) snaps, and keeps snapping for a few frames so the depth of the new shot is taken as
// it arrives; a change of the picture's depth alone eases.
static float convergence_update(const float *pose, int eye) {
    static uint64_t last_ns;
    static float last_eye[3], last_own;
    static bool have, was_weak;
    static int settle;
    if (!g_settings.stereo_auto_converge) {
        int d = g_settings.stereo_convergence;
        g_convergence = (float)(d < 100 ? 100 : d > 20000 ? 20000 : d);
        have = false;
        return g_convergence;
    }
    if (eye != 0 && have) return g_convergence;  // (the pair's second draw: the same plane)
    float dx = pose[3] - pose[0], dy = pose[4] - pose[1], dz = pose[5] - pose[2];
    float dist = sqrtf(dx * dx + dy * dy + dz * dz);
    g_target_dist = dist;
    float seen = 0.0f;
    bool fresh = false;
#ifndef __APPLE__
    {
        extern float renderer_stereo_scene_depth(uint64_t *frame);
        extern uint64_t renderer_present_count(void);
        uint64_t at = 0;
        seen = renderer_stereo_scene_depth(&at);
        fresh = seen > 1.0f && at + 30 >= renderer_present_count();
    }
#endif
    bool weak = dist < 200.0f;
    float look = dist;
    g_from_depth = false;
    if (weak && fresh) look = seen, g_from_depth = true;
    else if (weak && have) return g_convergence;  // (nothing to go by yet: the plane stays)
    else if (!weak && fresh && seen < 0.9f * look) {  // (fully the picture's depth from 0.7 of the target's distance down)
        float w = (0.9f - seen / look) / 0.2f;
        look += (seen - look) * (w > 1.0f ? 1.0f : w);
        g_from_depth = true;
    }
    int sc = g_settings.stereo_converge_scale;
    float scale = (float)(sc < 50 ? 50 : sc > 200 ? 200 : sc) / 100.0f;
    float target = look * scale;
    float least = g_from_depth ? 40.0f : 150.0f;  // (a close-up seen in the depth is really that near)
    if (!(target > least)) target = least;
    if (target > 50000.0f) target = 50000.0f;
    uint64_t now = plat_now_ns();
    float dt = have && now > last_ns ? (float)(now - last_ns) / 1e9f : 0.0f;
    if (dt > 0.1f) dt = 0.1f;
    float travel = 0.0f;
    for (int i = 0; i < 3; i++) { float d = pose[i] - last_eye[i]; travel += d * d; }
    float own = weak ? 0.0f : dist;  // (the camera's own word: its target's distance)
    bool cut = !have || weak != was_weak || travel > 400.0f * 400.0f || (!weak && fabsf(own - last_own) > 0.5f * fmaxf(own, last_own));
    if (cut) settle = 8;
    if (settle > 0) settle--, g_convergence = target;
    else g_convergence += (target - g_convergence) * (1.0f - expf(-dt / 0.35f));
    memcpy(last_eye, pose, sizeof last_eye);
    last_own = own, was_weak = weak;
    last_ns = now;
    have = true;
    return g_convergence;
}

// The convergence: an off-axis projection, by the scene projection's own offset (sead::PerspectiveProjection +0xb4, a
// share of the picture's width; its matrix gets 2 x it at [0][2], so x' = P00 (x + k z) for an offset of k P00 / 2).
// Every draw takes it along: StageScene::drawMain builds its projection anew from the scene projection's near, far,
// angle, aspect and offset - which is why an edit of that projection's *matrices* never reached a draw - and the
// game's graphics preparation reads the scene's projection itself.
// Until 2026-12-19 the convergence was a shear of the view matrix (row 0 += k x row 2). Parts of the game take the view
// matrix for a pure rotation and turn it round by transposing it: the fog (al's full-screen height fog, its block 12)
// takes the world's up axis and the camera's height that way, and the height came out k x up.z x (the view matrix's
// x translation) wrong - 49 units up in one eye, 49 down in the other, in the Lake Kingdom's zipper room, more the
// further a place is from the stage's origin. At the fog's upper edge (it fades within 140 units there) one eye had the
// fog and the other none (owner's report).
// ODYSSEY_STEREO_SHEAR=1 (tests): the shear, as before. The shear also stands in where the projection isn't the kind
// this file knows.
static uint64_t g_offset_at;              // the projection that holds an eye's offset now; 0: none
static uint8_t g_projection_was[0xbc - 8];  // (its fields from +8, as the game made them)
static bool projection_offset(Cpu *c, float k, float thx) {
    static int shear = -1;
    if (shear < 0) { const char *e = getenv("ODYSSEY_STEREO_SHEAR"); shear = e && atoi(e); }
    if (shear || !g_projection || !g_get_matrix) return false;
    uint64_t p = g_projection;
    // (a perspective projection: its near, far, angle and aspect are where they should be, and its matrix is theirs)
    const float *f = (const float *)(uintptr_t)(p + 0x98);  // near, far, angle, sin, cos, tan, aspect, offset x, y
    if (!(f[0] > 0.0f && f[1] > f[0] && f[2] > 0.01f && f[2] < 3.1f && f[5] > 0.0f && f[6] > 0.1f && f[6] < 10.0f)) return false;
    if (fabsf(f[5] * f[6] - thx) > 0.01f * thx || !(fabsf(f[7]) < 2.0f)) return false;
    memcpy(g_projection_was, (const void *)(uintptr_t)(p + 8), sizeof g_projection_was);
    g_offset_at = p;
    *(float *)(uintptr_t)(p + 0xb4) += 0.5f * k / thx;
    *(uint8_t *)(uintptr_t)(p + 8) = 1;  // (its matrices are to be made again)
    Cpu probe = *c;
    probe.x[0] = p;
    guest_call(&probe, g_get_matrix);
    return true;
}
static void projection_restore(void) {
    if (g_offset_at) memcpy((void *)(uintptr_t)(g_offset_at + 8), g_projection_was, sizeof g_projection_was);
    g_offset_at = 0;
}

// The sun's shadow map, the same for both eyes. The game fits that map to the view's camera each draw
// (al::GraphicsSystemInfo::updateViewGpu -> al::ShadowDirector::updateViewGpu(view, camera, projection), 1.0.0
// 0x7000a1e0d4, 1.4.1 0x700079e2c0),
// so each eye had its own fit - and where a shadow texel is about as wide as the eyes are apart (Shadow distance Very
// high in a large kingdom: 52,000 units in one map, ~25 units a texel, the eyes ~35 apart) the two maps rasterise a
// shadow differently: present in one eye, gone in the other, changing as the camera turns (owner, 2026-12-19: the
// Odyssey's shadow in the Sand Kingdom). The shadow director has a camera and projection of its own (a
// sead::LookAtCamera at +0x38, a sead::PerspectiveProjection at +0x98) that it fits the map to instead when a graphics
// parameter of its is set (the byte at +0x6c of the parameter at +0xb8 of its parameter table, [[director + 0x20] +
// 0x10]: a test camera the game fills from other parameters in its tick while the flag is set, and leaves alone
// otherwise). Here: the camera as the game made it - before the eye - and the scene's projection are put there and the
// flag is set for the length of the draw (odyssey_stereo_draw_end clears it). The map's fit and contents are then the
// same in both eyes, and the same as in 2D; the lookups still go through each eye's own view matrix.
// scene: the StageScene (+0x90 the LiveActorKit, its +0x38 the GraphicsSystemInfo, its +0xb0 the shadow director -
// 1.4.1: +0xb8; the director's own layout is the same in both builds, read from each one's update and updateViewGpu).
// ODYSSEY_STEREO_SHADOW_FIT=0 (tests): each eye's own fit, as before.
static uint64_t g_flag_at;
static uint8_t g_flag_was;
static bool guest_ptr(uint64_t p, uint64_t room) { return p >= GUEST_LO && p < GUEST_HI - room && !(p & 3); }
static void shadow_fit_shared(uint64_t scene, uint64_t cam, const void *view) {
    static int on = -1;
    static uint64_t director_at;
    if (on < 0) { const char *e = getenv("ODYSSEY_STEREO_SHADOW_FIT"); on = !(e && !atoi(e)); director_at = loader_main_is_v141() ? 0xb8 : 0xb0; }
    if (!on || !g_projection || !guest_ptr(scene, 0x98)) return;
    uint64_t kit = *(uint64_t *)(uintptr_t)(scene + 0x90);
    if (!guest_ptr(kit, 0x40)) return;
    uint64_t gfx = *(uint64_t *)(uintptr_t)(kit + 0x38);
    if (!guest_ptr(gfx, 0xc0)) return;
    uint64_t sd = *(uint64_t *)(uintptr_t)(gfx + director_at);
    if (!guest_ptr(sd, 0x160)) return;
    uint64_t table = *(uint64_t *)(uintptr_t)(sd + 0x20);
    if (!guest_ptr(table, 0x18)) return;
    table = *(uint64_t *)(uintptr_t)(table + 0x10);
    if (!guest_ptr(table, 0xc0)) return;
    uint64_t param = *(uint64_t *)(uintptr_t)(table + 0xb8);
    if (!guest_ptr(param, 0x70)) return;
    // (the same classes as the scene's own, or nothing is touched)
    if (*(uint64_t *)(uintptr_t)(sd + 0x38) != *(uint64_t *)(uintptr_t)cam ||
        *(uint64_t *)(uintptr_t)(sd + 0x98) != *(uint64_t *)(uintptr_t)g_projection) {
        static bool said;
        if (!said) { said = true; LOG("[stereo] the shadow director's camera isn't the scene's kind: each eye keeps its own shadow fit\n"); }
        return;
    }
    memcpy((void *)(uintptr_t)(sd + 0x40), view, 0x30 + 0x24);  // the view matrix, then eye / target / up
    memcpy((void *)(uintptr_t)(sd + 0x98 + 8), g_offset_at ? (const void *)g_projection_was : (const void *)(uintptr_t)(g_projection + 8),
           0xbc - 8);  // (as the game made it: before the eye's offset; its matrices are up to date)
    if (!g_flag_at) g_flag_was = *(uint8_t *)(uintptr_t)(param + 0x6c);
    g_flag_at = param + 0x6c;
    *(uint8_t *)(uintptr_t)g_flag_at = 1;
}

// (hle/odyssey_120.c proc_draw, after the frame's draw) the scene's projection as the game made it, and the shadow
// director's own behaviour again
void odyssey_stereo_draw_end(void) {
    projection_restore();
    if (g_flag_at) { *(uint8_t *)(uintptr_t)g_flag_at = g_flag_was; g_flag_at = 0; }
}

void odyssey_stereo_camera(Cpu *c, uint64_t scene, uint64_t cam, uint64_t update_matrix, float *pose, int eye);
static bool g_fit_here = true;
// (hle/odyssey_120.c stage_draw) the same without the shadow director's part, which then comes separately - after the
// game's graphics preparation, whose shadow director update would overwrite it: odyssey_stereo_shadow_fit, with the
// camera's matrix and eye / target / up (0x54 bytes, sead::LookAtCamera +8) as they were before the eye
void odyssey_stereo_camera_only(Cpu *c, uint64_t scene, uint64_t cam, uint64_t update_matrix, float *pose, int eye) {
    g_fit_here = false;
    odyssey_stereo_camera(c, scene, cam, update_matrix, pose, eye);
    g_fit_here = true;
}
void odyssey_stereo_shadow_fit(uint64_t scene, uint64_t cam, const void *view) {
    if (g_projection) shadow_fit_shared(scene, cam, view);
}

void odyssey_stereo_camera(Cpu *c, uint64_t scene, uint64_t cam, uint64_t update_matrix, float *pose, int eye) {
    if (!update_matrix || cam < GUEST_LO || cam >= GUEST_HI - 0x60) return;
    float depth = g_settings.stereo_depth;
    if (!(depth >= 0.1f && depth <= 6.0f)) depth = 1.5f;
    {   // ODYSSEY_STEREO_DEPTH=<percent> (tests; 0: both eyes from the one camera - what still differs between the
        // halves then isn't parallax but something the second draw does differently)
        static float env = -2.0f;
        if (env < -1.0f) { const char *e = getenv("ODYSSEY_STEREO_DEPTH"); env = e && *e ? (float)atof(e) : -1.0f; }
        if (env >= 0.0f) depth = env;
    }
    depth *= 0.01f;  // (percent of the width -> share of the width: the far parallax in NDC half-widths)
    float sign = eye ? 1.0f : -1.0f;  // (right eye: the camera moved to the right)
    if (g_settings.stereo_swap_eyes) sign = -sign;
    projection_restore();  // (never two eyes' offsets on one projection)
    float thx = tan_half_fovx(c, scene);
    float conv = convergence_update(pose, eye);
    float e = depth * conv * thx;  // the eye's offset from the game's camera, world units
    if (g_fit_here) shadow_fit_shared(scene, cam, (const void *)(uintptr_t)(cam + 8));  // (while the camera is still the game's own)
    // the camera's right vector: forward x up (looking down -z with +y up gives +x)
    float f[3] = {pose[3] - pose[0], pose[4] - pose[1], pose[5] - pose[2]};
    float fl = sqrtf(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]);
    if (!(fl > 1e-3f)) return;
    for (int i = 0; i < 3; i++) f[i] /= fl;
    const float *u = pose + 6;
    float r[3] = {f[1] * u[2] - f[2] * u[1], f[2] * u[0] - f[0] * u[2], f[0] * u[1] - f[1] * u[0]};
    float rl = sqrtf(r[0] * r[0] + r[1] * r[1] + r[2] * r[2]);
    if (!(rl > 1e-3f)) return;
    float k = -sign * depth * thx;  // the convergence: x' = x + k z in view space
    for (int i = 0; i < 3; i++) {
        r[i] /= rl;
        pose[i] += sign * e * r[i];      // eye
        pose[3 + i] += sign * e * r[i];  // target: parallel axes (toe-in would add vertical parallax)
    }
    Cpu draw = *c;
    draw.x[0] = cam;
    draw.x[1] = cam + 8;
    guest_call(&draw, update_matrix);
    // the convergence: x' = x + k z (in the projection; else on the view matrix - sead::Matrix34f, row-major, the
    // translation in column 3)
    bool off_axis = projection_offset(c, k, thx);
    float *m = (float *)(uintptr_t)(cam + 8);
    if (!off_axis) for (int j = 0; j < 4; j++) m[j] += k * m[8 + j];
    static int lg = -1;
    static uint64_t lg_ns;
    if (lg < 0) lg = getenv("ODYSSEY_LOG_STEREO") != NULL;
    if (lg && eye == 0 && plat_now_ns() - lg_ns > 2000000000ull) {
        lg_ns = plat_now_ns();
        LOG("[stereo] convergence %.0f (%s), eye offset %.2f, %s %.5f, tan(fovx/2) %.4f, depth %.2f%%\n", conv,
            !g_settings.stereo_auto_converge ? "manual" : g_from_depth ? "auto, from the picture's depth" : "auto", e, off_axis ? "off-axis" : "shear", k, thx, depth * 100.0f);
#ifndef __APPLE__
        { extern float renderer_stereo_scene_depth(uint64_t *frame); LOG("[stereo]   the camera's target %.0f away, the picture's near quartile %.0f\n", g_target_dist, renderer_stereo_scene_depth(NULL)); }
#endif
    }
}
