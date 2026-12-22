// A code mod's OS edges, without a game run (docs/smoo-plus.md): the shared pages and their RW aliases
// (runtime/platform/linux.c: a write through the alias is the code at the original, and back), the module list's nodes
// (runtime/rtld.c: LibHakkun's nn::ro::detail::RoModule at its own offsets, filled from a real NSO's dynamic section - its
// GNU hash fields for a module with DT_GNU_HASH, its ELF ones for one without - on the list rtld keeps, with no alias:
// LibHakkun maps those itself), GetInfo 65001 and svc 0x74/0x75 (runtime/kernel.c, with real modules in memory), the
// trampoline resolver (runtime/dispatch.c: the backups LibHakkun writes in its own text, and the words that aren't one),
// and the override table (a reboot's re-registration replaces its entry, it doesn't append one).
//
// Every check is an assertion. The NSOs are read-only: the release's subsdk4 (CODEMOD_RELEASE=<the SMOO-Plus/ folder of the
// Emulator zip>, .refs/smoo/x/SMOO-Plus), and exefs/{main,sdk} of a game 1.0.0 (CODEGAME=<its extracted/ folder>, or the
// folder; this checkout's extracted/); without one the checks that need it say so and skip (nothing fails for it). The node's offsets are LibHakkun's
// own header's, compiled for aarch64 before the test (.refs/w5/ro_proof.c: static_asserts of every field's offsetof).
//
// The runtime files run as they are; what the app is around them is here (a console, the guest window as memory: guest
// addresses are host addresses, runtime/cpu.h - the modules at rt.h's bases, as the loader places them).
#define _GNU_SOURCE
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/mman.h>

#ifndef MAP_FIXED_NOREPLACE
#define MAP_FIXED_NOREPLACE 0x100000
#endif

#include "codemod.h"    // the code mod's state (runtime/codemod.h)
#include "cpu.h"        // Cpu (runtime/cpu.h)
#include "hle.h"        // ResetFn (the reboot's hooks)
#include "kernel.h"     // kernel_query_type, kernel.c
#include "platform.h"   // plat_share, plat_alias, plat_unalias, plat_reset_guest
#include "rt.h"         // the address space, rtld.c's and loader.c's

static int g_fail, g_checks;
static void check(int ok, const char *fmt, ...) {
    char line[600];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    g_checks++;
    if (!ok) g_fail++;
    fprintf(stderr, "%s%s\n", ok ? "  ok   " : "  FAIL ", line);
}
static void section(const char *s) {
    fprintf(stderr, "\n== %s\n", s);
    fflush(stderr);
}
static void note(const char *fmt, ...) {  // (the checks' own line, not a result)
    va_list ap;
    va_start(ap, fmt);
    fprintf(stderr, "  ");
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    fflush(stderr);
    va_end(ap);
}

// ---- the runtime's neighbours
const char *rt_data_root(void) { return "."; }
Module g_modules[5];
int g_nmodules;
Module *loader_module(const char *name) {
    for (int i = 0; i < g_nmodules; i++)
        if (!strcmp(g_modules[i].name, name)) return &g_modules[i];
    return NULL;
}
Module *loader_rtld_module(void) { return loader_module("rtld"); }  // (the test lists its rtld image among g_modules)
static const CodeModState *g_state;
const CodeModState *codemod_state(void) { return g_state; }

// (the app's around the kernel, rtld.c and dispatch.c: nothing here runs a guest thread or a host call)
const char *gamelib_cpu_name(void) { return "test"; }
volatile int g_fnprof;
uint64_t renderer_present_count(void) { return 0; }
void sampler_main_thread(void) {}
int ipc_handle_request(Cpu *c, uint32_t handle) { (void)c; (void)handle; return 0; }
uint32_t ipc_connect_named_port(const char *name) { (void)name; return 0; }
void backend_prepare_guest_heap(uint64_t size) { (void)size; }
uint32_t vi_vsync_handle(void) { return 0; }
void vk_exit_now(void) {}
uint64_t loader_nso_size(const char *path) {  // (runtime/loader.c's: the image's end, its bss in it, to 16 KB)
    uint8_t h[0x40];
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    size_t n = fread(h, 1, sizeof h, f);
    fclose(f);
    if (n < sizeof h || memcmp(h, "NSO0", 4)) return 0;
    uint32_t mem = 0, len = 0, bss = 0;
    memcpy(&mem, h + 0x34, 4), memcpy(&len, h + 0x38, 4), memcpy(&bss, h + 0x3C, 4);
    return ((uint64_t)mem + len + bss + 0x3FFF) & ~0x3FFFull;
}
// (runtime/loader.c's, for the one use a code mod's rtld image makes of it: its pages, for kernel_init's regions)
typedef struct { bool loaded; uint64_t base, size, text_off, text_size, ro_off, ro_size, data_off, data_size; } TestRtldImage;
bool loader_rtld_image(uint64_t *base, uint64_t *size, uint64_t *text_off, uint64_t *text_size, uint64_t *ro_off,
                       uint64_t *ro_size, uint64_t *data_off, uint64_t *data_size);
static TestRtldImage g_rtld_img;
bool loader_rtld_image(uint64_t *base, uint64_t *size, uint64_t *text_off, uint64_t *text_size, uint64_t *ro_off,
                       uint64_t *ro_size, uint64_t *data_off, uint64_t *data_size) {
    if (!g_rtld_img.loaded) return false;
    *base = g_rtld_img.base, *size = g_rtld_img.size, *text_off = g_rtld_img.text_off, *text_size = g_rtld_img.text_size;
    *ro_off = g_rtld_img.ro_off, *ro_size = g_rtld_img.ro_size, *data_off = g_rtld_img.data_off, *data_size = g_rtld_img.data_size;
    return true;
}
bool subsdk4_fits(uint64_t base, uint64_t size, char *why, size_t why_size) {
    (void)base, (void)size, (void)why, (void)why_size;
    return true;
}
// (loader_set_host_data / loader_host_data / loader_host_data_reset are the runtime's own: runtime/loader_hostdata.c is
// compiled in, so the reboot's second boot is its table's, not a stand-in's)
void diagnostics_fatal_text(char *out, size_t size) { if (size) out[0] = 0; }
void diagnostics_reason(char *head, size_t hn, char *advice, size_t an, char *detail, size_t dn) {
    if (hn) head[0] = 0;
    if (an) advice[0] = 0;
    if (dn) detail[0] = 0;
}
bool diagnostics_capture_crash(char *out, size_t size) { (void)out, (void)size; return false; }
bool mods_applied(void) { return false; }
int renderer_guard_fault(uint64_t addr, bool can_step, bool is_write) { (void)addr; (void)can_step; (void)is_write; return 0; }
bool renderer_guard_stepping(void) { return false; }
void renderer_guard_step_end(void) {}
const char *loader_symbol_at(uint64_t addr, uint64_t *offset) { (void)addr; if (offset) *offset = 0; return NULL; }
const char *__start_hle_impls[1], *__stop_hle_impls[1];  // (none registered: no host function this test reaches)
// (runtime/loader.c's symbol index: the test's own module has the mod's g_pAutoLoadList, in its image - where the loader would
// put LibHakkun's definition of it, as rtld.c finds it)
static uint64_t g_autoload_slot;  // (none: 0, until the test's subsdk4 image is loaded and says where its is)
uint64_t loader_find_symbol(const char *name) {
    return !strcmp(name, "_ZN2nn2ro6detail15g_pAutoLoadListE") ? g_autoload_slot : 0;
}
// (rtld's own .dynamic, as loader.c's module has it: the rtld image's MOD0 + its dynamic's offset, at its base: RTLD_BASE)
static uint64_t g_rtld_dynamic;
uint64_t rtld_dynamic(void) { return g_rtld_dynamic; }
const GameLibTables *gamelib_tables(void) {  // (dispatch_init: a library with no module here)
    static GameLibTables none;
    return &none;
}
void diagnostics_fault(const char *what, uint64_t fa, uint64_t pc, uint64_t lr) {
    (void)what, (void)fa, (void)pc, (void)lr;
}
void diagnostics_fault_where(const char *sym, uint64_t offset) { (void)sym; (void)offset; }
bool rt_launcher_data_root(char *dir, size_t size) { (void)dir; (void)size; return false; }

