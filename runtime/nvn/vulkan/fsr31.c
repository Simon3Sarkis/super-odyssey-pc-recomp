// AMD FSR 3.1 temporal upscaler on our renderer: AMD's GLSL passes (third_party/fsr31/shaders: FidelityFX SDK 1.1.4,
// FSR 3.1.4, MIT, unchanged), with the host side of AMD's ffx_fsr3upscaler.cpp redone here - its resources, constants
// and the passes of a frame: prepare inputs -> luminance pyramid (SPD) -> shading change pyramid (SPD) -> shading
// change -> prepare reactivity -> luminance instability -> accumulate (-> RCAS sharpening). For Linux / the Steam Deck,
// where AMD's own runtime (a Windows DLL: fsr3_sdk.c) can't go; on Windows it stands in when that one is missing.
// Shaders: read from fsr31/ next to the executable (in the repository: third_party/fsr31/shaders), their #includes
// expanded here, compiled on a thread at the first use (a few frames of plain scaling until then). Every image stays in
// the GENERAL layout, with a full barrier between passes.
// Permutation: motion vectors at the render size and without the jitter, depth not inverted, auto exposure on; half
// floats where the GPU has them; the HDR colour path built when HDR output is on.
#include "fsr2.h"

#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../paths.h"
#include "../../platform.h"

enum {  // our images (the caller's first)
    R_COLOR, R_DEPTH, R_MOTION, R_OUTPUT,
    R_RECON, R_DMV, R_DDEPTH, R_ACCUM1, R_ACCUM2, R_LUMA1, R_LUMA2, R_HISTORY1, R_HISTORY2, R_UP1, R_UP2, R_FP16,
    R_SHADING, R_NEWLOCKS, R_SPD, R_FARMIP, R_DREACTIVE, R_ATOMIC, R_LANCZOS, R_REACTIVE0, R_INFO,
    R_COUNT
};
enum { CB_MAIN, CB_SPD, CB_RCAS, CB_COUNT };
enum { P_INPUTS, P_LUMA, P_SHADING_PYR, P_SHADING, P_REACTIVITY, P_INSTABILITY, P_ACCUM, P_ACCUM_SHARP, P_RCAS, P_COUNT };
enum { K_SRV, K_UAV, K_CB };
enum { SPD_MIPS = 6, MAX_BIND = 16, SAMPLER_POINT = 30, SAMPLER_LINEAR = 31 };

typedef struct {
    VkImage image;
    VmaAllocation mem;
    VkImageView view, mip[SPD_MIPS];
    VkFormat format;
    uint32_t w, h, mips;
} Img;

// A binding of a pass: what goes there. flip: which of a pair (res, res + 1) - 0 always res; 1 the even frame's first
// (last frame's), 2 the other (this frame's); mip: -1 the whole image
typedef struct { uint8_t binding, kind, res, flip; int8_t mip; } Bind;
typedef struct {
    VkDescriptorSetLayout set;
    VkPipelineLayout layout;
    VkPipeline pipeline;
    Bind b[MAX_BIND];
    int n;
} Pass;
typedef struct { _Atomic int state; Pass pass[P_COUNT]; } Variant;  // state: 0 untried, 1 building, 2 ready, -1 failed

static struct {
    VkSampler point, linear;
    Variant v[2];  // (LDR, HDR colour)
    Img img[R_COUNT];
    uint32_t mw, mh, dw, dh;  // the images' max render and display sizes
    uint32_t frame;           // (its parity picks the ping-pong images)
    bool first, hdr;
    float pre_exposure;
    struct {  // = cbFSR3UPSCALER_t (std140, the same offsets)
        int32_t render[2], prev_render[2], upscale[2], prev_upscale[2], max_render[2], max_upscale[2];
        float device_to_view[4], jitter[2], prev_jitter[2], motion_scale[2], downscale[2], motion_jitter_cancel[2];
        float tan_half_fov, jitter_phases, dt, delta_pre_exposure, view_to_meters, frame_index;
        float velocity_factor, reactiveness_scale, shading_change_scale, accumulation_added, min_disocclusion_accumulation;
        float pad[3];
    } c;
} f3;
_Static_assert(sizeof f3.c == 160, "cbFSR3UPSCALER_t");

