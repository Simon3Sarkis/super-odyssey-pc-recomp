// Motion vectors of moving objects, for DLSS, FSR and XeSS (and their frame generation).
//
// The camera pass (dlss_probe.c motion_dispatch) says where each pixel was in the last frame if only the camera had
// moved. Mario, enemies, platforms move on their own: there the upscaler looked up its history in the wrong place and
// smeared or dropped it - soft characters. The game has no motion vectors of its own to hand over, but a draw's
// vertex shader and constants say where its vertices are, and the last frame's constants where they were. So:
//  - while the scene is drawn, each draw writing its depth is noted with a copy of its vertex constant blocks;
//  - when the upscaler runs, each is paired with its draw of the last frame (same mesh, nearest constants), and those
//    whose own blocks changed are drawn once more, into the motion image only. The vertex shader is the draw's own,
//    its body run twice: with this frame's blocks and with the last one's. The fragment shader keeps the pixels whose
//    depth is the scene's - what is visible of the object - and writes the difference.
// Everything else keeps the camera's motion. A shader's version is made on a worker; its draws wait without it.
// ODYSSEY_OBJECT_MOTION=0: camera motion only. ODYSSEY_OM_LOG=<n>: counts every n frames, with
// ODYSSEY_OM_VERBOSE=1 each draw too. ODYSSEY_OM_DUMP=<folder>: the shaders. tools/motion_check.py rates the result.
#include "object_motion.h"
#ifndef __APPLE__
#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../platform.h"
#include "dlss_probe.h"
#include "shaders.h"

typedef struct { uint64_t src, hash; uint32_t at, size, uses; } Block;  // a constant block's copy in the frame's bytes
typedef struct {
    uint64_t key;                // the mesh: the same in the next frame
    uint64_t place;              // what places it, as a hash: the same while it stands still
    int32_t next;                // the next draw of its key bucket
    uint8_t nblk, bound;         // constant blocks kept / bound
    bool used;
    uint8_t slot[OM_BLOCKS];
    uint32_t blk[OM_BLOCKS];
} Draw;
typedef struct { OmDrawInfo i; uint64_t mesh; uint32_t draw, partner, changed; } Moved;  // a draw that may have moved
#define BUCKETS 4096
typedef struct {
    uint64_t frame;
    Draw *draws; uint32_t ndraws, cap;
    Moved *moved; uint32_t nmoved, moved_cap;
    Block *blocks; uint32_t nblocks, blocks_cap;
    uint8_t *bytes; uint32_t nbytes, bytes_cap;
    int32_t head[BUCKETS];
} Frame;
static Frame frames[2], *cur = &frames[0], *prev = &frames[1];
// The draw being noted: its blocks as bound. Copied at once: the ones that say whether it moved, and the driver's (0),
// whose bytes the renderer reuses for the next stage. The others follow in vk_om_draw, if they are wanted.
static struct { VkDescriptorBufferInfo bi; const void *cpu; uint32_t blk; uint8_t slot; } pend[OM_BLOCKS];
static uint32_t pend_n;
enum { EAGER = 1u << 0 | 1u << 4 | 1u << 6 | 1u << 7 };
static bool pend_bad;
static uint32_t skipped[3];  // (the log) draws left out: game memory, other shader inputs or outputs, too many constants
static int log_every = -1;

static bool enabled(void) {
    static int on = -1;
    if (on < 0) {
        const char *e = getenv("ODYSSEY_OBJECT_MOTION"), *l = getenv("ODYSSEY_OM_LOG");
        on = !e || atoi(e) != 0;
        log_every = l ? atoi(l) : 0;
    }
    return on;
}

// ODYSSEY_OM_AB=1 (tests): off and on by turns, 100 frames each, with the frame times of both
static bool ab_off(uint64_t frame) {
    static int ab = -1;
    if (ab < 0) ab = getenv("ODYSSEY_OM_AB") != NULL;
    if (!ab) return false;
    // Every frame counts. Those of 50 ms and more (a load, a shader being made) are also told apart: one of them moves the
    // mean more than what is measured, so it is given with them and without.
    static uint64_t last, at, sum[2], n[2], long_sum[2], nlong[2];
    if (frame != last) {
        uint64_t now = plat_now_ns(), t = now - at;
        int off = (int)(last / 100 & 1);
        if (last + 1 == frame && last % 100 > 5) {
            sum[off] += t, n[off]++;
            if (t >= 50000000) long_sum[off] += t, nlong[off]++;
        }
        if (frame % 1000 == 0 && n[0] > nlong[0] && n[1] > nlong[1]) {
            double all[2], rest[2];
            for (int k = 0; k < 2; k++)
                all[k] = sum[k] / 1e6 / n[k], rest[k] = (sum[k] - long_sum[k]) / 1e6 / (n[k] - nlong[k]);
            LOG("[object-motion] frame %llu: %.3f ms a frame with, %.3f without (all %llu + %llu frames); %.3f / %.3f leaving out "
                "%llu / %llu of 50 ms and more\n", (unsigned long long)frame, all[0], all[1], (unsigned long long)n[0],
                (unsigned long long)n[1], rest[0], rest[1], (unsigned long long)nlong[0], (unsigned long long)nlong[1]);
            memset(sum, 0, sizeof sum), memset(n, 0, sizeof n), memset(long_sum, 0, sizeof long_sum), memset(nlong, 0, sizeof nlong);
        }
        last = frame, at = now;
    }
    return frame / 100 & 1;
}

