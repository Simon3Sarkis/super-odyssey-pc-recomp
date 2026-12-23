// AMD Anti-Lag 2 (VK_AMD_anti_lag, #351): the driver holds the frame's start back until the graphics card is about to be
// free, so the picture shows a later state of the game - what NVIDIA Reflex does on their cards (sl_glue.cpp). It helps
// where the card is the limit; at a frame rate limit the card keeps up with there is nothing to gain.
// AMD's Windows driver has it. Mesa has it as a layer beside RADV that loads only when asked for
// (vk_antilag_before_instance), but on Linux the setting isn't offered: there a thread of its own presents a picture that
// is long drawn (device.c, async_present), so the wait would hold up that picture and not the game's next frame.
// Setting `low_latency` (the same as Reflex's), read when the game starts;
// ODYSSEY_ANTI_LAG=0/1 overrides (tests). The build's Vulkan headers can be older than the extension: declared here.
#include <stdlib.h>
#include <string.h>

#include "../../rt.h"
#include "../../settings.h"
#include "vk.h"

#ifndef VK_AMD_anti_lag
#define VK_AMD_ANTI_LAG_EXTENSION_NAME "VK_AMD_anti_lag"
#define VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ANTI_LAG_FEATURES_AMD ((VkStructureType)1000476000)
#define VK_STRUCTURE_TYPE_ANTI_LAG_DATA_AMD ((VkStructureType)1000476001)
#define VK_STRUCTURE_TYPE_ANTI_LAG_PRESENTATION_INFO_AMD ((VkStructureType)1000476002)
typedef enum { VK_ANTI_LAG_MODE_DRIVER_CONTROL_AMD, VK_ANTI_LAG_MODE_ON_AMD, VK_ANTI_LAG_MODE_OFF_AMD } VkAntiLagModeAMD;
typedef enum { VK_ANTI_LAG_STAGE_INPUT_AMD, VK_ANTI_LAG_STAGE_PRESENT_AMD } VkAntiLagStageAMD;
typedef struct { VkStructureType sType; void *pNext; VkBool32 antiLag; } VkPhysicalDeviceAntiLagFeaturesAMD;
typedef struct { VkStructureType sType; void *pNext; VkAntiLagStageAMD stage; uint64_t frameIndex; } VkAntiLagPresentationInfoAMD;
typedef struct { VkStructureType sType; const void *pNext; VkAntiLagModeAMD mode; uint32_t maxFPS;
                 const VkAntiLagPresentationInfoAMD *pPresentationInfo; } VkAntiLagDataAMD;
typedef void (VKAPI_PTR *PFN_vkAntiLagUpdateAMD)(VkDevice device, const VkAntiLagDataAMD *pData);
#endif

static VkPhysicalDeviceAntiLagFeaturesAMD features = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ANTI_LAG_FEATURES_AMD};
static PFN_vkAntiLagUpdateAMD update;
static bool wanted, open_frame;
static uint64_t frame;

static bool asked(void) {
    const char *e = getenv("ODYSSEY_ANTI_LAG");
#ifdef __linux__
    bool setting = false;
#else
    bool setting = g_settings.low_latency != 0;
#endif
    return !g_vk.headless && (e && *e ? atoi(e) != 0 : setting);
}

// (before the Vulkan instance is made) Linux: Mesa's layer, loaded for this start when the option is on
static bool layer_there;
void vk_antilag_before_instance(void) {
#ifdef __linux__
    if (asked()) setenv("ENABLE_LAYER_MESA_ANTI_LAG", "1", 0);
    uint32_t n = 0;
    vkEnumerateInstanceLayerProperties(&n, NULL);
    VkLayerProperties *l = n ? calloc(n, sizeof *l) : NULL;
    if (l && vkEnumerateInstanceLayerProperties(&n, l) >= VK_SUCCESS)
        for (uint32_t i = 0; i < n; i++) layer_there |= !strcmp(l[i].layerName, "VK_LAYER_MESA_anti_lag");
    free(l);
#endif
}

// (before the device is made; there: the GPU lists the extension) its name when it is to be enabled, else NULL
static bool listed;
bool vk_antilag_available(void) { return listed || layer_there; }  // (the menu)
const char *vk_antilag_extension(bool there) {
    listed = there;
    wanted = false;
    if (!asked()) return NULL;
    if (!there) { LOG("[vk] low latency: AMD Anti-Lag 2 isn't there with this graphics card and driver\n"); return NULL; }
    VkPhysicalDeviceFeatures2 f2 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &features};
    features.pNext = NULL;
    vkGetPhysicalDeviceFeatures2(g_vk.phys, &f2);
    wanted = features.antiLag != 0;
    return wanted ? VK_AMD_ANTI_LAG_EXTENSION_NAME : NULL;
}
// ... its features in the device's chain
void *vk_antilag_features(void *next) {
    if (!wanted) return next;
    features.pNext = next;
    return &features;
}
void vk_antilag_init(void) {
    if (!wanted) return;
    update = (PFN_vkAntiLagUpdateAMD)vkGetDeviceProcAddr(g_vk.dev, "vkAntiLagUpdateAMD");
    LOG("[vk] low latency: AMD Anti-Lag 2 %s\n", update ? "on" : "not available (no vkAntiLagUpdateAMD)");
}

static void antilag_mark(VkAntiLagStageAMD stage) {
    VkAntiLagPresentationInfoAMD pi = {.sType = VK_STRUCTURE_TYPE_ANTI_LAG_PRESENTATION_INFO_AMD, .stage = stage, .frameIndex = frame};
    VkAntiLagDataAMD d = {.sType = VK_STRUCTURE_TYPE_ANTI_LAG_DATA_AMD, .mode = VK_ANTI_LAG_MODE_ON_AMD, .pPresentationInfo = &pi};
    update(g_vk.dev, &d);
}
// (render thread) before a frame's first work - the driver waits in here - and right before its present
void vk_antilag_frame_start(void) {
    if (!update || open_frame) return;  // (an acquire tried again: the same frame)
    frame++;
    open_frame = true;
    antilag_mark(VK_ANTI_LAG_STAGE_INPUT_AMD);
}
void vk_antilag_before_present(void) {
    if (!update || !open_frame) return;
    open_frame = false;
    antilag_mark(VK_ANTI_LAG_STAGE_PRESENT_AMD);
}
