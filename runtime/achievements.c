// Recomp Achievements: the channel to RecompLauncher (written from RecompAchievements' docs/SPEC.md, version 1).
//
// RecompLauncher starts the game with RL_SESSION set: a named pipe on Windows (\\.\pipe\RecompLauncher-<session>, byte
// mode), a Unix socket's path on Linux and macOS. Both sides send one JSON object per line. The game says "hello", then
// sends its events ("event": a name and the frame), "save_loaded", "casual" and "presence"; the launcher sends the
// list's rules ("list": memory rules, none for an events list like ours), "quiet" (it shows the toasts) and "peek"
// (memory reads for its dev tools: not answered, this game has no console memory to read). The launcher keeps each
// unlock once, so a line sent twice is harmless.
//
// Everything runs on a thread of its own, which wakes ten times a second: the game never waits for the launcher.
// Lines that matter (event, save_loaded, casual) wait in a queue until they are written whole, oldest first; while
// there is no connection the thread looks for the pipe again every 2 s and starts each connection with "hello".
// "presence" is live-only: the newest text, at most every 5 s, dropped while there is no connection.
//
// Test Mode (RL_ACH_TEST=1, or the path of a list's JSON; only without RL_SESSION): no launcher; every line goes to the
// log and to rl_achievements_test.log (or RL_ACH_TEST_LOG). With a list, an event name that isn't on it is marked
// PROBLEM, so a typo shows straight away.
#include <stdarg.h>
#include <stddef.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#endif

#include "achievements.h"
#include "platform.h"
#include "rt.h"
#include "version.h"

#define ACH_GAME "super-odyssey-pc-recomp"  // the game's id on RecompLauncher
#define QUEUE_MAX 1024

extern uint64_t renderer_present_count(void);

static bool g_on, g_test;
static char g_session[512];
static char *g_list;  // (Test Mode) the list file's text, or NULL
static FILE *g_test_log;

static pthread_mutex_t g_mx = PTHREAD_MUTEX_INITIALIZER;
static char *g_queue[QUEUE_MAX];  // (g_mx) lines to send, each ending in '\n'
static int g_qn;
static char g_presence[256];      // (g_mx) the newest presence text
static bool g_presence_new;

bool ach_enabled(void) { return g_on; }

// ---- JSON lines
static void json_str(char *o, size_t cap, const char *s) {  // a JSON string literal
    size_t n = 0;
    if (cap < 3) return;
    o[n++] = '"';
    for (; *s && n + 8 < cap; s++) {
        unsigned char ch = (unsigned char)*s;
        if (ch == '"' || ch == '\\') o[n++] = '\\', o[n++] = (char)ch;
        else if (ch < 0x20) n += (size_t)snprintf(o + n, cap - n, "\\u%04x", ch);
        else o[n++] = (char)ch;
    }
    o[n++] = '"';
    o[n] = 0;
}

static void test_note(const char *line) {  // (Test Mode) one line to the log and the test log file
    char problem[160] = "";
    const char *ev = strstr(line, "\"t\":\"event\"");
    if (ev && g_list) {  // (its name: on the list?)
        const char *nm = strstr(line, "\"name\":\"");
        if (nm) {
            nm += 8;
            char name[96], a[128], b[128];
            size_t k = 0;
            while (nm[k] && nm[k] != '"' && k < sizeof name - 1) name[k] = nm[k], k++;
            name[k] = 0;
            snprintf(a, sizeof a, "\"event\": \"%s\"", name);
            snprintf(b, sizeof b, "\"event\":\"%s\"", name);
            if (!strstr(g_list, a) && !strstr(g_list, b)) snprintf(problem, sizeof problem, "  PROBLEM: \"%s\" is not on the list", name);
        }
    }
    LOG("[ach] test: %.*s%s\n", (int)strcspn(line, "\n"), line, problem);
    if (g_test_log) {
        fprintf(g_test_log, "%.*s%s\n", (int)strcspn(line, "\n"), line, problem);
        fflush(g_test_log);
    }
}

