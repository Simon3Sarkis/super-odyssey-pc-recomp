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
#include "../odyssey_v141.h"
#include "../nvn/rqueue.h"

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
//
// Menus with a 3D Mario over a flat picture (StageScene::drawMain's "chromakey" drawing: the Odyssey's wardrobe, the
// pause menu). The scene isn't drawn there, so no depth arrives, and the camera's target is the room's (or none): the
// plane stayed where the room had it - 1134 in the cabin - with Mario drawn close to the camera, 4% of the picture's
// width apart between the eyes. The game puts him at a fixed distance along the view (read in both builds:
// StageSceneStateCloset::exeAppear 340, StageSceneStatePauseMenu::updatePlayerPose 500), so the plane goes there while
// the menu is drawn, at once, and back to where it was when the scene is drawn again.
static float g_menu_dist;  // (odyssey_stereo_menu) how far away this draw's menu has Mario; 0: the scene is drawn
void odyssey_stereo_menu(Cpu *c, uint64_t scene) {
    g_menu_dist = 0.0f;
    if (!g_settings.stereo_auto_converge || scene < GUEST_LO || scene >= GUEST_HI - 0x200 || (scene & 7)) return;
    bool v141 = loader_main_is_v141();
    uint64_t pause = *(uint64_t *)(uintptr_t)(scene + 0x180), closet = *(uint64_t *)(uintptr_t)(scene + 0x188);
    Cpu probe;
    if (pause >= GUEST_LO && pause < GUEST_HI - 0x100 && !*(uint8_t *)(uintptr_t)(pause + 0x10)) {  // (+0x10: the state is dead)
        probe = *c;
        probe.x[0] = pause;
        guest_call(&probe, v141 ? 0x7000495d10ull : 0x70004ea7ccull);  // StageSceneStatePauseMenu::isDrawChromakey
        if (probe.x[0] & 1) g_menu_dist = 500.0f;
        return;
    }
    if (closet < GUEST_LO || closet >= GUEST_HI - 0x200) return;
    probe = *c;
    probe.x[0] = scene, probe.x[1] = v141 ? 0x70012c5db8ull : 0x7001d8cb88ull;  // the StageScene's Closet nerve
    guest_call(&probe, v141 ? 0x70006c7c40ull : 0x7000959c58ull);               // al::isNerve
    if (!(probe.x[0] & 1)) return;
    probe = *c;
    probe.x[0] = closet;
    guest_call(&probe, v141 ? 0x7000480ce0ull : 0x70004d5838ull);  // StageSceneStateCloset::isDrawViewRenderer: the room still shows
    bool room = probe.x[0] & 1;
    if (room) {  // (fading in over the room, Mario is there already: its Appear nerve)
        probe = *c;
        probe.x[0] = closet, probe.x[1] = v141 ? 0x70012c6bc8ull : 0x7001d8d280ull;
        guest_call(&probe, v141 ? 0x70006c7c40ull : 0x7000959c58ull);
        room = !(probe.x[0] & 1);
    }
    if (!room) g_menu_dist = 340.0f;
}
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
    static float before_menu;  // (the scene's plane while a menu has its own; 0: no menu)
    if (g_menu_dist > 0.0f) {
        if (!(before_menu > 0.0f)) before_menu = have ? g_convergence : g_menu_dist;
        int s = g_settings.stereo_converge_scale;
        g_from_depth = false, g_target_dist = g_menu_dist;
        return g_convergence = g_menu_dist * (float)(s < 50 ? 50 : s > 200 ? 200 : s) / 100.0f;
    }
    if (before_menu > 0.0f) g_convergence = before_menu, before_menu = 0.0f, settle = 8;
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
    // At rest the plane holds still until its target is 2% away: the picture's depth wobbles a little from frame to frame,
    // and each wobble moved both eyes by a hair - too little to see in the scene, but the edges in the low-resolution
    // picture of the Odyssey's mirror flickered with it.
    static bool resting;
    if (settle > 0 || fabsf(target - g_convergence) > 0.02f * g_convergence) resting = false;
    else if (fabsf(target - g_convergence) < 0.003f * g_convergence) resting = true;
    if (settle > 0) settle--, g_convergence = target;
    else if (!resting) g_convergence += (target - g_convergence) * (1.0f - expf(-dt / 0.35f));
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

