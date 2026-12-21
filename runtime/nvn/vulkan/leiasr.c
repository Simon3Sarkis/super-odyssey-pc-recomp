// LeiaSR displays (Acer SpatialLabs, Samsung Odyssey 3D; Windows): the two eyes' pictures woven for the lenticular
// screen by the Leia SR runtime's own weaver, which exists for Direct3D and OpenGL but not Vulkan. So: a Direct3D 11
// device on the same adapter as the game's Vulkan device, a texture shared between the two (VK_KHR_external_memory_win32:
// the Vulkan side composes the left and right pictures side by side into it - vk_leiasr_compose, inside the window's
// present), and the SR weaver (SR::PredictingDX11Weaver, with the runtime's eye tracking) renders the woven picture from
// it into a DXGI swapchain on a child window laid over the game's (vk_leiasr_after_present). The game's own window keeps
// presenting the flat picture through Vulkan underneath (frame pacing, screenshots and the menu are unchanged); while
// the menu is open the child window is hidden, so the menu shows plainly.
//
// The runtime is loaded at run time from where the SpatialLabs / Samsung Odyssey 3D software installs it (no SDK headers
// or import libraries are needed): the C API for the context and the lens (SimulatedRealityCore.dll,
// SimulatedRealityDisplays.dll) and the weaver's C++ members by their decorated names (SimulatedRealityDirectX.dll;
// x64 has one calling convention, `this` first). Its calls are wrapped in SEH: the runtime throws C++ exceptions when
// the SR service isn't running or no SR display is there - caught, the mode falls back to the flat picture with a
// reason the menu shows (vk_leiasr_status).
//
// Synchronisation between the two APIs is by the CPU, off the critical path: the shared textures are two, the picture
// composed in frame N is woven in frame N + 1 (one frame of latency on the 3D display), by when the Vulkan work that
// wrote it is normally done (vk_wait_seq on its submission otherwise), and a Direct3D event query says when the weave
// that read a texture is over before Vulkan writes it again.
// ODYSSEY_LEIASR_DIR=<folder>: the runtime's bin folder, if it isn't in one of the usual places. ODYSSEY_LOG_LEIASR=1:
// the steps, per-second counts and the tracked eyes. ODYSSEY_LEIASR_DUMP=<n>, ODYSSEY_LEIASR_SHARE=nt|kmt|keyed: below.
#if defined(_WIN32) && !defined(LEIASR_VK_TEST)  // (Linux: leiasr_linux.c)
#define COBJMACROS
#define INITGUID
#include <windows.h>
#include <d3d11_1.h>
#include <dxgi1_2.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <SDL3/SDL.h>

#include "vk.h"
#include <vulkan/vulkan_win32.h>
#include "../../rt.h"
#include "../../settings.h"
#include "../../ui/menu.h"

extern bool g_vk_ext_mem_win32;  // (device.c)
extern void *vk_window_hwnd(void);
extern void vk_frame_suspend(void), vk_frame_resume(void);
extern void vk_present_view_fmt(VkCommandBuffer cb, VkFormat fmt, VkImageView src, float vx, float vy, float vw, float vh, const float pv[8]);
extern int g_present_out;
extern int vk_stereo_mode(void);

#define SR_FMT_DXGI DXGI_FORMAT_B8G8R8A8_UNORM
#define SR_FMT_VK VK_FORMAT_B8G8R8A8_UNORM

typedef void *(*fn_new_ctx)(void);
typedef void (*fn_ctx)(void *);
typedef void *(*fn_new_hint)(void *);
typedef void *(*fn_weaver_ctor)(void *self, void *ctx, ID3D11Device *, ID3D11DeviceContext *, unsigned w, unsigned h, HWND);
typedef void (*fn_weaver_dtor)(void *self);
typedef void (*fn_set_input)(void *self, ID3D11ShaderResourceView *);
typedef void (*fn_weave)(void *self, unsigned w, unsigned h);
typedef bool (*fn_can_weave)(void *self);
typedef void (*fn_set_window)(void *self, HWND);

typedef struct {
    ID3D11Texture2D *tex;
    ID3D11ShaderResourceView *srv;
    HANDLE handle;
    VkImage img;
    VkDeviceMemory mem;
    VkImageView view;
    IDXGIKeyedMutex *km; // (only where the driver gives no share without one: taken around the weave, key 0)
    bool kmt;            // the handle is a legacy (KMT) one: not closed
    ID3D11Query *done;   // the weave that read it (NULL: none pending)
    uint64_t seq;        // the Vulkan submission that composed it
    bool composed;
} SharedPic;

