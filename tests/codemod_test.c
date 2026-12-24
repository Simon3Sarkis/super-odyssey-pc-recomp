// Code mods, without a game install (runtime/codemod.h, runtime/codemod_modules.c, runtime/mods.c): a mod's folder in
// mods/ in the console and the emulator layouts, its sha256 as the known mod's, its library's name and id, the single-mod
// rule, and subsdk4's base (and the ones it can't have) from the modules' images - 1.0.0's own images give 0x7003800000
// (codemod.h). Online multiplayer (SMOO-Plus) off: a known code mod is NEEDS_ONLINE and isn't loaded (a forked child, as
// the mods scanner answers once per process) and its romfs/ files don't apply; on: ACTIVE, as before. The real runtime files
// run; the app's parts they ask for (the data root, settings, the loader's two readers of an NSO's header, localization's
// files, the library's id) are here. No game files. The release's files (read-only) are CODEMOD_RELEASE=<the Emulator
// zip's SMOO-Plus/ folder>. CODEMOD_TEST_TWO=1: the single-mod rule alone (the mods scanner answers once per process).
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifndef _WIN32
#include <sys/wait.h>
#endif
#include <unistd.h>

#include "../runtime/codemod.h"
#include "../runtime/gamelib_cpu.h"  // gamelib_id
#include "../runtime/localization.h"
#include "../runtime/mods.h"
#include "../runtime/paths.h"
#include "../runtime/rt.h"
#include "../runtime/settings.h"

static int g_fail;
static char g_out[300];  // this run's folder: what the test removes

static void check(int ok, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    fprintf(stderr, ok ? "  ok   " : "  FAIL ");
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    va_end(ap);
    if (!ok) g_fail++;
}

static void rm_rf(const char *p) {
    char cmd[1200];
    if (!g_out[0] || strncmp(p, g_out, strlen(g_out))) { fprintf(stderr, "refusing to remove %s\n", p); exit(2); }
    snprintf(cmd, sizeof cmd, "rm -rf '%s'", p);
    if (system(cmd) != 0) {}
}

// ---- runtime/paths.h's data root (the app's is the working directory: rt_paths_init)
static char g_root[1024];
static bool g_root_set;
void codemod_test_set_root(const char *root) {
    g_root_set = true;
    snprintf(g_root, sizeof g_root, "%s", root);
}
const char *rt_data_root(void) {
    if (g_root_set) return g_root;
    static char cwd[900];
    return getcwd(cwd, sizeof cwd) ? cwd : ".";
}
// (runtime/paths.c: the app's own files - none here, so a known mod's manifest is looked for in the data root only)
bool rt_resource(const char *name, const char *dev_rel, char *out, size_t n) {
    (void)name, (void)dev_rel, (void)out, (void)n;
    return false;
}

// ---- runtime/loader_query.c (nothing is loaded here), and runtime/loader.c's two readers of the game files' headers
Module *loader_module(const char *name) {
    (void)name;
    return NULL;
}
uint64_t loader_peek_base(const char *name) {
    if (!strcmp(name, "main")) return MAIN_BASE;
    if (!strcmp(name, "subsdk0")) return SUBSDK0_BASE;
    if (!strcmp(name, "sdk")) return SDK_BASE;
    return 0;
}
uint64_t loader_nso_size(const char *path) {  // (loader.c's: its data's end, its bss in it, to 16 KB)
    uint8_t h[0x40];
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    size_t n = fread(h, 1, sizeof h, f);
    fclose(f);
    if (n < sizeof h || memcmp(h, "NSO0", 4)) return 0;
    uint32_t data_mem = 0, data_size = 0, bss = 0;
    for (int i = 0; i < 4; i++) data_mem |= (uint32_t)h[0x34 + i] << (8 * i);
    for (int i = 0; i < 4; i++) data_size |= (uint32_t)h[0x38 + i] << (8 * i);
    for (int i = 0; i < 4; i++) bss |= (uint32_t)h[0x3c + i] << (8 * i);
    return ((uint64_t)data_mem + data_size + bss + 0x3FFF) & ~0x3FFFull;
}

// ---- runtime/localization.h's translations (a mod's files, for the menu: none here)
const Localization *localization_get(int which) {
    (void)which;
    return NULL;
}
int localization_file(const Localization *l, const char *rel) {
    (void)l, (void)rel;
    return -1;
}
bool localization_matches(const Localization *l, int file, const char *host) {
    (void)l, (void)file, (void)host;
    return false;
}

