// The smoo.it server list (runtime/smooit.c): the tolerant JSON parser and the online mod's keyboard prefill.
// Run: make test-smooit.
//
// No network and no game files: download_https_file is stubbed (and asserts it is never called with Online off), and
// the fixtures use made-up *.example host names and the documentation ranges 192.0.2.x / 198.51.100.x only.
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "download.h"
#include "paths.h"
#include "settings.h"
#include "smooit.h"

static int g_downloads;
static char g_root[512];

// ---- the app around smooit.c
bool download_https_file(const char *url, const char *path, uint64_t limit, DownloadProgress progress, void *ctx,
                         char *why, size_t cap) {
    (void)url, (void)path, (void)limit, (void)progress, (void)ctx;
    g_downloads++;
    if (why && cap) snprintf(why, cap, "the test never downloads");
    return false;
}
const char *rt_data_root(void) { return g_root; }
bool settings_online(void) { return false; }  // (the tests' Online multiplayer (SMOO-Plus) is off: nothing may be fetched)

static void test_array_form(void) {
    static const char json[] =
        "{\"stamp\":\"2026-11-30T18:23:32+01:00\",\"servers\":["
        "{\"stamp\":\"x\",\"host\":\"alpha.example\",\"ipv4\":\"192.0.2.10\",\"port\":1027,\"state\":true},"
        "{\"stamp\":\"x\",\"host\":\"beta.example\",\"ipv4\":\"192.0.2.11\",\"port\":1028,\"state\":false},"
        "{\"stamp\":\"x\",\"host\":\"gamma.example\",\"ipv4\":\"192.0.2.12\",\"port\":1029,\"state\":\"{'Settings': "
        "{'Server': {'MaxPlayers': 8}}}\"},"
        "{\"stamp\":\"x\",\"host\":\"delta.example\",\"ipv4\":\"192.0.2.13\",\"port\":1030,\"state\":{\"Settings\":"
        "{\"Server\":{\"MaxPlayers\":10}}}},"
        "{\"host\":\"epsilon.example\",\"port\":1031},"
        "{\"ipv4\":\"192.0.2.99\",\"port\":1032,\"state\":true},"
        "{\"host\":\"zeta\\\"quote.example\",\"ipv4\":\"192.0.2.14\",\"port\":1033,\"state\":\"online\"},"
        "{\"host\":\"eta.example\",\"ipv4\":\"192.0.2.15\",\"port\":70000,\"state\":true},"
        "{\"host\":\"theta.example\",\"ipv4\":\"192.0.2.16\"},"
        "{\"host\":\"iota.example\",\"ipv4\":\"192.0.2.17\",\"port\":1034,\"state\":null,"
        "\"extra\":[1,{\"a\":\"b\"}]}"
        "]}";
    SmooServer s[SMOOIT_MAX_SERVERS];
    int n = smooit_parse(json, sizeof json - 1, s, SMOOIT_MAX_SERVERS);
    // (6 usable: the entry without a host, the one whose host is no host name, the port past 65535 and the entry
    // without a port are left out)
    assert(n == 6);
    assert(!strcmp(s[0].host, "alpha.example") && !strcmp(s[0].ipv4, "192.0.2.10"));
    assert(s[0].port == 1027 && s[0].state == SMOO_STATE_ONLINE);
    assert(s[1].port == 1028 && s[1].state == SMOO_STATE_OFFLINE);
    assert(s[2].port == 1029 && s[2].state == SMOO_STATE_ONLINE);  // (a settings string)
    assert(s[3].port == 1030 && s[3].state == SMOO_STATE_ONLINE);  // (a settings object)
    assert(s[4].port == 1031 && s[4].state == SMOO_STATE_UNKNOWN && s[4].ipv4[0] == 0);
    assert(!strcmp(s[5].host, "iota.example") && s[5].port == 1034 && s[5].state == SMOO_STATE_UNKNOWN);  // (null: unknown, not offline)
}

static void test_object_form(void) {
    // (what api.smoo.it/servers.json really is: "servers" is an object of servers, not an array)
    static const char json[] =
        "{\"stamp\":\"x\",\"servers\":{"
        "\"first\":{\"host\":\"one.example\",\"ipv4\":\"198.51.100.1\",\"port\":1027,\"state\":true},"
        "\"second\":{\"host\":\"two.example\",\"ipv4\":\"198.51.100.2\",\"port\":1028,\"state\":false}}}";
    SmooServer s[SMOOIT_MAX_SERVERS];
    int n = smooit_parse(json, sizeof json - 1, s, SMOOIT_MAX_SERVERS);
    assert(n == 2);
    assert(!strcmp(s[0].host, "one.example") && s[0].state == SMOO_STATE_ONLINE);
    assert(!strcmp(s[1].host, "two.example") && s[1].state == SMOO_STATE_OFFLINE);
}