static struct {
    bool tried, ok, failed;
    char status[160];
    HMODULE core, displays, trackers, dx;
    fn_new_ctx new_ctx;
    fn_ctx init_ctx, del_ctx;
    fn_new_hint new_hint;
    fn_ctx lens_on, lens_off, del_hint;
    fn_weaver_ctor weaver_ctor;
    fn_weaver_dtor weaver_dtor;
    fn_set_input set_input;
    fn_weave weave;
    fn_can_weave can_weave;
    fn_set_window set_window;
    void *ctx, *hint, *weaver;
    ID3D11Device *dev;
    ID3D11DeviceContext *dc;
    IDXGISwapChain1 *sc;
    ID3D11RenderTargetView *rtv;
    HWND parent;
    _Atomic(HWND) child;
    _Atomic bool child_shown, child_wanted;
    uint32_t w, h;      // the window / woven picture
    uint32_t tw, th;    // the shared picture: both eyes side by side (2w x h)
    SharedPic pic[2];
    int cur;            // the picture the next compose goes into
    int wove_cannot;    // (log) frames the weaver said it can't weave
    uint64_t n_weaves, n_cannot, n_waits, log_ns;
    bool lens_said;
} L;

static int lg(void) { static int on = -1; if (on < 0) on = getenv("ODYSSEY_LOG_LEIASR") != NULL; return on; }
static void fail(const char *why) {
    L.failed = true;
    snprintf(L.status, sizeof L.status, "%s", why);
    LOG("[leiasr] %s: the 3D display gets the flat picture\n", why);
}
const char *vk_leiasr_status(void) { return L.status; }

// ---- the runtime's folder: where the SpatialLabs / Odyssey 3D / Simulated Reality software put it
static const char *const k_dirs[] = {
    "C:\\Program Files\\LeiaSR\\Platform\\bin",
    "C:\\Program Files\\Acer\\SpatialLabs\\Platform\\bin",
    "C:\\Program Files (x86)\\Simulated Reality\\Platform\\bin",
    "C:\\Program Files\\Simulated Reality\\Platform\\bin",
};
static bool runtime_dir(char *out, size_t n) {
    const char *e = getenv("ODYSSEY_LEIASR_DIR");
    for (int i = -1; i < (int)(sizeof k_dirs / sizeof k_dirs[0]); i++) {
        const char *d = i < 0 ? e : k_dirs[i];
        if (!d || !*d) continue;
        char probe[1024];
        snprintf(probe, sizeof probe, "%s\\SimulatedRealityCore.dll", d);
        if (GetFileAttributesA(probe) != INVALID_FILE_ATTRIBUTES) { snprintf(out, n, "%s", d); return true; }
    }
    return false;
}
// (the menu: the runtime is installed here)
bool vk_leiasr_available(void) {
    static int have = -1;
    char d[1024];
    if (have < 0) have = runtime_dir(d, sizeof d);
    return have > 0;
}

static HMODULE load_sr(const char *dir, const char *name) {
    char path[1100];
    snprintf(path, sizeof path, "%s\\%s", dir, name);
    HMODULE m = LoadLibraryExA(path, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!m && lg()) LOG("[leiasr] %s: LoadLibrary error %lu\n", path, GetLastError());
    return m;
}
#define SYM(mod, var, name) do { *(FARPROC *)&(var) = GetProcAddress(mod, name); if (!(var)) { miss = name; } } while (0)

static bool load_runtime(void) {
    char dir[1024];
    if (!runtime_dir(dir, sizeof dir)) { fail("LeiaSR runtime not found (install the SpatialLabs or Odyssey 3D software)"); return false; }
    L.core = load_sr(dir, "SimulatedRealityCore.dll");
    L.displays = load_sr(dir, "SimulatedRealityDisplays.dll");
    L.trackers = load_sr(dir, "SimulatedRealityFaceTrackers.dll");
    L.dx = load_sr(dir, "SimulatedRealityDirectX.dll");
    if (!L.core || !L.displays || !L.dx) { fail("LeiaSR runtime DLLs could not be loaded"); return false; }
    const char *miss = NULL;
    SYM(L.core, L.new_ctx, "newSRContext");
    SYM(L.core, L.init_ctx, "initializeSRContext");
    SYM(L.core, L.del_ctx, "deleteSRContext");
    SYM(L.displays, L.new_hint, "createSwitchableLensHint");
    SYM(L.displays, L.lens_on, "lensEnableHint");
    SYM(L.displays, L.lens_off, "lensDisableHint");
    SYM(L.displays, L.del_hint, "deleteSwitchableLensHint");
    SYM(L.dx, L.weaver_ctor, "??0PredictingDX11Weaver@SR@@QEAA@AEAVSRContext@1@PEAUID3D11Device@@PEAUID3D11DeviceContext@@IIPEAUHWND__@@@Z");
    SYM(L.dx, L.weaver_dtor, "??1PredictingDX11Weaver@SR@@QEAA@XZ");
    SYM(L.dx, L.set_input, "?setInputFrameBuffer@DX11WeaverBase@SR@@QEAAXPEAUID3D11ShaderResourceView@@@Z");
    SYM(L.dx, L.weave, "?weave@DX11WeaverBase@SR@@QEAAXII@Z");
    SYM(L.dx, L.can_weave, "?canWeave@DX11WeaverBase@SR@@QEAA_NXZ");
    SYM(L.dx, L.set_window, "?setWindowHandle@DX11WeaverBase@SR@@QEAAXPEAUHWND__@@@Z");
    if (miss) {
        char why[200];
        snprintf(why, sizeof why, "LeiaSR runtime lacks %.120s (another version?)", miss);
        fail(why);
        return false;
    }
    LOG("[leiasr] runtime loaded from %s\n", dir);
    return true;
}