static uint64_t mix(uint64_t h, uint64_t v) { h = (h ^ v) * 0x9E3779B97F4A7C15ull; return h ^ (h >> 29); }
static uint64_t bytes_hash(const uint8_t *p, uint32_t n) {
    uint64_t a = n, b = 0x51ED270B9F0Cull, c = 0xC2B2AE3D27D4EB4Full, d = 1;
    uint32_t i = 0;
    for (; i + 32 <= n; i += 32) {  // (four words at a time: ~200 KB a frame go through here)
        uint64_t w[4];
        memcpy(w, p + i, 32);
        a = (a ^ w[0]) * 0x9E3779B97F4A7C15ull, a ^= a >> 29;
        b = (b ^ w[1]) * 0x9E3779B97F4A7C15ull, b ^= b >> 29;
        c = (c ^ w[2]) * 0x9E3779B97F4A7C15ull, c ^= c >> 29;
        d = (d ^ w[3]) * 0x9E3779B97F4A7C15ull, d ^= d >> 29;
    }
    for (; i < n; i += 4) { uint32_t w; memcpy(&w, p + i, 4); a = mix(a, w); }
    return mix(mix(mix(a, b), c), d);
}

static void frame_clear(Frame *f, uint64_t frame) {
    f->frame = frame;
    f->ndraws = f->nmoved = f->nblocks = f->nbytes = 0;
    memset(f->head, 0xFF, sizeof f->head);
}

// The blocks copied this frame, by where the renderer put them for the GPU: draws sharing a copy there share it here
static struct { VkBuffer buf; uint64_t off, src, frame, seq; uint32_t size, blk; } btab[4096];

bool vk_om_begin(const TexBackend *depth, const ShaderInfo *vs, uint64_t frame) {
    if (!enabled() || ab_off(frame) || !depth || !vk_dlss_scene_depth(depth, frame)) return false;
    if (cur->frame != frame) frame_clear(cur, frame);
    if (vs->uses_gmem || vs->nimages) {
        skipped[vs->uses_gmem ? 0 : 1]++;
        return false;
    }
    pend_n = 0;
    pend_bad = false;
    return true;
}

static uint32_t keep(const VkDescriptorBufferInfo *bi, const void *cpu) {
    uint64_t seq = vk_pending_seq(), src = (uint64_t)(uintptr_t)cpu;
    uint32_t size = (uint32_t)bi->range;
    uint64_t h = mix(mix((uint64_t)(uintptr_t)bi->buffer, bi->offset), size);
    uint32_t s = (uint32_t)(h >> 20) & 4095;
    if (btab[s].buf == bi->buffer && btab[s].off == bi->offset && btab[s].size == size && btab[s].frame == cur->frame &&
        btab[s].seq == seq && btab[s].src == src) return btab[s].blk;
    if (cur->nblocks == cur->blocks_cap) cur->blocks = realloc(cur->blocks, (cur->blocks_cap = cur->blocks_cap ? cur->blocks_cap * 2 : 1024) * sizeof *cur->blocks);
    uint32_t need = (size + 63) & ~63u;
    if (cur->nbytes + need > cur->bytes_cap) {
        cur->bytes_cap = cur->bytes_cap ? cur->bytes_cap * 2 : 4u << 20;
        cur->bytes = realloc(cur->bytes, cur->bytes_cap);
    }
    uint32_t b = cur->nblocks++;
    memcpy(cur->bytes + cur->nbytes, cpu, size);
    cur->blocks[b] = (Block){src, bytes_hash(cur->bytes + cur->nbytes, size), cur->nbytes, size, 0};
    cur->nbytes += need;
    btab[s].buf = bi->buffer, btab[s].off = bi->offset, btab[s].size = size, btab[s].src = src;
    btab[s].frame = cur->frame, btab[s].seq = seq, btab[s].blk = b;
    return b;
}

void vk_om_block(uint32_t slot, const VkDescriptorBufferInfo *bi, const void *cpu) {
    if (pend_n == OM_BLOCKS || !cpu || bi->range > 0x10000) { pend_bad = true; return; }
    pend[pend_n].bi = *bi, pend[pend_n].cpu = cpu, pend[pend_n].slot = (uint8_t)slot;
    pend[pend_n++].blk = EAGER >> slot & 1 ? keep(bi, cpu) : ~0u;
}


static const Block *slot_block(const Frame *f, const Draw *d, int slot) {
    for (uint32_t i = 0; i < d->nblk; i++) if (d->slot[i] == slot) return &f->blocks[d->blk[i]];
    return NULL;
}

// How far apart two draws' own blocks are; changed: a bit per slot that differs at all
static float distance(const Draw *c, const Draw *p, uint32_t slots, uint32_t *changed) {
    float sum = 0;
    *changed = 0;
    for (uint32_t i = 0; i < c->nblk; i++) {
        if (!(slots >> c->slot[i] & 1)) continue;
        const Block *a = &cur->blocks[c->blk[i]], *b = p->slot[i] == c->slot[i] ? &prev->blocks[p->blk[i]] : slot_block(prev, p, c->slot[i]);
        if (!b || b->size != a->size) return 1e30f;
        if (a->hash == b->hash) continue;
        const float *x = (const float *)(cur->bytes + a->at), *y = (const float *)(prev->bytes + b->at);
        uint32_t n = a->size / 4;
        if (n > 12) n = 12;  // (its first matrix: which object)
        // A rigid model's block: only its matrix places it (every such vertex shader of the game, checked); the rest is
        // light and leftovers that change for models standing still
        if (c->slot[i] != 7 || memcmp(x, y, n * 4)) *changed |= 1u << c->slot[i];
        for (uint32_t q = 0; q < n; q++) {
            float e = fabsf(x[q] - y[q]);
            sum += e < 1e6f ? e : 1e6f;  // (and NaN)
        }
    }
    return sum;
}