static char g_root[1024];      // CODEGAME
static char g_mod_path[1024];  // CODEMOD_RELEASE's subsdk4

static bool have(const char *path) {
    FILE *f = fopen(path, "rb");
    if (f) fclose(f);
    return f != NULL;
}

static uint8_t *read_all(const char *path, size_t *len) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) || (*len = (size_t)ftell(f)) == 0 || fseek(f, 0, SEEK_SET)) { fclose(f); return NULL; }
    uint8_t *p = malloc(*len);
    if (p && fread(p, 1, *len, f) != *len) { free(p); p = NULL; }
    fclose(f);
    return p;
}

// runtime/loader.c's lz4 block (an NSO's segments are compressed)
static size_t lz4_decompress(const uint8_t *src, size_t srclen, uint8_t *dst, size_t dstlen) {
    const uint8_t *s = src, *se = src + srclen;
    uint8_t *d = dst, *de = dst + dstlen;
    while (s < se) {
        uint8_t tok = *s++;
        size_t lit = tok >> 4;
        if (lit == 15) { uint8_t b; do { if (s == se) return 0; b = *s++; lit += b; } while (b == 255); }
        if (lit > (size_t)(de - d) || lit > (size_t)(se - s)) return 0;
        memcpy(d, s, lit);
        d += lit, s += lit;
        if (s >= se) break;
        if (se - s < 2) return 0;
        size_t off = (size_t)s[0] | ((size_t)s[1] << 8);
        s += 2;
        size_t ml = tok & 15;
        if (ml == 15) { uint8_t b; do { if (s == se) return 0; b = *s++; ml += b; } while (b == 255); }
        ml += 4;
        if (!off || off > (size_t)(d - dst) || ml > (size_t)(de - d)) return 0;
        uint8_t *m = d - off;
        while (ml--) *d++ = *m++;
    }
    return (size_t)(d - dst);
}

// A module as runtime/loader.c's load_nso loads it: its image, decompressed from the NSO. Where it is is the test's: a
// module of the guest window at rt.h's base gets it (the window's pages, as the app), and one that isn't (rtld.c's own
// checks) needs no exact address - its dynamic section's offsets are its own (a module at 0 says so here).
static uint8_t *g_images[6];
static int g_nimages;
static bool load_module(const char *name, const char *path, uint64_t base, bool codemod) {
    size_t len;
    uint8_t *raw = read_all(path, &len);
    if (!raw || len < 0x100 || memcmp(raw, "NSO0", 4)) { free(raw); return false; }
    uint32_t flags, bss, seg[3][3];
    memcpy(&flags, raw + 0xC, 4);
    for (int i = 0; i < 3; i++) memcpy(seg[i], raw + 0x10 + i * 0x10, 12);
    memcpy(&bss, raw + 0x3C, 4);
    uint64_t size = (seg[2][1] + seg[2][2] + bss + 0x3FFF) & ~0x3FFFull;
    uint8_t *image;
    bool in_window = base && base + size <= GUEST_HI;
    if (in_window) {
        plat_commit(base, size);
        if (codemod && !rtld_module_pages(base)) note("the code mod's own pages aren't the platform's (plat_share)");
        else if (!codemod && !plat_share(base + seg[0][1], seg[0][2]))
            note("%s: its .text isn't the platform's (plat_share): svc 0x74 can't alias it", name);  // (loader.c shares every module's)
        memset((void *)(uintptr_t)base, 0, size);
        image = (uint8_t *)(uintptr_t)base;
    } else {
        base = 0;  // (not in the window: an image of its own)
        image = calloc(1, (size_t)size);
        if (!image) { free(raw); return false; }
    }
    for (int i = 0; i < 3; i++) {
        uint32_t csize;
        memcpy(&csize, raw + 0x60 + i * 4, 4);
        uint8_t *dst = image + seg[i][1];
        bool ok = (flags & (1u << i)) ? lz4_decompress(raw + seg[i][0], csize, dst, seg[i][2]) == seg[i][2]
                                      : (memcpy(dst, raw + seg[i][0], seg[i][2]), true);
        if (!ok) {
            if (!in_window) free(image);
            free(raw);
            return false;
        }
    }
    memcpy(image + 0x40, raw + 0x40, 32);  // (the build id's there already)
    free(raw);
    Module m;
    memset(&m, 0, sizeof m);
    m.name = name;
    memcpy(m.build_id, image + 0x40, 8);
    m.base = base ? base : (uint64_t)(uintptr_t)image;  // (0, not in the window: an image of its own)
    m.size = ((uint64_t)seg[2][1] + seg[2][2] + bss + 0x3FFF) & ~0x3FFFull;  // (as load_nso: the image's end, to 16 KB)
    m.text_off = seg[0][1], m.text_size = seg[0][2];
    m.ro_off = seg[1][1], m.ro_size = seg[1][2];
    m.data_off = seg[2][1], m.data_size = seg[2][2] + bss;
    m.file = path;
    m.codemod = codemod;
    uint32_t mod0;
    memcpy(&mod0, image + 4, 4);
    int32_t dyn;
    memcpy(&dyn, image + mod0 + 4, 4);
    m.dynamic = m.base + mod0 + (uint64_t)(int64_t)dyn;  // (the image's, in the window or not: a module of the test's)
    if (g_nmodules == 5) { if (!in_window) free(image); return false; }
    g_modules[g_nmodules++] = m;
    if (g_nimages < 6) g_images[g_nimages++] = image;
    return true;
}

// rtld.c's node address (its own type is private; the node is 0x108 bytes, and the fields at their offsets)
static uint64_t rd64(const void *p) { uint64_t v; memcpy(&v, p, 8); return v; }
static uint32_t rd32(const void *p) { uint32_t v; memcpy(&v, p, 4); return v; }
// (a read of memory another way wrote: not the object's contents this compiler last knew, which is how the fields of a
// node are read below - the function that writes them takes the node as a pointer. A volatile load, not memcpy: the
// compiler makes memcpy of 8 bytes an llvm.memcpy marked readnone, and then drops the stores that would have to be
// seen before it)
static uint64_t ld64(uint64_t at) { return *(const volatile uint64_t *)(uintptr_t)at; }
// ---- the platform (Linux: runtime/platform/linux.c; elsewhere the app's stand-ins)
#ifdef __linux__
extern bool plat_share(uint64_t addr, uint64_t size);
extern bool plat_alias(uint64_t dst, uint64_t src, uint64_t size);
extern bool plat_unalias(uint64_t dst, uint64_t size);
#else
bool plat_share(uint64_t addr, uint64_t size) { (void)addr; (void)size; return false; }
bool plat_alias(uint64_t dst, uint64_t src, uint64_t size) { (void)dst; (void)src; (void)size; return false; }
bool plat_unalias(uint64_t dst, uint64_t size) { (void)dst; (void)size; return false; }
#endif

// A window of the test's own for the alias alone: platform/linux.c's checks are the app's guest window's (12.5 GB at
// GUEST_LO), and this one is the same addresses (guest addresses are host addresses) - the aliases' there, away from the
// kernel's regions and the modules' images (main, subsdk0, subsdk4 and sdk: rt.h's bases, 0x7000000000 on).
#define AWIN 0x7006000000ull
#define ASLR (AWIN + 0x200000ull)

