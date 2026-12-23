// A block of graphics memory kept ready (integrated graphics).
//
// The memory allocator (VMA) gives textures and buffers room in blocks of 64 MB and asks the driver for another block
// when none has room left - on the render thread, in the middle of a frame. On integrated graphics that memory is the
// PC's own, and the system clears it first: 13-15 ms for one block on a Steam Deck (2026-12-22), so walking into a new
// part of a kingdom gave one frame of 26-38 ms now and then ("[hitch] ... tex_new 13.9", "prefetch 15.7"). Now the
// next block is asked for on another thread as soon as the last one is taken, and handed over when it is needed.
//
// One block per memory type that has needed a second one, so 64 MB each (two types in practice). Not with "Memory use:
// Low", nor when the graphics memory is nearly used up. ODYSSEY_VK_SPARE_BLOCK=0: off, =1: with a discrete GPU too
// (blocks of 256 MB there); ODYSSEY_LOG_BLOCKS=1 logs every request to the driver of 1 MB or more.
#include <SDL3/SDL.h>
#include <pthread.h>
#include <stdlib.h>
#include <vulkan/vulkan.h>

#include "../../settings.h"
#include "vk.h"

#define SPARES 4
static struct { uint32_t type; bool want; VkDeviceMemory mem; } spare[SPARES];  // (slots in use: n_spare)
static int n_spare;
static VkDeviceSize block_size;
static bool on, started, log_blocks;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t wake = PTHREAD_COND_INITIALIZER;

static bool room_for(uint32_t type) {  // (not the last of the memory)
    if (!g_vk.vma) return false;
    const VkPhysicalDeviceMemoryProperties *mp;
    VmaBudget b[VK_MAX_MEMORY_HEAPS];
    vmaGetMemoryProperties(g_vk.vma, &mp);
    vmaGetHeapBudgets(g_vk.vma, b);
    uint32_t h = mp->memoryTypes[type].heapIndex;
    return b[h].usage + 8 * block_size < b[h].budget;
}

static void *spare_thread(void *arg) {
    (void)arg;
    SDL_SetCurrentThreadPriority(SDL_THREAD_PRIORITY_LOW);
    pthread_mutex_lock(&lock);
    for (;;) {
        int k = 0;
        while (k < n_spare && !(spare[k].want && !spare[k].mem)) k++;
        if (k == n_spare) { pthread_cond_wait(&wake, &lock); continue; }
        spare[k].want = false;
        uint32_t type = spare[k].type;
        pthread_mutex_unlock(&lock);
        VkDeviceMemory m = VK_NULL_HANDLE;
        uint64_t t0 = SDL_GetTicksNS();
        if (room_for(type)) {
            VkMemoryAllocateInfo ai = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = block_size, .memoryTypeIndex = type};
            if (vkAllocateMemory(g_vk.dev, &ai, NULL, &m) != VK_SUCCESS) m = VK_NULL_HANDLE;
        }
        if (log_blocks)
            LOG("[block] spare of type %u: %s, %.1f ms\n", type, m ? "ready" : "none (memory nearly used up)", (SDL_GetTicksNS() - t0) / 1e6);
        pthread_mutex_lock(&lock);
        spare[k].mem = m;
    }
    return NULL;
}

static VKAPI_ATTR VkResult VKAPI_CALL block_allocate(VkDevice dev, const VkMemoryAllocateInfo *ai, const VkAllocationCallbacks *cb,
                                                     VkDeviceMemory *out) {
    bool block = on && !cb && !ai->pNext && ai->allocationSize == block_size;
    if (block) {
        VkDeviceMemory m = VK_NULL_HANDLE;
        pthread_mutex_lock(&lock);
        int k = 0;
        while (k < n_spare && spare[k].type != ai->memoryTypeIndex) k++;
        if (k == n_spare && n_spare < SPARES) spare[n_spare].type = ai->memoryTypeIndex, spare[n_spare++].mem = VK_NULL_HANDLE;
        if (k < n_spare) {
            m = spare[k].mem;
            spare[k].mem = VK_NULL_HANDLE;
            spare[k].want = true;  // (the next one)
            if (!started) {
                pthread_t t;
                started = true;
                if (pthread_create(&t, NULL, spare_thread, NULL) == 0) pthread_detach(t);
                else on = false;
            }
            pthread_cond_signal(&wake);
        }
        pthread_mutex_unlock(&lock);
        if (m) {
            if (log_blocks) LOG("[block] type %u: %llu MB, the spare\n", ai->memoryTypeIndex, (unsigned long long)(block_size >> 20));
            *out = m;
            return VK_SUCCESS;
        }
    }
    uint64_t t0 = log_blocks ? SDL_GetTicksNS() : 0;
    VkResult r = vkAllocateMemory(dev, ai, cb, out);
    if (log_blocks && ai->allocationSize >= (1u << 20))
        LOG("[block] type %u: %.1f MB%s, %.1f ms (%d)\n", ai->memoryTypeIndex, ai->allocationSize / 1048576.0,
            ai->pNext ? " for one resource" : "", (SDL_GetTicksNS() - t0) / 1e6, (int)r);
    return r;
}

// (before the allocator is made) block: its block size
const VmaVulkanFunctions *vk_spare_block_functions(VkDeviceSize block, bool igpu) {
    static VmaVulkanFunctions f;
    const char *e = getenv("ODYSSEY_VK_SPARE_BLOCK");
    block_size = block;
    log_blocks = getenv("ODYSSEY_LOG_BLOCKS") != NULL;
    on = e && *e ? atoi(e) != 0 : igpu && !settings_low_memory() && !g_vk.headless;
    if (!on && !log_blocks) return NULL;
    f.vkAllocateMemory = block_allocate;  // (the others stay VMA's own: vma.cpp, static functions)
    return &f;
}