static Draw *partner(const Draw *c, uint32_t slots, uint32_t *changed) {
    Draw *best = NULL;
    float bd = 1e29f;
    int looked = 0;
    for (int32_t j = prev->head[(uint32_t)(c->key >> 40) & (BUCKETS - 1)]; j >= 0 && looked < 64; j = prev->draws[j].next) {
        Draw *p = &prev->draws[j];
        if (p->key != c->key || p->used || p->bound != c->bound) continue;
        looked++;
        uint32_t ch;
        float d = distance(c, p, slots, &ch);
        if (d < bd) { bd = d, best = p, *changed = ch; if (!ch) break; }
    }
    if (best) best->used = true;
    return best;
}

// ---------------------------------------------------------------- shaders
typedef struct {
    uint64_t hash;
    uint8_t *code; size_t size;
    ShaderKey key;
    VkShaderModule module;
    VkBindingInfo binds[64];
    int nbinds;
    VkDescriptorSetLayout set;
    VkPipelineLayout layout;
    _Atomic int state;  // 0 being made, 1 ready, 2 none
} Shader;
typedef struct { uint64_t hash; Shader *vs; OmLayout l; VkPipeline pipe; _Atomic int state; } Pipe;
#define SHADERS 1024
#define PIPES 2048
static Shader *shaders[SHADERS];
static struct { const void *id; Shader *s; } by_prog[4096];
static Pipe *pipes[PIPES];
static VkDescriptorSetLayout depth_set;
static VkShaderModule frag;

typedef struct { char *s; size_t n, cap; } Text;
static void put(Text *t, const char *s, size_t n) {
    if (t->n + n + 1 > t->cap) t->s = realloc(t->s, t->cap = (t->n + n + 1) * 2);
    memcpy(t->s + t->n, s, n);
    t->s[t->n += n] = 0;
}
static bool idc(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_'; }

// The shader's body with its position in om_pos; last: reading the last frame's blocks (pcb<k>, k >= 3). Texture reads
// become 0: Mario's and most characters' vertex shaders sample light for their varyings, not for where they are. One
// that does move its vertices by a texture then lands off the scene's depth, and the fragment shader leaves it out.
static void put_body(Text *t, const char *b, const char *end, bool last) {
    while (b < end) {
        const char *e = b;
        if (!idc(*b)) { while (e < end && !idc(*e)) e++; put(t, b, (size_t)(e - b)); b = e; continue; }
        while (e < end && idc(*e)) e++;
        size_t n = (size_t)(e - b);
        if (n == 11 && !memcmp(b, "gl_Position", 11)) put(t, "om_pos", 6);
        else if (n == 12 && !memcmp(b, "gl_PointSize", 12)) put(t, "om_size", 7);
        else if (((n >= 7 && !memcmp(b, "texture", 7)) || (n >= 10 && !memcmp(b, "texelFetch", 10))) && *e == '(') {
            e++;
            for (int depth = 1; e < end && depth; e++) depth += *e == '(' ? 1 : *e == ')' ? -1 : 0;
            put(t, "vec4(0.0f)", 10);
        }
        else {
            if (last && n >= 3 && n <= 4 && b[0] == 'c' && b[1] == 'b' && b[2] >= '0' && b[2] <= '9' && atoi(b + 2) >= 3) put(t, "p", 1);
            put(t, b, n);
        }
        b = e;
    }
}

// The translator's GLSL (maxwell/translate.c glsl_finish) as a shader that gives both positions
static char *variant_source(const char *src) {
    const char *m = strstr(src, "void main() {\n");
    if (!m) return NULL;
    const char *body = m + 14, *end = src + strlen(src);
    if (strstr(body, "textureQuery") || strstr(body, "tsize") || strstr(src, "Shadow t")) return NULL;  // (reads that aren't a vec4)
    Text t = {0};
    for (const char *l = src; l < m;) {
        const char *e = strchr(l, '\n');
        e = e && e < m ? e + 1 : m;
        int loc, v, set, bind, k; unsigned n;
        char line[160];
        snprintf(line, sizeof line, "%.*s", (int)(e - l), l);
        if (strstr(line, "uniform sampler") || !strncmp(line, "ivec3 tsize", 11)) { l = e; continue; }
        if (!strncmp(line, "invariant gl_Position", 21) || !strncmp(line, "precise gl_Position", 19)) { l = e; continue; }
        if (sscanf(line, "layout(location = %d) out vec4 v%d;", &loc, &v) == 2) {
            char o[32];
            put(&t, o, (size_t)snprintf(o, sizeof o, "vec4 v%d;\n", v));
        } else {
            put(&t, l, (size_t)(e - l));
            if (sscanf(line, "layout(std140, set = %d, binding = %d) uniform CB%d { uvec4 cb%*d[%u]; };", &set, &bind, &k, &n) == 4 && k >= 3) {
                char o[128];
                put(&t, o, (size_t)snprintf(o, sizeof o, "layout(std140, set = 0, binding = %d) uniform PCB%d { uvec4 pcb%d[%u]; };\n", k + 32, k, k, n));
            }
        }
        l = e;
    }
    static const char head[] = "invariant gl_Position;\nprecise gl_Position;\nvec4 om_pos;\nfloat om_size;\n"  // (not precise: glslang makes such a global a local of one function; shaders.c no_contraction does it)
                               "layout(location = 0) out vec4 om_c;\nlayout(location = 1) out vec4 om_p;\nvoid om_now() {\n",
                      mid[] = "void om_last() {\n",
                      tail[] = "void main() {\n  om_now();\n  gl_Position = om_pos;\n  om_c = om_pos;\n  om_last();\n  om_p = om_pos;\n}\n";
    put(&t, head, sizeof head - 1);
    put_body(&t, body, end, false);
    put(&t, mid, sizeof mid - 1);
    put_body(&t, body, end, true);
    put(&t, tail, sizeof tail - 1);
    return t.s;
}

static void make_shader(void *arg) {
    Shader *s = arg;
    int state = 2;
    ShaderInfo *si = maxwell_translate(s->code, s->size, STAGE_VERTEX, &s->key);
    char *src = si && si->msl ? variant_source(si->msl) : NULL;
    size_t n = 0;
    uint32_t *spv = src ? vk_glsl_to_spirv(src, STAGE_VERTEX, "object_motion", &n) : NULL;
    const char *dump = getenv("ODYSSEY_OM_DUMP");  // =<folder>: each source and its SPIR-V
    if (dump && src) {
        char path[512];
        snprintf(path, sizeof path, "%s/%016llx.vert", dump, (unsigned long long)s->hash);
        FILE *f = fopen(path, "wb");
        if (f) fputs(src, f), fclose(f);
        snprintf(path, sizeof path, "%s/%016llx.spv", dump, (unsigned long long)s->hash);
        if (spv && (f = fopen(path, "wb"))) fwrite(spv, 4, n, f), fclose(f);
    }
    if (spv && (uint32_t)(s->nbinds = vk_reflect(spv, n, s->binds, 64)) <= g_vk.props.limits.maxPerStageDescriptorUniformBuffers &&
        (s->module = vk_module(spv, n))) {
        s->set = vk_set_layout(s->binds, s->nbinds, 0, VK_SHADER_STAGE_VERTEX_BIT);
        VkDescriptorSetLayout sets[2] = {s->set, depth_set};
        VkPushConstantRange pc[2] = {{VK_SHADER_STAGE_VERTEX_BIT, 0, 16}, {VK_SHADER_STAGE_FRAGMENT_BIT, 16, 16}};
        VkPipelineLayoutCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 2, .pSetLayouts = sets,
                                         .pushConstantRangeCount = 2, .pPushConstantRanges = pc};
        if (vkCreatePipelineLayout(g_vk.dev, &ci, NULL, &s->layout) == VK_SUCCESS) state = 1;
    }
    if (state == 2) {
        static _Atomic int told;
        if (atomic_fetch_add(&told, 1) < 5) LOG("[object-motion] no version of a vertex shader (%s): camera motion for its objects\n", si && si->msl ? "compile" : "translation");
    }
    free(spv);
    free(src);
    if (si) maxwell_free(si);
    free(s->code);
    s->code = NULL;
    atomic_store(&s->state, state);
}