// plat_share first (shared, zeroed pages where the window had private ones) ...
static void the_alias(void) {
    enum { SZ = 0x4000 };  // (a module's text of 16 KB)
#ifdef __linux__
    note("the guest window at %#llx: reserved at the start (the modules are in it)", (unsigned long long)AWIN);
    bool ok = plat_share(AWIN, SZ);
    check(ok, "plat_share: %#llx+%#x shared, zeroed", (unsigned long long)AWIN, SZ);
    if (!ok) return;
    volatile uint32_t *orig = (volatile uint32_t *)(uintptr_t)AWIN;
    check(orig[0] == 0 && orig[SZ / 4 - 1] == 0, "the shared pages come back zeroed");
#else
    note("SKIP the shared pages and aliases are platform/linux.c's");
#endif
}

// ... then a second mapping of those pages: a write through it is the original's, and back (the check that is the
// reason for all of this: the lifted code reads the words at the original address, the mod writes them through the alias).
static void the_priors(void) {
    enum { SZ = 0x4000 };
    volatile uint32_t *orig = (volatile uint32_t *)(uintptr_t)AWIN;
#ifdef __linux__
    if (!plat_share(AWIN, SZ)) return;  // (the_alias's: the window is there)
    orig[0] = 0x14000000u;  // (a B: the mod's hook)
    orig[1] = 0xd503201f;
    bool ok_alias = plat_alias(ASLR, AWIN, SZ);
    check(ok_alias, "plat_alias: %#llx is a second mapping of %#llx+%#x", (unsigned long long)ASLR, (unsigned long long)AWIN, SZ);
    if (!ok_alias) return;
    volatile uint32_t *alias = (volatile uint32_t *)(uintptr_t)ASLR;
    check(alias[0] == 0x14000000u && alias[1] == 0xd503201f, "read through the alias: the original's words (%#x, %#x)", alias[0],
          alias[1]);
    alias[2] = 0xaa0003e0u;
    check(orig[2] == 0xaa0003e0u, "a write through the alias, read at the original: %#x", orig[2]);
    orig[3] = 0xd65f03c0u;
    check(alias[3] == 0xd65f03c0u, "a write at the original, read through the alias: %#x", alias[3]);
    alias[SZ / 4 - 1] = 0x12345678u;
    check(orig[SZ / 4 - 1] == 0x12345678u, "the range's last word: the alias's %#x is the original's %#x", alias[SZ / 4 - 1],
          orig[SZ / 4 - 1]);
    check(!plat_alias(AWIN + 8, AWIN, SZ), "an alias over its source: refused");
    check(plat_unalias(ASLR, SZ), "plat_unalias: %#llx back to the window's own pages", (unsigned long long)ASLR);
    check(orig[3] == 0xd65f03c0u, "the original keeps its pages once the alias is gone (%#x)", orig[3]);
    bool second = plat_share(AWIN + SZ, SZ) && plat_alias(ASLR + SZ, AWIN + SZ, SZ) &&
                  *(volatile uint32_t *)(uintptr_t)(ASLR + SZ) == 0 && plat_unalias(ASLR + SZ, SZ);
    check(second, "a second alias, of other shared pages (a module's text, then its rodata), unmapped again");
#else
    note("SKIP the shared pages and aliases are platform/linux.c's");
#endif
}

// ---- the nodes (runtime/rtld.c)
// A module's dynamic section as this test reads it (rtld.c's parse_dynamic and kernel.c's are apart from it)
typedef struct {
    uint64_t hash, gnu, symtab, strtab, strsz, hash_nchain, pltgot, jmprel, rela, relasz, relacount;
} Dyn;
static void read_dynamic(const Module *m, Dyn *f) {
    memset(f, 0, sizeof *f);
    for (uint64_t d = m->dynamic; ld64(d) != 0; d += 16) {
        uint64_t tag = ld64(d), v = ld64(d + 8);
        switch (tag) {
        case 4: f->hash = m->base + v; break;    // DT_HASH
        case 6: f->symtab = m->base + v; break;  // DT_SYMTAB
        case 5: f->strtab = m->base + v; break;  // DT_STRTAB
        case 10: f->strsz = v; break;            // DT_STRSZ
        case 3: f->pltgot = m->base + v; break;  // DT_PLTGOT
        case 23: f->jmprel = m->base + v; break; // DT_JMPREL
        case 7: f->rela = m->base + v; break;    // DT_RELA
        case 8: f->relasz = v; break;            // DT_RELASZ
        case 0x6ffffff9: f->relacount = v; break;  // DT_RELACOUNT
        case 0x6ffffef5: f->gnu = m->base + v; break;  // DT_GNU_HASH
        }
    }
    if (f->hash) f->hash_nchain = rd32((const void *)(uintptr_t)(f->hash + 4));  // (hashTable[1]: the dynsym's count)
}