// ---- runtime/gamelib.h's id (the modded library's id is made from it: runtime/codemod.c)
// CODEMOD_TEST_BUILD_ID: the app's own (make's GAMELIB_ID, with its CPU level), to compare its id with the Makefile's.
const char *gamelib_id(void) {
    const char *e = getenv("CODEMOD_TEST_BUILD_ID");
    return e && *e ? e : "testbuild";
}

// ---- runtime/code_patches.c's decompressor (runtime/loader.c's), for the patched copy of main: not made here
size_t rt_lz4_decompress(const uint8_t *src, size_t srclen, uint8_t *dst, size_t dstlen) {
    (void)src, (void)srclen, (void)dst, (void)dstlen;
    return 0;
}

// ---- runtime/settings.h's mods' switches: in memory (nothing is saved)
static char g_off[8][512];
static int g_noff;
bool settings_mod_off(const char *id) {
    for (int i = 0; i < g_noff; i++)
        if (!strcmp(g_off[i], id)) return true;
    return false;
}
void settings_set_mod_off(const char *id, bool off) {
    if (!off) {
        for (int i = 0; i < g_noff; i++)
            if (!strcmp(g_off[i], id)) { snprintf(g_off[i], sizeof g_off[i], "%s", g_off[--g_noff]); return; }
        return;
    }
    if (settings_mod_off(id) || g_noff == (int)(sizeof g_off / sizeof g_off[0])) return;
    snprintf(g_off[g_noff++], sizeof g_off[0], "%s", id);
}
Settings g_settings;  // (code_patches.c reads the Extended memory switch: off here)
void settings_load(void) {}
void settings_save(void) {}
// Online multiplayer (SMOO-Plus) (runtime/settings.c settings_online): the test's own, read as often as asked (the app's
// reads the setting once a start), so the forked child below can have it off and this process on.
static bool g_online = true;
bool settings_online(void) { return g_online; }

// ---- the files a test makes: folders, copies, and an NSO's header (its segments' sizes: loader_nso_size's)
static void mkdir_p(const char *p) {
    char dir[1024];
    snprintf(dir, sizeof dir, "%s", p);
    for (char *s = dir + 1; *s; s++)
        if (*s == '/') { *s = 0; mkdir(dir, 0755); *s = '/'; }
    mkdir(dir, 0755);
}

static bool copy_file(const char *from, const char *to) {
    FILE *in = fopen(from, "rb");
    if (!in) return false;
    if (fseek(in, 0, SEEK_END) != 0) { fclose(in); return false; }
    long len = ftell(in);
    if (len < 0 || fseek(in, 0, SEEK_SET) != 0) { fclose(in); return false; }
    char *buf = malloc((size_t)len + 1);
    size_t n = buf ? fread(buf, 1, (size_t)len, in) : 0;
    fclose(in);
    FILE *out = buf ? fopen(to, "wb") : NULL;
    bool ok = out && n == (size_t)len && fwrite(buf, 1, n, out) == n;
    if (out) fclose(out);
    free(buf);
    return ok;
}

// The NSO at `at`, whose image ends `image` bytes from its base (its data segment at 0x1000, to there): loader_nso_size's
// answer for it is `image`. `id`: its build id (main's: Odyssey 1.0.0's, which a code mod is for)
static void write_nso(const char *at, uint32_t image, const uint8_t *id) {
    uint8_t h[0x48];
    (void)image;
    memset(h, 0, sizeof h);
    memcpy(h, "NSO0", 4);
    if (id) memcpy(h + 0x40, id, 8);
    for (int i = 0; i < 4; i++) h[0x34 + i] = (uint8_t)(0x1000u >> (8 * i));  // (its data's memory offset)
    for (int i = 0; i < 4; i++) h[0x38 + i] = (uint8_t)((image - 0x1000u) >> (8 * i));  // (its data's size: to the image's end)
    FILE *f = fopen(at, "wb");
    if (!f || fwrite(h, 1, sizeof h, f) != sizeof h) { fprintf(stderr, "can't write %s\n", at); exit(2); }
    fclose(f);
}

// The game's modules: main 0x7000000000-0x70025a8000, a subsdk0 that ends at 0x7003300000 (with room between it and
// SDK_BASE for a mod of SUBSDK4_MAX bytes), and sdk 0x7004000000-0x7004a11000.
static void game_files(const char *exefs, bool subsdk0) {
    mkdir_p(exefs);
    char at[1100];
    snprintf(at, sizeof at, "%s/main", exefs);
    static const uint8_t odyssey_100[8] = {0x3c, 0xa1, 0x2d, 0xfa, 0xaf, 0x9c, 0x82, 0xda};
    write_nso(at, 0x25a8000, odyssey_100);
    snprintf(at, sizeof at, "%s/subsdk0", exefs);
    if (subsdk0) write_nso(at, 0x300000, (const uint8_t *)"subsdk0.");
    else unlink(at);
    snprintf(at, sizeof at, "%s/sdk", exefs);
    write_nso(at, 0xa11000, (const uint8_t *)"sdkstand");
}