static Shader *shader_for(const OmShader *o) {
    uint32_t a = (uint32_t)(mix(0, (uint64_t)(uintptr_t)o->id) >> 40) & 4095;
    if (by_prog[a].id == o->id) return by_prog[a].s;
    const uint8_t *code = (const uint8_t *)(uintptr_t)o->code;
    size_t n = maxwell_code_extent(code, o->max, STAGE_VERTEX);
    uint64_t h = mix(mix(n, o->key.flip_y | o->key.flip_x << 1 | o->key.depth_minus_one << 2), 1);
    for (size_t i = 0; i + 8 <= n; i += 8) { uint64_t w; memcpy(&w, code + i, 8); h = mix(h, w); }
    if (!h) h = 1;
    Shader *s = NULL;
    for (uint32_t i = 0, b = (uint32_t)(h >> 40) & (SHADERS - 1); i < SHADERS; i++, b = (b + 1) & (SHADERS - 1)) {
        if (shaders[b] && shaders[b]->hash != h) continue;
        if (!shaders[b]) {
            s = shaders[b] = calloc(1, sizeof *s);
            s->hash = h, s->key = o->key, s->size = n;
            s->code = calloc(1, n + 64);
            memcpy(s->code, code, n);
            vk_worker_job(make_shader, s);
        }
        s = shaders[b];
        break;
    }
    by_prog[a].id = o->id, by_prog[a].s = s;
    return s;
}