// (the log: is a viewer tracked? The weaver shows the left eye's picture alone while the tracker sees no one)
typedef struct { uint64_t frame, time; double left[3], right[3]; } SrEyePair;
static _Atomic uint64_t g_eye_samples;
static _Atomic int g_eye_mm[6];
static void eye_pair_cb(SrEyePair p) {
    atomic_fetch_add(&g_eye_samples, 1);
    for (int i = 0; i < 3; i++) atomic_store(&g_eye_mm[i], (int)p.left[i]), atomic_store(&g_eye_mm[3 + i], (int)p.right[i]);
}
static void sr_watch_eyes(void) {
    if (!L.trackers) return;
    void *(*mk_tracker)(void *) = (void *(*)(void *))(void *)GetProcAddress(L.trackers, "createEyeTracker");
    void *(*mk_listener)(void *, void (*)(SrEyePair)) = (void *(*)(void *, void (*)(SrEyePair)))(void *)GetProcAddress(L.trackers, "createEyePairListener");
    if (!mk_tracker || !mk_listener) return;
    __try {
        void *t = mk_tracker(L.ctx);
        if (t) mk_listener(t, eye_pair_cb);
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

// ---- the SR runtime's calls, guarded (its C++ exceptions - no service, no display - would end the process)
static int sr_step;  // (which call failed)
static bool sr_make_context(void) {
    __try {
        sr_step = 1;
        L.ctx = L.new_ctx();
        if (!L.ctx) return false;
        sr_step = 2;
        L.hint = L.new_hint(L.ctx);
        if (lg()) sr_watch_eyes();
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
static bool sr_make_weaver(HWND hwnd) {
    __try {
        sr_step = 3;
        void *mem = _aligned_malloc(65536, 64);  // (the object's size isn't known here: generous, zeroed)
        if (!mem) return false;
        memset(mem, 0, 65536);
        L.weaver = L.weaver_ctor(mem, L.ctx, L.dev, L.dc, L.tw, L.th, hwnd);
        if (!L.weaver) L.weaver = mem;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
static bool sr_init_context(void) {
    __try {
        sr_step = 4;
        L.init_ctx(L.ctx);
        if (L.hint) L.lens_on(L.hint);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
static bool sr_weave(ID3D11ShaderResourceView *srv, unsigned w, unsigned h, bool *can) {
    __try {
        sr_step = 5;
        *can = L.can_weave(L.weaver);
        if (!*can) return true;
        L.set_input(L.weaver, srv);
        L.weave(L.weaver, w, h);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
static void sr_lens(bool on) {
    __try {
        if (L.hint) (on ? L.lens_on : L.lens_off)(L.hint);
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

// ---- the child window (the SDL main thread owns it: its messages are pumped there, and a hit test passes through it
// to the game's window - HTTRANSPARENT works within one thread)
static LRESULT CALLBACK child_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_NCHITTEST: return HTTRANSPARENT;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: { PAINTSTRUCT ps; BeginPaint(h, &ps); EndPaint(h, &ps); return 0; }
    case WM_SETCURSOR: return 0;
    default: return DefWindowProcW(h, msg, wp, lp);
    }
}
static void child_create_cb(void *arg) {
    (void)arg;
    static bool registered;
    HINSTANCE inst = GetModuleHandleW(NULL);
    if (!registered) {
        WNDCLASSW wc = {.lpfnWndProc = child_proc, .hInstance = inst, .lpszClassName = L"OdysseyLeiaSRView", .hCursor = NULL,
                        .style = CS_OWNDC};
        registered = RegisterClassW(&wc) != 0;
    }
    RECT r;
    GetClientRect(L.parent, &r);
    HWND c = CreateWindowExW(WS_EX_NOPARENTNOTIFY, L"OdysseyLeiaSRView", L"", WS_CHILD | WS_CLIPSIBLINGS, 0, 0,
                             r.right - r.left, r.bottom - r.top, L.parent, NULL, inst, NULL);
    atomic_store(&L.child, c);
    if (lg()) LOG("[leiasr] child window %p over %p (%ldx%ld)\n", (void *)c, (void *)L.parent, r.right - r.left, r.bottom - r.top);
}
static void child_show_cb(void *arg) {
    HWND c = atomic_load(&L.child);
    bool show = arg != NULL;
    if (!c) return;
    if (show) {
        RECT r;
        GetClientRect(L.parent, &r);
        SetWindowPos(c, HWND_TOP, 0, 0, r.right - r.left, r.bottom - r.top, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    } else ShowWindow(c, SW_HIDE);
    atomic_store(&L.child_shown, show);
}
static void child_show(bool show) {
    if (atomic_load(&L.child_wanted) == show && atomic_load(&L.child_shown) == show) return;
    atomic_store(&L.child_wanted, show);
    SDL_RunOnMainThread(child_show_cb, show ? (void *)1 : NULL, false);  // (asynchronous: the main thread may be waiting for the render lock)
}

// ---- Direct3D 11 on the Vulkan device's adapter
static bool d3d_create(void) {
    VkPhysicalDeviceIDProperties idp = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES};
    VkPhysicalDeviceProperties2 p2 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &idp};
    vkGetPhysicalDeviceProperties2(g_vk.phys, &p2);
    IDXGIFactory1 *f = NULL;
    if (FAILED(CreateDXGIFactory1(&IID_IDXGIFactory1, (void **)&f))) { fail("DXGI factory unavailable"); return false; }
    IDXGIAdapter1 *pick = NULL;
    for (UINT i = 0; ; i++) {
        IDXGIAdapter1 *a = NULL;
        if (IDXGIFactory1_EnumAdapters1(f, i, &a) != S_OK) break;
        DXGI_ADAPTER_DESC1 d;
        IDXGIAdapter1_GetDesc1(a, &d);
        if (idp.deviceLUIDValid && !memcmp(&d.AdapterLuid, idp.deviceLUID, sizeof d.AdapterLuid)) { pick = a; break; }
        IDXGIAdapter1_Release(a);
    }
    IDXGIFactory1_Release(f);
    if (!pick) { fail("no Direct3D adapter matches the Vulkan device"); return false; }
    D3D_FEATURE_LEVEL lv = 0;
    static const D3D_FEATURE_LEVEL want[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
    HRESULT hr = D3D11CreateDevice((IDXGIAdapter *)pick, D3D_DRIVER_TYPE_UNKNOWN, NULL, D3D11_CREATE_DEVICE_BGRA_SUPPORT, want, 2,
                                   D3D11_SDK_VERSION, &L.dev, &lv, &L.dc);
    IDXGIAdapter1_Release(pick);
    if (FAILED(hr)) { fail("Direct3D 11 device creation failed"); return false; }
    if (lg()) LOG("[leiasr] Direct3D 11 device on the Vulkan adapter (feature level %x)\n", (unsigned)lv);
    return true;
}

static void pic_destroy(SharedPic *p) {
    if (p->view) vkDestroyImageView(g_vk.dev, p->view, NULL);
    if (p->img) vkDestroyImage(g_vk.dev, p->img, NULL);
    if (p->mem) vkFreeMemory(g_vk.dev, p->mem, NULL);
    if (p->done) ID3D11Query_Release(p->done);
    if (p->srv) ID3D11ShaderResourceView_Release(p->srv);
    if (p->km) IDXGIKeyedMutex_Release(p->km);
    if (p->tex) ID3D11Texture2D_Release(p->tex);
    if (p->handle && !p->kmt) CloseHandle(p->handle);
    memset(p, 0, sizeof *p);
}

// A texture both sides can use: made by Direct3D, imported into Vulkan as a dedicated allocation. Neither side locks
// it - the CPU orders their work (above) - so the share is one without a keyed mutex: an NT handle (Windows 10's
// SHARED | SHARED_NTHANDLE), else a legacy handle. (A keyed-mutex texture reads as black in Direct3D unless the mutex
// is held: only where a driver offers nothing else, and then Direct3D takes it around the weave.)
// ODYSSEY_LEIASR_SHARE=nt|kmt|keyed forces one.
static bool pic_make(SharedPic *p, uint32_t w, uint32_t h) {
    static const struct { UINT misc; const char *name; } k_share[] = {
        {D3D11_RESOURCE_MISC_SHARED | D3D11_RESOURCE_MISC_SHARED_NTHANDLE, "nt"},
        {D3D11_RESOURCE_MISC_SHARED, "kmt"},
        {D3D11_RESOURCE_MISC_SHARED_NTHANDLE | D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX, "keyed"},
    };
    const char *force = getenv("ODYSSEY_LEIASR_SHARE");
    D3D11_TEXTURE2D_DESC td = {.Width = w, .Height = h, .MipLevels = 1, .ArraySize = 1, .Format = SR_FMT_DXGI,
                               .SampleDesc = {1, 0}, .Usage = D3D11_USAGE_DEFAULT,
                               .BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET};
    VkExternalMemoryHandleTypeFlagBits htype = 0;
    const char *how = NULL;
    for (int i = 0; i < 3 && !how; i++) {
        if (force && *force && strcmp(force, k_share[i].name)) continue;
        td.MiscFlags = k_share[i].misc;
        if (FAILED(ID3D11Device_CreateTexture2D(L.dev, &td, NULL, &p->tex))) { p->tex = NULL; continue; }
        HRESULT hr;
        if (td.MiscFlags & D3D11_RESOURCE_MISC_SHARED_NTHANDLE) {
            IDXGIResource1 *res = NULL;
            hr = ID3D11Texture2D_QueryInterface(p->tex, &IID_IDXGIResource1, (void **)&res);
            if (SUCCEEDED(hr)) {
                hr = IDXGIResource1_CreateSharedHandle(res, NULL, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE, NULL, &p->handle);
                IDXGIResource1_Release(res);
            }
            htype = VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT;
            p->kmt = false;
        } else {
            IDXGIResource *res = NULL;
            hr = ID3D11Texture2D_QueryInterface(p->tex, &IID_IDXGIResource, (void **)&res);
            if (SUCCEEDED(hr)) {
                hr = IDXGIResource_GetSharedHandle(res, &p->handle);
                IDXGIResource_Release(res);
            }
            htype = VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_KMT_BIT;
            p->kmt = true;
        }
        if (SUCCEEDED(hr) && (td.MiscFlags & D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX))
            hr = ID3D11Texture2D_QueryInterface(p->tex, &IID_IDXGIKeyedMutex, (void **)&p->km);
        if (FAILED(hr) || !p->handle) {
            if (p->km) { IDXGIKeyedMutex_Release(p->km); p->km = NULL; }
            ID3D11Texture2D_Release(p->tex);
            p->tex = NULL, p->handle = NULL;
            continue;
        }
        how = k_share[i].name;
    }
    if (!how) { fail("shared texture creation failed"); return false; }
    if (FAILED(ID3D11Device_CreateShaderResourceView(L.dev, (ID3D11Resource *)p->tex, NULL, &p->srv))) { fail("shared texture: no shader view"); return false; }
    // Vulkan's side
    VkExternalMemoryImageCreateInfo emi = {.sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO, .handleTypes = htype};
    VkImageCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .pNext = &emi, .imageType = VK_IMAGE_TYPE_2D, .format = SR_FMT_VK,
                            .extent = {w, h, 1}, .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT,
                            .tiling = VK_IMAGE_TILING_OPTIMAL,
                            .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                            .sharingMode = VK_SHARING_MODE_EXCLUSIVE, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED};
    {   // (the driver supports importing this)
        VkPhysicalDeviceExternalImageFormatInfo xi = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_IMAGE_FORMAT_INFO,
                                                      .handleType = htype};
        VkPhysicalDeviceImageFormatInfo2 fi = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2, .pNext = &xi,
                                               .format = ci.format, .type = ci.imageType, .tiling = ci.tiling, .usage = ci.usage};
        VkExternalImageFormatProperties xp = {.sType = VK_STRUCTURE_TYPE_EXTERNAL_IMAGE_FORMAT_PROPERTIES};
        VkImageFormatProperties2 fp = {.sType = VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2, .pNext = &xp};
        VkResult r = vkGetPhysicalDeviceImageFormatProperties2(g_vk.phys, &fi, &fp);
        if (r != VK_SUCCESS || !(xp.externalMemoryProperties.externalMemoryFeatures & VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT)) {
            fail("this Vulkan driver can't import a Direct3D 11 texture");
            return false;
        }
    }
    if (vkCreateImage(g_vk.dev, &ci, NULL, &p->img) != VK_SUCCESS) { fail("shared texture: Vulkan image creation failed"); return false; }
    VkMemoryDedicatedRequirements ded = {.sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_REQUIREMENTS};
    VkMemoryRequirements2 mr = {.sType = VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2, .pNext = &ded};
    VkImageMemoryRequirementsInfo2 mi = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_REQUIREMENTS_INFO_2, .image = p->img};
    vkGetImageMemoryRequirements2(g_vk.dev, &mi, &mr);
    VkPhysicalDeviceMemoryProperties mp;
    vkGetPhysicalDeviceMemoryProperties(g_vk.phys, &mp);
    uint32_t type = UINT32_MAX;
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++)
        if ((mr.memoryRequirements.memoryTypeBits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)) { type = i; break; }
    if (type == UINT32_MAX) for (uint32_t i = 0; i < mp.memoryTypeCount; i++) if (mr.memoryRequirements.memoryTypeBits & (1u << i)) { type = i; break; }
    VkMemoryDedicatedAllocateInfo dai = {.sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO, .image = p->img};
    VkImportMemoryWin32HandleInfoKHR imp = {.sType = VK_STRUCTURE_TYPE_IMPORT_MEMORY_WIN32_HANDLE_INFO_KHR, .pNext = &dai,
                                            .handleType = htype, .handle = p->handle};
    VkMemoryAllocateInfo ai = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .pNext = &imp, .allocationSize = mr.memoryRequirements.size,
                               .memoryTypeIndex = type};
    VkResult r = vkAllocateMemory(g_vk.dev, &ai, NULL, &p->mem);
    if (r != VK_SUCCESS) { LOG("[leiasr] vkAllocateMemory (import): %d\n", r); fail("shared texture: Vulkan import failed"); return false; }
    if (vkBindImageMemory(g_vk.dev, p->img, p->mem, 0) != VK_SUCCESS) { fail("shared texture: Vulkan bind failed"); return false; }
    VkImageViewCreateInfo vci = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = p->img, .viewType = VK_IMAGE_VIEW_TYPE_2D,
                                 .format = SR_FMT_VK, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    if (vkCreateImageView(g_vk.dev, &vci, NULL, &p->view) != VK_SUCCESS) { fail("shared texture: Vulkan view failed"); return false; }
    vk_image_init_layout(vk_cmd(), p->img, VK_IMAGE_ASPECT_COLOR_BIT);
    D3D11_QUERY_DESC qd = {.Query = D3D11_QUERY_EVENT};
    ID3D11Device_CreateQuery(L.dev, &qd, &p->done);
    if (p->done) { ID3D11Query_Release(p->done); p->done = NULL; }  // (made per weave: a fresh one each time)
    LOG("[leiasr] shared picture %ux%u (%s share)\n", w, h, how);
    return true;
}

// (ODYSSEY_LEIASR_DUMP=<n>: at the nth weave, what Direct3D sees - the two eyes' picture and the woven one - as BMPs
// in the working folder (leiasr-eyes-0..2.bmp, leiasr-woven-0..2.bmp: three weaves in a row): is a black screen the
// share, the weaver or the window? Do both eyes carry the same lighting?)
static void dump_tex(ID3D11Texture2D *tex, const char *path, uint32_t step) {
    D3D11_TEXTURE2D_DESC d;
    ID3D11Texture2D_GetDesc(tex, &d);
    D3D11_TEXTURE2D_DESC sd = {.Width = d.Width, .Height = d.Height, .MipLevels = 1, .ArraySize = 1, .Format = d.Format, .SampleDesc = {1, 0},
                               .Usage = D3D11_USAGE_STAGING, .CPUAccessFlags = D3D11_CPU_ACCESS_READ};
    ID3D11Texture2D *st = NULL;
    if (FAILED(ID3D11Device_CreateTexture2D(L.dev, &sd, NULL, &st))) return;
    ID3D11DeviceContext_CopyResource(L.dc, (ID3D11Resource *)st, (ID3D11Resource *)tex);
    D3D11_MAPPED_SUBRESOURCE m;
    if (SUCCEEDED(ID3D11DeviceContext_Map(L.dc, (ID3D11Resource *)st, 0, D3D11_MAP_READ, 0, &m))) {
        uint32_t w = d.Width / step, h = d.Height / step, row = (w * 3 + 3) & ~3u;
        FILE *f = fopen(path, "wb");
        if (f) {
#pragma pack(push, 1)
            struct { uint16_t bm; uint32_t size; uint32_t rsv; uint32_t off; uint32_t hs; int32_t w, h; uint16_t planes, bpp; uint32_t comp, isz; int32_t xp, yp; uint32_t cu, ci; } hd =
                {0x4D42, 54 + row * h, 0, 54, 40, (int32_t)w, -(int32_t)h, 1, 24, 0, row * h, 2835, 2835, 0, 0};
#pragma pack(pop)
            fwrite(&hd, 1, sizeof hd, f);
            uint8_t *line = calloc(1, row);
            unsigned long long sum = 0;
            for (uint32_t y = 0; y < h; y++) {
                const uint8_t *src = (const uint8_t *)m.pData + (size_t)(y * step) * m.RowPitch, *px = src;
                for (uint32_t x = 0; x < w; x++, px += 4 * step) { memcpy(line + x * 3, px, 3); sum += px[0] + px[1] + px[2]; }
                fwrite(line, 1, row, f);
            }
            free(line);
            fclose(f);
            LOG("[leiasr] dump %s: %ux%u, mean level %.1f\n", path, d.Width, d.Height, (double)sum / (3.0 * w * h));
        }
        ID3D11DeviceContext_Unmap(L.dc, (ID3D11Resource *)st, 0);
    }
    ID3D11Texture2D_Release(st);
}

static bool swapchain_make(HWND child, uint32_t w, uint32_t h) {
    if (L.rtv) { ID3D11RenderTargetView_Release(L.rtv); L.rtv = NULL; }
    if (L.sc) {
        if (FAILED(IDXGISwapChain1_ResizeBuffers(L.sc, 0, w, h, DXGI_FORMAT_UNKNOWN, 0))) { fail("the weaver's swapchain could not be resized"); return false; }
    } else {
        IDXGIDevice *dd = NULL;
        IDXGIAdapter *ad = NULL;
        IDXGIFactory2 *f2 = NULL;
        if (FAILED(ID3D11Device_QueryInterface(L.dev, &IID_IDXGIDevice, (void **)&dd)) || FAILED(IDXGIDevice_GetAdapter(dd, &ad)) ||
            FAILED(IDXGIAdapter_GetParent(ad, &IID_IDXGIFactory2, (void **)&f2))) { fail("DXGI factory 2 unavailable"); return false; }
        DXGI_SWAP_CHAIN_DESC1 sd = {.Width = w, .Height = h, .Format = SR_FMT_DXGI, .SampleDesc = {1, 0},
                                    .BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT, .BufferCount = 2, .Scaling = DXGI_SCALING_STRETCH,
                                    .SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD, .AlphaMode = DXGI_ALPHA_MODE_IGNORE};
        HRESULT hr = IDXGIFactory2_CreateSwapChainForHwnd(f2, (IUnknown *)L.dev, child, &sd, NULL, NULL, &L.sc);
        IDXGIFactory2_MakeWindowAssociation(f2, child, DXGI_MWA_NO_ALT_ENTER | DXGI_MWA_NO_WINDOW_CHANGES);
        IDXGIFactory2_Release(f2);
        IDXGIAdapter_Release(ad);
        IDXGIDevice_Release(dd);
        if (FAILED(hr)) { fail("the weaver's swapchain could not be made"); return false; }
    }
    ID3D11Texture2D *bb = NULL;
    if (FAILED(IDXGISwapChain1_GetBuffer(L.sc, 0, &IID_ID3D11Texture2D, (void **)&bb))) { fail("the weaver's back buffer is missing"); return false; }
    HRESULT hr = ID3D11Device_CreateRenderTargetView(L.dev, (ID3D11Resource *)bb, NULL, &L.rtv);
    ID3D11Texture2D_Release(bb);
    if (FAILED(hr)) { fail("the weaver's render target view failed"); return false; }
    return true;
}

// Everything in place for the window's size (made at the first frame of the mode, remade at a size change)
static bool ensure(uint32_t w, uint32_t h) {
    if (L.failed) return false;
    if (!L.tried) {
        L.tried = true;
        if (!g_vk_ext_mem_win32) { fail("this Vulkan driver lacks VK_KHR_external_memory_win32"); return false; }
        L.parent = (HWND)vk_window_hwnd();
        if (!L.parent) { fail("no window handle"); return false; }
        if (!load_runtime() || !d3d_create()) return false;
        if (!sr_make_context()) { fail(sr_step == 1 ? "the SR service isn't running (is the SpatialLabs / Odyssey 3D software on?)" : "the SR lens hint failed"); return false; }
        if (!L.ctx) { fail("the SR service isn't running (is the SpatialLabs / Odyssey 3D software on?)"); return false; }
        SDL_RunOnMainThread(child_create_cb, NULL, false);
    }
    HWND child = atomic_load(&L.child);
    if (!child) return false;  // (the main thread hasn't made it yet: this frame goes flat)
    if (L.ok && L.w == w && L.h == h) return true;
    // (a new size: the pictures, the swapchain; the weaver once)
    bool first = !L.weaver;
    vkDeviceWaitIdle(g_vk.dev);
    for (int i = 0; i < 2; i++) pic_destroy(&L.pic[i]);
    L.w = w, L.h = h, L.tw = 2 * w, L.th = h;
    for (int i = 0; i < 2; i++) if (!pic_make(&L.pic[i], L.tw, L.th)) return false;
    if (!swapchain_make(child, w, h)) return false;
    if (first) {
        if (!sr_make_weaver(child)) { fail("the SR weaver could not be made (no SR display?)"); return false; }
        if (!sr_init_context()) { fail("the SR context failed to initialise (no SR display?)"); return false; }
        LOG("[leiasr] weaver ready: %ux%u, the two eyes %ux%u\n", w, h, L.tw, L.th);
    }
    L.cur = 0;
    L.ok = true;
    return true;
}

// (exec.c vk_present_draw_eyes, inside the window's rendering) both eyes into the shared picture: left in the left half.
// false: the window itself takes the flat picture (the woven one goes over it)
bool vk_leiasr_compose(VkCommandBuffer cb, VkImageView left, const float lpv[8], VkImageView right, const float rpv[8],
                       float vx, float vy, float vw, float vh) {
    uint32_t w = g_vk.sc_extent.width, h = g_vk.sc_extent.height;
    if (!w || !h) return false;
    if (!L.ok || L.w != w || L.h != h) {  // (what it makes is cleared and laid out outside the window's rendering)
        vk_frame_suspend();
        bool ok = ensure(w, h);
        vk_frame_resume();
        if (!ok) return false;
    }
    SharedPic *p = &L.pic[L.cur];
    if (p->done) {  // (the weave that read this picture must be over before it is written again)
        uint64_t t0 = plat_now_ns();
        while (ID3D11DeviceContext_GetData(L.dc, (ID3D11Asynchronous *)p->done, NULL, 0, 0) == S_FALSE) {
            if (plat_now_ns() - t0 > 200000000ull) break;
            Sleep(0);
        }
        ID3D11Query_Release(p->done);
        p->done = NULL;
    }
    vk_frame_suspend();
    vk_full_barrier(cb);
    static const float black[4] = {0, 0, 0, 1};
    vk_begin_color_pass(cb, SR_FMT_VK, p->view, VK_IMAGE_LAYOUT_GENERAL, (VkExtent2D){L.tw, L.th}, VK_ATTACHMENT_LOAD_OP_CLEAR, black);
    VkRect2D both = {{0, 0}, {L.tw, L.th}}, window = {{0, 0}, {w, h}};
    vkCmdSetScissor(cb, 0, 1, &both);  // (the frame's scissor is the window's: it would cut the right eye off)
    int out = g_present_out;
    g_present_out = 0;  // (SDR bytes: what the weaver expects)
    vk_present_view_fmt(cb, SR_FMT_VK, left, vx, vy, vw, vh, lpv);
    vk_present_view_fmt(cb, SR_FMT_VK, right, (float)w + vx, vy, vw, vh, rpv);
    g_present_out = out;
    vkCmdSetScissor(cb, 0, 1, &window);
    vk_end_color_pass(cb);
    vk_full_barrier(cb);
    vk_frame_resume();
    p->seq = vk_pending_seq();
    p->composed = true;
    L.cur ^= 1;
    return false;
}

// (device.c, after the window's present) the picture composed last frame woven and shown; the child window hidden
// while the menu is open or the mode is off
void vk_leiasr_after_present(void) {
    bool on = vk_stereo_mode() == STEREO_LEIASR && L.ok && !L.failed;
    bool lens = on && !menu_is_open();  // (the lens off with the mode, and for the menu: a flat picture, in 2D)
    if (L.ok && lens == L.lens_said) { sr_lens(lens); L.lens_said = !lens; }
    if (!on) {
        if (L.ok) child_show(false);
        return;
    }
    if (menu_is_open()) { child_show(false); return; }
    SharedPic *p = &L.pic[L.cur];  // (the one composed last frame: the next compose goes into the other)
    if (!p->composed) return;
    if (vk_completed_seq() < p->seq) { L.n_waits++; vk_wait_seq(p->seq); }
    ID3D11DeviceContext_OMSetRenderTargets(L.dc, 1, &L.rtv, NULL);
    D3D11_VIEWPORT vp = {0, 0, (float)L.w, (float)L.h, 0, 1};
    ID3D11DeviceContext_RSSetViewports(L.dc, 1, &vp);
    bool can = false;
    bool held = p->km && IDXGIKeyedMutex_AcquireSync(p->km, 0, 100) == S_OK;
    bool wove = sr_weave(p->srv, L.w, L.h, &can);
    if (held) { ID3D11DeviceContext_Flush(L.dc); IDXGIKeyedMutex_ReleaseSync(p->km, 0); }
    if (!wove) { fail("the SR weaver failed while weaving"); child_show(false); return; }
    if (!can) {  // (no viewer in front of the display, or no SR display: the flat window shows)
        L.n_cannot++;
        child_show(false);
    } else {
        L.n_weaves++;
        static int dump_at = -1, dump_n;
        if (dump_at < 0) { const char *e = getenv("ODYSSEY_LEIASR_DUMP"); dump_at = e ? atoi(e) : 0; }
        if (dump_at > 0 && ++dump_n >= dump_at && dump_n < dump_at + 3) {  // (three in a row: a game frame and an in-between one)
            ID3D11Texture2D *bb = NULL;
            char name[64];
            bool mine = p->km && IDXGIKeyedMutex_AcquireSync(p->km, 0, 100) == S_OK;
            snprintf(name, sizeof name, "leiasr-eyes-%d.bmp", dump_n - dump_at);
            dump_tex(p->tex, name, 1);
            if (mine) IDXGIKeyedMutex_ReleaseSync(p->km, 0);
            snprintf(name, sizeof name, "leiasr-woven-%d.bmp", dump_n - dump_at);
            if (SUCCEEDED(IDXGISwapChain1_GetBuffer(L.sc, 0, &IID_ID3D11Texture2D, (void **)&bb))) { dump_tex(bb, name, 1); ID3D11Texture2D_Release(bb); }
        }
        child_show(true);
        IDXGISwapChain1_Present(L.sc, 0, 0);
        D3D11_QUERY_DESC qd = {.Query = D3D11_QUERY_EVENT};
        if (SUCCEEDED(ID3D11Device_CreateQuery(L.dev, &qd, &p->done))) ID3D11DeviceContext_End(L.dc, (ID3D11Asynchronous *)p->done);
    }
    ID3D11DeviceContext_OMSetRenderTargets(L.dc, 0, NULL, NULL);
    p->composed = false;
    uint64_t now = plat_now_ns();
    if (lg() && now - L.log_ns > 2000000000ull) {
        L.log_ns = now;
        LOG("[leiasr] 2 s: %llu woven, %llu not weavable, %llu waits for the GPU; %llu eye samples, last left %d %d %d right %d %d %d mm\n",
            (unsigned long long)L.n_weaves, (unsigned long long)L.n_cannot, (unsigned long long)L.n_waits,
            (unsigned long long)atomic_exchange(&g_eye_samples, 0), atomic_load(&g_eye_mm[0]), atomic_load(&g_eye_mm[1]), atomic_load(&g_eye_mm[2]),
            atomic_load(&g_eye_mm[3]), atomic_load(&g_eye_mm[4]), atomic_load(&g_eye_mm[5]));
        L.n_weaves = L.n_cannot = L.n_waits = 0;
    }
}
#endif