static void the_nodes(void) {
    section("a real NSO's node, as rtld's RoModule::Initialize makes it (runtime/rtld.c)");
    char path[1200];
    snprintf(path, sizeof path, "%s/sdk", g_root);
    Module *sdk = loader_module("sdk");
    if (!sdk) {
        note("SKIP no %s (CODEGAME=<the extracted/ folder of a game 1.0.0>)", path);
        return;
    }
    // The node's own memory, as a module's bss is. It is given to the runtime as an address, and every field is then read
    // through that address (ld64): the memory another function wrote, not the object's contents this compiler last knew.
    static uint8_t node_mem[0x108 + 8] __attribute__((aligned(8)));
    uint64_t node = rtld_test_unseen((uint64_t)(uintptr_t)node_mem);  // (the compiler can't know the value)
    rtld_node_init_at(node, sdk->base, sdk->dynamic);
    check(ld64(node + 0x00) == node && ld64(node + 0x08) == node, "Initialize: next and prev are the node itself (0x00, 0x08)");
    check(ld64(node + 0x20) == sdk->base, "m_Base %#llx (0x20)", (unsigned long long)ld64(node + 0x20));
    check(ld64(node + 0x28) == sdk->dynamic, "m_pDynamicSection %#llx (0x28)", (unsigned long long)ld64(node + 0x28));
    // What the dynamic section says, as this test reads it (rtld.c's parse and kernel.c's are apart from it)
    Dyn f;
    read_dynamic(sdk, &f);
    // Initialize: m_IsGnuHash = a DT_GNU_HASH exists (64-bit), and then the GNU fields - not the ELF ones - are used
    uint32_t gnu_nbucket = rd32((const void *)(uintptr_t)f.gnu), gnu_maskwords = rd32((const void *)(uintptr_t)(f.gnu + 8));
    uint32_t gnu_shift2 = rd32((const void *)(uintptr_t)(f.gnu + 12));
    check(f.gnu && (ld64(node + 0xC3) & 0x10), "sdk has a DT_GNU_HASH (and a DT_HASH): the node is a GNU hash one (flags 0xC3's "
          "bit 4 set: m_IsGnuHash, as Initialize)");
    check(ld64(node + 0x50) == f.gnu + 16, "m_pGnuBloomFilter = &gnuHashTable[4] (0x50)");
    check(ld64(node + 0x58) == gnu_maskwords, "m_GnuHashMaskwords = gnuHashTable[2] %u (0x58)", gnu_maskwords);
    check(ld64(node + 0xA0) == gnu_shift2, "m_GnuHashShift2 = gnuHashTable[3] %u (0xA0)", gnu_shift2);
    check(ld64(node + 0xA8) == f.gnu, "m_pGnuHash = DT_GNU_HASH (0xA8): %#llx", (unsigned long long)ld64(node + 0xA8));
    check(f.hash && gnu_nbucket && ld64(node + 0xA8) != f.hash, "  ... not DT_HASH's table %#llx (the union's ELF side)",
          (unsigned long long)f.hash);
    check(ld64(node + 0x60) == f.strtab && ld64(node + 0x68) == f.symtab && ld64(node + 0x70) == f.strsz,
          "m_pStrTab, m_pDynSym, m_StrSz (0x60, 0x68, 0x70)");
    check(ld64(node + 0x78) == f.pltgot, "m_pGot = DT_PLTGOT (0x78)");
    check(ld64(node + 0x10) == f.jmprel, "m_pPlt = DT_JMPREL (0x10)");
    check(ld64(node + 0x18) == f.rela, "m_pDyn = DT_RELA (0x18): %#llx", (unsigned long long)ld64(node + 0x18));
    check(ld64(node + 0x80) == f.relasz, "m_DynRelaSz = DT_RELASZ (0x80): %llu", (unsigned long long)ld64(node + 0x80));
    // LibHakkun's RoModule::Initialize takes m_RelaCount from DT_RELACOUNT alone (hk/ro/ElfUtil.h parseDynamic: no
    // count from DT_RELASZ / sizeof(Elf_Rela))
    check(ld64(node + 0x98) == f.relacount, "m_RelaCount = DT_RELACOUNT (0x98): %llu (not DT_RELASZ / 24)",
          (unsigned long long)ld64(node + 0x98));
    check(ld64(node + 0xB0) == 0, "got_stub_ptr (0xB0): zero");
    // (m_Padding is 0x30 long: 0xC4 + 0x30 = 0xF4 of the 0x108-byte node; the last 0x14 are the stride's tail)
    uint64_t pad_or = 0, tail_or = 0;
    for (int i = 0xC4; i < 0xF4; i++) pad_or |= *(const volatile uint8_t *)(uintptr_t)(node + (uint64_t)i);
    for (int i = 0xF4; i < 0x108; i++) tail_or |= *(const volatile uint8_t *)(uintptr_t)(node + (uint64_t)i);
    check(!pad_or, "m_Padding (0xC4..0xF3): zero");
    check(!tail_or, "0xF4..0x107 (the stride's tail past the class): zero");
    check((ld64(node + 0xC3) & 0x0A) == 0x02, "_C3's flags: only _m_IsPltRela set (%#x: Initialize sets m_IsPltRela from DT_PLTREL, "
          "and m_BindNow only for DT_BIND_NOW, m_IsGnuHash), no _C0 byte can reach it", (unsigned)ld64(node + 0xC3));
    // GetSymbolByName (rtld_ro_module_symbol) is the ELF hash's lookup: a GNU hash node has none (GetSymbolByNameGnu is the
    // one LibHakkun asks there, and rtld.c doesn't implement it - nothing in the mod asks it of the sdk)
    uint64_t found = 0;
    check(rtld_node_symbol_at(node, "nvnBootstrapLoader", &found) == NULL && found == 0,
          "GetSymbolByName on the GNU hash node: NULL (rtld_ro_module_symbol is the ELF hash's)");
    const uint8_t *id = rtld_find_build_id(sdk->base + sdk->ro_off, sdk->base + sdk->ro_off + sdk->ro_size);
    check(id != NULL, "findBuildId: \"GNU\\0\" in sdk's last two pages of .rodata");
    if (id) {
        char a[20] = "", b[20] = "";
        for (int i = 0; i < 8; i++) snprintf(a + 2 * i, 3, "%02x", id[i]), snprintf(b + 2 * i, 3, "%02x", sdk->build_id[i]);
        check(!memcmp(id, sdk->build_id, 8), "  ... the NSO's own build id (%s, its header's %s)", a, b);
    }
}

// A module with DT_HASH and no DT_GNU_HASH: the node's ELF hash side, and the lookup through it. (All of the game's and
// the mod's modules have a DT_GNU_HASH; their DT_HASH is still read here for the lookup's own words - one made by hand, as
// a node of the module's dynamic section without its DT_GNU_HASH tag.)
static void the_elf_node(void) {
    section("a node with only DT_HASH (runtime/rtld.c's GetSymbolByName, rtld_ro_module_symbol)");
    Module *sdk = loader_module("sdk");
    if (!sdk) {
        note("SKIP no sdk (CODEGAME=<the extracted/ folder of a game 1.0.0>)");
        return;
    }
    Dyn f;
    read_dynamic(sdk, &f);
    if (!f.hash || !f.symtab || !f.strtab || !f.hash_nchain) {
        note("SKIP sdk has no DT_HASH (a DT_GNU_HASH only)");
        return;
    }
    // The module's dynamic section, its DT_GNU_HASH tag left out: the same image, the node an ELF hash one
    static uint8_t dyn[0x400] __attribute__((aligned(8)));
    size_t n = 0;
    for (uint64_t d = sdk->dynamic; ld64(d) != 0; d += 16) {
        if (ld64(d) == 0x6ffffef5 || n + 16 >= sizeof dyn) continue;  // (DT_GNU_HASH)
        *(uint64_t *)(uintptr_t)(dyn + n) = ld64(d), *(uint64_t *)(uintptr_t)(dyn + n + 8) = ld64(d + 8);
        n += 16;
    }
    *(uint64_t *)(uintptr_t)(dyn + n) = 0, *(uint64_t *)(uintptr_t)(dyn + n + 8) = 0;
    static uint8_t node_mem[0x108 + 8] __attribute__((aligned(8)));
    uint64_t node = rtld_test_unseen((uint64_t)(uintptr_t)node_mem);
    uint64_t dynamic = rtld_test_unseen((uint64_t)(uintptr_t)dyn);
    rtld_node_init_at(node, sdk->base, dynamic);
    uint32_t nbucket = rd32((const void *)(uintptr_t)f.hash), nchain = f.hash_nchain;
    check(!(ld64(node + 0xC3) & 0x10), "no DT_GNU_HASH: m_IsGnuHash clear (0xC3's bit 4)");
    check(ld64(node + 0xA8) == nbucket, "m_HashSize = hashTable[0] %u (0xA8)", (unsigned)ld64(node + 0xA8));
    check(ld64(node + 0xA0) == nchain, "m_Symbols = hashTable[1] %u (0xA0)", (unsigned)ld64(node + 0xA0));
    check(ld64(node + 0x50) == f.hash + 8, "m_pBuckets = &hashTable[2] (0x50)");
    check(ld64(node + 0x58) == f.hash + 8 + 4ull * nbucket, "m_pChains = &hashTable[2 + nbuckets] (0x58)");
    // A symbol it really exports: the first one of the first bucket that isn't zeroed by the fix-up
    uint64_t name_at = 0, value = 0;
    char name[512] = "";
    for (uint32_t b = 0; b < nbucket && !name_at; b++) {
        for (uint32_t i = rd32((const void *)(uintptr_t)(f.hash + 8 + 4ull * b)); i && i < nchain;
             i = rd32((const void *)(uintptr_t)(f.hash + 8 + 4ull * nbucket + 4ull * i))) {
            uint64_t sym = f.symtab + 24ull * i;
            uint32_t st_name = rd32((const void *)(uintptr_t)sym);
            if (!st_name || !ld64(sym + 8)) continue;  // (no name, or 0: a defined symbol's st_value)
            uint64_t s = f.strtab + st_name;
            size_t len = 0;
            while (len < sizeof name - 1 && *(const volatile char *)(uintptr_t)(s + len)) name[len] = *(const char *)(uintptr_t)(s + len), len++;
            name[len] = 0;
            if (!len) continue;
            value = ld64(sym + 8);
            name_at = sym;
        }
    }
    if (!name_at) {
        note("SKIP sdk's DT_HASH has no named symbol with a st_value");
        return;
    }
    uint64_t found = 0;
    const char *sname = rtld_node_symbol_at(node, name, &found);
    check(sname && !strcmp(sname, name) && found == value,
          "GetSymbolByName(\"%s\") -> %#llx, its dynsym's st_value (bucket %u)", name, (unsigned long long)found,
          (unsigned)rtld_elf_bucket_hash(name) % nbucket);
    check(rtld_node_symbol_at(node, "not a symbol the sdk has", NULL) == NULL, "  ... a name it doesn't have: NULL");
}