// ------------------------------------------------------------------ shaders
typedef struct { char *s; size_t n, cap; } Buf;
static void put(Buf *b, const char *s, size_t n) {
    if (b->n + n + 1 > b->cap) b->s = realloc(b->s, b->cap = (b->n + n + 1) * 2);
    memcpy(b->s + b->n, s, n);
    b->n += n;
    b->s[b->n] = 0;
}

static char *read_text(const char *name) {
    char rel[96], dev[160], path[1100];
    snprintf(rel, sizeof rel, "fsr31/%s", name);
    snprintf(dev, sizeof dev, "third_party/fsr31/shaders/%s", name);
    FILE *f = rt_resource(rel, dev, path, sizeof path) ? fopen(path, "rb") : NULL;
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *s = malloc((size_t)n + 1);
    if (s && fread(s, 1, (size_t)n, f) != (size_t)n) { free(s); s = NULL; }
    if (s) s[n] = 0;
    fclose(f);
    return s;
}

// The source with its #include "folder/x" lines replaced by the files (all in one folder here). Headers not shipped
// (the CPU's, HLSL's) are only included under #ifs that are false here: this expansion doesn't evaluate them, and
// were one needed, the compile would say so.
static bool expand(Buf *out, const char *name, int depth) {
    char *src = read_text(name);
    if (!src) return depth > 0;
    bool ok = true;
    for (char *p = src; *p && ok;) {
        char *e = strchr(p, '\n');
        size_t n = e ? (size_t)(e - p + 1) : strlen(p);
        const char *q = p;
        while (*q == ' ' || *q == '\t') q++;
        char inc[96];
        if (depth < 8 && sscanf(q, "#include \"%95[^\"]\"", inc) == 1)
            ok = expand(out, strrchr(inc, '/') ? strrchr(inc, '/') + 1 : inc, depth + 1);
        else if (strncmp(q, "#extension GL_GOOGLE_include_directive", 38)) put(out, p, n);
        p += n;
    }
    put(out, "\n", 1);
    free(src);
    return ok;
}

// (same length or shorter: padded with spaces)
static void replace_text(char *s, const char *from, const char *to) {
    size_t n = strlen(from), m = strlen(to);
    if (m > n) return;
    for (; (s = strstr(s, from)) != NULL; s += n) memcpy(s, to, m), memset(s + m, ' ', n - m);
}

static bool binding_target(int kind, const char *name, Bind *b) {
    static const struct { const char *n; uint8_t res, flip; } srv[] = {
        {"INPUT_COLOR", R_COLOR}, {"INPUT_MOTION_VECTORS", R_MOTION}, {"INPUT_DEPTH", R_DEPTH},
        {"INPUT_EXPOSURE", R_INFO}, {"FRAME_INFO", R_INFO},  // (auto exposure: the frame's own)
        {"REACTIVE_MASK", R_REACTIVE0}, {"TRANSPARENCY_AND_COMPOSITION_MASK", R_REACTIVE0},
        {"RECONSTRUCTED_PREV_NEAREST_DEPTH", R_RECON}, {"DILATED_MOTION_VECTORS", R_DMV}, {"DILATED_DEPTH", R_DDEPTH},
        {"INTERNAL_UPSCALED", R_UP1, 1}, {"RCAS_INPUT", R_UP1, 2}, {"ACCUMULATION", R_ACCUM1, 1},
        {"LUMA_HISTORY", R_HISTORY1, 1}, {"CURRENT_LUMA", R_LUMA1, 1}, {"PREVIOUS_LUMA", R_LUMA1, 2},
        {"LANCZOS_LUT", R_LANCZOS}, {"SPD_MIPS", R_SPD}, {"DILATED_REACTIVE_MASKS", R_DREACTIVE}, {"NEW_LOCKS", R_NEWLOCKS},
        {"FARTHEST_DEPTH", R_FP16}, {"FARTHEST_DEPTH_MIP1", R_FARMIP}, {"SHADING_CHANGE", R_SHADING}, {"LUMA_INSTABILITY", R_FP16}};
    static const struct { const char *n; uint8_t res, flip; } uav[] = {
        {"RECONSTRUCTED_PREV_NEAREST_DEPTH", R_RECON}, {"DILATED_MOTION_VECTORS", R_DMV}, {"DILATED_DEPTH", R_DDEPTH},
        {"INTERNAL_UPSCALED", R_UP1, 2}, {"ACCUMULATION", R_ACCUM1, 2}, {"LUMA_HISTORY", R_HISTORY1, 2},
        {"CURRENT_LUMA", R_LUMA1, 1}, {"UPSCALED_OUTPUT", R_OUTPUT}, {"DILATED_REACTIVE_MASKS", R_DREACTIVE},
        {"FRAME_INFO", R_INFO}, {"SPD_GLOBAL_ATOMIC", R_ATOMIC}, {"NEW_LOCKS", R_NEWLOCKS}, {"SHADING_CHANGE", R_SHADING},
        {"FARTHEST_DEPTH", R_FP16}, {"FARTHEST_DEPTH_MIP1", R_FARMIP}, {"LUMA_INSTABILITY", R_FP16}};
    b->mip = -1, b->flip = 0;
    if (kind == K_CB) {
        b->res = !strcmp(name, "FSR3UPSCALER") ? CB_MAIN : !strcmp(name, "SPD") ? CB_SPD : !strcmp(name, "RCAS") ? CB_RCAS : 255;
        return b->res != 255;
    }
    int m;
    if (kind == K_UAV && sscanf(name, "SPD_MIPS_LEVEL_%d", &m) == 1 && m >= 0 && m < SPD_MIPS) {
        b->res = R_SPD, b->mip = (int8_t)m;
        return true;
    }
    if (kind == K_SRV) {
        for (size_t i = 0; i < sizeof srv / sizeof *srv; i++)
            if (!strcmp(srv[i].n, name)) { b->res = srv[i].res, b->flip = srv[i].flip; return true; }
    } else
        for (size_t i = 0; i < sizeof uav / sizeof *uav; i++)
            if (!strcmp(uav[i].n, name)) { b->res = uav[i].res, b->flip = uav[i].flip; return true; }
    return false;
}