// The mirrors (the Odyssey's cabin: the Mirror actor HomeMirror). al::ShaderMirrorDirector holds two cameras, each the
// scene's camera reflected in its mirror actor, made once a tick; al::ViewRenderer::drawMirror draws the room from the
// one in use with the draw's own projection; and the glass looks that picture up through projection x mirror camera, a
// matrix the mirror actor's control writes into its material, once a tick as well. In 3D the picture was then drawn
// with the eye's off-centre projection and looked up with the centred one - the reflection slid sideways, the other way
// in each eye, past the picture's edge in one - and both eyes had the one reflection.
// So for each eye's draw, the scene's camera and projection being the eye's: the director's cameras are made again by
// the game's own function, and the mirror actors' control is run again. Same layout in 1.0.0 and 1.4.1 but for the
// director's place in the graphics system (+0xc8 / +0xd0): the cameras at +0x4a30 and +0x4a90 (sead::LookAtCamera), the
// actors at +0x4af0 and +0x4af8, the parameters at [[+0x4a28] + 0x10] (the planes' offsets at [+0x30], [+0x38] + 0x6c;
// portal mode at [+0x60] + 0x6c: its cameras are made otherwise and left as they are).
// The material reaches the GPU's memory once a tick (al::ModelCtrl::updateModelDrawBuffer), into the tick's one of its
// buffers, which both eyes' draws read: so it is written again here (nn::g3d::ModelObj::CalculateMaterial, for each
// buffer), after the render thread has run what is queued - the other eye's draws read the same memory.
// That wait for each eye cost the cabin a tenth of its frame rate (165 -> 148 FPS at 4K), so it is done once for a
// mirror's model: where the matrix landed in the buffers is looked up then (mirror_learn), and from the next draw on the
// matrix is made here and written there by the render thread, in order with the lists (rq_guest_write). Where it isn't
// found, each draw waits.
// ODYSSEY_STEREO_MIRROR=0 (tests): as before.
typedef struct { uint64_t model; int mats, buffers, found; int16_t at[16]; bool transposed[16]; } MirrorPlace;
static uint64_t mirror_buffer(Cpu *c, uint64_t material, int b, uint64_t *size) {  // the CPU's address of a material's uniforms
    *size = *(uint64_t *)(uintptr_t)(material + 0x60);
    uint64_t blocks = *(uint64_t *)(uintptr_t)(material + 0x40);
    if (!(*(uint8_t *)(uintptr_t)(material + 8) & 1) || *size < 64 || *size > 0x8000 || !guest_ptr(blocks, 0x48 * 4)) return 0;
    Cpu probe = *c;
    probe.x[0] = blocks + 0x48 * (uint64_t)b;
    guest_call(&probe, loader_main_is_v141() ? ODYSSEY_V141_BUFFER_MAP : 0x7000ae6e40ull);
    return guest_ptr(probe.x[0], *size) ? probe.x[0] : 0;
}
// the matrix the glass looks the picture up with: projection x the mirror's camera (rows; as control makes it)
static void mirror_matrix(const float *p, const float *v, float m[16]) {
    for (int r = 0; r < 4; r++)
        for (int k = 0; k < 4; k++)
            m[4 * r + k] = p[4 * r] * v[k] + p[4 * r + 1] * v[4 + k] + p[4 * r + 2] * v[8 + k] + (k == 3 ? p[4 * r + 3] : 0.0f);
}
static void mirror_learn(Cpu *c, MirrorPlace *pl, uint64_t model, int buffers, const float m[16]) {
    memset(pl, 0, sizeof *pl);
    pl->model = model, pl->buffers = buffers, pl->mats = *(uint16_t *)(uintptr_t)(model + 0x32);
    uint64_t mats = *(uint64_t *)(uintptr_t)(model + 0x48);
    float big = 0.0f;
    for (int i = 0; i < 16; i++) big = fmaxf(big, fabsf(m[i]));
    for (int i = 0; i < pl->mats && i < 16; i++) {
        pl->at[i] = -1;
        uint64_t size, at = guest_ptr(mats, 0x80 * 16) ? mirror_buffer(c, mats + 0x80 * (uint64_t)i, 0, &size) : 0;
        for (uint64_t o = 0; at && o + 64 <= size && pl->at[i] < 0; o += 16)
            for (int t = 0; t < 2; t++) {
                const float *f = (const float *)(uintptr_t)(at + o);
                bool same = true;
                for (int k = 0; k < 16 && same; k++) {
                    float want = t ? m[4 * (k & 3) + (k >> 2)] : m[k];
                    same = fabsf(f[k] - want) <= 1e-4f * fabsf(want) + 1e-6f * big;
                }
                if (same) { pl->at[i] = (int16_t)o, pl->transposed[i] = t, pl->found++; break; }
            }
    }
    if (pl->mats > 16) pl->found = 0;
    LOG("[stereo] mirror: %d material(s), %d buffers, the lookup matrix found in %d\n", pl->mats, buffers, pl->found);
}
static bool mirror_queue(Cpu *c, const MirrorPlace *pl, const float m[16]) {
    uint64_t mats = *(uint64_t *)(uintptr_t)(pl->model + 0x48);
    if (!guest_ptr(mats, 0x80 * 16)) return false;
    RqGuestWrite *w[2] = {calloc(1, sizeof **w), calloc(1, sizeof **w)};
    bool ok = w[0] && w[1];
    for (int i = 0; i < pl->mats && ok; i++) {
        if (pl->at[i] < 0) continue;
        RqGuestWrite *q = w[pl->transposed[i]];
        for (int b = 0; b < pl->buffers && ok; b++) {
            uint64_t size, at = mirror_buffer(c, mats + 0x80 * (uint64_t)i, b, &size);
            ok = at && (uint64_t)pl->at[i] + 64 <= size && q->n < 16;
            if (ok) q->addr[q->n++] = at + (uint64_t)pl->at[i];
        }
    }
    for (int t = 0; t < 2; t++) {
        if (!ok || !w[t]->n) { free(w[t]); continue; }
        float f[16];
        for (int k = 0; k < 16; k++) f[k] = t ? m[4 * (k & 3) + (k >> 2)] : m[k];
        memcpy(w[t]->data, f, sizeof f);
        rq_guest_write(w[t]);
    }
    return ok;
}
static uint64_t g_mirror_at;          // the director whose cameras are an eye's now; 0: none
static uint8_t g_mirror_was[0xc0];
static void mirror_restore(void) {
    if (g_mirror_at) memcpy((void *)(uintptr_t)(g_mirror_at + 0x4a30), g_mirror_was, sizeof g_mirror_was);
    g_mirror_at = 0;
}
void odyssey_stereo_mirror(Cpu *c, uint64_t scene) {
    static int on = -1;
    static bool v141;
    static uint64_t get_projection;
    if (on < 0) {
        const char *e = getenv("ODYSSEY_STEREO_MIRROR");
        on = !(e && !atoi(e));
        v141 = loader_main_is_v141();
        get_projection = loader_find_symbol("_ZN2al13getProjectionEPKNS_10IUseCameraEi");
    }
    mirror_restore();
    if (!on || !g_projection || !get_projection || !guest_ptr(scene, 0x98)) return;
    uint64_t kit = *(uint64_t *)(uintptr_t)(scene + 0x90);
    if (!guest_ptr(kit, 0x40)) return;
    uint64_t gfx = *(uint64_t *)(uintptr_t)(kit + 0x38);
    if (!guest_ptr(gfx, 0xd8)) return;
    uint64_t md = *(uint64_t *)(uintptr_t)(gfx + (v141 ? 0xd0 : 0xc8));
    if (!guest_ptr(md, 0x4b08)) return;
    const uint64_t *actor = (const uint64_t *)(uintptr_t)(md + 0x4af0);
    if (!actor[0] && !actor[1]) return;  // (no mirror here)
    uint64_t look_at = *(uint64_t *)(uintptr_t)(md + 0x4a30);
    if (look_at != *(uint64_t *)(uintptr_t)(md + 0x4a90) || !guest_ptr(look_at, 0x28)) return;
    uint64_t param = *(uint64_t *)(uintptr_t)(md + 0x4a28);
    if (!guest_ptr(param, 0x18)) return;
    param = *(uint64_t *)(uintptr_t)(param + 0x10);
    if (!guest_ptr(param, 0x68)) return;
    uint64_t portal = *(uint64_t *)(uintptr_t)(param + 0x60);
    if (!guest_ptr(portal, 0x70)) return;
    memcpy(g_mirror_was, (const void *)(uintptr_t)(md + 0x4a30), sizeof g_mirror_was);
    g_mirror_at = md;
    Cpu probe = *c;
    // (the mirror's lookup takes its projection from the scene's view 1: the eye's for as long)
    probe.x[0] = scene + 0x18, probe.x[1] = 1;
    guest_call(&probe, get_projection);
    uint64_t p1 = probe.x[0];
    uint8_t p1_was[0xbc - 8];
    bool own = p1 != g_projection && guest_ptr(p1, 0xbc) && *(uint64_t *)(uintptr_t)p1 == *(uint64_t *)(uintptr_t)g_projection;
    if (own) {
        memcpy(p1_was, (const void *)(uintptr_t)(p1 + 8), sizeof p1_was);
        memcpy((void *)(uintptr_t)(p1 + 8), (const void *)(uintptr_t)(g_projection + 8), sizeof p1_was);
    }
    for (int i = 0; i < 2; i++) {
        if (!guest_ptr(actor[i], 0x110)) continue;
        uint64_t plane = *(uint64_t *)(uintptr_t)(param + 0x30 + 8 * i);
        if (!*(uint8_t *)(uintptr_t)(portal + 0x6c) && guest_ptr(plane, 0x70)) {
            probe = *c;
            probe.x[0] = md + 0x4a30 + 0x60 * i, probe.x[1] = actor[i];
            memcpy(&probe.v[0], (const void *)(uintptr_t)(plane + 0x6c), 4);
            guest_call(&probe, v141 ? 0x7000789aa0ull : 0x7000a07bacull);
        }
        uint64_t keeper = *(uint64_t *)(uintptr_t)(actor[i] + 0x88);  // al::ModelKeeper, its al::ModelCtrl, its ModelObj
        uint64_t ctrl = guest_ptr(keeper, 0x18) ? *(uint64_t *)(uintptr_t)(keeper + 0x10) : 0;
        uint64_t model = guest_ptr(ctrl, 0x160) ? *(uint64_t *)(uintptr_t)ctrl : 0;
        int buffers = model ? *(int *)(uintptr_t)(ctrl + 0x158) : 0;
        if (!guest_ptr(model, 0x50) || buffers < 1 || buffers > 4) continue;
        float m[16];
        mirror_matrix((const float *)(uintptr_t)(g_projection + 0x4c), (const float *)(uintptr_t)(md + 0x4a30 + 0x60 * i + 8), m);
        static MirrorPlace place[2];
        MirrorPlace *pl = &place[i];
        bool known = pl->model == model && pl->buffers == buffers && pl->mats == *(uint16_t *)(uintptr_t)(model + 0x32);
        if (known && pl->found && !*(uint8_t *)(uintptr_t)(portal + 0x6c) && mirror_queue(c, pl, m)) continue;
        if (rq_enabled()) rq_drain();
        probe = *c;
        probe.x[0] = actor[i];
        guest_call(&probe, v141 ? 0x700078a830ull : 0x7000a08bd4ull);  // al::MirrorActorBase::control
        for (int b = 0; b < buffers; b++) {
            probe = *c;
            probe.x[0] = model, probe.x[1] = (uint64_t)b;
            guest_call(&probe, v141 ? 0x70008f5e04ull : 0x7000b1a44cull);
        }
        if (!known) mirror_learn(c, pl, model, buffers, m);
    }
    if (own) memcpy((void *)(uintptr_t)(p1 + 8), p1_was, sizeof p1_was);
    static int lg = -1;
    if (lg < 0) lg = getenv("ODYSSEY_LOG_STEREO") ? 4 : 0;
    if (lg > 0) {
        lg--;
        const float *a = (const float *)(g_mirror_was + 0x38), *b = (const float *)(uintptr_t)(md + 0x4a30 + 0x38);
        LOG("[stereo] mirror: camera %.2f %.2f %.2f -> %.2f %.2f %.2f, view 1 has %s projection\n", a[0], a[1], a[2], b[0], b[1], b[2], own ? "its own" : "the scene's");
    }
}

// (hle/odyssey_120.c proc_draw, after the frame's draw) the scene's projection as the game made it, and the shadow
// director's own behaviour again
void odyssey_stereo_draw_end(void) {
    g_menu_dist = 0.0f;
    mirror_restore();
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