// The list as LibHakkun walks it (RoModuleList): begin() is back, ++ follows prev, end() is the list object.
static void the_list(void) {
    section("the module list (RoModuleList's pushBack, the list object as the sentinel)");
    static uint8_t list[16 + 4 * 0x108];
    memset(list, 0, sizeof list);
    *(uint64_t *)list = (uint64_t)(uintptr_t)list;
    *((uint64_t *)list + 1) = (uint64_t)(uintptr_t)list;
    uint8_t *nodes = list + 16;
    for (int i = 0; i < 4; i++) {
        rtld_ro_module_init(nodes + i * 0x108, 0, 0);  // (next and prev itself, as rtld's Initialize has them)
        rtld_list_push_back(list, nodes + i * 0x108);
    }
    check(*(uint64_t *)list == (uint64_t)(uintptr_t)nodes, "front is the first pushed");
    check(*((uint64_t *)list + 1) == (uint64_t)(uintptr_t)(nodes + 3 * 0x108), "back is the last pushed");
    check(ld64((uint64_t)(uintptr_t)nodes + 0x08) == (uint64_t)(uintptr_t)list && ld64((uint64_t)(uintptr_t)nodes + 0x108 + 0x08) == (uint64_t)(uintptr_t)nodes,
          "front.prev is the list, the second's prev the first (0x08)");
    check(ld64((uint64_t)(uintptr_t)nodes + 3 * 0x108) == (uint64_t)(uintptr_t)list && ld64((uint64_t)(uintptr_t)nodes + 2 * 0x108) == (uint64_t)(uintptr_t)(nodes + 3 * 0x108),
          "back.next is the list (end()), the third's next the last (0x00)");
    int seen = 0;
    for (uint64_t m = *((uint64_t *)list + 1); m != (uint64_t)(uintptr_t)list && seen < 8;
         m = rd64((const void *)(uintptr_t)(m + 8)), seen++) {}
    check(seen == 4, "LibHakkun's loop (for (m : *g_pAutoLoadList): from back, ++ follows prev): %d modules", seen);
    rtld_list_push_back(list, nodes);
    check(*((uint64_t *)list + 1) == (uint64_t)(uintptr_t)(nodes + 3 * 0x108), "a node already on the list isn't added twice");
}

// ---- the trampoline resolver (runtime/dispatch.c: rt_tramp_lookup), without a game: the mod's text is the test's own, and
// T - the hooked game function - is in another image, away from the mod's text.
static uint64_t g_site;      // (T, and its original word: what the runtime's two callbacks answer for)
static uint32_t g_orig;
static GuestFn site_body(uint64_t site) {
    if (site != g_site) return NULL;
    return (GuestFn)(uintptr_t)(site | 1);  // (a value of its own per site)
}
static bool site_orig(uint64_t site, uint32_t *word) {
    if (site != g_site) return false;
    *word = g_orig;
    return true;
}

// (The resolver gets the addresses as values it can't know, and reads the memory they are: what a module's text is to it.)
static uint64_t tramp_text, tramp_loaded;  // (TRAMP_LOOKUP's text and loaded, as the resolver's arguments)
static const RtTrampSites tramp_sites = {site_body, site_orig};
#define TRAMP_LOOKUP(text, loaded, size, pc, why)                                                                     \
    (tramp_text = rtld_test_unseen(text), tramp_loaded = rtld_test_unseen(loaded),                                    \
     (uint64_t)(uintptr_t)rt_tramp_lookup((const uint32_t *)(uintptr_t)tramp_text,                                    \
                                          (const uint32_t *)(uintptr_t)tramp_loaded, tramp_text, (size), &tramp_sites, \
                                          (pc), (why)))
#define LIVE_WORD(a) (*(volatile uint32_t *)(uintptr_t)(a))

// (The test's memory, as a module's bss is: the words are written and read here, and nothing in this translation unit is
// told of them - this compiler folds a test's own writes to an object it knows, and passes the folded value on.)
void rt_tramp_words(uint32_t *text, uint32_t *loaded, uint32_t n, uint64_t at, uint64_t t, uint32_t t_word);

static void the_trampolines(void) {
    section("the trampoline resolver (runtime/dispatch.c: a backup in the mod's text whose {w0, B T+4} decode to T)");
    static uint32_t text_mem[0x200 / 4], loaded_mem[0x200 / 4];
    enum { B = 0x100, OWN = 0x80, BAD_W0 = 0x110, NO_B = 0x1E0 };  // (B: the pool's backups; OWN: the mod's own words)
    uint64_t base = (uint64_t)(uintptr_t)text_mem;  // (the text live, and as the image had it: made unseen)
    uint64_t input = (uint64_t)(uintptr_t)loaded_mem;
    // The mod's text is the test's own memory, and the resolver is given it as the mod's text (base). T - the hooked game
    // function - is in another image, the pages after the text: a backup's `B T+4` is an imm26 (+-128 MB), so T is there as
    // a code image's beginning would be, outside the mod's text. g_orig: T's first word, stp x29, x30, [sp, #-16]!
    uint64_t t = ((base + 0x200 + 0xFFFull) & ~(uint64_t)0xFFF) + 0x100;
    g_site = t, g_orig = 0xa9bf7bfdu;
    rt_tramp_words((uint32_t *)(uintptr_t)base, (uint32_t *)(uintptr_t)input, 0x200 / 4, base, t, g_orig);
    bool why = false;
    uint64_t fn = TRAMP_LOOKUP(base, input, 0x200, base + B, &why);
    check(!why && fn == (uint64_t)(uintptr_t)site_body(g_site),
          "a backup at %#llx whose B points to T + 4 (%#llx, outside the mod's text) and whose w0 is T's original word: the "
          "entry site's lifted body (fn %#llx, why %d; w0 %#x, w1 %#x)", (unsigned long long)(base + B), (unsigned long long)g_site,
          (unsigned long long)fn, (int)why, LIVE_WORD(base + B), LIVE_WORD(base + B + 4));
    why = false;
    uint64_t again = TRAMP_LOOKUP(base, input, 0x200, base + B, &why);
    check(again == fn && !why, "  ... resolved once (the cache)");
    why = false;
    fn = TRAMP_LOOKUP(base, input, 0x200, base + BAD_W0, &why);
    check(fn == 0 && why, "a backup whose w0 (%#x) isn't T's original word (%#x): the FATAL's reason",
          LIVE_WORD(base + BAD_W0), (unsigned)g_orig);
    why = false;
    fn = TRAMP_LOOKUP(base, input, 0x200, base + NO_B, &why);
    check(fn == 0 && why, "a word pair that looks like a backup but has no B back to T + 4: the FATAL's reason");
    why = false;
    fn = TRAMP_LOOKUP(base, input, 0x200, base + OWN, &why);
    check(fn == 0 && !why, "a word of the mod's own (%#llx), as the image has it: the generated table's",
          (unsigned long long)(base + OWN));
    why = false;
    fn = TRAMP_LOOKUP(base, input, 0x200, base + 0x200, &why);  // (the first word past the text)
    check(fn == 0 && !why, "a word outside the mod's text: not the resolver's");
}