static bool build_pass(Pass *p, const char *file, const char *options) {
    char *head = read_text(file);  // (the pass's own text: its binding numbers, before any #include)
    Buf b = {0}, src = {0};
    if (!head || !expand(&b, file, 0)) { free(head), free(b.s); return false; }
    // the options after #version (which must come first)
    char *v = strstr(b.s, "#version"), *eol = v ? strchr(v, '\n') : NULL;
    if (!eol) { free(head), free(b.s); return false; }
    put(&src, b.s, (size_t)(eol - b.s + 1));
    put(&src, options, strlen(options));
    put(&src, eol + 1, strlen(eol + 1));
    free(b.s);
    replace_text(src.s, "binding = 1000)", "binding = 30)");  // (the samplers: no layout with a thousand bindings)
    replace_text(src.s, "binding = 1001)", "binding = 31)");
    // (AMD's own image for this is half floats; the shader names it rgba8: a mismatch the driver may take either way)
    replace_text(src.s, "BIND_UAV_LUMA_HISTORY, rgba8) uniform", "BIND_UAV_LUMA_HISTORY,rgba16f)uniform");
    VkDescriptorSetLayoutBinding lb[MAX_BIND + 2];
    p->n = 0;
    bool ok = true;
    for (char *q = head; (q = strstr(q, "#define FSR3UPSCALER_BIND_")) != NULL; q++) {
        char kind[4] = "", name[64] = "";
        int num = -1;
        if (sscanf(q + 26, "%3[A-Z]_%63[A-Z0-9_] %d", kind, name, &num) != 3 || num < 0 || num >= SAMPLER_POINT) continue;
        int k = !strcmp(kind, "SRV") ? K_SRV : !strcmp(kind, "UAV") ? K_UAV : K_CB;
        bool seen = false;  // (one number for two names under an #if: the first is the one our options keep)
        for (int i = 0; i < p->n; i++) seen |= p->b[i].binding == num;
        if (seen) continue;
        Bind *bd = &p->b[p->n];
        if (p->n == MAX_BIND || !binding_target(k, name, bd)) { LOG("[fsr3.1] %s: binding %s\n", file, name); ok = false; break; }
        bd->binding = (uint8_t)num, bd->kind = (uint8_t)k;
        lb[p->n++] = (VkDescriptorSetLayoutBinding){(uint32_t)num, k == K_SRV ? VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE :
            k == K_UAV ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE : VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL};
    }
    free(head);
    for (int k = 0; k < 2; k++)
        lb[p->n + k] = (VkDescriptorSetLayoutBinding){SAMPLER_POINT + (uint32_t)k, VK_DESCRIPTOR_TYPE_SAMPLER, 1,
            VK_SHADER_STAGE_COMPUTE_BIT, k ? &f3.linear : &f3.point};
    VkShaderModule m = ok ? vk_compile_glsl(src.s, STAGE_COMPUTE, file) : VK_NULL_HANDLE;
    free(src.s);
    if (!m) return false;
    VkDescriptorSetLayoutCreateInfo si = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = (uint32_t)p->n + 2, .pBindings = lb};
    VkResult r = vkCreateDescriptorSetLayout(g_vk.dev, &si, NULL, &p->set);
    VkPipelineLayoutCreateInfo li = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &p->set};
    if (r == VK_SUCCESS) r = vkCreatePipelineLayout(g_vk.dev, &li, NULL, &p->layout);
    VkComputePipelineCreateInfo pi = {.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT,
                  .module = m, .pName = "main"}, .layout = p->layout};
    if (r == VK_SUCCESS) r = vkCreateComputePipelines(g_vk.dev, VK_NULL_HANDLE, 1, &pi, NULL, &p->pipeline);
    vkDestroyShaderModule(g_vk.dev, m, NULL);
    if (r != VK_SUCCESS) LOG("[fsr3.1] %s: pipeline failed (%d)\n", file, r);
    return r == VK_SUCCESS;
}

