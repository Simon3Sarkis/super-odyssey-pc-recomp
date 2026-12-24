// Settings > Online's SMOO-Plus installer (runtime/smoo_install.c, runtime/mods.c), without network: the release's zip
// from a local file, checked with the pinned SHA-256s and unpacked into a temporary data root - the installed copy is
// what the game's scan finds (runtime/mods.c), with the switch on and not with it off, and a copy in mods/ winning over
// it. Also refused: a zip whose bytes are another one's, a truncated one, and an unpacked copy whose subsdk4 (or romfs/)
// isn't the release's - with nothing half-installed left behind and the installed copy untouched. And the start's own
// decision (smoo_install_wanted): Online on with nothing installed and no copy in mods/ downloads; off, a copy in mods/
// that runs, or a copy installed doesn't. On Linux the unpacking is also given an explicit bsdtar (ODYSSEY_BSDTAR), and
// a first one that fails leaves the system's (/usr/bin/bsdtar) to unpack the zip, as an AppImage's bundled one needs.
//
// The real runtime files run (smoo_install.c, mods.c, codemod.c, codemod_modules.c, code_patches.c, nxcrypto.c); the
// app's parts they ask for (the data root, settings, the loader's readers, localization, the process calls the unpacking
// needs) are here. The mods' scan answers once per process, so each of its cases runs in a child of its own: forked on
// Linux and macOS, this program again with SMOO_TEST_SCAN=<the case> on Windows, which has no fork().
//
// It runs on all three hosts (`make test-smoo-install`): on Windows the unpacking is the system's own tar.exe
// (C:\Windows\System32\tar.exe, bsdtar - runtime/smoo_install.c's extractor, not one found on the PATH), so the test
// spawns the very program the app does.
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef _WIN32
#include <process.h>  // (_spawnl: a scan case is this program again)
#include <windows.h>
#include <shellapi.h>
#else
#include <spawn.h>
#include <sys/wait.h>
#endif

#include "../runtime/codemod.h"
#include "../runtime/download.h"
#include "../runtime/mods.h"
#include "../runtime/nxcrypto.h"
#include "../runtime/paths.h"
#include "../runtime/platform.h"
#include "../runtime/rt.h"
#include "../runtime/settings.h"
#include "../runtime/smoo_install.h"

#ifndef _WIN32
extern char **environ;  // (posix_spawn's, below; Windows' environ is a macro of its own)
#endif

static int g_fail;
static char g_out[600];   // this run's folder: what the test removes
static char g_root[400];  // the data root the app's scan reads (rt_data_root)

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
    if (!g_out[0] || strncmp(p, g_out, strlen(g_out))) { fprintf(stderr, "refusing to remove %s\n", p); exit(2); }
#ifdef _WIN32
    struct stat sb;  // (plat_remove_tree refuses a path that isn't there; rm -rf doesn't)
    if (stat(p, &sb) == 0 && !plat_remove_tree(p)) { fprintf(stderr, "couldn't remove %s\n", p); exit(2); }
#else
    char cmd[1200];
    snprintf(cmd, sizeof cmd, "rm -rf '%s'", p);
    if (system(cmd) != 0) {}
#endif
}

static void mkdir_p(const char *p) {
    char dir[1024];
    snprintf(dir, sizeof dir, "%s", p);
    for (char *s = dir + 1; *s; s++)
        if (*s == '/' || *s == '\\') { char sep = *s; *s = 0; mkdir(dir, 0755); *s = sep; }
    mkdir(dir, 0755);
}

static bool copy_file(const char *from, const char *to) {
    FILE *in = fopen(from, "rb"), *out = in ? fopen(to, "wb") : NULL;
    bool ok = in && out;
    char data[16384];
    size_t n;
    while (ok && (n = fread(data, 1, sizeof data, in))) ok = fwrite(data, 1, n, out) == n;
    if (in) { ok = ok && !ferror(in); fclose(in); }
    if (out && fclose(out)) ok = false;
    return ok;
}

// The first `bytes` of `from` into `to` (a truncated download)
static bool copy_prefix(const char *from, const char *to, size_t bytes) {
    FILE *in = fopen(from, "rb"), *out = in ? fopen(to, "wb") : NULL;
    bool ok = in && out;
    char data[16384];
    size_t left = bytes;
    while (ok && left) {
        size_t n = fread(data, 1, left < sizeof data ? left : sizeof data, in);
        if (!n) { ok = false; break; }
        ok = fwrite(data, 1, n, out) == n;
        left -= n;
    }
    if (in) { ok = ok && !ferror(in); fclose(in); }
    if (out && fclose(out)) ok = false;
    return ok;
}

// One byte of a file changed (a damaged download, or a copy that isn't the release's)
static bool flip_byte(const char *path, long at) {
    FILE *f = fopen(path, "r+b");
    if (!f) return false;
    if (fseek(f, at, SEEK_SET) != 0) { fclose(f); return false; }
    int c = fgetc(f);
    if (c == EOF || fseek(f, at, SEEK_SET) != 0) { fclose(f); return false; }
    bool ok = fputc(c ^ 0x40, f) != EOF;
    fclose(f);
    return ok;
}