static void test_many(void) {
    char json[8192];
    size_t k = (size_t)snprintf(json, sizeof json, "{\"servers\":[");
    for (int i = 0; i < 80; i++)
        k += (size_t)snprintf(json + k, sizeof json - k,
                             "%s{\"host\":\"h%d.example\",\"ipv4\":\"192.0.2.%d\",\"port\":%d,\"state\":%s}", i ? "," : "",
                             i, i % 200 + 1, 1027 + i, i % 2 ? "true" : "false");
    snprintf(json + k, sizeof json - k, "]}");
    SmooServer s[SMOOIT_MAX_SERVERS];
    int n = smooit_parse(json, strlen(json), s, SMOOIT_MAX_SERVERS);
    assert(n == SMOOIT_MAX_SERVERS);
    assert(!strcmp(s[0].host, "h0.example") && s[0].port == 1027);
    assert(!strcmp(s[SMOOIT_MAX_SERVERS - 1].host, "h63.example") && s[63].port == 1090);
    // (a small output cap keeps the first ones and reports only what fit)
    n = smooit_parse(json, strlen(json), s, 3);
    assert(n == 3 && !strcmp(s[2].host, "h2.example"));
}

static void test_garbage(void) {
    static const char *const bad[] = {
        "", "null", "{", "[]", "{\"servers\":\"nope\"}", "{\"servers\":[", "{\"servers\":[{\"host\":\"x",
        "{\"servers\":[{\"host\":\"x.example\",\"port\":\"1027\"}]}", "not json at all",
    };
    SmooServer s[SMOOIT_MAX_SERVERS];
    for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) {
        int n = smooit_parse(bad[i], strlen(bad[i]), s, SMOOIT_MAX_SERVERS);
        assert(n == 0);
    }
    assert(smooit_parse(NULL, 0, s, SMOOIT_MAX_SERVERS) == 0);
    assert(smooit_parse("{}", 2, NULL, SMOOIT_MAX_SERVERS) == 0);
    assert(smooit_parse("{}", 2, s, 0) == 0);
    // (a NUL in the middle of the buffer isn't a terminator: len rules)
    static const char embedded[] = "{\"servers\":[{\"host\":\"nul.example\",\"port\":1027}]}\0trailing";
    assert(smooit_parse(embedded, sizeof embedded - 1, s, SMOOIT_MAX_SERVERS) == 1);
}

static void test_prefill(void) {
    char b[96];
    static const char *const ips[] = {"IP Address", "Enter Server IP Address", "Save File does not contain an IP!"};
    static const char *const ports[] = {"Port", "Enter Server Port", "Save File does not contain a port!"};
    for (size_t i = 0; i < sizeof ips / sizeof *ips; i++) {
        assert(swkbd_smoo_prefill(ips[i], "alpha.example:1027", b, sizeof b));
        assert(!strcmp(b, "alpha.example"));
    }
    for (size_t i = 0; i < sizeof ports / sizeof *ports; i++) {
        assert(swkbd_smoo_prefill(ports[i], "alpha.example:1027", b, sizeof b));
        assert(!strcmp(b, "1027"));
        assert(swkbd_smoo_prefill(ports[i], "alpha.example:65535", b, sizeof b) && !strcmp(b, "65535"));
    }
    // a keyboard that isn't the mod's, or no chosen server: untouched
    assert(!swkbd_smoo_prefill("Enter your name", "alpha.example:1027", b, sizeof b) && b[0] == 0);
    assert(!swkbd_smoo_prefill("IP Address", "", b, sizeof b) && b[0] == 0);
    assert(!swkbd_smoo_prefill("Port", "", b, sizeof b) && b[0] == 0);
    assert(!swkbd_smoo_prefill("IP Address", NULL, b, sizeof b) && b[0] == 0);
    // a server that isn't "host:port" answers neither prompt
    assert(!swkbd_smoo_prefill("IP Address", "alpha.example", b, sizeof b) && b[0] == 0);
    assert(!swkbd_smoo_prefill("Port", "alpha.example:", b, sizeof b) && b[0] == 0);
    assert(!swkbd_smoo_prefill("Port", "alpha.example:0", b, sizeof b) && b[0] == 0);
    assert(!swkbd_smoo_prefill("Port", "alpha.example:65536", b, sizeof b) && b[0] == 0);
    assert(!swkbd_smoo_prefill("Port", "alpha.example:10x7", b, sizeof b) && b[0] == 0);
    assert(!swkbd_smoo_prefill("Port", ":1027", b, sizeof b) && b[0] == 0);
    // exact headers only (case, trailing space)
    assert(!swkbd_smoo_prefill("ip address", "alpha.example:1027", b, sizeof b));
    assert(!swkbd_smoo_prefill("IP Address ", "alpha.example:1027", b, sizeof b));
    // a small buffer truncates, never overruns
    char tiny[5];
    assert(swkbd_smoo_prefill("IP Address", "alphabeta.example:1027", tiny, sizeof tiny) && !strcmp(tiny, "alph"));
}