static void make_pipe(void *arg) {
    Pipe *p = arg;
    const OmLayout *l = &p->l;
    VkPipelineShaderStageCreateInfo st[2] = {
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = p->vs->module, .pName = "main"},
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = frag, .pName = "main"}};
    VkVertexInputAttributeDescription va[OM_ATTRS];
    VkVertexInputBindingDescription vb[OM_STREAMS];
    VkVertexInputBindingDivisorDescriptionEXT vd[OM_STREAMS];
    uint32_t na = 0, nb = 0, nd = 0;
    for (uint32_t i = 0; i < OM_ATTRS; i++)
        if (l->attr_mask >> i & 1) va[na++] = (VkVertexInputAttributeDescription){i, l->bind[i], (VkFormat)l->fmt[i], l->off[i]};
    for (uint32_t s = 0; s < OM_STREAMS; s++) {
        if (!(l->streams >> s & 1)) continue;
        vb[nb++] = (VkVertexInputBindingDescription){s, l->stride[s], l->divisor[s] ? VK_VERTEX_INPUT_RATE_INSTANCE : VK_VERTEX_INPUT_RATE_VERTEX};
        if (l->divisor[s] > 1 && g_vk.divisor) vd[nd++] = (VkVertexInputBindingDivisorDescriptionEXT){s, l->divisor[s]};
    }
    VkPipelineVertexInputDivisorStateCreateInfoEXT dv = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_DIVISOR_STATE_CREATE_INFO_EXT,
                                                         .vertexBindingDivisorCount = nd, .pVertexBindingDivisors = vd};
    VkPipelineVertexInputStateCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, .pNext = nd ? &dv : NULL,
        .vertexBindingDescriptionCount = nb, .pVertexBindingDescriptions = vb, .vertexAttributeDescriptionCount = na, .pVertexAttributeDescriptions = va};
    static const VkPrimitiveTopology topo[3] = {VK_PRIMITIVE_TOPOLOGY_POINT_LIST, VK_PRIMITIVE_TOPOLOGY_LINE_LIST, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
    VkPipelineInputAssemblyStateCreateInfo ia = {.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, .topology = topo[l->topo_class]};
    VkPipelineViewportStateCreateInfo vs = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, .viewportCount = 1, .scissorCount = 1};
    VkPipelineRasterizationStateCreateInfo rs = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, .lineWidth = 1};
    VkPipelineMultisampleStateCreateInfo ms = {.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT};
    VkPipelineDepthStencilStateCreateInfo ds = {.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    VkPipelineColorBlendAttachmentState ba = {.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT};
    VkPipelineColorBlendStateCreateInfo bs = {.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, .attachmentCount = 1, .pAttachments = &ba};
    static const VkDynamicState dyn[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR, VK_DYNAMIC_STATE_CULL_MODE, VK_DYNAMIC_STATE_FRONT_FACE,
                                         VK_DYNAMIC_STATE_PRIMITIVE_TOPOLOGY, VK_DYNAMIC_STATE_PRIMITIVE_RESTART_ENABLE};
    VkPipelineDynamicStateCreateInfo dy = {.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
                                           .dynamicStateCount = sizeof dyn / sizeof *dyn, .pDynamicStates = dyn};
    VkFormat fmt = VK_FORMAT_R16G16_SFLOAT;
    VkPipelineRenderingCreateInfo ri = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO, .colorAttachmentCount = 1, .pColorAttachmentFormats = &fmt};
    VkGraphicsPipelineCreateInfo pi = {.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .pNext = &ri, .stageCount = 2, .pStages = st,
        .pVertexInputState = &vi, .pInputAssemblyState = &ia, .pViewportState = &vs, .pRasterizationState = &rs, .pMultisampleState = &ms,
        .pDepthStencilState = &ds, .pColorBlendState = &bs, .pDynamicState = &dy, .layout = p->vs->layout};
    if (g_vk.legacy_renderpass) {
        pi.pNext = NULL;
        pi.renderPass = vk_color_render_pass(fmt, VK_IMAGE_LAYOUT_GENERAL, VK_ATTACHMENT_LOAD_OP_LOAD);
    }
    VkResult r = vkCreateGraphicsPipelines(g_vk.dev, g_vk.pcache, 1, &pi, NULL, &p->pipe);
    atomic_store(&p->state, r == VK_SUCCESS ? 1 : 2);
}

static Pipe *pipe_for(Shader *s, const OmLayout *l) {
    uint64_t h = mix((uint64_t)(uintptr_t)s, 7);
    const uint32_t *w = (const uint32_t *)l;
    for (size_t i = 0; i < sizeof *l / 4; i++) h = mix(h, w[i]);
    for (uint32_t i = 0, b = (uint32_t)(h >> 40) & (PIPES - 1); i < PIPES; i++, b = (b + 1) & (PIPES - 1)) {
        if (!pipes[b]) {
            Pipe *p = pipes[b] = calloc(1, sizeof *p);
            p->hash = h, p->vs = s, p->l = *l;
            vk_worker_job(make_pipe, p);
            return p;
        }
        if (pipes[b]->hash == h) return pipes[b];
    }
    return NULL;
}

static bool init(void) {
    static int state;
    if (state) return state == 1;
    state = 2;
    static const char src[] =
        "#version 450\n"
        "layout(location=0) in vec4 c;\nlayout(location=1) in vec4 p;\n"
        "layout(set=1, binding=0) uniform sampler2D depth;\n"
        "layout(push_constant) uniform P { layout(offset=16) vec4 k; } pc;\n"  // (half the viewport's size, depth tolerance)
        "layout(location=0) out vec2 mv;\n"
        "void main() {\n"
        "  if (abs(gl_FragCoord.z - texelFetch(depth, ivec2(gl_FragCoord.xy), 0).r) > pc.k.z || p.w <= 1e-6) discard;\n"
        "  vec2 m = (p.xy / p.w - c.xy / c.w) * pc.k.xy;\n"
        "  if (any(greaterThan(abs(m), abs(pc.k.xy)))) discard;\n"  // (half the picture in a frame: not the same object)
        "  mv = m;\n"
        "}\n";
    frag = vk_compile_glsl(src, STAGE_FRAGMENT, "object_motion");
    VkDescriptorSetLayoutBinding b = {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL};
    VkDescriptorSetLayoutCreateInfo si = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 1, .pBindings = &b};
    if (!frag || vkCreateDescriptorSetLayout(g_vk.dev, &si, NULL, &depth_set) != VK_SUCCESS) return false;
    state = 1;
    return true;
}