// ---- runtime/paths.h (the app's own files: none here, so a known mod's manifest is looked for in the data root only)
const char *rt_data_root(void) { return g_root; }
bool rt_resource(const char *name, const char *dev_rel, char *out, size_t n) {
    (void)name, (void)dev_rel, (void)out, (void)n;
    return false;
}

// ---- runtime/loader_query.c and runtime/loader.c's readers of the game files' headers (no game is loaded here)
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
const char *gamelib_id(void) { return "testbuild"; }

// ---- runtime/code_patches.c's decompressor (runtime/loader.c's), for the patched copy of main: not made here
size_t rt_lz4_decompress(const uint8_t *src, size_t srclen, uint8_t *dst, size_t dstlen) {
    (void)src, (void)srclen, (void)dst, (void)dstlen;
    return 0;
}

// ---- runtime/settings.h: the switches in memory (nothing is saved); read as often as asked, so a forked child can
// have another answer
static char g_off[8][512];
static int g_noff;
static bool g_online = true;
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
bool settings_online(void) { return g_online; }

// ---- runtime/download.h: the tests never download (the zip is a local file, smoo_install_local)
bool download_https_file(const char *url, const char *path, uint64_t limit, DownloadProgress progress, void *ctx,
                         char *why, size_t cap) {
    (void)url, (void)path, (void)limit, (void)progress, (void)ctx;
    snprintf(why, cap, "the tests have no network");
    return false;
}

// ---- runtime/platform.h's process calls (platform/linux.c's and platform/windows.c's, for the test: the unpacking runs
// the system's tar for real)
#ifdef _WIN32
// runtime/codemod.c's data_roots looks for a copy next to the program (build/ here: there is none)
bool plat_exe_path(char *buf, size_t size) {
    DWORD n = GetModuleFileNameA(NULL, buf, (DWORD)size);
    return n > 0 && n < size;
}

// Quote one argument the way CommandLineToArgvW / the CRT parse it back (runtime/platform/windows.c's append_arg).
static void append_arg(char *out, size_t cap, const char *a) {
    size_t n = strlen(out);
    bool q = !*a || strpbrk(a, " \t\"") != NULL;
    if (n && n + 1 < cap) out[n++] = ' ';
    if (q && n + 1 < cap) out[n++] = '"';
    for (const char *p = a; *p; p++) {
        int bs = 0;
        while (*p == '\\') { bs++; p++; }
        int reps = !*p ? (q ? 2 * bs : bs) : *p == '"' ? 2 * bs + 1 : bs;
        for (int i = 0; i < reps && n + 1 < cap; i++) out[n++] = '\\';
        if (!*p) break;
        if (n + 1 < cap) out[n++] = *p;
    }
    if (q && n + 1 < cap) out[n++] = '"';
    out[n] = 0;
}