// ---- overriding a guest function (runtime/dispatch.c: hle_override, dispatch_slow's first match)
// "Restart game" keeps the table (its callers register once per process), and a reboot registers the same hooks again:
// a re-registration replaces the entry, so the table doesn't grow, and the lookup runs the latest function.
static int g_override_called;
static void override_a(Cpu *c) { (void)c; g_override_called = 1; }
static void override_b(Cpu *c) { (void)c; g_override_called = 2; }

static void the_overrides(void) {
    section("hle_override: a re-registration (a reboot) replaces the entry (runtime/dispatch.c)");
    static const uint64_t addr = 0x7000dead00ull, other = 0x7000dead08ull;
    Cpu c;
    memset(&c, 0, sizeof c);
    c.pc = addr;
    g_override_called = 0;
    hle_override(addr, override_a, "override a");
    rt_dispatch(&c);
    check(g_override_called == 1, "the first registration: the lookup runs it");
    // More registrations of that address than the table holds (MAX_OVERRIDE, 1024): appending would FATAL, and the
    // lookup would run the first function. Each one replaces the entry: the latest is what runs.
    for (int i = 0; i < 2000; i++) hle_override(addr, override_b, "re-registered");
    g_override_called = 0;
    rt_dispatch(&c);
    check(g_override_called == 2, "2000 more registrations of %#llx: no FATAL, and the latest function runs",
          (unsigned long long)addr);
    hle_override(addr, override_a, "the latest");
    g_override_called = 0;
    rt_dispatch(&c);
    check(g_override_called == 1, "  ... and one more: that one (%d)", g_override_called);
    c.pc = other;
    hle_override(other, override_b, "another address");
    g_override_called = 0;
    rt_dispatch(&c);
    check(g_override_called == 2, "another address keeps an entry of its own");
    c.pc = addr;
    g_override_called = 0;
    rt_dispatch(&c);
    check(g_override_called == 1, "  ... and the first address's is still the latest registered for it");
}

// ---- GetInfo 65001 and svc 0x74/0x75, the kernel's own code (runtime/kernel.c)
void rt_svc(Cpu *c, uint32_t imm, uint64_t pc);

static uint64_t svc(Cpu *c, uint32_t imm) {
    rt_svc(c, imm, 0x7000);
    return c->x[0];
}

// rtld_build's list, as LibHakkun walks it (RoModuleList: begin is back, ++ follows prev, end is the list object): a node
// of each module at its MOD0 module_object, sorted by base, rtld first, and *g_pAutoLoadList the list.
static void the_node_list(void) {
    enum { MAXMODS = 6 };
    uint64_t rb = 0, rs, rto, rts, rro, rrs, rdo, rds;
    bool rtld = loader_rtld_image(&rb, &rs, &rto, &rts, &rro, &rrs, &rdo, &rds);
    typedef struct { const char *name; uint64_t base, dynamic, node; } Want;
    static Want w[MAXMODS];
    int n = 0;
    if (rtld) w[n].name = "rtld", w[n].base = rb, w[n].dynamic = rtld_dynamic(), w[n].node = rtld_node_address(rb), n++;
    for (int i = 0; i < g_nmodules && n < MAXMODS; i++) {
        if (rtld && g_modules[i].base == rb) continue;  // (the test lists its rtld image among g_modules too: one node)
        w[n].name = g_modules[i].name, w[n].base = g_modules[i].base, w[n].dynamic = g_modules[i].dynamic;
        w[n].node = rtld_node_address(g_modules[i].base);
        n++;
    }
    for (int i = 0; i < n; i++)  // (by base: rtld, main, subsdk0, subsdk4, sdk)
        for (int j = i + 1; j < n; j++)
            if (w[j].base < w[i].base) { Want t = w[i]; w[i] = w[j], w[j] = t; }
    bool five = n == 5, rtld_first = n > 0 && !strcmp(w[0].name, "rtld");
    check(rtld_node_count() == n && five, "%d modules on the list%s: %s", rtld_node_count(), five ? "" : " (expected 5)",
          "rtld, main, subsdk0, subsdk4, sdk");
    uint64_t list = (uint64_t)(uintptr_t)rtld_list();
    int at_nodes = 0, sorted = 0, filled = 0;
    uint64_t m = ld64(list + 8);  // (from back, ++ follows prev: the last module by base first)
    int seen = 0;
    for (; m != list; seen++) {
        if (seen >= 8) break;
        uint64_t next = ld64(m + 8);
        for (int i = 0; i < n; i++)
            if (w[i].node == m) {
                at_nodes++;
                if (i == n - 1 - seen) sorted++;
                if (ld64(m + 0x20) == w[i].base && ld64(m + 0x28) == w[i].dynamic) filled++;
            }
        m = next;
    }
    check(seen == n, "LibHakkun's loop (from back, ++ follows prev) ends at the list: %d nodes", seen);
    check(at_nodes == n, "%d nodes, each at its module's MOD0 module_object (rtld_node_address)", at_nodes);
    check(sorted == n, "LibHakkun's loop from back (++ follows prev) meets them by base, last to first (%d of %d)", sorted, n);
    check(filled == n, "each node's m_Base and m_pDynamicSection are its module's (%d of %d)", filled, n);
    check(rtld_first && n && ld64(list) == w[0].node, "rtld is the front (the first module, its m_Base %#llx)",
          (unsigned long long)(n ? ld64(list + 0x20) : 0));
    check(n && ld64(w[n - 1].node) == list && ld64(w[0].node + 8) == list,
          "the sentinel: the last node's next and the first's prev are the list object itself (end())");
    uint64_t slot = loader_find_symbol("_ZN2nn2ro6detail15g_pAutoLoadListE");
    Module *mod = loader_module("subsdk4");
    check(slot && mod && slot >= mod->base && slot + 8 <= mod->base + mod->size,
          "rtld_register_host_data's slot: the mod's own g_pAutoLoadList, %#llx", (unsigned long long)slot);
    check(slot && ld64(slot) == list, "*g_pAutoLoadList is the list (%#llx)", slot ? (unsigned long long)ld64(slot) : 0);
}