// The copies the test makes for a mod: `-f <from> <to>`, `-d <dir>` - each its own step of the shell's run (a folder
// another step made may not be there yet, as it can't be seen here: system() waits for what it starts)
static int copy_step(const char *op, const char *a, const char *b) {
    char cmd[5000];
    if (!strcmp(op, "-d")) {
        snprintf(cmd, sizeof cmd, "mkdir -p '%s'", a);
    } else {
        // (every file of a folder: a mod's romfs is a folder of folders)
        snprintf(cmd, sizeof cmd,
                 "mkdir -p '%s' && for f in '%s'/*; do if [ -d \"$f\" ]; then mkdir -p '%s'/$(basename \"$f\") && "
                 "cp -f \"$f\"/* '%s'/$(basename \"$f\")/; else cp -f \"$f\" '%s'/; fi; done",
                 b, a, b, b, b);
    }
    if (system(cmd) != 0) return 0;
    return 1;
}

// Online multiplayer (SMOO-Plus) off: a known code mod in mods/ isn't loaded - its state is NEEDS_ONLINE, so there is no
// subsdk4 and the game code is the vanilla library's - and its romfs/ files don't apply either: they are made for its code
// (mods.c mods_files), so the game is the vanilla one. The mods scanner answers once per process,
// so this runs in a forked child, before this process's own scan (with Online on: ACTIVE, as before).
static int online_off_check(void) {
    int n = mods_count();
    const ModInfo *m = n == 1 ? mods_get(0) : NULL;
    check(n == 1 && m && m->code && m->code_state == MOD_CODE_NEEDS_ONLINE && m->code_name[0],
          "Online off: the known code mod (%s) is NEEDS_ONLINE, not ACTIVE", m ? m->code_name : "(no mod)");
    ModFile *v = NULL;
    int files = mods_files(&v);
    check(m && !m->applied && files == 0, "Online off: none of its romfs/ files apply (%d)", files);
    mods_files_free(v, files);
    CodeModState st;
    check(!mods_codemod_scan(&st) && !st.mod, "Online off: mods_codemod_scan finds no code mod to run");
    codemod_scan();
    check(!codemod_state()->mod && !codemod_state()->base,
          "Online off: codemod_scan leaves the vanilla library's code (no subsdk4, no base)");
    return g_fail ? 1 : 0;
}