// The child's stdout and stderr on the log file, as windows.c starts one (the tar's own errors land in extract.log).
PlatProc plat_spawn(const char *const argv[], const char *log_path, bool append_log) {
    static __thread char cmd[8192];
    static __thread wchar_t wcmd[8192], wlog[MAX_PATH];
    cmd[0] = 0;
    for (int i = 0; argv[i]; i++) append_arg(cmd, sizeof cmd, argv[i]);
    if (!MultiByteToWideChar(CP_UTF8, 0, cmd, -1, wcmd, 8192)) return 0;
    if (!MultiByteToWideChar(CP_UTF8, 0, log_path ? log_path : "NUL", -1, wlog, MAX_PATH)) return 0;
    SECURITY_ATTRIBUTES sa = {.nLength = sizeof sa, .bInheritHandle = TRUE};
    HANDLE log = CreateFileW(wlog, append_log ? FILE_APPEND_DATA : GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa,
                             append_log ? OPEN_ALWAYS : CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (log == INVALID_HANDLE_VALUE) return 0;
    STARTUPINFOW si = {.cb = sizeof si, .dwFlags = STARTF_USESTDHANDLES, .hStdOutput = log, .hStdError = log};
    PROCESS_INFORMATION pi;
    BOOL ok = CreateProcessW(NULL, wcmd, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi);
    CloseHandle(log);
    if (!ok) return 0;
    CloseHandle(pi.hThread);
    return (PlatProc)(intptr_t)pi.hProcess;
}
int plat_proc_wait(PlatProc p, bool block) {
    DWORD w = WaitForSingleObject((HANDLE)p, block ? INFINITE : 0);
    if (w == WAIT_TIMEOUT) return -1;
    if (w != WAIT_OBJECT_0) return 255;  // (not a process we can wait for: ended as far as the caller is concerned)
    DWORD code = 255;
    GetExitCodeProcess((HANDLE)p, &code);
    CloseHandle((HANDLE)p);
    return code > 255 ? 255 : (int)code;  // (a crash's NTSTATUS is not "still running" (-1))
}
void plat_proc_kill(PlatProc p) {
    TerminateProcess((HANDLE)p, 255);
    WaitForSingleObject((HANDLE)p, INFINITE);
    CloseHandle((HANDLE)p);
}
bool plat_remove_tree(const char *dir) {
    // SHFileOperation wants a double-NUL-terminated path with backslashes (runtime/platform/windows.c's)
    static __thread wchar_t w[MAX_PATH + 2];
    int n = MultiByteToWideChar(CP_UTF8, 0, dir, -1, w, MAX_PATH);
    if (n <= 1) return false;
    w[n] = 0;
    for (wchar_t *p = w; *p; p++) if (*p == L'/') *p = L'\\';
    SHFILEOPSTRUCTW op = {.wFunc = FO_DELETE, .pFrom = w, .fFlags = FOF_NO_UI};
    return SHFileOperationW(&op) == 0 && !op.fAnyOperationsAborted;
}
#else
PlatProc plat_spawn(const char *const argv[], const char *log_path, bool append_log) {
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_addopen(&fa, 1, log_path ? log_path : "/dev/null",
                                     O_WRONLY | O_CREAT | (append_log ? O_APPEND : O_TRUNC), 0644);
    posix_spawn_file_actions_adddup2(&fa, 1, 2);
    posix_spawnattr_t at;
    posix_spawnattr_init(&at);
    posix_spawnattr_setflags(&at, POSIX_SPAWN_SETPGROUP);
    posix_spawnattr_setpgroup(&at, 0);
    pid_t pid;
    int rc = posix_spawn(&pid, argv[0], &fa, &at, (char *const *)argv, environ);
    posix_spawnattr_destroy(&at);
    posix_spawn_file_actions_destroy(&fa);
    return rc ? 0 : (PlatProc)pid;
}
int plat_proc_wait(PlatProc p, bool block) {
    int st = 0;
    pid_t r = waitpid((pid_t)p, &st, block ? 0 : WNOHANG);
    if (r == 0) return -1;
    if (r < 0) return 255;
    return WIFEXITED(st) ? WEXITSTATUS(st) : 255;
}
void plat_proc_kill(PlatProc p) {
    kill(-(pid_t)p, SIGKILL);
    waitpid((pid_t)p, NULL, 0);
}
static int rm_entry(const char *path, const struct stat *sb, int flag, struct FTW *ftw) {
    (void)sb, (void)flag, (void)ftw;
    return remove(path);
}
bool plat_remove_tree(const char *dir) { return nftw(dir, rm_entry, 16, FTW_DEPTH | FTW_PHYS) == 0; }
#endif

// ---- the files the test makes
// The NSO at `at`, whose image ends `image` bytes from its base (loader_nso_size's answer), with build id `id` (main's:
// Odyssey 1.0.0's, which a code mod is for)
static void write_nso(const char *at, uint32_t image, const uint8_t *id) {
    uint8_t h[0x48];
    memset(h, 0, sizeof h);
    memcpy(h, "NSO0", 4);
    if (id) memcpy(h + 0x40, id, 8);
    for (int i = 0; i < 4; i++) h[0x34 + i] = (uint8_t)(0x1000u >> (8 * i));
    for (int i = 0; i < 4; i++) h[0x38 + i] = (uint8_t)((image - 0x1000u) >> (8 * i));
    FILE *f = fopen(at, "wb");
    if (!f || fwrite(h, 1, sizeof h, f) != sizeof h) { fprintf(stderr, "can't write %s\n", at); exit(2); }
    fclose(f);
}

// 1.0.0's own images (as the codemod test's): main ends at 0x70025a8000, subsdk0 at 0x7003300000
static void game_files(void) {
    char exefs[600], at[700];
    snprintf(exefs, sizeof exefs, "%s/extracted/exefs", g_root);
    mkdir_p(exefs);
    static const uint8_t odyssey_100[8] = {0x3c, 0xa1, 0x2d, 0xfa, 0xaf, 0x9c, 0x82, 0xda};
    snprintf(at, sizeof at, "%s/main", exefs);
    write_nso(at, 0x25a8000, odyssey_100);
    snprintf(at, sizeof at, "%s/subsdk0", exefs);
    write_nso(at, 0x300000, (const uint8_t *)"subsdk0.");
    snprintf(at, sizeof at, "%s/sdk", exefs);
    write_nso(at, 0xa11000, (const uint8_t *)"sdkstand");
}

// A file's SHA-256 as hex (runtime/nxcrypto.c's): what the installer's checks compare
static void sha_hex(const char *path, char out[65]) {
    out[0] = 0;
    FILE *f = fopen(path, "rb");
    if (!f) return;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *data = n > 0 ? malloc((size_t)n) : NULL;
    if (!data || fread(data, 1, (size_t)n, f) != (size_t)n) { free(data); fclose(f); return; }
    fclose(f);
    uint8_t h[32];
    nx_sha256(data, (size_t)n, h);
    for (int i = 0; i < 32; i++) snprintf(out + 2 * i, 3, "%02x", h[i]);
    free(data);
}

// Entries of `dir` (NULL: all of them; "." and ".." never)
static int count_entries(const char *dir, const char *prefix) {
    DIR *d = opendir(dir);
    if (!d) return -1;
    int n = 0;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        if (!prefix || !strncmp(e->d_name, prefix, strlen(prefix))) n++;
    }
    closedir(d);
    return n;
}

static void wait_install(void) {
    for (int i = 0; i < 600 && smoo_install_busy(); i++) usleep(20000);  // (12 s: 2.5 MB of local file)
}