static void the_kernel(void) {
    section("GetInfo 65001, svc 0x74 (MapProcessMemory) and 0x75, and rtld's list: kernel.c and rtld.c");
    if (!loader_module("subsdk4")) {
        note("SKIP no code mod's subsdk4 (CODEMOD_RELEASE=<the SMOO-Plus/ folder>)");
        return;
    }
    kernel_init();  // (the regions: every module's pages, and rtld's)
    Cpu c;
    memset(&c, 0, sizeof c);
    c.x[1] = 65001;
    uint64_t r = svc(&c, 0x29);
    check(r == 0 && c.x[1] == 0xFFFF8001u, "GetInfo 65001: the current process's handle, %#llx (r %#llx)",
          (unsigned long long)c.x[1], (unsigned long long)r);
    // rtld_build, as main.c calls it after the modules' relocation and before the mod's DT_INIT: the list's nodes, nothing
    // else (rtld.c makes no RW alias: LibHakkun maps each one itself with svc 0x74, below)
    char why[400] = "";
    bool built = rtld_build(why, sizeof why);
    check(built, "rtld_build: the module list%s", built ? "" : why);
    check(rtld_alias_count() == 0, "  ... and no RW alias: those are LibHakkun's own svc 0x74 (%d)", rtld_alias_count());
    if (built) the_node_list();
    // svc 0x74, as LibHakkun asks it (mapRoToRw): an RW alias of a module's .text at a free place in the alias region. The
    // source has to lie in a loaded module's image (or in rtld's), and the destination has to be free.
    enum { ALIAS_SZ = 0x4000 };
    static const uint64_t at = ALIAS_BASE;  // (the alias region's first page: nothing mapped there)
    Module *sdk = loader_module("sdk");
    if (!sdk) {
        note("SKIP svc 0x74 needs the game's sdk (CODEGAME=)");
    } else {
        uint64_t src = (sdk->base + sdk->text_off + 0xFFFull) & ~(uint64_t)0xFFF;  // (a page of sdk's .text: whole pages)
        check(kernel_query_type(at) == 0, "the alias's place %#llx is free (QueryMemory 0)", (unsigned long long)at);
        memset(&c, 0, sizeof c);
        c.x[0] = at, c.x[1] = 0xFFFF8001u, c.x[2] = src, c.x[3] = ALIAS_SZ;
        r = svc(&c, 0x74);
        check(r == 0 && kernel_query_type(at) == 7, "svc 0x74: %#llx is an alias of sdk's .text %#llx+%#x (r %#llx, "
              "QueryMemory %#x)", (unsigned long long)at, (unsigned long long)src, ALIAS_SZ, (unsigned long long)r,
              kernel_query_type(at));
        // The two are the same pages: a word written through the alias is the module's code at the original address, and back
        volatile uint32_t *alias = (volatile uint32_t *)(uintptr_t)at, *orig = (volatile uint32_t *)(uintptr_t)src;
        uint32_t was = orig[0x40 / 4];
        alias[0x40 / 4] = 0xD503201F;
        check(orig[0x40 / 4] == 0xD503201F, "  ... a write through the alias is the module's code at %#llx (%#x for %#x)",
              (unsigned long long)(src + 0x40), orig[0x40 / 4], was);
        orig[0x40 / 4] = was;
        check(rtld_alias_count() == 0 && !rtld_alias_source(at, ALIAS_SZ, src), "  ... and it isn't rtld.c's (LibHakkun's own)");
        memset(&c, 0, sizeof c);
        c.x[0] = at, c.x[1] = 0xFFFF8001u, c.x[2] = src, c.x[3] = ALIAS_SZ;
        r = svc(&c, 0x75);
        check(r == 0 && kernel_query_type(at) != 7, "svc 0x75: %#llx unmapped, its region removed (r %#llx, QueryMemory %#x)",
              (unsigned long long)at, (unsigned long long)r, kernel_query_type(at));
        // Refused (R_INVALID_ADDRESS, not a FATAL): a source that is no loaded module's image, and a destination that isn't free
        static uint8_t elsewhere[ALIAS_SZ] __attribute__((aligned(0x1000)));
        memset(&c, 0, sizeof c);
        c.x[0] = at, c.x[1] = 0xFFFF8001u, c.x[2] = (uint64_t)(uintptr_t)elsewhere, c.x[3] = ALIAS_SZ;
        r = svc(&c, 0x74);
        check(r != 0 && kernel_query_type(at) == 0, "svc 0x74: a source outside every module's image is refused, nothing mapped "
              "(r %#llx)", (unsigned long long)r);
        Module *m0 = loader_module("main");
        memset(&c, 0, sizeof c);
        c.x[0] = m0 ? m0->base + 0x100000 : at, c.x[1] = 0xFFFF8001u, c.x[2] = src, c.x[3] = ALIAS_SZ;  // (in main's image: not free)
        r = svc(&c, 0x74);
        check(r != 0, "svc 0x74: a destination that isn't free is refused (r %#llx)", (unsigned long long)r);
    }
    // The modules in memory (the list's order is by base: rtld, main, subsdk0, subsdk4, sdk)
    char mods[400] = "";
    for (int i = 0; i < g_nmodules; i++)
        snprintf(mods + strlen(mods), sizeof mods - strlen(mods), "%s%s %#llx", i ? ", " : "", g_modules[i].name,
                 (unsigned long long)g_modules[i].base);
    note("the modules in memory: %s", mods);
}

// ---- a reboot (runtime/main.c: teardown, then boot again in the same process)
// The reboot's reset hooks, as main.c's teardown runs them (RT_ON_RESET, runtime/hle.h). This binary has the ones its
// files register: dispatch.c's HLE heap, and runtime/loader_hostdata.c's host data table.
static void reboot_reset_hooks(void) {
#if defined(__linux__)
    extern const ResetFn __start_resets[], __stop_resets[];
    const ResetFn *start = __start_resets, *stop = __stop_resets;
    __asm__("" : "+r"(start), "+r"(stop));  // separate objects: keep the compiler from reasoning about them
    int n = 0;
    for (const ResetFn *p = start; p < stop; p++)
        if (*p) { (*p)(); n++; }
    check(n > 0, "the reboot's reset hooks ran (%d)", n);
#else
    loader_host_data_reset();  // (the hook main.c's teardown runs; this build's section isn't the test's)
#endif
}

static void the_second_boot(void) {
    section("a reboot: the host data table and rtld's list, the second time (runtime/loader_hostdata.c, rtld.c)");
    if (!loader_module("subsdk4")) {
        note("SKIP no code mod's subsdk4 (CODEMOD_RELEASE=<the SMOO-Plus/ folder>)");
        return;
    }
    static const char *const name = "_ZN2nn2ro6detail15g_pAutoLoadListE";
    uint64_t slot = loader_find_symbol(name);
    void *list = rtld_list();
    check(slot && loader_host_data(name) == slot, "the first boot registered the mod's g_pAutoLoadList at %#llx",
          (unsigned long long)slot);
    check(!loader_set_host_data(name, slot), "a second registration of the name, with no reset: refused (one entry per name)");
    reboot_reset_hooks();  // (main.c's teardown)
    check(!loader_host_data(name), "the reboot: the host data table is empty, as a cold start's");
    kernel_reset();  // (teardown: the memory map, the thread list)
    // The second boot's loader_load: rtld_prepare, the modules' load and relocation, then rtld_register_host_data
    rtld_prepare(g_root, true);
    check(rtld_register_host_data(), "the second boot registers it again");
    check(loader_host_data(name) == slot, "  ... at the same address (%#llx)", (unsigned long long)slot);
    check(rtld_list() == list, "  ... and its list is at the first boot's (%#llx: the HLE heap, reset with the rest)",
          (unsigned long long)(uintptr_t)list);
    char why[400] = "";
    bool built = rtld_build(why, sizeof why);
    check(built, "the second boot's rtld_build: the module list%s", built ? "" : why);
    if (built) the_node_list();  // (the five nodes, by base, and *g_pAutoLoadList the list, as the first boot's)
    kernel_init();  // (the second boot's, after loader_load: every module's pages, the map)
    Module *sdk = loader_module("sdk");
    if (built && sdk) {
        // svc 0x74 again, where the first boot's was: the map is a new boot's, and the pages are still the shared ones
        uint64_t src = (sdk->base + sdk->text_off + 0xFFFull) & ~(uint64_t)0xFFF;
        Cpu c;
        memset(&c, 0, sizeof c);
        c.x[0] = ALIAS_BASE, c.x[1] = 0xFFFF8001u, c.x[2] = src, c.x[3] = 0x4000;
        uint64_t r = svc(&c, 0x74);
        check(r == 0 && kernel_query_type(ALIAS_BASE) == 7,
              "the second boot's svc 0x74: %#llx is an alias of sdk's .text again (r %#llx)", (unsigned long long)ALIAS_BASE,
              (unsigned long long)r);
        memset(&c, 0, sizeof c);
        c.x[0] = ALIAS_BASE, c.x[1] = 0xFFFF8001u, c.x[2] = src, c.x[3] = 0x4000;
        r = svc(&c, 0x75);
        check(r == 0 && kernel_query_type(ALIAS_BASE) != 7, "  ... and 0x75 unmapped it again (r %#llx)",
              (unsigned long long)r);
    }
}