static char *slurp(const char *name) {
    static char b[4096];
    char path[700];
    snprintf(path, sizeof path, "%s/SMOO-Plus/%s", g_root, name);
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    b[fread(b, 1, sizeof b - 1, f)] = 0;
    fclose(f);
    return b;
}
// What the mod reads from its SD card: the picked server and the list for its own browser
static void test_mod_files(void) {
    assert(smooit_host_ok("a-1.Example_x") && smooit_host_ok("192.0.2.1"));
    assert(!smooit_host_ok("") && !smooit_host_ok("a|b") && !smooit_host_ok("a\nb") && !smooit_host_ok("a b") &&
           !smooit_host_ok("m\xc3\xa4x.example"));
    assert(!smooit_mod_server(g_root, "") && !smooit_mod_server(g_root, "alpha.example") &&
           !smooit_mod_server(g_root, "a|b:1027") && !slurp("Server.txt"));
    assert(smooit_mod_server(g_root, "alpha.example:1027") && !strcmp(slurp("Server.txt"), "alpha.example|1027\n"));
    assert(smooit_mod_server(g_root, "192.0.2.1:1") && !strcmp(slurp("Server.txt"), "192.0.2.1|1\n"));
    SmooServer s[2] = {{.host = "one.example", .port = 1027}, {.host = "two.example", .port = 1028}};
    assert(!smooit_mod_list(g_root, s, 0) && !slurp("ServerList.txt"));  // (no list yet: nothing is written)
    assert(smooit_mod_list(g_root, s, 1) && smooit_mod_list(g_root, s, 2));  // (its own file is replaced)
    assert(strstr(slurp("ServerList.txt"), "\none.example|one.example|1027\ntwo.example|two.example|1028\n"));
    // the player's own file stays
    char path[700];
    snprintf(path, sizeof path, "%s/SMOO-Plus/ServerList.txt", g_root);
    FILE *f = fopen(path, "wb");
    fputs("Mine|192.0.2.7|1027\n", f);
    fclose(f);
    assert(!smooit_mod_list(g_root, s, 2) && !strcmp(slurp("ServerList.txt"), "Mine|192.0.2.7|1027\n"));
    remove(path);
    snprintf(path, sizeof path, "%s/SMOO-Plus/Server.txt", g_root);
    remove(path);
    snprintf(path, sizeof path, "%s/SMOO-Plus", g_root);
    rmdir(path);
}

static void test_cache_and_online_off(void) {
    char path[700];
    snprintf(path, sizeof path, "%s/smoo-servers.json", g_root);
    FILE *f = fopen(path, "wb");
    assert(f);
    fputs("{\"servers\":[{\"host\":\"one.example\",\"port\":1027,\"state\":true},"
          "{\"host\":\"two.example\",\"port\":1028,\"state\":false}]}", f);
    fclose(f);
    SmooServer s[SMOOIT_MAX_SERVERS];
    int n = smooit_list(s, SMOOIT_MAX_SERVERS);
    assert(n == 2 && !strcmp(s[0].host, "one.example"));
    // the cache stays after the file is gone (a refresh failure keeps the last list)
    assert(remove(path) == 0);
    assert(smooit_list(s, SMOOIT_MAX_SERVERS) == 2);
    // Online multiplayer (SMOO-Plus) off: neither a direct refresh nor a menu-started one touches the network
    char why[256];
    assert(!smooit_refresh(why, sizeof why));
    assert(strstr(why, "Online multiplayer (SMOO-Plus) is off") != NULL);
    assert(!smooit_refresh_force(why, sizeof why));
    assert(!smooit_refresh_start(false));
    assert(!smooit_refresh_busy());
    assert(g_downloads == 0);
}

int main(void) {
    char dir[] = "/tmp/sopr-smooit-XXXXXX";
    assert(mkdtemp(dir));
    snprintf(g_root, sizeof g_root, "%s", dir);
    test_array_form();
    test_object_form();
    test_many();
    test_garbage();
    test_prefill();
    test_mod_files();
    test_cache_and_online_off();
    // (the fixture's file is gone; the empty folder stays behind if the test fails early)
    rmdir(dir);
    puts("smooit: ok");
    return 0;
}
