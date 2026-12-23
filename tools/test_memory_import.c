// Does a program lose writes to memory while a graphics driver imports it (VK_EXT_external_memory_host)? On Windows it
// does: single bytes, always the first of a 4 KB page, with NVIDIA's and AMD's drivers alike (2026-12-23,
// docs/ENGINEERING-NOTES.md "bytes lost while the graphics driver imports memory"). Windows only:
//   clang -O2 -o test_memory_import.exe tools/test_memory_import.c -lvulkan-1
//   test_memory_import.exe <gpu> <seconds> <MB> <threads> <1: import, 0: not (the counter-check)>
// One block of memory, as the game's heap (MEM_WRITE_WATCH). Each thread fills a part of its own with a new pattern and
// compares it, again and again, while the main thread imports the whole block and lets it go.
#include <windows.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <vulkan/vulkan.h>

enum { CHUNK = 2 << 20, MOST = 64 };
typedef struct { size_t at, len; uint32_t seed; } Part;
static uint8_t *heap;
static volatile LONG stop, importing, shown;
static volatile LONG64 lost, lost_outside, rounds;

static DWORD WINAPI writer(void *arg) {
    const Part *w = arg;
    uint8_t *src = VirtualAlloc(NULL, w->len, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (!src) return 1;
    for (uint32_t v = w->seed; !stop; InterlockedIncrement64(&rounds)) {
        LONG was = importing;
        v = v * 1103515245 + 12345;
        memset(src, (int)(v >> 16 & 0xff), w->len);
        for (size_t i = 0; i < w->len; i += 4096) src[i] = (uint8_t)(v >> 8 | 1);
        for (size_t i = 0; i < w->len; i += CHUNK) memcpy(heap + w->at + i, src + i, CHUNK);
        for (size_t i = 0; i < w->len; i += CHUNK) {
            if (!memcmp(heap + w->at + i, src + i, CHUNK)) continue;
            for (size_t j = i; j < i + CHUNK; j++) {
                if (heap[w->at + j] == src[j]) continue;
                bool outside = !was && !importing;
                InterlockedIncrement64(&lost);
                if (outside) InterlockedIncrement64(&lost_outside);
                if (InterlockedIncrement(&shown) <= 12)
                    printf("  lost: byte %zu of page %zu is %02x, written was %02x (%s)\n", (w->at + j) % 4096,
                           (w->at + j) / 4096, heap[w->at + j], src[j], outside ? "no import" : "an import running");
            }
        }
    }
    return 0;
}

static double seconds(void) {
    LARGE_INTEGER f, t;
    QueryPerformanceFrequency(&f), QueryPerformanceCounter(&t);
    return (double)t.QuadPart / (double)f.QuadPart;
}

int main(int argc, char **argv) {
    if (argc < 6) return puts("test_memory_import <gpu> <seconds> <MB> <threads> <1: import, 0: not>"), 2;
    uint32_t gpu = (uint32_t)atoi(argv[1]), count = 8;
    double run = atof(argv[2]);
    size_t size = (size_t)atoi(argv[3]) << 20, threads = (size_t)atoi(argv[4]);
    bool import = atoi(argv[5]) != 0;
    if (threads < 1 || threads > MOST || size / threads < CHUNK) return puts("1 to 64 threads, 2 MB each at least"), 2;
    heap = VirtualAlloc(NULL, size, MEM_RESERVE | MEM_COMMIT | MEM_WRITE_WATCH, PAGE_READWRITE);
    if (!heap) return puts("not enough memory"), 2;

    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_3};
    VkInstanceCreateInfo ii = {.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app};
    VkInstance inst;
    VkPhysicalDevice phys[8];
    if (vkCreateInstance(&ii, NULL, &inst) != VK_SUCCESS) return puts("no Vulkan"), 2;
    vkEnumeratePhysicalDevices(inst, &count, phys);
    if (gpu >= count) return puts("no such GPU"), 2;
    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(phys[gpu], &props);
    float one = 1;
    const char *ext = VK_EXT_EXTERNAL_MEMORY_HOST_EXTENSION_NAME;
    VkDeviceQueueCreateInfo qi = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &one};
    VkDeviceCreateInfo di = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1, .pQueueCreateInfos = &qi,
                             .enabledExtensionCount = 1, .ppEnabledExtensionNames = &ext};
    VkDevice dev;
    if (vkCreateDevice(phys[gpu], &di, NULL, &dev) != VK_SUCCESS) return puts("no device with host memory import"), 2;
    PFN_vkGetMemoryHostPointerPropertiesEXT pointer_props =
        (PFN_vkGetMemoryHostPointerPropertiesEXT)(void *)vkGetDeviceProcAddr(dev, "vkGetMemoryHostPointerPropertiesEXT");
    VkMemoryHostPointerPropertiesEXT mp = {.sType = VK_STRUCTURE_TYPE_MEMORY_HOST_POINTER_PROPERTIES_EXT};
    pointer_props(dev, VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT, heap, &mp);
    if (!mp.memoryTypeBits) return puts("this memory can't be imported"), 2;
    printf("%s, %zu MB, %zu threads writing, %s\n", props.deviceName, size >> 20, threads, import ? "importing" : "NOT importing");

    HANDLE t[MOST];
    Part part[MOST];
    size_t each = size / threads / CHUNK * CHUNK;
    for (size_t i = 0; i < threads; i++) {
        part[i] = (Part){each * i, each < (8 << 20) ? each : 8 << 20, (uint32_t)i * 7 + 1};
        t[i] = CreateThread(NULL, 0, writer, &part[i], 0, NULL);
    }
    int imports = 0;
    double begin = seconds(), took = 0;
    while (seconds() - begin < run) {
        if (!import) { Sleep(100); continue; }
        VkImportMemoryHostPointerInfoEXT hi = {.sType = VK_STRUCTURE_TYPE_IMPORT_MEMORY_HOST_POINTER_INFO_EXT,
                                               .handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT,
                                               .pHostPointer = heap};
        VkMemoryAllocateInfo ai = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .pNext = &hi, .allocationSize = size,
                                   .memoryTypeIndex = (uint32_t)__builtin_ctz(mp.memoryTypeBits)};
        VkDeviceMemory mem;
        double t0 = seconds();
        InterlockedExchange(&importing, 1);
        VkResult r = vkAllocateMemory(dev, &ai, NULL, &mem);
        InterlockedExchange(&importing, 0);
        if (r != VK_SUCCESS) return printf("the import failed (%d)\n", r), 2;
        took += seconds() - t0, imports++;
        vkFreeMemory(dev, mem, NULL);
    }
    InterlockedExchange(&stop, 1);
    WaitForMultipleObjects((DWORD)threads, t, TRUE, INFINITE);
    printf("%d imports, %.0f ms each; %lld rounds of writing; %lld bytes lost, %lld of them with no import running\n", imports,
           imports ? took * 1000 / imports : 0, (long long)rounds, (long long)lost, (long long)lost_outside);
    return lost != 0;
}