// The window's own pages again (main.c's teardown: plat_reset_guest): the first boot's shared ranges and aliases are gone,
// so the second boot's plat_share / plat_alias (the loader's shares, LibHakkun's mapRoToRw aliases) work at the same
// addresses. Last: it wipes every module's image in the window.
static void the_reboot_window(void) {
    section("a reboot's plat_reset_guest: the window's own pages, and an alias again (platform/linux.c)");
#ifdef __linux__
    enum { SZ = 0x4000 };
    if (!plat_reset_guest(GUEST_LO, GUEST_HI)) {
        check(false, "plat_reset_guest: the window at %#llx is the window's own pages again", (unsigned long long)GUEST_LO);
        return;
    }
    volatile uint32_t *orig = (volatile uint32_t *)(uintptr_t)AWIN, *alias = (volatile uint32_t *)(uintptr_t)ASLR;
    check(orig[0] == 0, "the window's own pages: the first boot's shared page is zero again (%#x)", orig[0]);
    bool ok = plat_share(AWIN, SZ) && plat_alias(ASLR, AWIN, SZ);
    check(ok, "the second boot's plat_share and plat_alias at the first boot's addresses (%#llx, %#llx)",
          (unsigned long long)AWIN, (unsigned long long)ASLR);
    if (!ok) return;
    alias[0] = 0x14000000u;
    check(orig[0] == 0x14000000u, "  ... the alias is the same pages again (a write through it at the original: %#x)", orig[0]);
    check(plat_unalias(ASLR, SZ), "  ... and unmapped again");
#else
    note("SKIP plat_reset_guest is platform/linux.c's");
#endif
}

int main(void) {
    const char *game = getenv("CODEGAME"), *release = getenv("CODEMOD_RELEASE");
    snprintf(g_root, sizeof g_root, "%s", game && *game ? game : "extracted");
    if (release && *release) {
        snprintf(g_mod_path, sizeof g_mod_path, "%s/exefs/subsdk4", release);
        if (!have(g_mod_path)) snprintf(g_mod_path, sizeof g_mod_path, "%s/subsdk4", release);  // (the Emulator zip's folder)
    }
    if (!have(g_mod_path)) snprintf(g_mod_path, sizeof g_mod_path, ".refs/smoo/x/SMOO-Plus/exefs/subsdk4");  // (this checkout's)
    if (!have(g_mod_path)) g_mod_path[0] = 0;
    fprintf(stderr, "code mod: %s\ngame: %s/exefs\n", g_mod_path[0] && have(g_mod_path) ? g_mod_path : "(none)", g_root);
    {   // (the modules' folder: an exefs/ path is the folder itself; this checkout's own game, if any)
        char probe[1200], folder[1200];
        snprintf(folder, sizeof folder, "%s", g_root);
        snprintf(probe, sizeof probe, "%s/exefs/main", folder);
        if (have(probe)) snprintf(folder, sizeof folder, "%s/exefs", g_root);
        else snprintf(probe, sizeof probe, "%s/main", folder);
        if (have(probe)) snprintf(g_root, sizeof g_root, "%s", folder);
        else {
            note("%s: no main there (the game's checks skip: CODEGAME=<the game's exefs/ or extracted/ folder>)", probe);
            g_root[0] = 0;
        }
    }

    // The modules, as the loader would have them: the code mod's subsdk4 (rtld.c's work is on for it), and the game's. A
    // module outside the window (rtld.c's own checks) is its image; one in it (rtld.c's, the kernel's) is at its base.
    static CodeMod cm = {"test subsdk4", {0}, "", 0, "1.0.0"};
    static CodeModState state;
    g_state = &state;
    if (g_mod_path[0] && have(g_mod_path)) {
        state.mod = &cm;
        snprintf(state.path, sizeof state.path, "%s", g_mod_path);
        state.base = 0x7003800000ull;
    }
    char path[1200];
    // The guest window, as the app has it (runtime/main.c's constructor, from the rtld slot: rtld is below the window). A code
    // mod's pages are its own before its image goes in (rtld.c: nothing without one), and rtld.c's list and the rtld image's
    // path come first, before the modules (loader_load's order: rtld_prepare, rtld, the modules, rtld_register_host_data).
    bool window = plat_reserve_guest(GUEST_RESERVE_LO, GUEST_HI);
    bool mod_loaded = false;
    bool rtld_loaded = false;
    note("the guest window: %s", window ? "reserved" : "NOT FREE");
    if (window && g_root[0]) {
        bool subsdk4 = g_mod_path[0] && have(g_mod_path);
        rtld_prepare(g_root, subsdk4);  // (this boot: subsdk4 will)
        {   // (rtld is loader.c's image, loaded as data at rt.h's RTLD_BASE: this test loads it as a module of its own there)
            snprintf(path, sizeof path, "%s", rtld_image_path());
            g_rtld_img.loaded = false;
            rtld_loaded = subsdk4 && have(path) && load_module("rtld", path, RTLD_BASE, false);
            if (rtld_loaded) {
                Module *r = loader_module("rtld");  // (loader.c's: its pages, for kernel_init's regions)
                g_rtld_dynamic = r->dynamic;
                g_rtld_img = (TestRtldImage){true, r->base, r->size, r->text_off, r->text_size,
                                             r->ro_off, r->ro_size, r->data_off, r->data_size};
            } else {
                note("%s: no rtld image (the code mod has no module list: its init stops at InitModuleList)", path);
            }
        }
        mod_loaded = rtld_loaded && load_module("subsdk4", g_mod_path, 0x7003800000ull, true);  // (at its base: in it)
        // (in the guest window at rt.h's bases, as loader.c places them: sdk's pages are what svc 0x74 aliases)
        static const char *const game_mods[] = {"main", "subsdk0", "sdk"};
        static const uint64_t game_bases[] = {MAIN_BASE, SUBSDK0_BASE, SDK_BASE};
        for (size_t i = 0; i < sizeof game_mods / sizeof game_mods[0]; i++) {
            snprintf(path, sizeof path, "%s/%s", g_root, game_mods[i]);
            if (have(path) && load_module(game_mods[i], path, game_bases[i], false)) continue;
            if (strcmp(game_mods[i], "subsdk0"))  // (1.4.1 has none: nothing that needs it)
                note("%s: no NSO there (CODEGAME=<the game's exefs/ or extracted/ folder>)", path);
        }
        if (mod_loaded) {  // (the loader's symbol index: the mod's g_pAutoLoadList, in its bss)
            Module *m = loader_module("subsdk4");
            g_autoload_slot = (m->base + m->data_off + m->data_size) & ~(uint64_t)7;  // (its data's end: a word of its own)
            if (g_autoload_slot + 8 > m->base + m->size) g_autoload_slot = (m->base + m->size - 8) & ~(uint64_t)7;
            if (!rtld_register_host_data()) {
                note("rtld_register_host_data: the mod's g_pAutoLoadList %#llx isn't registered",
                     (unsigned long long)g_autoload_slot);
                mod_loaded = false;
            }
        }
    }
    if (!mod_loaded || !g_root[0]) state.mod = NULL;  // (no mod, or no game's rtld: vanilla for the list and the rest)
    note("a code mod%s: %s", state.mod ? "" : " is not loaded here (vanilla)",
         state.mod ? "is loaded" : "no module list, no GetInfo 65001 to map with");

    section("shared pages and their RW aliases (platform/linux.c: plat_share, plat_alias, plat_unalias)");
    the_alias();
    the_priors();
    the_nodes();
    the_elf_node();
    the_list();
    the_trampolines();
    the_overrides();
    the_kernel();
    the_second_boot();
    the_reboot_window();  // (last: it wipes the window, and the modules' images with it)

    fprintf(stderr, "\n%d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