// ---------------------------------------------------------------- the frame
static VkSpan upload(const Frame *f, uint32_t blk, VkSpan **memo, uint32_t *cap) {
    if (*cap < f->nblocks) *memo = realloc(*memo, (*cap = f->nblocks * 2) * sizeof **memo), memset(*memo, 0, *cap * sizeof **memo);
    VkSpan *m = &(*memo)[blk];
    if (!m->buf) *m = vk_transient_copy(f->bytes + f->blocks[blk].at, f->blocks[blk].size, 256);
    return *m;
}

// The objects to draw: the game draws most of them twice, for the depth first and then the colours, from the same mesh
// and matrices - once is enough here
static uint64_t done[2048];
static uint32_t again, alone;
static bool first_time(uint64_t mesh, uint64_t own) {
    uint64_t id = mix(mesh, own) | 1;
    uint32_t at = (uint32_t)(id >> 40) & 2047;
    for (int q = 0; q < 16 && done[at] && done[at] != id; q++) at = (at + 1) & 2047;
    if (done[at] == id) { again++; return false; }
    if (!done[at]) done[at] = id;
    return true;
}

// Where the game keeps the changed block that moves the draw (0: none). A block many draws share is the scene's (binding
// 4: the camera and the light), not an object's: no sign of its own motion.
static uint64_t own_change(const Draw *c, uint32_t changed) {
    uint32_t best = 32;
    uint64_t src = 0;
    for (uint32_t i = 0; i < c->nblk; i++) {
        const Block *b = &cur->blocks[c->blk[i]];
        if (!(changed >> c->slot[i] & 1) || c->slot[i] >= best || b->uses > (c->slot[i] == 4 ? 8 : 256)) continue;
        best = c->slot[i], src = b->src;
    }
    return src;
}

static void add_blocks(Draw *o, uint32_t slots, bool eager) {
    for (uint32_t i = 0; i < pend_n; i++) {
        if (!(slots >> pend[i].slot & 1) || (EAGER >> pend[i].slot & 1) != eager) continue;
        o->blk[o->nblk] = eager ? pend[i].blk : keep(&pend[i].bi, pend[i].cpu);
        o->slot[o->nblk] = pend[i].slot;
        cur->blocks[o->blk[o->nblk++]].uses++;
    }
}

OmDrawInfo *vk_om_draw(uint64_t vs_code, uint64_t iaddr, uint32_t count, uint32_t first, uint32_t inst, int32_t base_vertex, uint64_t vaddr0) {
    if (pend_bad) { skipped[2]++; return NULL; }
    if (cur->ndraws == cur->cap) cur->draws = realloc(cur->draws, (cur->cap = cur->cap ? cur->cap * 2 : 1024) * sizeof *cur->draws);
    Draw *o = &cur->draws[cur->ndraws];
    uint32_t slots = 0, changed = 0;
    for (uint32_t i = 0; i < pend_n; i++) slots |= 1u << pend[i].slot;
    // Models: only their skeleton (6) or matrix (7) places them. The others are the game's copies of the last tick's (14,
    // 15) and materials.
    bool model = slots & (1u << 6 | 1u << 7);
    o->nblk = 0, o->bound = (uint8_t)pend_n, o->used = false;
    add_blocks(o, ~0u, true);
    if (!model) add_blocks(o, ~0u, false);
    uint64_t mesh = mix(mix(mix(iaddr, (uint64_t)count << 32 | first), mix(vaddr0, (uint32_t)base_vertex)), inst);
    o->key = mix(mesh, vs_code);
    uint32_t b = (uint32_t)(o->key >> 40) & (BUCKETS - 1);
    o->next = cur->head[b];
    cur->head[b] = (int32_t)cur->ndraws++;
    o->place = 0;
    for (uint32_t i = 0; i < o->nblk; i++) {
        const Block *x = &cur->blocks[o->blk[i]];
        if (o->slot[i] == 6 || (!model && o->slot[i] >= 3)) o->place = mix(o->place, x->hash);
        else if (o->slot[i] == 7) {  // (its matrix)
            uint64_t w[6] = {0};
            memcpy(w, cur->bytes + x->at, x->size < 48 ? x->size : 48);
            for (int q = 0; q < 6; q++) o->place = mix(o->place, w[q]);
        }
    }
    static uint32_t after;  // the last frame's draw after the last one paired: most frames draw the same things in the same order
    if (cur->ndraws == 1) after = 0;
    if (prev->frame + 1 != cur->frame) return NULL;
    Draw *p = after < prev->ndraws ? &prev->draws[after] : NULL;
    if (p && p->key == o->key && p->place == o->place && p->bound == o->bound && !p->used) {  // stands still
        p->used = true, after++;
        return NULL;
    }
    p = partner(o, model ? 1u << 6 | 1u << 7 : ~7u, &changed);
    if (p) after = (uint32_t)(p - prev->draws) + 1;
    if (!p) alone++;
    if (!p || !changed) return NULL;
    if (model) add_blocks(o, ~0u, false);
    if (cur->nmoved == cur->moved_cap) cur->moved = realloc(cur->moved, (cur->moved_cap = cur->moved_cap ? cur->moved_cap * 2 : 256) * sizeof *cur->moved);
    Moved *m = &cur->moved[cur->nmoved++];
    m->mesh = mesh, m->draw = cur->ndraws - 1, m->partner = (uint32_t)(p - prev->draws), m->changed = changed;
    return &m->i;
}