// A scan in a child (its answer is the process's first): 0 = its checks passed. Windows has no fork(): the child is
// this program again with SMOO_TEST_SCAN=<name>, which main runs and ends with (run_scan_case).
static int child_scan(int (*fn)(void), const char *name) {
#ifdef _WIN32
    char exe[MAX_PATH];
    if (!GetModuleFileNameA(NULL, exe, sizeof exe)) return 1;
    setenv("SMOO_TEST_SCAN", name, 1);
    setenv("SMOO_TEST_ROOT", g_root, 1);
    setenv("SMOO_TEST_ONLINE", g_online ? "1" : "0", 1);
    setenv("SMOO_TEST_MOD_OFF", settings_mod_off("MySmoo/exefs") ? "MySmoo/exefs" : "", 1);
    intptr_t rc = _spawnl(_P_WAIT, exe, exe, (char *)0);  // (the same environment, the same stdout and stderr)
    return rc == 0 ? 0 : 1;
#else
    (void)name;
    pid_t pid = fork();
    if (pid < 0) return 1;
    if (pid == 0) {
        g_fail = 0;  // (the checks before the fork aren't this child's)
        _exit(fn());
    }
    int status = 0;
    waitpid(pid, &status, 0);
    return WIFEXITED(status) ? WEXITSTATUS(status) : 1;
#endif
}

// The downloaded copy alone, the switch on: a switched-on code mod whose romfs/ applies - and not one of the Mods tab's
static int scan_download_only(void) {
    CodeModState st;
    ModFile *v = NULL;
    check(mods_count() == 0, "switch on, only the download: the Mods tab lists no mod (%d)", mods_count());
    check(!mods_own_code_mod(), "and there is no copy in mods/ that wins");
    ModInfo dl;
    check(mods_download_info(&dl) && dl.managed && dl.on && dl.code_state == MOD_CODE_ACTIVE,
          "the downloaded copy is a switched-on code mod of its own (state %d)", dl.code_state);
    check(mods_codemod_scan(&st), "mods_codemod_scan: the downloaded copy runs");
    check(st.downloaded && st.mod && !strcmp(st.mod->name, CODEMOD_SMOO_NAME),
          "its code is the release's known one (%s), not a mod in mods/", st.mod ? st.mod->name : "(none)");
    check(strstr(st.path, "/online/" CODEMOD_SMOO_FOLDER "/exefs/subsdk4") != NULL, "from its own folder: %s", st.path);
    int n = mods_files(&v);
    check(n == 16, "its romfs/ files apply: %d", n);
    mods_files_free(v, n);
    codemod_scan();
    check(codemod_state()->mod && codemod_state()->downloaded,
          "codemod_scan: the game's library is the mod's (%s)", codemod_state()->mod ? codemod_state()->mod->name : "(none)");
    return g_fail ? 1 : 0;
}

// The switch off: exactly as without the download
static int scan_switch_off(void) {
    CodeModState st;
    ModFile *v = NULL;
    ModInfo dl;
    check(mods_count() == 0, "switch off: the Mods tab lists no mod");
    check(!mods_codemod_scan(&st) && !st.mod, "switch off: no code mod runs");
    int n = mods_files(&v);
    check(n == 0, "switch off: none of its files apply (%d)", n);
    mods_files_free(v, n);
    codemod_scan();
    check(!codemod_state()->mod, "switch off: the game code is the vanilla library's");
    check(mods_download_info(&dl) && dl.code_state == MOD_CODE_NEEDS_ONLINE,
          "the copy is there, and the rule makes it NEEDS_ONLINE (%d)", dl.code_state);
    return g_fail ? 1 : 0;
}

// A known copy in mods/, on: it wins, and the downloaded copy isn't used at all
static int scan_own_wins(void) {
    CodeModState st;
    ModFile *v = NULL;
    const ModInfo *own = mods_own_code_mod();
    check(mods_count() == 1, "a copy in mods/, on: the Mods tab lists it");
    check(own && !strcmp(own->id, "MySmoo/exefs") && own->code_state == MOD_CODE_ACTIVE,
          "mods_own_code_mod: %s (%s)", own ? own->id : "(none)", own ? own->code_name : "none");
    check(mods_codemod_scan(&st) && !st.downloaded && strstr(st.path, "mods/MySmoo/exefs/subsdk4"),
          "the code mod that runs is the one in mods/: %s", st.path);
    int n = mods_files(&v);
    check(n == 0, "and the downloaded copy's files are not layered (%d)", n);
    mods_files_free(v, n);
    return g_fail ? 1 : 0;
}

// The same copy switched off in the menu: the downloaded one is used
static int scan_own_off(void) {
    CodeModState st;
    ModFile *v = NULL;
    check(mods_count() == 1, "the copy in mods/, off: still listed");
    check(!mods_own_code_mod(), "switched off: it doesn't win");
    check(mods_codemod_scan(&st) && st.downloaded && strstr(st.path, "/online/"),
          "the downloaded copy runs instead: %s", st.path);
    int n = mods_files(&v);
    check(n == 16, "and its files apply (%d)", n);
    mods_files_free(v, n);
    return g_fail ? 1 : 0;
}

