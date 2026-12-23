// sarc_message_tags (runtime/romfs_read.c): a mod's texts made for the other game version (#341).
//   message_tags_test                     made-up archives: renumbered both ways, left alone, broken ones
//   message_tags_test ROMFS100 ROMFS141   the games' own texts too: each version's, renumbered for the other, must hold
//                                         as many tags of every name as the other version's own (nothing is written)
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../runtime/romfs_read.c"

static int fails, checks;
#define CHECK(c) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static void put16(uint8_t *p, unsigned v) { p[0] = (uint8_t)v, p[1] = (uint8_t)(v >> 8); }

// One message file with one text: 'A', a String tag per number (2 parameter bytes), a tag of another group, 0
static size_t make_msbt(uint8_t *d, const int *numbers, int n) {
    uint8_t t[512] = {0};
    size_t at = 8;
    put32(t, 1), put32(t + 4, 8);
    put16(t + at, 'A'), at += 2;
    for (int i = 0; i < n; i++, at += 10) put16(t + at, 0xE), put16(t + at + 2, 5), put16(t + at + 4, (unsigned)numbers[i]), put16(t + at + 6, 2), put16(t + at + 8, 0xE);
    put16(t + at, 0xE), put16(t + at + 2, 6), put16(t + at + 4, 9), put16(t + at + 6, 0), at += 10;
    memset(d, 0, 0x20);
    memcpy(d, "MsgStdBn", 8), d[8] = 0xFF, d[9] = 0xFE, d[12] = 1, d[13] = 3, put16(d + 14, 1);
    memset(d + 0x20, 0, 16), memcpy(d + 0x20, "TXT2", 4), put32(d + 0x24, (uint32_t)at);
    memcpy(d + 0x30, t, at);
    size_t n16 = (0x30 + at + 15) & ~(size_t)15;
    memset(d + 0x30 + at, 0xAB, n16 - 0x30 - at);
    put32(d + 0x12, (uint32_t)n16);
    return n16;
}

static uint8_t *make_sarc(const char *const *names, uint8_t (*files)[1024], const size_t *sizes, int n, size_t *out) {
    uint8_t *d = calloc(1, 8192), *nt = d + 0x20 + n * 16;
    size_t np = 0, data = 0x200, dp = 0;
    memcpy(d, "SARC", 4), d[4] = 0x14, d[6] = 0xFF, d[7] = 0xFE, put32(d + 0xC, (uint32_t)data), memcpy(d + 0x14, "SFAT", 4);
    d[0x18] = 0xC, d[0x1a] = (uint8_t)n, put32(d + 0x1c, 0x65), memcpy(nt, "SFNT", 4), nt[4] = 8;
    for (int i = 0; i < n; i++) {
        uint8_t *e = d + 0x20 + i * 16;
        put32(e, sarc_hash(names[i], 0x65)), put32(e + 4, 0x01000000u | (uint32_t)(np / 4)), put32(e + 8, (uint32_t)dp), put32(e + 12, (uint32_t)(dp + sizes[i]));
        strcpy((char *)nt + 8 + np, names[i]), np += (strlen(names[i]) + 4) & ~(size_t)3;
        memcpy(d + data + dp, files[i], sizes[i]), dp += sizes[i];
    }
    put32(d + 8, (uint32_t)(data + dp)), *out = data + dp;
    return d;
}

static int number_at(const uint8_t *sarc, size_t n, const char *file, int which) {
    size_t z = 0;
    const uint8_t *d = sarc_find(sarc, n, file, &z);
    return d ? d[0x30 + 8 + 2 + which * 10 + 4] : -1;
}