static void *build_thread(void *arg) {
    bool hdr = arg != NULL;
    Variant *v = &f3.v[hdr];
    // The passes built with half floats, a bit each (ODYSSEY_FSR31_FP16=<mask>: tests). Not the two pyramids: AMD's GLSL
    // has their half float versions as stubs that read nothing (SpdLoadSourceImageH returns 0), so there would be no
    // luminance average and no exposure - in HDR the picture was a third too dark.
    const char *e = getenv("ODYSSEY_FSR31_FP16");
    int half = !g_vk.half_floats ? 0 : e ? (int)strtol(e, NULL, 0) : 0x1ff & ~(1 << P_LUMA | 1 << P_SHADING_PYR);
    static const char *const files[P_COUNT] = {"prepare_inputs", "luma_pyramid", "shading_change_pyramid", "shading_change",
        "prepare_reactivity", "luma_instability", "accumulate", "accumulate", "rcas"};
    uint64_t t0 = plat_now_ns();
    bool ok = true;
    for (int i = 0; i < P_COUNT && ok; i++) {
        char opt[900], file[80];
        snprintf(opt, sizeof opt, "#define FFX_GPU 1\n#define FFX_GLSL 1\n#define FFX_HALF %d\n"
            "#define FFX_FSR3UPSCALER_OPTION_UPSAMPLE_SAMPLERS_USE_DATA_HALF 0\n"
            "#define FFX_FSR3UPSCALER_OPTION_ACCUMULATE_SAMPLERS_USE_DATA_HALF 0\n"
            "#define FFX_FSR3UPSCALER_OPTION_REPROJECT_SAMPLERS_USE_DATA_HALF %d\n"
            "#define FFX_FSR3UPSCALER_OPTION_POSTPROCESSLOCKSTATUS_SAMPLERS_USE_DATA_HALF 0\n"
            "#define FFX_FSR3UPSCALER_OPTION_UPSAMPLE_USE_LANCZOS_TYPE 2\n#define FFX_FSR3UPSCALER_OPTION_REPROJECT_USE_LANCZOS_TYPE 1\n"
            "#define FFX_FSR3UPSCALER_OPTION_HDR_COLOR_INPUT %d\n#define FFX_FSR3UPSCALER_OPTION_LOW_RESOLUTION_MOTION_VECTORS 1\n"
            "#define FFX_FSR3UPSCALER_OPTION_JITTERED_MOTION_VECTORS 0\n#define FFX_FSR3UPSCALER_OPTION_INVERTED_DEPTH 0\n"
            "#define FFX_FSR3UPSCALER_OPTION_APPLY_SHARPENING %d\n", half >> i & 1, !(half & 0x1000), hdr, i == P_ACCUM_SHARP);
        snprintf(file, sizeof file, "ffx_fsr3upscaler_%s_pass.glsl", files[i]);
        ok = build_pass(&v->pass[i], file, opt);
    }
    if (ok) LOG("[fsr3.1] passes built in %.0f ms (%s%s)\n", (plat_now_ns() - t0) / 1e6, half ? "half floats" : "full precision", hdr ? ", HDR" : "");
    else LOG("[fsr3.1] unavailable: shaders missing or not built\n");
    atomic_store(&v->state, ok ? 2 : -1);
    return NULL;
}