void vk_om_render(VkCommandBuffer cb, VkImageView depth, VkImageView motion, uint32_t w, uint32_t h, uint64_t frame, bool reset) {
    if (!enabled() || cur->frame != frame || reset || prev->frame + 1 != frame || !init()) return;
    static VkSpan *memo_c, *memo_p; static uint32_t cap_c, cap_p;
    if (memo_c) memset(memo_c, 0, cap_c * sizeof *memo_c);
    if (memo_p) memset(memo_p, 0, cap_p * sizeof *memo_p);
    uint64_t t0 = log_every ? plat_now_ns() : 0;
    uint32_t moving = 0, drawn = 0, waiting = 0;
    memset(done, 0, sizeof done);
    bool verbose = log_every > 0 && getenv("ODYSSEY_OM_VERBOSE") && frame % (uint64_t)log_every == 0;
    bool open = false;
    VkDescriptorSet zset = VK_NULL_HANDLE;
    for (uint32_t j = 0; j < cur->nmoved; j++) {
        const Moved *m = &cur->moved[j];
        const OmDrawInfo *d = &m->i;
        const Draw *c = &cur->draws[m->draw], *p = &prev->draws[m->partner];
        uint32_t changed = m->changed;
        uint64_t own = own_change(c, changed);
        if (verbose) {
            char s[400]; int n = 0;
            for (uint32_t i = 0; i < c->nblk && n < 340; i++)
                n += snprintf(s + n, sizeof s - (size_t)n, " c%u%s:%u/%u", c->slot[i], changed >> c->slot[i] & 1 ? "*" : "", cur->blocks[c->blk[i]].size, cur->blocks[c->blk[i]].uses);
            LOG("[om] %u vs %llx n %u inst %u%s%s\n", j, (unsigned long long)d->vs.code, d->count, d->inst, own ? " MOVES" : "", s);
        }
        if (!own) continue;
        moving++;
        if (!first_time(m->mesh, own)) continue;
        Shader *s = shader_for(&d->vs);
        if (!s || atomic_load(&s->state) != 1) { waiting++; continue; }
        Pipe *pp = pipe_for(s, &d->layout);
        if (!pp || atomic_load(&pp->state) != 1) { waiting++; continue; }
        // geometry (looked up again: the copies made for the draw itself may be reused by now)
        VkBuffer vb[OM_STREAMS]; VkDeviceSize vo[OM_STREAMS]; VkSpan ib = {0};
        bool ok = true;
        for (uint32_t q = 0; q < OM_STREAMS && ok; q++) {
            if (!(d->layout.streams >> q & 1)) continue;
            VkSpan sp;
            if (q == OM_STREAMS - 1 || !d->vaddr[q]) {
                static const float zero[4] = {0, 0, 0, 1};
                sp = vk_transient_copy(zero, 16, 16);
            } else ok = vk_guest_buffer(d->vaddr[q], d->vsize[q], &sp);
            if (ok) vb[q] = sp.buf, vo[q] = sp.off;
        }
        if (ok && d->iaddr) ok = vk_guest_buffer(d->iaddr, (uint64_t)d->count * d->isize, &ib);
        if (!ok) continue;
        VkDescriptorBufferInfo bi[64];
        VkWriteDescriptorSet wr[64];
        for (int b = 0; b < s->nbinds && ok; b++) {
            uint32_t slot = s->binds[b].binding;
            bool last = slot >= 32;
            const Draw *o = last ? p : c;
            const Frame *f = last ? prev : cur;
            uint32_t i = 0;
            if (last) slot -= 32;
            while (i < o->nblk && o->slot[i] != slot) i++;
            if (last && i == o->nblk) {  // (a model that stood still then: only what places it was kept. The others: today's)
                last = false, o = c, f = cur;
                for (i = 0; i < o->nblk && o->slot[i] != slot; i++) {}
            }
            if (i == o->nblk || s->binds[b].type != VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER) { ok = false; break; }
            VkSpan sp = last ? upload(f, o->blk[i], &memo_p, &cap_p) : upload(f, o->blk[i], &memo_c, &cap_c);
            bi[b] = (VkDescriptorBufferInfo){sp.buf, sp.off, f->blocks[o->blk[i]].size};
            wr[b] = (VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = s->binds[b].binding, .descriptorCount = 1,
                                           .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, .pBufferInfo = &bi[b]};
        }
        if (!ok) continue;
        VkDescriptorSet set = vk_alloc_set(s->set);
        for (int b = 0; b < s->nbinds; b++) wr[b].dstSet = set;
        if (s->nbinds) vkUpdateDescriptorSets(g_vk.dev, (uint32_t)s->nbinds, wr, 0, NULL);
        if (!zset) {
            zset = vk_alloc_set(depth_set);
            VkDescriptorImageInfo z = {vk_default_sampler(false), depth, VK_IMAGE_LAYOUT_GENERAL};
            VkWriteDescriptorSet zw = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = zset, .descriptorCount = 1,
                                       .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &z};
            vkUpdateDescriptorSets(g_vk.dev, 1, &zw, 0, NULL);
        }
        if (!open) {
            vk_begin_color_pass(cb, VK_FORMAT_R16G16_SFLOAT, motion, VK_IMAGE_LAYOUT_GENERAL, (VkExtent2D){w, h}, VK_ATTACHMENT_LOAD_OP_LOAD, NULL);
            open = true;
        }
        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pp->pipe);
        VkDescriptorSet sets[2] = {set, zset};
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, s->layout, 0, 2, sets, 0, NULL);
        vkCmdPushConstants(cb, s->layout, VK_SHADER_STAGE_VERTEX_BIT, 0, 16, d->akind);
        float k[4] = {d->vp.width / 2, d->vp.height / 2, 1e-6f, 0};
        vkCmdPushConstants(cb, s->layout, VK_SHADER_STAGE_FRAGMENT_BIT, 16, 16, k);
        vkCmdSetViewport(cb, 0, 1, &d->vp);
        vkCmdSetScissor(cb, 0, 1, &d->sc);
        vkCmdSetCullMode(cb, d->cull);
        vkCmdSetFrontFace(cb, d->front);
        vkCmdSetPrimitiveTopology(cb, d->topo);
        vkCmdSetPrimitiveRestartEnable(cb, d->restart);
        for (uint32_t q = 0; q < OM_STREAMS; q++)
            if (d->layout.streams >> q & 1) vkCmdBindVertexBuffers(cb, q, 1, &vb[q], &vo[q]);
        if (d->iaddr) {
            vkCmdBindIndexBuffer(cb, ib.buf, ib.off, d->isize == 2 ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32);
            vkCmdDrawIndexed(cb, d->count, d->inst, 0, d->base_vertex, d->base_inst);
        } else vkCmdDraw(cb, d->count, d->inst, d->first, d->base_inst);
        drawn++;
    }
    if (open) {
        vk_end_color_pass(cb);
        vk_full_barrier(cb);
    }
    if (log_every > 0 && frame % (uint64_t)log_every == 0)
        LOG("[object-motion] frame %llu: %u draws (%u without a partner), %u moving, %u drawn (%u again), %u waiting for a shader; %u blocks %u KB, %.2f ms; left out %u %u %u\n",
            (unsigned long long)frame, cur->ndraws, alone, moving, drawn, again, waiting, cur->nblocks, cur->nbytes >> 10, (plat_now_ns() - t0) / 1e6,
            skipped[0], skipped[1], skipped[2]);
    memset(skipped, 0, sizeof skipped);
    again = alone = 0;
}