static void made_up(void) {
    static uint8_t f[3][1024];
    const char *names[3] = {"AchievementMessage.msbt", "AmiiboNpc.msbt", "Readme.txt"};
    size_t z[3], n;
    // 1.4.1's numbers on 1.0.0
    z[0] = make_msbt(f[0], (int[]){9, 9}, 2), z[1] = make_msbt(f[1], (int[]){0, 1, 2, 3, 8}, 5), z[2] = 16, memcpy(f[2], "not a text file!", 16);
    uint8_t *d = make_sarc(names, f, z, 3, &n), *c = malloc(n);
    memcpy(c, d, n);
    CHECK(sarc_message_tags(d, n, false) == 0 && !memcmp(c, d, n));  // (1.4.1 itself: nothing to do)
    CHECK(sarc_message_tags(d, n, true) == 4);
    CHECK(number_at(d, n, names[0], 0) == 8 && number_at(d, n, names[0], 1) == 8);
    const int want[5] = {0, 1, 2, 2, 7};
    for (int i = 0; i < 5; i++) CHECK(number_at(d, n, names[1], i) == want[i]);
    int differ = 0;
    for (size_t i = 0; i < n; i++) differ += c[i] != d[i];
    CHECK(differ == 4);  // (nothing else touched)
    memcpy(c, d, n);
    CHECK(sarc_message_tags(d, n, true) == 0 && !memcmp(c, d, n));  // (a second time: already 1.0.0's)
    CHECK(sarc_message_tags(d, n, false) == 5);                     // 1.0.0's numbers on 1.4.1
    CHECK(number_at(d, n, names[0], 0) == 9 && number_at(d, n, names[1], 4) == 8 && number_at(d, n, names[1], 1) == 1);
    // Broken archives: cut short at every length, and every byte changed - no read outside (run it with -fsanitize=address)
    for (size_t k = 0; k <= n; k += 3) {
        uint8_t *t = malloc(k ? k : 1);
        memcpy(t, d, k), sarc_message_tags(t, k, true), free(t);
    }
    for (size_t k = 0; k < n; k++)
        for (int v = 0; v < 2; v++) {
            uint8_t *t = malloc(n);
            memcpy(t, d, n), t[k] = v ? 0xFF : (uint8_t)(t[k] ^ 0x80), sarc_message_tags(t, n, true), free(t);
        }
    free(c), free(d);
    // The same texts as a mod's loose files (fs.c: a folder named like the archive), in any order
    {
        z[0] = make_msbt(f[0], (int[]){9, 9}, 2), z[1] = make_msbt(f[1], (int[]){0, 1, 2, 3, 8}, 5);
        const SarcFile lf[3] = {{names[1], f[1], (uint32_t)z[1]}, {names[0], f[0], (uint32_t)z[0]}, {names[2], f[2], 16}};
        CHECK(loose_message_tags(lf, 1, true) == 0);   // (without the achievements' text: no way to tell)
        CHECK(loose_message_tags(lf, 3, false) == 0);
        CHECK(loose_message_tags(lf, 3, true) == 4);
        for (int i = 0; i < 5; i++) CHECK(f[1][0x30 + 8 + 2 + i * 10 + 4] == want[i]);
        CHECK(f[0][0x30 + 8 + 2 + 4] == 8 && f[0][0x30 + 8 + 2 + 10 + 4] == 8 && !memcmp(f[2], "not a text file!", 16));
        CHECK(loose_message_tags(lf, 3, true) == 0 && loose_message_tags(lf, 0, true) == 0);
    }
    // No achievements text in the archive: no way to tell, left alone
    d = make_sarc(names + 1, f + 1, z + 1, 2, &n);
    CHECK(sarc_message_tags(d, n, true) == 0 && sarc_message_tags(d, n, false) == 0);
    free(d);
}

static int count_number(uint8_t *number, int arg) { return tag_is(number, arg); }

static void own_texts(const char *rom100, const char *rom141) {
    static const char *langs[] = {"USen", "USes", "USfr", "EUen", "EUfr", "EUde", "EUit", "EUes", "EUru", "EUnl", "JPja", "CNzh", "TWzh"};
    for (size_t l = 0; l < sizeof langs / sizeof *langs; l++) {
        char path[128];
        snprintf(path, sizeof path, "LocalizedData/%s/MessageData/SystemMessage.szs", langs[l]);
        uint8_t *d[2] = {0}, *raw;
        size_t n[2] = {0}, z;
        for (int v = 0; v < 2; v++) {
            raw = romfs_read_file(v ? rom141 : rom100, path, &z);
            d[v] = raw ? yaz0_decode(raw, z, &n[v]) : NULL;
            free(raw);
        }
        CHECK(d[0] && d[1]);
        if (!d[0] || !d[1]) { printf("%s: not read\n", langs[l]); continue; }
        CHECK(sarc_message_tags(d[0], n[0], true) == 0 && sarc_message_tags(d[1], n[1], false) == 0);
        int counts[2][12] = {{0}}, moved = 0;
        for (int v = 0; v < 2; v++) {
            if (v) moved = sarc_message_tags(d[1], n[1], true);
            SarcEntry *m = NULL;
            uint32_t key;
            int nm = sarc_entries(d[v], n[v], &m, &key);
            for (int i = 0; i < nm; i++)
                for (int k = 0; k < 12; k++) {
                    size_t other = 0;  // (only the files both versions have)
                    if (sarc_find(d[!v], n[!v], m[i].name, &other)) counts[v][k] += msbt_string_tags(d[v] + (m[i].data - d[v]), m[i].size, count_number, k);
                }
            free(m);
        }
        printf("%s: %d tags of 1.4.1 renumbered for 1.0.0; per number 1.0.0 /", langs[l], moved);
        for (int k = 0; k < 12; k++) printf(" %d", counts[0][k]);
        printf(" - 1.4.1 renumbered /");
        for (int k = 0; k < 12; k++) printf(" %d", counts[1][k]);
        printf("\n");
        CHECK(moved > 0 && counts[1][9] == 0 && counts[1][8] == counts[0][8]);
        free(d[0]), free(d[1]);
    }
}

int main(int argc, char **argv) {
    made_up();
    if (argc == 3) own_texts(argv[1], argv[2]);
    printf("message_tags: %d checks, %d failed\n", checks, fails);
    return fails != 0;
}