static void push(const char *line) {  // a line that matters: queued until written whole
    if (g_test) { test_note(line); return; }
    size_t n = strlen(line);
    char *copy = malloc(n + 2);
    if (!copy) return;
    memcpy(copy, line, n);
    copy[n] = '\n', copy[n + 1] = 0;
    pthread_mutex_lock(&g_mx);
    if (g_qn == QUEUE_MAX) {  // (no launcher for a long time: the oldest goes)
        free(g_queue[0]);
        memmove(g_queue, g_queue + 1, sizeof *g_queue * (QUEUE_MAX - 1));
        g_qn--;
    }
    g_queue[g_qn++] = copy;
    pthread_mutex_unlock(&g_mx);
}

static bool on_test_list(const char *name) {  // (Test Mode with a list)
    char a[128], b[128];
    snprintf(a, sizeof a, "\"event\": \"%s\"", name);
    snprintf(b, sizeof b, "\"event\":\"%s\"", name);
    return strstr(g_list, a) || strstr(g_list, b);
}

void ach_event(const char *name, const char *other, bool earlier) {
    if (!g_on || !name || !*name) return;
    if (other && g_test && g_list) {  // (the one on the list; neither: the game's own, marked)
        if (on_test_list(other)) name = other;
        other = NULL;
    }
    char nm[160], line[256];
    json_str(nm, sizeof nm, name);
    snprintf(line, sizeof line, "{\"t\":\"event\",\"name\":%s,\"frame\":%llu%s}", nm, (unsigned long long)renderer_present_count(),
             earlier ? ",\"earlier\":true" : "");
    LOG("[ach] event %s%s%s%s\n", name, other ? " / " : "", other ? other : "", earlier ? " (the save had it)" : "");
    push(line);
    if (!other) return;
    json_str(nm, sizeof nm, other);
    snprintf(line, sizeof line, "{\"t\":\"event\",\"name\":%s,\"frame\":%llu%s}", nm, (unsigned long long)renderer_present_count(),
             earlier ? ",\"earlier\":true" : "");
    push(line);
}

void ach_save_loaded(void) {
    if (!g_on) return;
    char line[96];
    snprintf(line, sizeof line, "{\"t\":\"save_loaded\",\"frame\":%llu}", (unsigned long long)renderer_present_count());
    LOG("[ach] save loaded\n");
    push(line);
}

void ach_casual(const char *reason) {
    static char sent[8][64];
    if (!g_on || !reason) return;
    for (int i = 0; i < 8; i++) {
        if (!strcmp(sent[i], reason)) return;
        if (!sent[i][0]) { snprintf(sent[i], sizeof sent[i], "%s", reason); break; }
    }
    char r[128], line[192];
    json_str(r, sizeof r, reason);
    snprintf(line, sizeof line, "{\"t\":\"casual\",\"reason\":%s}", r);
    LOG("[ach] casual: %s\n", reason);
    push(line);
}

void ach_presence(const char *text) {
    if (!g_on || !text) return;
    pthread_mutex_lock(&g_mx);
    if (strcmp(g_presence, text)) {
        snprintf(g_presence, sizeof g_presence, "%s", text);
        g_presence_new = true;
        if (g_test) {
            char t[300], line[340];
            json_str(t, sizeof t, text);
            snprintf(line, sizeof line, "{\"t\":\"presence\",\"text\":%s}", t);
            test_note(line);
            g_presence_new = false;
        }
    }
    pthread_mutex_unlock(&g_mx);
}

