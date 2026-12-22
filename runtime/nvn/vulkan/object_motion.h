// Motion vectors of moving objects for the temporal upscalers (object_motion.c).
#pragma once
#include "vk.h"
#ifndef __APPLE__
enum { OM_BLOCKS = 16, OM_ATTRS = 32, OM_STREAMS = 17 };
// The vertex shader a draw used, as the translator takes it
typedef struct { const void *id; uint64_t code, max; ShaderKey key; } OmShader;
// What decides a pipeline besides the shader
typedef struct {
    uint32_t attr_mask, streams;
    uint32_t fmt[OM_ATTRS], off[OM_ATTRS], stride[OM_STREAMS], divisor[OM_STREAMS];
    uint8_t bind[OM_ATTRS], topo_class, pad[3];
} OmLayout;
typedef struct {
    OmShader vs;
    OmLayout layout;
    uint32_t akind[4];
    uint64_t vaddr[OM_STREAMS], vsize[OM_STREAMS];  // the game's vertex buffers
    uint64_t iaddr;                                 // and its indices (0: none)
    uint32_t isize, count, first, inst, base_inst;
    int32_t base_vertex;
    VkPrimitiveTopology topo;
    VkBool32 restart;
    VkCullModeFlags cull;
    VkFrontFace front;
    VkViewport vp;
    VkRect2D sc;
} OmDrawInfo;
bool vk_om_begin(const TexBackend *depth, const ShaderInfo *vs, uint64_t frame);  // this draw is wanted: blocks, then the draw
void vk_om_block(uint32_t slot, const VkDescriptorBufferInfo *bi, const void *cpu);
// The noted draw, by its mesh; returns the record to fill when it may have moved since the last frame, else NULL
OmDrawInfo *vk_om_draw(uint64_t vs_code, uint64_t iaddr, uint32_t count, uint32_t first, uint32_t inst, int32_t base_vertex, uint64_t vaddr0);
void vk_om_render(VkCommandBuffer cb, VkImageView depth, VkImageView motion, uint32_t w, uint32_t h, uint64_t frame, bool reset);
void vk_om_end_frame(uint64_t frame);  // the frame's draws become the last one's
void vk_om_reset(void);
void vk_om_save(VkCommandBuffer cb, int what, VkImage img, uint32_t bpp, uint32_t w, uint32_t h, uint64_t frame);  // (tests)
// exec.c
void vk_worker_job(void (*fn)(void *), void *arg);
bool vk_guest_buffer(uint64_t addr, uint64_t size, VkSpan *out);  // the game's memory as a buffer, for the pending submission
bool vk_dlss_scene_depth(const TexBackend *depth, uint64_t frame);  // (dlss_probe.c) the main scene's depth, not finished yet
#endif
