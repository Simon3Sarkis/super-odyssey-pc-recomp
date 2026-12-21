// The HTTPS transport behind Settings > Online's download (runtime/download.h, runtime/updater.c download_https_file):
// the real SMOO-Plus release's URL (runtime/codemod.h) into a temporary file, then its pinned size and SHA-256. It is the
// one check of the transport itself - curl on Linux and macOS (there /usr/bin/curl), WinHTTP on Windows - and it needs
// the network, so it only runs when ODYSSEY_TEST_NETWORK=1 (the macOS and Windows CI jobs' steps). Without it, it says
// it skipped and passes: a local run is offline.
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#ifdef _WIN32
#include <process.h>  // (_getpid: mingw's getpid is a deprecated alias of it)
#endif

#include "../runtime/codemod.h"
#include "../runtime/download.h"
#include "../runtime/nxcrypto.h"
#include "../runtime/platform.h"
#include "../runtime/settings.h"

// ---- runtime/settings.c and the process call runtime/updater.c names (the update check and the self-update are Linux's
// and Windows': here only download_https_file runs)
Settings g_settings;
#if defined(_WIN32) || defined(__linux__)
void settings_save(void) {}
void plat_terminate(void) {}
bool plat_exe_path(char *buf, size_t size) { (void)buf; (void)size; return false; }
#endif

static int g_fail;
static int g_progress;

// This process (Windows: %TEMP% and _getpid(); elsewhere: $TMPDIR and /tmp)
static long test_pid(void) {
#ifdef _WIN32
    return (long)_getpid();
#else
    return (long)getpid();
#endif
}

static void temp_dir(char *out, size_t cap) {
#ifdef _WIN32
    const char *tmp = getenv("TEMP");  // (no /tmp on Windows; the CRT and WinHTTP take either separator)
    snprintf(out, cap, "%s/odyssey-download-test-%ld.zip", tmp && *tmp ? tmp : ".", test_pid());
#else
    const char *tmp = getenv("TMPDIR");
    snprintf(out, cap, "%s/odyssey-download-test-%ld.zip", tmp && *tmp ? tmp : "/tmp", test_pid());
#endif
}

static void check(bool ok, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    fprintf(stderr, ok ? "  ok   " : "  FAIL ");
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    va_end(ap);
    if (!ok) g_fail++;
}

// The download's progress callback (runtime/download.h): true lets it continue
static bool progress(uint64_t got, uint64_t total, void *ctx) {
    (void)got, (void)ctx;
    if (total != CODEMOD_SMOO_ZIP_SIZE) return false;  // (the size limit is the expected size)
    g_progress++;
    return true;
}

// A file's size and SHA-256 as hex (runtime/nxcrypto.c's, as the installer's check uses it)
static bool file_size_sha256(const char *path, uint64_t *size, char hex[65]) {
    hex[0] = 0, *size = 0;
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return false; }
    long n = ftell(f);
    bool ok = n > 0 && fseek(f, 0, SEEK_SET) == 0;
    uint8_t *data = ok ? malloc((size_t)n) : NULL;
    ok = ok && data && fread(data, 1, (size_t)n, f) == (size_t)n && !ferror(f);
    fclose(f);
    if (ok) {
        uint8_t h[32];
        nx_sha256(data, (size_t)n, h);
        for (int i = 0; i < 32; i++) snprintf(hex + 2 * i, 3, "%02x", h[i]);
        *size = (uint64_t)n;
    }
    free(data);
    return ok;
}

int main(void) {
    const char *net = getenv("ODYSSEY_TEST_NETWORK");
    if (!net || strcmp(net, "1")) {
        printf("download_https_test: skipped (ODYSSEY_TEST_NETWORK isn't 1: no network in this run)\n");
        return 0;
    }
    char path[1200], why[256] = "";
    temp_dir(path, sizeof path);
    remove(path);
    // (the transport's own rule first: plain HTTP is refused before any process is started)
    check(!download_https_file("http://github.com/mitch030504/SMOO-Plus/releases/download/sr-1.0.0-recomp.1/"
                               "SMOO-Plus-SR-1.0.0-recomp.zip",
                               path, CODEMOD_SMOO_ZIP_SIZE, NULL, NULL, why, sizeof why),
          "an http:// URL is refused");
    bool ok = download_https_file(CODEMOD_SMOO_ZIP_URL, path, CODEMOD_SMOO_ZIP_SIZE, progress, NULL, why, sizeof why);
    check(ok, "download_https_file fetched the release zip");
    if (!ok) fprintf(stderr, "         why: %s\n", why[0] ? why : "(none)");
    if (ok) {
        uint64_t size = 0;
        char hex[65];
        check(g_progress > 0, "the progress callback ran (%d times)", g_progress);
        check(file_size_sha256(path, &size, hex), "the download can be read");
        check(size == CODEMOD_SMOO_ZIP_SIZE, "its size is the pinned one (%llu bytes)", (unsigned long long)size);
        check(!strcmp(hex, CODEMOD_SMOO_ZIP_SHA256), "its SHA-256 is the pinned one (%s)", hex);
    }
    remove(path);
    printf("%s: %d failed\n", g_fail ? "FAILED" : "PASSED", g_fail);
    return g_fail ? 1 : 0;
}