// (any thread: true until a build failed - the build happens on a thread, begun by the first dispatch)
bool vk_fsr31_available(void) { return atomic_load(&f3.v[0].state) >= 0 && g_vk.storage_write_without_format; }

static bool ensure_built(bool hdr) {
    Variant *v = &f3.v[hdr];
    int s = atomic_load(&v->state);
    if (s) return s == 2;
    if (!f3.point) {
        VkSamplerCreateInfo sc = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
            .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .maxLod = VK_LOD_CLAMP_NONE};
        VkResult r = vkCreateSampler(g_vk.dev, &sc, NULL, &f3.point);
        sc.magFilter = sc.minFilter = VK_FILTER_LINEAR, sc.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
        if (r == VK_SUCCESS) r = vkCreateSampler(g_vk.dev, &sc, NULL, &f3.linear);
        if (r != VK_SUCCESS) { atomic_store(&v->state, -1); return false; }
    }
    atomic_store(&v->state, 1);
    pthread_t t;
    if (pthread_create(&t, NULL, build_thread, hdr ? &f3 : NULL) == 0) pthread_detach(t);
    else build_thread(hdr ? &f3 : NULL);
    return atomic_load(&v->state) == 2;
}

// ------------------------------------------------------------------ resources
static bool make(Img *im, VkCommandBuffer cb, uint32_t w, uint32_t h, uint32_t mips, VkFormat fmt, bool storage) {
    VkImageCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = fmt,
        .extent = {w, h, 1}, .mipLevels = mips, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
        .usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | (storage ? VK_IMAGE_USAGE_STORAGE_BIT : 0)};
    VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    if (vmaCreateImage(g_vk.vma, &ci, &ai, &im->image, &im->mem, NULL) != VK_SUCCESS) { im->image = VK_NULL_HANDLE; return false; }
    im->format = fmt, im->w = w, im->h = h, im->mips = mips;
    VkImageViewCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = im->image,
        .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = fmt, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, mips, 0, 1}};
    if (vkCreateImageView(g_vk.dev, &vi, NULL, &im->view) != VK_SUCCESS) return false;
    for (uint32_t k = 0; k < SPD_MIPS && mips > 1; k++) {  // (a picture too small for all six: the last level again)
        vi.subresourceRange = (VkImageSubresourceRange){VK_IMAGE_ASPECT_COLOR_BIT, k < mips ? k : mips - 1, 1, 0, 1};
        if (vkCreateImageView(g_vk.dev, &vi, NULL, &im->mip[k]) != VK_SUCCESS) return false;
    }
    VkImageMemoryBarrier b = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_GENERAL, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = im->image, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, mips, 0, 1}};
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0, NULL, 1, &b);
    return true;
}

void vk_fsr31_release(void) {
    for (int i = R_OUTPUT + 1; i < R_COUNT; i++) {
        Img *im = &f3.img[i];
        for (int k = 0; k < SPD_MIPS; k++) if (im->mip[k]) vkDestroyImageView(g_vk.dev, im->mip[k], NULL);
        if (im->view) vkDestroyImageView(g_vk.dev, im->view, NULL);
        if (im->image) vmaDestroyImage(g_vk.vma, im->image, im->mem);
        *im = (Img){0};
    }
    f3.mw = f3.mh = f3.dw = f3.dh = 0;
}

static void clear(VkCommandBuffer cb, int id, float r, float g) {
    Img *im = &f3.img[id];
    VkClearColorValue v = {.float32 = {r, g, 0, 0}};  // (R32_UINT: the float's bits, as the shaders keep depth there)
    VkImageSubresourceRange all = {VK_IMAGE_ASPECT_COLOR_BIT, 0, im->mips, 0, 1};
    vkCmdClearColorImage(cb, im->image, VK_IMAGE_LAYOUT_GENERAL, &v, 1, &all);
}