// A code mod that can't run now (Online multiplayer off): its romfs/ belongs to its code and isn't used either
// Game 1.4.1 with a copy for 1.0.0 still switched on in mods/: that one is left out whole, and the download runs
static int scan_old_beside(void) {
    CodeModState st;
    ModFile *v = NULL;
    const ModInfo *m = mods_count() == 1 ? mods_get(0) : NULL;
    check(m && m->on && m->romfs && m->code_state == MOD_CODE_NEEDS_GAME, "a copy for 1.0.0 in mods/, on, with 1.4.1's game files");
    check(mods_codemod_scan(&st) && st.downloaded && st.mod && !strcmp(st.mod->name, CODEMOD_SMOO141_NAME),
          "the downloaded copy for 1.4.1 runs (%s)", st.mod ? st.mod->name : "none");
    int n = mods_files(&v), mine = 0;
    for (int i = 0; i < n; i++) mine += strstr(v[i].host, "mods/Old/") != NULL;
    check(n == 16 && !mine && m && !m->applied, "with its own files only (%d, %d of the refused mod's)", n, mine);
    mods_files_free(v, n);
    return g_fail ? 1 : 0;
}
static int scan_own_refused(void) {
    CodeModState st;
    ModFile *v = NULL;
    const ModInfo *m = mods_count() == 1 ? mods_get(0) : NULL;
    check(m && m->on && m->romfs && m->code_state == MOD_CODE_NEEDS_ONLINE, "a whole copy in mods/, on, and Online off");
    check(!mods_codemod_scan(&st) && !st.mod, "its code doesn't run");
    int n = mods_files(&v);
    check(n == 0 && m && !m->applied, "and none of its files apply (%d)", n);
    mods_files_free(v, n);
    return g_fail ? 1 : 0;
}

#ifdef _WIN32
// Windows: the scan case this program was started for (child_scan), run here and now - the process's first scan is
// this one's. 0: its checks passed.
static int run_scan_case(const char *name) {
    static const struct { const char *name; int (*fn)(void); } cases[] = {
        {"download_only", scan_download_only}, {"switch_off", scan_switch_off},
        {"own_wins", scan_own_wins},           {"own_off", scan_own_off},
        {"own_refused", scan_own_refused}, {"old_beside", scan_old_beside},
    };
    const char *root = getenv("SMOO_TEST_ROOT"), *online = getenv("SMOO_TEST_ONLINE"), *off = getenv("SMOO_TEST_MOD_OFF");
    int (*fn)(void) = NULL;
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++)
        if (!strcmp(cases[i].name, name)) fn = cases[i].fn;
    if (!fn || !root || !*root) {
        fprintf(stderr, "smoo_install_test: SMOO_TEST_SCAN=%s with SMOO_TEST_ROOT=<the data root>\n", name);
        return 2;
    }
    snprintf(g_root, sizeof g_root, "%s", root);
    g_online = !online || strcmp(online, "0") != 0;
    if (off && *off) settings_set_mod_off(off, true);
    int rc = fn();
    printf("%s: %d failed\n", rc ? "FAILED" : "PASSED", g_fail);
    return rc;
}
#endif