int main(void) {
    const char *rel = getenv("CODEMOD_RELEASE");
    const char *out = getenv("CODEMOD_TEST_OUT");
    if (!rel || !*rel) {
        fprintf(stderr, "codemod_test: CODEMOD_RELEASE=<the Emulator zip's SMOO-Plus/ folder> is needed (read-only)\n");
        return 2;
    }
    static char release[1200];
    if (!realpath(rel, release)) {
        fprintf(stderr, "codemod_test: %s: %s\n", rel, strerror(errno));
        return 2;
    }
    snprintf(g_out, sizeof g_out, "%s", out && *out ? out : "/tmp/sopr-codemod-test");
    rm_rf(g_out);
    mkdir_p(g_out);

    if (getenv("CODEMOD_TEST_TWO")) {
        // ---- the single-mod rule (runtime/mods.c): two known, active code mods on - neither runs, and the log says why
        static char root[400], exefs[900], mods[500], e1[1100], e2[1100], c1[1200], c2[1200], sub[1200];
        snprintf(root, sizeof root, "%s/two", g_out);
        mkdir_p(root);
        snprintf(exefs, sizeof exefs, "%s/extracted/exefs", root);  // (the data root's extracted/, as main.c boots)
        game_files(exefs, true);
        snprintf(mods, sizeof mods, "%s/mods", root);
        snprintf(e1, sizeof e1, "%s/First/atmosphere/contents/0100000000010000/exefs", mods);
        snprintf(e2, sizeof e2, "%s/Second/exefs", mods);
        snprintf(sub, sizeof sub, "%s/exefs/subsdk4", release);
        snprintf(c1, sizeof c1, "%s/subsdk4", e1);
        snprintf(c2, sizeof c2, "%s/subsdk4", e2);
        mkdir_p(e1), mkdir_p(e2);
        check(copy_file(sub, c1) && copy_file(sub, c2), "the release's subsdk4 twice, as two mods' code");
        check(chdir(root) == 0, "chdir %s", root);
        codemod_test_set_root(root);
        codemod_scan();
        check(!codemod_state()->mod, "two code mods on: neither runs");
        int active = 0, held = 0;
        for (int i = 0; i < mods_count(); i++) {
            active += mods_get(i)->code_state == MOD_CODE_ACTIVE;
            held += mods_get(i)->code_blocked;
        }
        check(active == 2 && held == 2, "both are known for this game (%d), both held back (%d)", active, held);
        check(!codemod_state()->mod, "and codemod_scan: none either");
        printf("%s: %d failed\n", g_fail ? "FAILED" : "PASSED", g_fail);
        if (!g_fail) rm_rf(g_out);
        return g_fail ? 1 : 0;
    }

    // (a data root of the test's own, with 1.0.0's game files: the app's data root is where it runs)
    static char root[400], exefs[900];
    snprintf(root, sizeof root, "%s/data", g_out);
    mkdir_p(root);
    snprintf(exefs, sizeof exefs, "%s/extracted/exefs", root);  // (the data root's extracted/, as main.c boots)
    game_files(exefs, true);
    check(chdir(root) == 0, "chdir %s (the app's data root)", root);
    codemod_test_set_root(root);

    // (the mods scanner answers once per process, and the first answer is the one: this data root must have the mod
    // before anything asks - as at the game's start, where the setup and the menu can ask first)

    // ---- 2. subsdk4's base, from the images' ends (codemod.h's rule): 1.0.0's images give 0x7003800000, where a mod as
    // large as SUBSDK4_MAX would end past SDK_BASE (the rule refuses that: the base the real 0x75e000 byte mod gets)
    {
        char why[300] = "";
        check(((0x70036bb000ull + SUBSDK4_ALIGN - 1) & ~(SUBSDK4_ALIGN - 1)) == 0x7003800000ull,
              "1.0.0's images: the first 2 MB boundary after subsdk0 (0x70036bb000) is 0x7003800000");
        uint64_t base = (0x70036bb000ull + SUBSDK4_ALIGN - 1) & ~(SUBSDK4_ALIGN - 1);
        check(base == 0x7003800000ull && base % SUBSDK4_ALIGN == 0 && base < SDK_BASE,
              "after subsdk0 and before SDK_BASE (%#llx): between subsdk0 and sdk, as on the console", (unsigned long long)SDK_BASE);
        // (the base doesn't assume a size: the mod's own decides, subsdk4_fits)
        check(subsdk4_base(0x70036bb000ull, 0x70025a8000ull, why, sizeof why) == 0x7003800000ull,
              "1.0.0's subsdk0 (ending at 0x70036bb000): 0x7003800000, whatever the mod's size");
        // (the release's own size there: 0x75e000 bytes fit, where SUBSDK4_MAX's worst case doesn't)
        check(subsdk4_fits(0x7003800000ull, 0x75e000ull, why, sizeof why), "and the 0.6.0-pre release's 0x75e000 bytes fit "
              "there (%#llx + 0x75e000 = %#llx)", (unsigned long long)0x7003800000ull, (unsigned long long)(0x7003800000ull + 0x75e000ull));
        why[0] = 0;
        check(!subsdk4_fits(0x7003800000ull, SUBSDK4_MAX, why, sizeof why) && why[0],
              "a mod as large as SUBSDK4_MAX there doesn't - %s", why);
        check(subsdk4_base(SDK_BASE - SUBSDK4_MAX, 0x70025a8000ull, why, sizeof why) == SDK_BASE - SUBSDK4_MAX,
              "the last base a %llu MB mod fits at: %#llx (its image ending at SDK_BASE)", (unsigned long long)(SUBSDK4_MAX >> 20),
              (unsigned long long)(SDK_BASE - SUBSDK4_MAX));
        check(((0x70025a8000ull + SUBSDK4_ALIGN - 1) & ~(SUBSDK4_ALIGN - 1)) == 0x7002600000ull,
              "no subsdk0: the first 2 MB boundary after main's image (0x70025a8000) is 0x7002600000");
        why[0] = 0;
        check(subsdk4_base(0x7003f80000ull, 0x70025a8000ull, why, sizeof why) == 0 && why[0],
              "a subsdk0 ending at 0x7003f80000: none - %s", why);
        why[0] = 0;
        check(subsdk4_base(MAIN_BASE + SUBSDK4_BRANCH_RANGE + 0x1000, MAIN_BASE, why, sizeof why) == 0 && why[0],
              "an image ending %#llx past main's base: over the code's +-128 MB reach - %s",
              (unsigned long long)(SUBSDK4_BRANCH_RANGE + 0x1000), why);
        check(SUBSDK4_BRANCH_RANGE == 0x8000000ull && SUBSDK4_ALIGN == 0x200000ull,
              "the branch range is +-128 MB (0x8000000) and the alignment 2 MB (0x200000)");
        why[0] = 0;
        check(subsdk4_base(0, 0, why, sizeof why) == 0 && why[0], "no images at all: no base - %s", why);
    }

    // ---- 3. codemod_modules_end reads the files' images (main's end, and subsdk0's): 1.0.0's, the two before subsdk4
    {
        static const char *const names[] = {"main", "subsdk0"};
        char why[300] = "";
        uint64_t main_end = 0, sub_end = 0;
        uint64_t e = codemod_modules_end(exefs, names, 1, 2, why, sizeof why, &main_end, &sub_end);
        check(e == SUBSDK0_BASE + 0x300000ull && sub_end == e && main_end == MAIN_BASE + 0x25a8000ull,
              "codemod_modules_end: main's image ends at %#llx, subsdk0's at %#llx (the last of the two: %#llx)",
              (unsigned long long)main_end, (unsigned long long)sub_end, (unsigned long long)e);
        uint64_t b = subsdk4_base(sub_end, main_end, why, sizeof why);
        uint64_t want = (sub_end + SUBSDK4_ALIGN - 1) & ~(SUBSDK4_ALIGN - 1);
        check(b == want || (b == 0 && why[0]), "so subsdk4 goes to the first 2 MB boundary after subsdk0's image (%#llx) - or "
              "nowhere, for a mod as large as SUBSDK4_MAX (%#llx)", (unsigned long long)want, (unsigned long long)b);
        check(b ? subsdk4_fits(b, 0x75e000, why, sizeof why) : 1, "where the real mod (%#llx bytes) fits%s",
              (unsigned long long)0x75e000ull, b ? "" : " - (no base for a mod of SUBSDK4_MAX: the mod's own size decides)");
        char exefs2[900];
        snprintf(exefs2, sizeof exefs2, "%s/no-main/exefs", g_out);
        game_files(exefs2, true);
        unlink((snprintf(exefs2, sizeof exefs2, "%s/no-main/exefs/main", g_out), exefs2));
        why[0] = 0;
        check(codemod_modules_end(exefs2, names, 1, 2, why, sizeof why, &main_end, &sub_end) == 0 && why[0],
              "without main (which it can't do without): 0, and why - %s", why);
    }

    // ---- 4. the release's code mod, in the console layout: its sha256, its library's name and id, its base
    {
        static char mods[500], exefs4[1100], romfs4[1100];
        snprintf(mods, sizeof mods, "%s/mods", root);
        snprintf(exefs4, sizeof exefs4, "%s/atmosphere/contents/0100000000010000/exefs", mods);
        snprintf(romfs4, sizeof romfs4, "%s/atmosphere/contents/0100000000010000/romfs", mods);
        char sub[1200];
        snprintf(sub, sizeof sub, "%s/exefs/subsdk4", release);
        char roms[1200];
        snprintf(roms, sizeof roms, "%s/romfs", release);
        check(copy_step("-f", roms, romfs4) && copy_step("-d", romfs4, NULL), "its romfs files, first (%s)", romfs4);
        check(copy_step("-d", exefs4, NULL), "the console layout's exefs/ (%s)", exefs4);
        {
            char at[1200];
            snprintf(at, sizeof at, "%s/subsdk4", exefs4);
            check(copy_file(sub, at), "the release's subsdk4 in it");
        }

        // Online multiplayer (SMOO-Plus) off first, in a child: the known mod isn't loaded at all (then this process scans
        // with it on - ACTIVE, as before).
#ifndef _WIN32
        g_online = false;
        pid_t pid = fork();
        if (pid == 0) _exit(online_off_check());
        g_online = true;
        if (pid > 0) {
            int status = 0;
            waitpid(pid, &status, 0);
            check(WIFEXITED(status) && WEXITSTATUS(status) == 0,
                  "Online off (in the forked child): a known code mod in mods/ isn't loaded");
        } else {
            check(0, "fork for the Online off check");
        }
#endif

        // Which known release the folder is (CODEMOD_EXPECT, default 0.6.0-pre): its name and its sha256's first bytes,
        // written out here so the test doesn't take them from the table it checks. alias64k: its LibHakkun picks an RW
        // alias address congruent to the source modulo 64 KB (only the recomp fork's build), which Windows needs and
        // macOS' 16 KB pages accept.
        static const struct {
            const char *name, *sha8;
            uint8_t sha256[32];
            bool alias64k;
        } RELEASES[] = {
            {"SMOO-Plus 0.6.0-pre", "03065ed4",
             {0x03, 0x06, 0x5e, 0xd4, 0x24, 0x08, 0xb9, 0xf6, 0x88, 0x55, 0x69, 0xcc, 0xef, 0x6a, 0x71, 0xae,
              0x6c, 0x4f, 0x27, 0xd8, 0x78, 0x83, 0x4f, 0x4f, 0x3b, 0xcc, 0x9b, 0xd0, 0x7c, 0xf4, 0x5e, 0xd8}, false},
            {"SMOO-Plus SR-1.0.0", "552e8cb3",
             {0x55, 0x2e, 0x8c, 0xb3, 0x38, 0x9c, 0x04, 0xea, 0xe9, 0xdd, 0x28, 0xee, 0x47, 0x6c, 0x37, 0x76,
              0x71, 0x19, 0x96, 0x01, 0x28, 0xb2, 0x53, 0x8b, 0x80, 0x0b, 0x4b, 0x6e, 0x84, 0x89, 0x38, 0x17}, false},
            {"SMOO-Plus SR-1.0.0 (recomp fork)", "fe0c76d5",
             {0xfe, 0x0c, 0x76, 0xd5, 0xcf, 0x54, 0x26, 0x3e, 0x29, 0xf0, 0xd9, 0x61, 0xa0, 0xaf, 0xdd, 0x39,
              0x73, 0x54, 0x69, 0xfd, 0x60, 0xb2, 0x5e, 0x15, 0xb8, 0x3c, 0x0d, 0x45, 0x2d, 0x49, 0xb5, 0x9f}, true},
        };

        // The OS and Online rules (runtime/codemod.h codemod_runs_on, runtime/mods.h mods_code_state): Linux runs every
        // known release; on Windows and macOS only the recomp fork's build can map its RW aliases (64 KB-congruent, and
        // so 16 KB-congruent too), and the official ones are refused there (MOD_CODE_NEEDS_OS) instead of dying at boot.
        // With Online multiplayer (SMOO-Plus) off, a release that would run is NEEDS_ONLINE (and the game version's and
        // the OS's rules still come first).
        for (size_t r = 0; r < sizeof RELEASES / sizeof RELEASES[0]; r++) {
            const CodeMod *cm = codemod_known(RELEASES[r].sha256);
            check(cm != NULL && !strcmp(cm->name, RELEASES[r].name), "%s is a known code mod (%s)", RELEASES[r].name,
                  cm ? cm->name : "no");
            check(codemod_runs_on(cm, CODEMOD_OS_LINUX), "%s runs on Linux", RELEASES[r].name);
            check(codemod_runs_on(cm, CODEMOD_OS_WINDOWS) == RELEASES[r].alias64k, "%s on Windows: %s", RELEASES[r].name,
                  codemod_runs_on(cm, CODEMOD_OS_WINDOWS) ? "runs (its aliases are 64 KB-congruent)"
                                                          : "refused (its aliases aren't 64 KB-congruent)");
            check(codemod_runs_on(cm, CODEMOD_OS_MACOS) == RELEASES[r].alias64k, "%s on macOS: %s", RELEASES[r].name,
                  codemod_runs_on(cm, CODEMOD_OS_MACOS) ? "runs (its aliases are 16 KB-congruent)"
                                                        : "refused (its aliases aren't page-congruent)");
            check(mods_code_state(true, cm, CODEMOD_OS_LINUX, true) == MOD_CODE_ACTIVE,
                  "%s: ACTIVE on Linux with Online on", RELEASES[r].name);
            check(mods_code_state(true, cm, CODEMOD_OS_LINUX, false) == MOD_CODE_NEEDS_ONLINE,
                  "%s: NEEDS_ONLINE on Linux with Online multiplayer (SMOO-Plus) off", RELEASES[r].name);
            check(mods_code_state(true, cm, CODEMOD_OS_WINDOWS, true) ==
                  (RELEASES[r].alias64k ? MOD_CODE_ACTIVE : MOD_CODE_NEEDS_OS),
                  "%s: %s on Windows", RELEASES[r].name, RELEASES[r].alias64k ? "ACTIVE" : "NEEDS_OS");
            check(mods_code_state(true, cm, CODEMOD_OS_WINDOWS, false) ==
                  (RELEASES[r].alias64k ? MOD_CODE_NEEDS_ONLINE : MOD_CODE_NEEDS_OS),
                  "%s: %s on Windows with Online off", RELEASES[r].name,
                  RELEASES[r].alias64k ? "NEEDS_ONLINE" : "NEEDS_OS (its code can't run there at all)");
            check(mods_code_state(true, cm, CODEMOD_OS_MACOS, true) ==
                  (RELEASES[r].alias64k ? MOD_CODE_ACTIVE : MOD_CODE_NEEDS_OS),
                  "%s: %s on macOS", RELEASES[r].name, RELEASES[r].alias64k ? "ACTIVE" : "NEEDS_OS");
            check(mods_code_state(true, cm, CODEMOD_OS_MACOS, false) ==
                  (RELEASES[r].alias64k ? MOD_CODE_NEEDS_ONLINE : MOD_CODE_NEEDS_OS),
                  "%s: %s on macOS with Online off", RELEASES[r].name,
                  RELEASES[r].alias64k ? "NEEDS_ONLINE" : "NEEDS_OS (its code can't run there at all)");
            check(mods_code_state(false, cm, CODEMOD_OS_LINUX, true) == MOD_CODE_NEEDS_GAME &&
                  mods_code_state(false, cm, CODEMOD_OS_WINDOWS, true) == MOD_CODE_NEEDS_GAME &&
                  mods_code_state(false, cm, CODEMOD_OS_MACOS, true) == MOD_CODE_NEEDS_GAME &&
                  mods_code_state(false, cm, CODEMOD_OS_LINUX, false) == MOD_CODE_NEEDS_GAME &&
                  mods_code_state(false, cm, CODEMOD_OS_WINDOWS, false) == MOD_CODE_NEEDS_GAME &&
                  mods_code_state(false, cm, CODEMOD_OS_MACOS, false) == MOD_CODE_NEEDS_GAME,
                  "%s: NEEDS_GAME for other game files (on any OS, Online on or off)", RELEASES[r].name);
        }
        check(!codemod_runs_on(NULL, CODEMOD_OS_LINUX) && !codemod_runs_on(NULL, CODEMOD_OS_WINDOWS) &&
              !codemod_runs_on(NULL, CODEMOD_OS_MACOS), "no mod: no code to run on any OS");
        const char *expect_name = getenv("CODEMOD_EXPECT");
        if (!expect_name || !*expect_name) expect_name = "SMOO-Plus 0.6.0-pre";
        const char *expect_sha8 = NULL;
        for (size_t r = 0; r < sizeof RELEASES / sizeof RELEASES[0]; r++)
            if (!strcmp(RELEASES[r].name, expect_name)) expect_sha8 = RELEASES[r].sha8;
        check(expect_sha8 != NULL, "CODEMOD_EXPECT \"%s\" is a release this test knows", expect_name);
        if (!expect_sha8) expect_sha8 = "--------";
        char expect_lib[32];
        snprintf(expect_lib, sizeof expect_lib, "odyssey_game-%s", expect_sha8);

        int n = mods_count();
        const ModInfo *m = NULL;
        for (int i = 0; i < n; i++)
            if (!strcmp(mods_get(i)->id, "atmosphere/contents/0100000000010000/romfs")) m = mods_get(i);
        check(n == 1 && m && m->romfs && (int)m->code, "mods_count: %d (the mod: %s, %d files, code)", n,
              m ? m->id : "(none)", m ? m->files : 0);
        check(m && m->code_state == MOD_CODE_ACTIVE && !m->code_blocked && !strcmp(m->code_name, expect_name),
              "its code: %s, %s", m && m->code_state == MOD_CODE_ACTIVE ? "known for this game (ACTIVE)" : "not known",
              m ? m->code_name : "(none)");
        CodeModState st;
        check(mods_codemod_scan(&st), "mods_codemod_scan: one code mod runs at this start");
        check(st.mod && !memcmp(st.sha, expect_sha8, 8), "its sha256 begins %.8s (%s)", st.sha, expect_sha8);
        check(st.mod && !memcmp(st.sha256, st.mod->sha256, 32), "the file's sha256 is the known mod's");
        check(st.mod && st.mod->game_buildid == CODEMOD_GAME_100_MAIN_BUILDID, "for game %#llx",
              (unsigned long long)(st.mod ? st.mod->game_buildid : 0));
        check(st.manifest_hash == 0 && st.mod && strstr(st.mod->manifest, "smoo-plus"), "no manifest file yet (%s): no sites",
              st.mod ? st.mod->manifest : "");
        char lib[64];
        check(codemod_lib_name(lib, sizeof lib, st.sha) && strstr(lib, expect_lib), "its library: %s",
              codemod_lib_name(lib, sizeof lib, st.sha) ? lib : "(none)");
        char id[CODEMOD_ID_MAX], sha[17];
        int len = st.mod ? codemod_lib_id(id, sizeof id, gamelib_id(), st.mod->sha256, st.manifest_hash) : 0;
        check(len == (int)strlen(gamelib_id()) + 1 + 64 + 1 + 16 && (size_t)len < sizeof id,
              "its library's id: %s (%d bytes: the build's, the sha256, the manifest's part)", id, len);
        char want_tail[17];
        snprintf(want_tail, sizeof want_tail, "%016llx",
                 (unsigned long long)(st.manifest_hash ^ (uint64_t)HLE_FUNCS_HASH));
        check(len > 16 && !strcmp(id + len - 16, want_tail),
              "its manifest part is the manifest's hash xor the HLE_FUNC list's (%s): %s", want_tail,
              len > 16 ? id + len - 16 : "(no id)");
        check(codemod_id_matches(id),
              "and the id is this start's mod's (its base id, its sha256, its manifest's part)");
        check(!codemod_id_matches("testbuild-03065ed42408b9f6") && !codemod_lib_for_id("nonsense", sha),
              "an id that isn't one (the build's alone, no sha256 and manifest) is none");
        codemod_scan();
        check(codemod_state()->mod && codemod_state()->base == ((SUBSDK0_BASE + 0x300000ull + SUBSDK4_ALIGN - 1) & ~(SUBSDK4_ALIGN - 1)),
              "codemod_scan: %s at the first boundary after the test's subsdk0 (%s)", codemod_state()->mod ? codemod_state()->mod->name : "(none)", codemod_state()->why);

        // Its manifest there (the generator's --sites): its hash is in the id's manifest part too, folded with the
        // HLE_FUNC list's (codemod_lib_id). 0 without one, so both must be checked.
        if (st.mod) {
            char mpath[700];
            snprintf(mpath, sizeof mpath, "%s/%s", root, st.mod->manifest);
            char mdir[700];
            snprintf(mdir, sizeof mdir, "%s", mpath);
            char *slash = strrchr(mdir, '/');
            if (slash) *slash = 0;
            mkdir_p(mdir);
            // (CODEMOD_TEST_MANIFEST: the checkout's own manifest, for comparing the id with `make -n codemod`'s)
            const char *from = getenv("CODEMOD_TEST_MANIFEST");
            bool wrote = false;
            FILE *mf = fopen(mpath, "wb");
            if (mf) {
                FILE *in = from && *from ? fopen(from, "rb") : NULL;
                if (in) {
                    char buf[4096];
                    size_t n;
                    while ((n = fread(buf, 1, sizeof buf, in)) > 0) fwrite(buf, 1, n, mf);
                    fclose(in);
                    wrote = true;
                } else if (!from || !*from) {
                    fputs("{\"sites\": []}\n", mf);
                    wrote = true;
                }
                fclose(mf);
            }
            check(wrote, "its manifest at %s%s", mpath, from && *from ? " (the checkout's)" : "");
            codemod_scan();
            CodeModState with = *codemod_state();
            check(with.mod && with.manifest_hash != 0, "with it there, its manifest's hash: %016llx",
                  (unsigned long long)with.manifest_hash);
            char id2[CODEMOD_ID_MAX], tail2[17];
            int len2 = codemod_lib_id(id2, sizeof id2, gamelib_id(), with.sha256, with.manifest_hash);
            snprintf(tail2, sizeof tail2, "%016llx",
                     (unsigned long long)(with.manifest_hash ^ (uint64_t)HLE_FUNCS_HASH));
            check(len2 == (int)strlen(gamelib_id()) + 1 + 64 + 1 + 16 && !strcmp(id2 + len2 - 16, tail2),
                  "and its id is %s (that hash xor the HLE_FUNC list's: %s)", id2, tail2);
            remove(mpath);
        }
    }

    printf("%s: %d failed\n", g_fail ? "FAILED" : "PASSED", g_fail);
    if (!g_fail && !getenv("CODEMOD_TEST_KEEP")) rm_rf(g_out);  // (a failure's folder is kept, to look at)
    return g_fail ? 1 : 0;
}