static bool create_resources(VkCommandBuffer cb, uint32_t mw, uint32_t mh, uint32_t dw, uint32_t dh) {
    vk_fsr31_release();
    uint32_t hw = mw / 2 ? mw / 2 : 1, hh = mh / 2 ? mh / 2 : 1;
    const VkFormat F1 = VK_FORMAT_R16_SFLOAT, F4 = VK_FORMAT_R16G16B16A16_SFLOAT, U1 = VK_FORMAT_R8_UNORM;
    struct { int id; uint32_t w, h, mips; VkFormat f; } d[] = {
        {R_RECON, mw, mh, 1, VK_FORMAT_R32_UINT}, {R_DMV, mw, mh, 1, VK_FORMAT_R16G16_SFLOAT}, {R_DDEPTH, mw, mh, 1, VK_FORMAT_R32_SFLOAT},
        {R_ACCUM1, mw, mh, 1, U1}, {R_ACCUM2, mw, mh, 1, U1}, {R_LUMA1, mw, mh, 1, F1}, {R_LUMA2, mw, mh, 1, F1},
        {R_HISTORY1, mw, mh, 1, F4}, {R_HISTORY2, mw, mh, 1, F4}, {R_UP1, dw, dh, 1, F4}, {R_UP2, dw, dh, 1, F4},
        {R_FP16, mw, mh, 1, F1}, {R_SHADING, hw, hh, 1, U1}, {R_NEWLOCKS, dw, dh, 1, U1}, {R_SPD, hw, hh, 0, VK_FORMAT_R16G16_SFLOAT},
        {R_FARMIP, hw, hh, 1, F1}, {R_DREACTIVE, mw, mh, 1, VK_FORMAT_R8G8B8A8_UNORM}, {R_ATOMIC, 1, 1, 1, VK_FORMAT_R32_UINT},
        {R_LANCZOS, 128, 1, 1, VK_FORMAT_R16_SNORM}, {R_REACTIVE0, 1, 1, 1, U1}, {R_INFO, 1, 1, 1, VK_FORMAT_R32G32B32A32_SFLOAT}};
    for (size_t i = 0; i < sizeof d / sizeof *d; i++) {
        uint32_t mips = d[i].mips;
        if (!mips) for (uint32_t m = d[i].w > d[i].h ? d[i].w : d[i].h; m; m >>= 1) mips++;
        if (!make(&f3.img[d[i].id], cb, d[i].w, d[i].h, mips, d[i].f, d[i].id != R_LANCZOS && d[i].id != R_REACTIVE0)) {
            LOG("[fsr3.1] image %d (%ux%u format %d) failed\n", d[i].id, d[i].w, d[i].h, d[i].f);
            vk_fsr31_release();
            return false;
        }
    }
    int16_t lut[128];
    for (int i = 0; i < 128; i++) {
        const float pi = 3.14159265f, x = 2.0f * i / 127;
        float l = x < 1e-6f ? 1 : sinf(pi * x) / (pi * x) * (sinf(0.5f * pi * x) / (0.5f * pi * x));
        lut[i] = (int16_t)lroundf(l * 32767.0f);
    }
    VkSpan s = vk_transient_copy(lut, sizeof lut, 16);
    VkBufferImageCopy rg = {.bufferOffset = s.off, .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {128, 1, 1}};
    vkCmdCopyBufferToImage(cb, s.buf, f3.img[R_LANCZOS].image, VK_IMAGE_LAYOUT_GENERAL, 1, &rg);
    clear(cb, R_REACTIVE0, 0, 0);
    f3.mw = mw, f3.mh = mh, f3.dw = dw, f3.dh = dh;
    f3.first = true;
    memset(&f3.c, 0, sizeof f3.c);
    f3.c.velocity_factor = f3.c.reactiveness_scale = f3.c.shading_change_scale = 1;
    f3.c.accumulation_added = 1.0f / 3, f3.c.min_disocclusion_accumulation = -1.0f / 3;
    LOG("[fsr3.1] images: render %ux%u -> display %ux%u\n", mw, mh, dw, dh);
    return true;
}

// ------------------------------------------------------------------ a frame
static VkImageView view_of(const Fsr2Frame *f, const Bind *b) {
    switch (b->res) {
    case R_COLOR: return f->color_view;
    case R_DEPTH: return f->depth_view;
    case R_MOTION: return f->motion_view;
    case R_OUTPUT: return f->output_view;
    }
    if (b->mip >= 0) return f3.img[b->res].mip[b->mip];
    uint32_t odd = f3.frame & 1;
    return f3.img[b->res + (b->flip == 1 ? odd : b->flip == 2 ? !odd : 0)].view;
}