// ---- the connection (the channel's thread only)
#ifdef _WIN32
static HANDLE g_pipe = INVALID_HANDLE_VALUE;
static bool conn_open(void) {
    // The launcher passes the full pipe path; a bare name is accepted too (the SDK does the same).
    char path[600];
    if (!strncmp(g_session, "\\\\.\\pipe\\", 9)) snprintf(path, sizeof path, "%s", g_session);
    else snprintf(path, sizeof path, "\\\\.\\pipe\\%s", g_session);
    for (int tries = 0; tries < 4; tries++) {
        g_pipe = CreateFileA(path, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
        if (g_pipe != INVALID_HANDLE_VALUE) return true;
        if (GetLastError() != ERROR_PIPE_BUSY || !WaitNamedPipeA(path, 500)) break;
    }
    return false;
}
static void conn_close(void) {
    if (g_pipe != INVALID_HANDLE_VALUE) CloseHandle(g_pipe);
    g_pipe = INVALID_HANDLE_VALUE;
}
static bool conn_write(const char *s, size_t n) {
    while (n) {
        DWORD w = 0;
        if (!WriteFile(g_pipe, s, (DWORD)n, &w, NULL) || !w) return false;
        s += w, n -= w;
    }
    return true;
}
static int conn_read(char *buf, int cap) {  // bytes read, 0: none waiting, -1: closed
    DWORD avail = 0, got = 0;
    if (!PeekNamedPipe(g_pipe, NULL, 0, NULL, &avail, NULL)) return -1;
    if (!avail) return 0;
    if (!ReadFile(g_pipe, buf, avail < (DWORD)cap ? avail : (DWORD)cap, &got, NULL)) return -1;
    return (int)got;
}
#else
static int g_fd = -1;
static bool conn_open(void) {
    struct sockaddr_un a;
    memset(&a, 0, sizeof a);
#if defined(__APPLE__) || defined(__FreeBSD__)
    a.sun_len = (uint8_t)(offsetof(struct sockaddr_un, sun_path) + strlen(g_session) + 1);
#endif
    a.sun_family = AF_UNIX;
    if (strlen(g_session) >= sizeof a.sun_path) return false;
    memcpy(a.sun_path, g_session, strlen(g_session) + 1);
    g_fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (g_fd < 0) return false;
#ifdef SO_NOSIGPIPE
    int one = 1;
    setsockopt(g_fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one);
#endif
    if (connect(g_fd, (struct sockaddr *)&a, sizeof a) < 0) { close(g_fd); g_fd = -1; return false; }
    return true;
}
static void conn_close(void) {
    if (g_fd >= 0) close(g_fd);
    g_fd = -1;
}
static bool conn_write(const char *s, size_t n) {
#ifdef MSG_NOSIGNAL
    const int flags = MSG_NOSIGNAL;
#else
    const int flags = 0;
#endif
    while (n) {
        ssize_t w = send(g_fd, s, n, flags);
        if (w < 0 && errno == EINTR) continue;
        if (w <= 0) return false;
        s += w, n -= (size_t)w;
    }
    return true;
}
static int conn_read(char *buf, int cap) {
    struct pollfd p = {g_fd, POLLIN, 0};
    if (poll(&p, 1, 0) <= 0) return 0;
    if (p.revents & (POLLERR | POLLNVAL)) return -1;
    ssize_t r = recv(g_fd, buf, (size_t)cap, 0);
    return r > 0 ? (int)r : -1;  // (POLLIN and nothing: closed)
}
#endif

static void from_launcher(const char *line) {
    if (strstr(line, "\"t\":\"list\"")) LOG("[ach] the launcher sent its list (%zu bytes)\n", strlen(line));
    else LOG("[ach] launcher: %.200s\n", line);
}

static void *channel_main(void *arg) {
    (void)arg;
    bool up = false;
    uint64_t next_try = 0, last_presence = 0;
    char in[8192];
    int inn = 0;
    for (;;) {
        uint64_t now = plat_now_ns();
        if (!up && now >= next_try) {
            next_try = now + 2000000000ull;
            if (conn_open()) {
                char line[256];
                snprintf(line, sizeof line, "{\"t\":\"hello\",\"sdk\":1,\"console\":\"switch\",\"memory\":false,\"game\":\"%s\",\"version\":\"%s\"}\n",
                         ACH_GAME, APP_VERSION);
                up = conn_write(line, strlen(line));
                if (up) LOG("[ach] connected to RecompLauncher\n");
                else conn_close();
                inn = 0;
            }
        }
        if (up) {
            for (;;) {  // the queue, oldest first; a line leaves it once written whole
                pthread_mutex_lock(&g_mx);
                char *line = g_qn ? g_queue[0] : NULL;
                pthread_mutex_unlock(&g_mx);
                if (!line) break;
                if (!conn_write(line, strlen(line))) { up = false; break; }
                pthread_mutex_lock(&g_mx);
                free(g_queue[0]);
                memmove(g_queue, g_queue + 1, sizeof *g_queue * (size_t)(g_qn - 1));
                g_qn--;
                pthread_mutex_unlock(&g_mx);
            }
            if (up && now - last_presence >= 5000000000ull) {
                char text[256] = "";
                pthread_mutex_lock(&g_mx);
                if (g_presence_new) snprintf(text, sizeof text, "%s", g_presence), g_presence_new = false;
                pthread_mutex_unlock(&g_mx);
                if (text[0]) {
                    char t[300], line[340];
                    json_str(t, sizeof t, text);
                    snprintf(line, sizeof line, "{\"t\":\"presence\",\"text\":%s}\n", t);
                    up = conn_write(line, strlen(line));
                    last_presence = now;
                }
            }
            while (up) {  // what the launcher sent
                int r = conn_read(in + inn, (int)sizeof in - 1 - inn);
                if (r < 0) { up = false; break; }
                if (!r) break;
                inn += r;
                in[inn] = 0;
                char *nl;
                while ((nl = strchr(in, '\n'))) {
                    *nl = 0;
                    if (nl > in) from_launcher(in);
                    inn -= (int)(nl + 1 - in);
                    memmove(in, nl + 1, (size_t)inn + 1);
                }
                if (inn == (int)sizeof in - 1) inn = 0;  // (a line too long for us: dropped)
            }
            if (!up) {
                LOG("[ach] lost RecompLauncher's channel; looking for it again\n");
                conn_close();
                pthread_mutex_lock(&g_mx);
                g_presence_new = g_presence[0] != 0;  // (sent again on the next connection)
                pthread_mutex_unlock(&g_mx);
            }
        }
        plat_sleep_until_ns(plat_now_ns() + 100000000ull);  // (a line queued now waits at most this long)
    }
    return NULL;
}

void ach_start(void) {
    static bool started;
    if (started) return;
    started = true;
    const char *s = getenv("RL_SESSION"), *t = getenv("RL_ACH_TEST");
    if (s && *s) {
        if (!strncmp(s, "tcp:", 4)) { LOG("[ach] RL_SESSION is a TCP channel (Android's): not supported here\n"); return; }
        snprintf(g_session, sizeof g_session, "%s", s);
        g_on = true;
        pthread_t th;
        if (pthread_create(&th, NULL, channel_main, NULL)) { g_on = false; return; }
        pthread_detach(th);
        LOG("[ach] achievements: RecompLauncher's channel %s\n", g_session);
        return;
    }
    if (!(s && *s) && getenv("RECOMPLAUNCHER") && !(t && *t))
        LOG("[ach] started by RecompLauncher without RL_SESSION: achievements are off (the launcher sets it only when they are on for this account)\n");
    if (t && *t && strcmp(t, "0")) {
        g_on = g_test = true;
        if (strcmp(t, "1")) {
            FILE *f = fopen(t, "rb");
            if (f) {
                fseek(f, 0, SEEK_END);
                long n = ftell(f);
                fseek(f, 0, SEEK_SET);
                if (n > 0 && n < (16 << 20) && (g_list = malloc((size_t)n + 1))) {
                    g_list[fread(g_list, 1, (size_t)n, f)] = 0;
                    // (spaces after ':' as written by the website or by hand: both forms are looked for)
                }
                fclose(f);
            }
            LOG("[ach] Test Mode with the list %s%s\n", t, g_list ? "" : " (could not read it: no name checks)");
        } else LOG("[ach] Test Mode without a list\n");
        const char *lp = getenv("RL_ACH_TEST_LOG");
        g_test_log = fopen(lp && *lp ? lp : "rl_achievements_test.log", "a");
    }
}