int main(void) {
#ifdef _WIN32
    const char *scan_case = getenv("SMOO_TEST_SCAN");  // (a child_scan's: this program again, for one scan)
    if (scan_case && *scan_case) return run_scan_case(scan_case);
#endif
    const char *zip = getenv("SMOO_TEST_ZIP");
    const char *out = getenv("SMOO_TEST_OUT");
    if (!zip || !*zip) {
        fprintf(stderr, "smoo_install_test: SMOO_TEST_ZIP=<the SMOO-Plus release's zip (read-only)> is needed\n");
        return 2;
    }
    static char release[1200];
    if (!realpath(zip, release)) {
        fprintf(stderr, "smoo_install_test: %s: %s\n", zip, strerror(errno));
        return 2;
    }
    static char def[600];
#ifdef _WIN32
    char tmp[MAX_PATH];  // (%TEMP%: there is no /tmp; the CRT and tar take either separator)
    DWORD m = GetTempPathA((DWORD)sizeof tmp, tmp);
    if (m >= sizeof tmp) m = 0;  // (no room for it: this folder, as with a caller's SMOO_TEST_OUT)
    for (size_t n = m; n && (tmp[n - 1] == '\\' || tmp[n - 1] == '/'); n--) tmp[n - 1] = 0;
    snprintf(def, sizeof def, "%s/sopr-smoo-install-test", m ? tmp : ".");
#else
    snprintf(def, sizeof def, "%s", "/tmp/sopr-smoo-install-test");
#endif
    snprintf(g_out, sizeof g_out, "%s", out && *out ? out : def);
    rm_rf(g_out);
    mkdir_p(g_out);
    snprintf(g_root, sizeof g_root, "%s/data", g_out);
    mkdir_p(g_root);
#ifdef _WIN32
    check(_chdir(g_root) == 0, "chdir %s (the app's data root)", g_root);
#else
    check(chdir(g_root) == 0, "chdir %s (the app's data root)", g_root);
#endif
    game_files();

    // ---- 0. the start's own decision (runtime/smoo_install.c smoo_install_wanted, main.c's smoo_install_boot)
    check(smoo_install_wanted(true, false, false),
          "the start: Online multiplayer on, nothing installed, no copy in mods/ - it downloads");
    check(!smoo_install_wanted(false, false, false), "Online multiplayer off - it doesn't");
    check(!smoo_install_wanted(true, false, true), "a copy in mods/ that runs - it doesn't (that one wins)");
    check(!smoo_install_wanted(true, true, false), "a copy installed - it doesn't");
    check(!smoo_install_take_ready_notice(), "no download has finished yet: no ready note");

    char dir[600], sub[700], file[700];
    snprintf(dir, sizeof dir, "%s/online/%s", g_root, CODEMOD_SMOO_FOLDER);
    snprintf(sub, sizeof sub, "%s/exefs/subsdk4", dir);
    char online[600];
    snprintf(online, sizeof online, "%s/online", g_root);

    // ---- 1. nothing installed yet: neither the scan's side nor the installer's
    check(!smoo_install_installed(g_root), "no download: smoo_install_installed is false");
    {
        ModInfo dl;
        check(!mods_download_info(&dl), "no download: mods_download_info is false");
    }
    // (the menu's own start with nothing installed: it downloads - and the test's transport has no network, which must
    // leave no folder behind either)
    {
        SmooInstallStatus st;
        check(smoo_install_auto(g_root), "smoo_install_auto: with nothing installed, it starts the download");
        wait_install();
        smoo_install_status(&st);
        check(st.state == SMOO_INSTALL_FAILED && st.error[0], "without a network it failed, saying: %s", st.error);
        check(!smoo_install_installed(g_root), "and nothing was installed");
        check(count_entries(online, NULL) == 0, "and its folder holds nothing (%d entries)", count_entries(online, NULL));
    }

    // ---- 2. the release's zip, installed from a local file: the pinned checks pass and it is published whole
    {
        SmooInstallStatus st;
        // (an earlier release's copy, and something the app didn't put there)
        char older[1400], other[1400];
        snprintf(older, sizeof older, "%s/SMOO-Plus-older/exefs", online);
        snprintf(other, sizeof other, "%s/other", online);
        mkdir_p(older);
        mkdir_p(other);
        check(smoo_install_local(g_root, release), "smoo_install_local: the release's zip, as a file");
        wait_install();
        smoo_install_status(&st);
        check(st.state == SMOO_INSTALL_READY && !st.error[0], "installed (state %d%s%s)", st.state,
              st.error[0] ? ", " : "", st.error);
        check(smoo_install_installed(g_root), "smoo_install_installed: %s", dir);
        char hex[65];
        sha_hex(sub, hex);
        check(!strcmp(hex, CODEMOD_SMOO_SUBSDK4_SHA256), "its subsdk4 is the release's (%s...)", hex);
        snprintf(file, sizeof file, "%s/romfs/LayoutData", dir);
        check(count_entries(file, NULL) == 12, "its romfs/LayoutData is there, whole (%d .szs files)",
              count_entries(file, NULL));
        check(count_entries(online, ".smoo-install-") == 0, "no temporary folder is left next to it");
        check(count_entries(online, "SMOO-Plus") == 1 && count_entries(online, "other") == 1,
              "the earlier release's copy is gone, and nothing else is");
        rmdir(other);
        char why[256];
        check(smoo_install_check_dir(codemod_smoo_pin(g_root), dir, why, sizeof why), "smoo_install_check_dir: the published copy is the release's");
        check(smoo_install_check_zip(codemod_smoo_pin(g_root), release, why, sizeof why), "smoo_install_check_zip: the zip's size and SHA-256 match");
        check(!smoo_install_auto(g_root), "smoo_install_auto: nothing to do, the copy is installed");
    }

    // ---- 3. a zip whose bytes are another one's (the same size): refused, and the installed copy stays
    {
        char bad[700], why[256] = "";
        snprintf(bad, sizeof bad, "%s/bad.zip", g_out);
        check(copy_file(release, bad), "a copy of the zip, to damage");
        check(flip_byte(bad, 1000), "one byte of it changed");
        check(!smoo_install_check_zip(codemod_smoo_pin(g_root), bad, why, sizeof why) && why[0], "smoo_install_check_zip refuses it: %s", why);
        SmooInstallStatus st;
        check(smoo_install_local(g_root, bad), "smoo_install_local with the damaged zip");
        wait_install();
        smoo_install_status(&st);
        check(st.state == SMOO_INSTALL_FAILED && st.error[0], "it failed, with a reason: %s", st.error);
        check(smoo_install_installed(g_root), "the copy installed before is untouched");
        check(count_entries(online, ".smoo-install-") == 0, "and no temporary folder is left");
        remove(bad);
    }

    // ---- 4. a truncated zip: refused before its hash (its size is part of the pin)
    {
        char short_zip[700], why[256] = "";
        snprintf(short_zip, sizeof short_zip, "%s/short.zip", g_out);
        check(copy_prefix(release, short_zip, (size_t)CODEMOD_SMOO_ZIP_SIZE - 100), "a cut-short copy of the zip");
        check(!smoo_install_check_zip(codemod_smoo_pin(g_root), short_zip, why, sizeof why) && strstr(why, "size"),
              "smoo_install_check_zip refuses it by size: %s", why);
        remove(short_zip);
    }

    // ---- 5. an unpacked copy whose subsdk4 (or romfs/) isn't the release's: the check the unpacking goes through
    {
        char copy[600], cexefs[700], csub[800], cromfs[700], cfile[800], from[800];
        snprintf(copy, sizeof copy, "%s/badcopy", g_out);
        rm_rf(copy);
        snprintf(cexefs, sizeof cexefs, "%s/exefs", copy);
        snprintf(csub, sizeof csub, "%s/subsdk4", cexefs);
        mkdir_p(cexefs);
        check(copy_file(sub, csub), "a copy as the zip unpacks it: exefs/subsdk4");
        snprintf(cromfs, sizeof cromfs, "%s/romfs/LayoutData", copy);
        mkdir_p(cromfs);
        snprintf(from, sizeof from, "%s/romfs/LayoutData/OptionModCheck.szs", dir);
        snprintf(cfile, sizeof cfile, "%s/romfs/LayoutData/OptionModCheck.szs", copy);
        check(copy_file(from, cfile), "with its romfs/, as the zip unpacks it");
        char why[256] = "";
        check(smoo_install_check_dir(codemod_smoo_pin(g_root), copy, why, sizeof why), "the copy as unpacked is the release's");
        check(flip_byte(csub, 4096), "one byte of its subsdk4 changed");
        why[0] = 0;
        check(!smoo_install_check_dir(codemod_smoo_pin(g_root), copy, why, sizeof why) && strstr(why, "subsdk4"),
              "a changed subsdk4 is refused: %s", why);
        // (its code back as it was, and its romfs/ gone: the other half of the check)
        check(copy_file(sub, csub), "its subsdk4 back as unpacked");
        snprintf(cromfs, sizeof cromfs, "%s/romfs", copy);
        rm_rf(cromfs);
        why[0] = 0;
        check(!smoo_install_check_dir(codemod_smoo_pin(g_root), copy, why, sizeof why) && strstr(why, "romfs"), "no romfs/ is refused: %s", why);
        rm_rf(copy);
    }

    // ---- 6. a failed install with nothing installed before leaves nothing behind (no half folder)
    {
        char bad[700];
        snprintf(bad, sizeof bad, "%s/bad2.zip", g_out);
        check(copy_file(release, bad) && flip_byte(bad, 2000000), "another copy of the zip, damaged");
        check(smoo_install_remove(g_root), "smoo_install_remove: the installed copy removed");
        check(!smoo_install_installed(g_root), "and it is gone (%s)", dir);
        SmooInstallStatus st;
        check(smoo_install_local(g_root, bad), "smoo_install_local with the damaged zip, nothing installed");
        wait_install();
        smoo_install_status(&st);
        check(st.state == SMOO_INSTALL_FAILED && st.error[0], "it failed: %s", st.error);
        check(!smoo_install_installed(g_root), "no half-installed copy: smoo_install_installed is false");
        check(count_entries(online, NULL) == 0, "and its folder holds nothing (%d entries)", count_entries(online, NULL));
        remove(bad);
    }

    // ---- 6b. game files of version 1.4.1: the build for that version, and never the 1.0.0 one
    {
        static const uint8_t id[8] = {0xb4, 0x24, 0xbe, 0x15, 0x0a, 0x8e, 0x7d, 0x78};
        char root[700], path[800];
        uint8_t nso[0x48] = "NSO0";
        memcpy(nso + 0x40, id, 8);
        snprintf(root, sizeof root, "%s/game141", g_out);
        snprintf(path, sizeof path, "%s/extracted/exefs", root);
        mkdir_p(path);
        snprintf(path, sizeof path, "%s/extracted/exefs/main", root);
        FILE *f = fopen(path, "wb");
        check(f && fwrite(nso, 1, sizeof nso, f) == sizeof nso, "a main with 1.4.1's build id");
        if (f) fclose(f);
        const CodeModPin *pin = codemod_smoo_pin(root);
        check(pin->game_buildid == CODEMOD_GAME_141_MAIN_BUILDID && strcmp(pin->folder, CODEMOD_SMOO_FOLDER),
              "1.4.1's game files get %s", pin->folder);
        check(codemod_smoo_pin(g_out)->game_buildid == CODEMOD_GAME_100_MAIN_BUILDID, "no game files: 1.0.0's");
        SmooInstallStatus st;
        check(smoo_install_local(root, release), "smoo_install_local with 1.0.0's zip, for 1.4.1's game files");
        wait_install();
        smoo_install_status(&st);
        check(st.state == SMOO_INSTALL_FAILED && !smoo_install_installed(root), "it is refused: %s", st.error);
    }

    // ---- 7. installed again, for the scan's cases
    {
        SmooInstallStatus st;
        check(smoo_install_local(g_root, release), "installed again from the release's zip");
        wait_install();
        smoo_install_status(&st);
        check(st.state == SMOO_INSTALL_READY && smoo_install_installed(g_root), "installed (state %d)", st.state);
    }

    // ---- 7b. 1.4.1's zip (SMOO_ZIP141), for the 1.4.1 game files of 6b, and a copy for 1.0.0 beside it
    const char *zip141 = getenv("SMOO_TEST_ZIP141");
    if (!zip141 || !*zip141) printf("  skip 1.4.1's zip: no SMOO_ZIP141\n");
    else {
        SmooInstallStatus st;
        char root[700], keep[400], why[256], p[900];
        snprintf(root, sizeof root, "%s/game141", g_out);
        check(smoo_install_local(root, zip141), "smoo_install_local with 1.4.1's zip");
        wait_install();
        smoo_install_status(&st);
        check(st.state == SMOO_INSTALL_READY && smoo_install_installed(root), "installed (state %d%s%s)", st.state,
              st.error[0] ? ", " : "", st.error);
        check(!smoo_install_check_zip(codemod_smoo_pin(g_root), zip141, why, sizeof why), "for 1.0.0 it is refused: %s", why);
        snprintf(p, sizeof p, "%s/mods/Old/exefs", root);
        mkdir_p(p);
        snprintf(p, sizeof p, "%s/mods/Old/exefs/subsdk4", root);
        check(copy_file(sub, p), "a copy for 1.0.0 in its mods/");
        snprintf(p, sizeof p, "%s/mods/Old/romfs/LayoutData", root);
        mkdir_p(p);
        snprintf(p, sizeof p, "%s/mods/Old/romfs/LayoutData/SpeedrunIcon.szs", root);
        check(copy_file(sub, p), "with a romfs/ file (any bytes)");
        g_online = true;
        snprintf(keep, sizeof keep, "%s", g_root);
        snprintf(g_root, sizeof g_root, "%s", root);
        check(chdir(root) == 0, "chdir %s (mods/ is looked for there)", root);
        check(child_scan(scan_old_beside, "old_beside") == 0, "an old copy beside 1.4.1's download (in a child)");
        snprintf(g_root, sizeof g_root, "%s", keep);
        check(chdir(g_root) == 0, "and back");
    }

    // ---- 8. what the game's scan makes of it: with the switch on, with it off, and a copy in mods/ (each in a child:
    // the scan answers once per process)
    g_online = true;
    check(child_scan(scan_download_only, "download_only") == 0, "the scan, Online multiplayer on (in a child)");
    g_online = false;
    check(child_scan(scan_switch_off, "switch_off") == 0, "the scan, Online multiplayer off (in a child)");
    g_online = true;
    {
        // a known copy in mods/, as a player would install it: the release's own subsdk4
        char mine[700], msub[800];
        snprintf(mine, sizeof mine, "%s/mods/MySmoo/exefs", g_root);
        mkdir_p(mine);
        snprintf(msub, sizeof msub, "%s/subsdk4", mine);
        check(copy_file(sub, msub), "a copy in mods/ (mods/MySmoo/exefs/subsdk4)");
        check(child_scan(scan_own_wins, "own_wins") == 0, "a copy in mods/, on, wins over the downloaded one (in a child)");
        settings_set_mod_off("MySmoo/exefs", true);
        check(child_scan(scan_own_off, "own_off") == 0, "switched off, the downloaded copy runs (in a child)");
        settings_set_mod_off("MySmoo/exefs", false);
        snprintf(mine, sizeof mine, "%s/mods/MySmoo/romfs/LayoutData", g_root);
        mkdir_p(mine);
        snprintf(mine, sizeof mine, "%s/mods/MySmoo/romfs/LayoutData/SpeedrunIcon.szs", g_root);
        check(copy_file(sub, mine), "and with a romfs/ file (any bytes)");
        g_online = false;
        check(child_scan(scan_own_refused, "own_refused") == 0, "a code mod that can't run changes nothing (in a child)");
        g_online = true;
    }

    // ---- 9. the unpacking with a bsdtar named by hand (ODYSSEY_BSDTAR, runtime/smoo_install.c's extractors), and the
    // fallback a bundled libarchive without a zip codec needs: a first bsdtar that fails leaves Linux's system one
    // (/usr/bin/bsdtar) to unpack the release. Linux only: macOS's /usr/bin/tar is already bsdtar, and Windows'
    // extractor is its tar.exe (no second try there).
#ifdef __linux__
    if (access("/usr/bin/bsdtar", X_OK)) {
        printf("  skip the bsdtar named by hand: no /usr/bin/bsdtar\n");
    } else {
        SmooInstallStatus st;
        check(smoo_install_remove(g_root), "the copy removed, for the bsdtar named by hand");
        setenv("ODYSSEY_BSDTAR", "/usr/bin/bsdtar", 1);
        check(smoo_install_local(g_root, release), "smoo_install_local with ODYSSEY_BSDTAR=/usr/bin/bsdtar");
        wait_install();
        smoo_install_status(&st);
        check(st.state == SMOO_INSTALL_READY && smoo_install_installed(g_root),
              "the named bsdtar unpacked it (state %d%s%s)", st.state, st.error[0] ? ", " : "", st.error);
        check(smoo_install_remove(g_root), "the copy removed again, for the failing one");
        setenv("ODYSSEY_BSDTAR", "/bin/false", 1);  // (a bsdtar that fails: the system's gets the zip)
        check(smoo_install_local(g_root, release), "smoo_install_local with ODYSSEY_BSDTAR=/bin/false");
        wait_install();
        smoo_install_status(&st);
        check(st.state == SMOO_INSTALL_READY && smoo_install_installed(g_root),
              "it failed and /usr/bin/bsdtar unpacked the zip instead (state %d%s%s)", st.state, st.error[0] ? ", " : "",
              st.error);
        unsetenv("ODYSSEY_BSDTAR");
    }
#endif

    printf("%s: %d failed\n", g_fail ? "FAILED" : "PASSED", g_fail);
    if (!g_fail && !getenv("SMOO_TEST_KEEP")) {  // (a failure's folder is kept, to look at)
#ifdef _WIN32
        char sys[MAX_PATH];  // (Windows won't remove the folder the process is standing in: the data root's parent)
        if (GetSystemDirectoryA(sys, sizeof sys)) _chdir(sys);
#endif
        rm_rf(g_out);
    }
    return g_fail ? 1 : 0;
}