static void dispatch(VkCommandBuffer cb, const Fsr2Frame *f, int pi, const VkSpan *cbs, const uint32_t *cbsize,
                     uint32_t gx, uint32_t gy) {
    Pass *p = &f3.v[f->hdr].pass[pi];
    VkDescriptorSet set = vk_alloc_set(p->set);
    VkWriteDescriptorSet w[MAX_BIND];
    VkDescriptorImageInfo ii[MAX_BIND];
    VkDescriptorBufferInfo bi[MAX_BIND];
    for (int i = 0; i < p->n; i++) {
        const Bind *b = &p->b[i];
        w[i] = (VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = b->binding,
                                      .descriptorCount = 1};
        if (b->kind == K_CB) {
            bi[i] = (VkDescriptorBufferInfo){cbs[b->res].buf, cbs[b->res].off, cbsize[b->res]};
            w[i].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, w[i].pBufferInfo = &bi[i];
        } else {
            ii[i] = (VkDescriptorImageInfo){VK_NULL_HANDLE, view_of(f, b), VK_IMAGE_LAYOUT_GENERAL};
            w[i].descriptorType = b->kind == K_SRV ? VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
            w[i].pImageInfo = &ii[i];
        }
    }
    vkUpdateDescriptorSets(g_vk.dev, (uint32_t)p->n, w, 0, NULL);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, p->pipeline);
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, p->layout, 0, 1, &set, 0, NULL);
    vkCmdDispatch(cb, gx, gy, 1);
    vk_full_barrier(cb);
}

static uint32_t half_of(float v) {  // (RCAS's packed half: round to nearest, normal range only)
    union { float f; uint32_t u; } x = {v};
    uint32_t s = (x.u >> 16) & 0x8000, e = (x.u >> 23) & 0xff, m = x.u & 0x7fffff;
    return e < 113 ? s : e > 142 ? s | 0x7c00 : s | ((e - 112) << 10) | ((m + 0x1000) >> 13);
}