// ODYSSEY_OM_SAVE=<frame>:<n> (tests): those frames' upscaler inputs as raw files in build/ - om_<i>_color.raw, the
// camera's motion om_<i>_cam.raw and the final one om_<i>_obj.raw - for tools/motion_check.py
void vk_om_save(VkCommandBuffer cb, int what, VkImage img, uint32_t bpp, uint32_t w, uint32_t h, uint64_t frame) {
    static long at = -1, count;
    static struct { VkBuffer buf; VmaAllocation mem; void *ptr; uint64_t seq, size; char path[64]; } q[3 * 16];
    static int n, written;
    if (at < 0) {
        const char *e = getenv("ODYSSEY_OM_SAVE");
        at = e ? atol(e) : 0;
        count = e && strchr(e, ':') ? atol(strchr(e, ':') + 1) : 1;
        if (count > 16) count = 16;
    }
    if (!at) return;
    for (; written < n && q[written].seq <= vk_completed_seq(); written++) {
        FILE *f = fopen(q[written].path, "wb");
        if (f) fwrite(q[written].ptr, 1, q[written].size, f), fclose(f);
        vmaDestroyBuffer(g_vk.vma, q[written].buf, q[written].mem);
    }
    if (frame < (uint64_t)at || frame >= (uint64_t)(at + count) || n == 3 * 16) return;
    static const char *const name[3] = {"color", "cam", "obj"};
    q[n].size = (uint64_t)w * h * bpp;
    VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = q[n].size, .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT};
    VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST,
                                  .flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT};
    VmaAllocationInfo info;
    if (vmaCreateBuffer(g_vk.vma, &bi, &ai, &q[n].buf, &q[n].mem, &info) != VK_SUCCESS) return;
    q[n].ptr = info.pMappedData, q[n].seq = vk_pending_seq();
    snprintf(q[n].path, sizeof q[n].path, "build/om_%02d_%s_%ux%u_%u.raw", (int)(frame - (uint64_t)at), name[what], w, h, bpp);
    VkBufferImageCopy rg = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {w, h, 1}};
    vk_full_barrier(cb);
    vkCmdCopyImageToBuffer(cb, img, VK_IMAGE_LAYOUT_GENERAL, q[n].buf, 1, &rg);
    vk_full_barrier(cb);
    n++;
}

void vk_om_end_frame(uint64_t frame) {
    if (cur->frame != frame) return;
    Frame *t = prev;
    prev = cur, cur = t;
    frame_clear(cur, ~0ull);
    // (its draws are all unused as partners: a frame is only ever the last one of one frame)
}

void vk_om_reset(void) {
    frame_clear(cur, ~0ull);
    frame_clear(prev, ~0ull - 1);
    memset(by_prog, 0, sizeof by_prog);
}
#endif
