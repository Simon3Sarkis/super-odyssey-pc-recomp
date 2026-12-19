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
static float tan_half_fovx(Cpu *c, uint64_t scene) {
    static uint64_t get_projection, get_matrix;
    static int tried;
    if (!tried) {
        tried = 1;
        get_projection = loader_find_symbol("_ZN2al13getProjectionEPKNS_10IUseCameraEi");
        get_matrix = loader_find_symbol("_ZNK4sead10Projection25getDeviceProjectionMatrixEv");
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
                if (p00 > 0.05f && p00 < 50.0f) { last = 1.0f / p00; last_p00 = p00; return last; }
            }
        }
    }
    if (last > 0.0f) return last;
    (void)last_p00;
    return g_aspect_note * tanf(g_fovy_note * 0.5f);
}

// The convergence for this frame: eased toward the target's distance (auto), or the setting (manual)
static float convergence_update(const float *pose, int eye) {
    static uint64_t last_ns;
    static float last_eye[3];
    static bool have;
    if (!g_settings.stereo_auto_converge) {
        int d = g_settings.stereo_convergence;
        g_convergence = (float)(d < 100 ? 100 : d > 20000 ? 20000 : d);
        have = false;
        return g_convergence;
    }
    if (eye != 0 && have) return g_convergence;  // (the pair's second draw: the same plane)
    float dx = pose[3] - pose[0], dy = pose[4] - pose[1], dz = pose[5] - pose[2];
    float dist = sqrtf(dx * dx + dy * dy + dz * dz);
    int sc = g_settings.stereo_converge_scale;
    float target = dist * (float)(sc < 50 ? 50 : sc > 200 ? 200 : sc) / 100.0f;
    if (!(target > 150.0f)) target = 150.0f;
    if (target > 50000.0f) target = 50000.0f;
    uint64_t now = plat_now_ns();
    float dt = have && now > last_ns ? (float)(now - last_ns) / 1e9f : 0.0f;
    if (dt > 0.1f) dt = 0.1f;
    float travel = 0.0f;
    for (int i = 0; i < 3; i++) { float d = pose[i] - last_eye[i]; travel += d * d; }
    bool cut = !have || fabsf(target - g_convergence) > 0.5f * fmaxf(target, g_convergence) || travel > 400.0f * 400.0f;
    if (cut) g_convergence = target;
    else g_convergence += (target - g_convergence) * (1.0f - expf(-dt / 0.35f));
    memcpy(last_eye, pose, sizeof last_eye);
    last_ns = now;
    have = true;
    return g_convergence;
}

void odyssey_stereo_camera(Cpu *c, uint64_t scene, uint64_t cam, uint64_t update_matrix, float *pose, int eye) {
    if (!update_matrix || cam < GUEST_LO || cam >= GUEST_HI - 0x60) return;
    float depth = g_settings.stereo_depth;
    if (!(depth >= 0.1f && depth <= 6.0f)) depth = 1.5f;
    depth *= 0.01f;  // (percent of the width -> share of the width: the far parallax in NDC half-widths)
    float sign = eye ? 1.0f : -1.0f;  // (right eye: the camera moved to the right)
    if (g_settings.stereo_swap_eyes) sign = -sign;
    float thx = tan_half_fovx(c, scene);
    float conv = convergence_update(pose, eye);
    float e = depth * conv * thx;  // the eye's offset from the game's camera, world units
    // the camera's right vector: forward x up (looking down -z with +y up gives +x)
    float f[3] = {pose[3] - pose[0], pose[4] - pose[1], pose[5] - pose[2]};
    float fl = sqrtf(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]);
    if (!(fl > 1e-3f)) return;
    for (int i = 0; i < 3; i++) f[i] /= fl;
    const float *u = pose + 6;
    float r[3] = {f[1] * u[2] - f[2] * u[1], f[2] * u[0] - f[0] * u[2], f[0] * u[1] - f[1] * u[0]};
    float rl = sqrtf(r[0] * r[0] + r[1] * r[1] + r[2] * r[2]);
    if (!(rl > 1e-3f)) return;
    for (int i = 0; i < 3; i++) {
        r[i] /= rl;
        pose[i] += sign * e * r[i];      // eye
        pose[3 + i] += sign * e * r[i];  // target: parallel axes (toe-in would add vertical parallax)
    }
    Cpu draw = *c;
    draw.x[0] = cam;
    draw.x[1] = cam + 8;
    guest_call(&draw, update_matrix);
    // the convergence: x' = x + k z on the view matrix (sead::Matrix34f, row-major, the translation in column 3)
    float k = -sign * depth * thx;
    float *m = (float *)(uintptr_t)(cam + 8);
    for (int j = 0; j < 4; j++) m[j] += k * m[8 + j];
    static int lg = -1;
    static uint64_t lg_ns;
    if (lg < 0) lg = getenv("ODYSSEY_LOG_STEREO") != NULL;
    if (lg && eye == 0 && plat_now_ns() - lg_ns > 2000000000ull) {
        lg_ns = plat_now_ns();
        LOG("[stereo] convergence %.0f (%s), eye offset %.2f, shear %.5f, tan(fovx/2) %.4f, depth %.2f%%\n", conv,
            g_settings.stereo_auto_converge ? "auto" : "manual", e, k, thx, depth * 100.0f);
    }
}