bool vk_fsr31_dispatch(VkCommandBuffer cb, const Fsr2Frame *f) {
    if (!vk_fsr31_available() || !ensure_built(f->hdr)) return false;
    if (!f3.img[R_RECON].image || f->w > f3.mw || f->h > f3.mh || f->ow != f3.dw || f->oh != f3.dh)
        if (!create_resources(cb, f->w, f->h, f->ow, f->oh)) return false;
    uint32_t odd = f3.frame & 1;
    bool reset = f->reset || f3.first || f->hdr != f3.hdr;
    f3.hdr = f->hdr;
    if (f3.first) clear(cb, R_ACCUM1, 0, 0), clear(cb, R_ACCUM2, 0, 0), clear(cb, R_LUMA1, 0, 0), clear(cb, R_LUMA2, 0, 0);
    if (reset) {  // (the histories a frame reads: AMD leaves the colour's and luminance's as they are, unread after a reset)
        clear(cb, R_ACCUM1 + (int)odd, 0, 0);
        clear(cb, R_HISTORY1 + (int)odd, 0, 0);
        clear(cb, R_UP1 + (int)odd, 0, 0);
        clear(cb, R_INFO, -1, 1);
    }
    clear(cb, R_RECON, 1, 0);
    clear(cb, R_ATOMIC, 0, 0);
    clear(cb, R_SPD, 0, 0);
    vk_full_barrier(cb);
    // constants (as ffx_fsr3upscaler.cpp fsr3upscalerDispatch)
    int32_t rw = (int32_t)f->w, rh = (int32_t)f->h, ow = (int32_t)f->ow, oh = (int32_t)f->oh;
    memcpy(f3.c.prev_jitter, f3.c.jitter, sizeof f3.c.jitter);
    memcpy(f3.c.prev_render, f3.c.render, sizeof f3.c.render);
    memcpy(f3.c.prev_upscale, f3.c.upscale, sizeof f3.c.upscale);
    if (f3.first) {
        f3.c.prev_jitter[0] = f->jitter[0], f3.c.prev_jitter[1] = f->jitter[1];
        f3.c.prev_render[0] = rw, f3.c.prev_render[1] = rh, f3.c.prev_upscale[0] = ow, f3.c.prev_upscale[1] = oh;
    }
    f3.first = false;
    f3.c.jitter[0] = f->jitter[0], f3.c.jitter[1] = f->jitter[1];
    f3.c.render[0] = rw, f3.c.render[1] = rh, f3.c.upscale[0] = ow, f3.c.upscale[1] = oh;
    f3.c.max_render[0] = (int32_t)f3.mw, f3.c.max_render[1] = (int32_t)f3.mh, f3.c.max_upscale[0] = ow, f3.c.max_upscale[1] = oh;
    float aspect = (float)f->w / f->h, tan_y = tanf(f->fov_y / 2);
    f3.c.tan_half_fov = tan_y * aspect;
    f3.c.view_to_meters = 0.01f;
    float lo = fminf(f->near_z, f->far_z), hi = fmaxf(f->near_z, f->far_z), q = hi / (lo - hi);  // (not inverted, not infinite)
    f3.c.device_to_view[0] = -q, f3.c.device_to_view[1] = q * lo;
    f3.c.device_to_view[2] = aspect * tan_y, f3.c.device_to_view[3] = tan_y;
    f3.c.downscale[0] = (float)f->w / f->ow, f3.c.downscale[1] = (float)f->h / f->oh;
    f3.c.delta_pre_exposure = 1;
    f3.c.motion_scale[0] = 1.0f / f->w, f3.c.motion_scale[1] = 1.0f / f->h;  // (pixel motion vectors)
    float phases = floorf(8.0f * powf((float)f->ow / f->w, 2.0f));
    if (reset || f3.c.jitter_phases == 0) f3.c.jitter_phases = phases;
    else if (phases > f3.c.jitter_phases) f3.c.jitter_phases++;
    else if (phases < f3.c.jitter_phases) f3.c.jitter_phases--;
    f3.c.dt = fmaxf(0, fminf(1, f->dt_ms / 1000.0f));
    f3.c.frame_index = reset ? 0 : f3.c.frame_index + 1;
    // SPD setup: 64x64 tiles
    uint32_t tiles_x = (f->w - 1) / 64 + 1, tiles_y = (f->h - 1) / 64 + 1, mips = 0;
    for (uint32_t m = f->w > f->h ? f->w : f->h; m > 1; m >>= 1) mips++;
    uint32_t spd[8] = {mips < 12 ? mips : 12, tiles_x * tiles_y, 0, 0, f->w, f->h};
    float sharp = exp2f(-(2.0f - 2.0f * f->sharpness));
    uint32_t rcas[4] = {0, half_of(sharp) | half_of(sharp) << 16};
    memcpy(&rcas[0], &sharp, 4);
    uint64_t align = g_vk.props.limits.minUniformBufferOffsetAlignment;
    VkSpan cbs[CB_COUNT] = {vk_transient_copy(&f3.c, sizeof f3.c, align), vk_transient_copy(spd, sizeof spd, align),
                            vk_transient_copy(rcas, sizeof rcas, align)};
    uint32_t cbsize[CB_COUNT] = {sizeof f3.c, sizeof spd, sizeof rcas};
    uint32_t sx = (f->w + 7) / 8, sy = (f->h + 7) / 8, dx = (f->ow + 7) / 8, dy = (f->oh + 7) / 8;
    bool sharpen = f->sharpness > 0;
    dispatch(cb, f, P_INPUTS, cbs, cbsize, sx, sy);
    dispatch(cb, f, P_LUMA, cbs, cbsize, tiles_x, tiles_y);
    dispatch(cb, f, P_SHADING_PYR, cbs, cbsize, tiles_x, tiles_y);
    dispatch(cb, f, P_SHADING, cbs, cbsize, (f->w / 2 + 7) / 8, (f->h / 2 + 7) / 8);
    dispatch(cb, f, P_REACTIVITY, cbs, cbsize, sx, sy);
    dispatch(cb, f, P_INSTABILITY, cbs, cbsize, sx, sy);
    dispatch(cb, f, sharpen ? P_ACCUM_SHARP : P_ACCUM, cbs, cbsize, dx, dy);
    if (sharpen) dispatch(cb, f, P_RCAS, cbs, cbsize, (f->ow + 15) / 16, (f->oh + 15) / 16);
    f3.frame = (f3.frame + 1) % 16;
    return true;
}
