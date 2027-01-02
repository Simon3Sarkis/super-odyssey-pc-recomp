// fsp-srv: RomFS as a raw storage image, save data and SD card backed by host directories.
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "../hle.h"
#include "../ipc.h"
#include "../mods.h"
#include "../paths.h"
#include "../romfs_read.h"
#include "../save_copy.h"
#include "../settings.h"

#define FS_PATH_NOT_FOUND MAKE_RESULT(2, 1)
#define FS_PATH_EXISTS MAKE_RESULT(2, 2)
#define FS_TARGET_LOCKED MAKE_RESULT(2, 7)
#define FS_NOT_EMPTY MAKE_RESULT(2, 8)
#define FS_INVALID_HANDLE 0xE401  // (runtime/kernel.c R_INVALID_HANDLE: ipc.c's answer for a handle that isn't one)

static const char *g_save_dir;  // the save files' folder, chosen once per start (fs_save_dir)
static int romfs_fd = -1;

// ------------------------------------------------------------------ RomFS file index (offset -> path)
typedef struct StandIn StandIn;  // (stand_ins)
typedef struct { uint64_t start, size; char *path; int fd; const uint8_t *mem; uint8_t *owned; StandIn *stand_in; } Overlay;  // (owned: mem to free)
// in-image patches (copies of RomFS tables with changes): header, dir meta, file hash, file meta
typedef struct { uint64_t off, size; uint8_t *data; } Patch;
static Patch patches[12];
static int npatches;
static Overlay *ov;
static int ov_n, ov_cap;
static uint8_t *ov_meta;
static uint64_t ov_meta_off, ov_meta_size, ov_end;
// Lets the runtime see which game files are being streamed (e.g. which level is loading).
typedef struct { uint64_t off, size; char *path; uint32_t meta; } RomFile;
static RomFile *rom_files;
static int rom_nfiles;
static uint64_t rom_data_off;

static void stand_in_free(StandIn *s);
// (objects and their host handles, below: closes the IFile / IDirectory handles a reboot would otherwise leak)
static void hostobjs_close_all(void);

// Reboot: the index / overlay is built again when the game opens the RomFS again.
RT_ON_RESET(fs_reset) {
    hostobjs_close_all();  // (their Services are leaked by kernel_reset, so no on_close runs for them)
    for (int i = 0; i < ov_n; i++) {
        if (ov[i].fd >= 0) close(ov[i].fd);
        free(ov[i].path);
        free(ov[i].owned);
        stand_in_free(ov[i].stand_in);
    }
    for (int i = 0; i < npatches; i++) free(patches[i].data);  // (ov_meta and the extended table are among these)
    for (int i = 0; i < rom_nfiles; i++) free(rom_files[i].path);
    free(ov), free(rom_files);
    ov = NULL, ov_n = ov_cap = 0;
    ov_meta = NULL, ov_meta_off = ov_meta_size = ov_end = 0;
    npatches = 0;
    rom_files = NULL, rom_nfiles = 0, rom_data_off = 0;
    if (romfs_fd >= 0) close(romfs_fd);
    romfs_fd = -1;
    g_save_dir = NULL;
}

static int rom_cmp(const void *a, const void *b) {
    const RomFile *x = a, *y = b;
    return x->off < y->off ? -1 : x->off > y->off;
}

static void rom_dir_path(const uint8_t *dmeta, uint32_t dsize, uint32_t dir, char *out, size_t cap) {
    char parts[16][256];
    int n = 0;
    while (dir != 0 && dir < dsize && n < 16) {  // root (offset 0) has an empty name
        uint32_t parent, namelen;
        memcpy(&parent, dmeta + dir, 4);
        memcpy(&namelen, dmeta + dir + 0x14, 4);
        if (namelen > 255) namelen = 255;
        memcpy(parts[n], dmeta + dir + 0x18, namelen);
        parts[n][namelen] = 0;
        n++;
        dir = parent;
    }
    out[0] = 0;
    for (int i = n - 1; i >= 0; i--) { strlcat(out, parts[i], cap); strlcat(out, "/", cap); }
}

// ---- files a mod ADDS (names the game's RomFS doesn't have). The game parses the
// RomFS tables itself, so they're extended: a copy of the file-meta table with the new entries appended (linked
// into their directory's file list and the name hash buckets) is placed past the end of the image, the header,
// directory table and hash table are patched to match. A directory the game's RomFS doesn't have is made: appended to a
// copy of the directory table (then also past the end of the image), linked into its parent's and the directory hash's
// lists (a code mod's own folders: SMOO-Plus' OnlineData/, DebugData/Font/).
static uint32_t romfs_hash(uint32_t parent, const char *name, uint32_t len) {
    uint32_t hash = parent ^ 123456789;
    for (uint32_t i = 0; i < len; i++) { hash = (hash >> 5) | (hash << 27); hash ^= (uint8_t)name[i]; }
    return hash;
}

// directory entry offset for "a/b/c" (NULL-terminated walk from the root, offset 0), -1 if missing
static int64_t dir_lookup(const uint8_t *dm, uint64_t dsz, const char *path) {
    uint32_t cur = 0;
    char buf[1024];
    strlcpy(buf, path, sizeof buf);
    for (char *tok = strtok(buf, "/"); tok; tok = strtok(NULL, "/")) {
        uint32_t child;
        memcpy(&child, dm + cur + 8, 4);
        while (child != 0xFFFFFFFFu && child + 0x18 <= dsz) {
            uint32_t nl;
            memcpy(&nl, dm + child + 0x14, 4);
            // (case-insensitive: a mod made on Windows may spell a folder differently from the game)
            if (nl == strlen(tok) && !strncasecmp((const char *)dm + child + 0x18, tok, nl)) break;
            memcpy(&child, dm + child + 4, 4);
        }
        if (child == 0xFFFFFFFFu || child + 0x18 > dsz) return -1;
        cur = child;
    }
    return cur;
}

// The directory "a/b/c" in the table dm (dlen bytes used, room for more): made where missing - a new entry at the
// table's end, first among its parent's child directories and in its hash bucket (dh: the directory hash table, nb
// buckets). Its offset; -1 if a name is too long or there is no room.
static int64_t dir_ensure(uint8_t *dm, uint64_t *dlen, uint64_t dcap, uint8_t *dh, uint32_t nb, const char *path) {
    uint32_t cur = 0;
    char buf[1024];
    strlcpy(buf, path, sizeof buf);
    for (char *tok = strtok(buf, "/"); tok; tok = strtok(NULL, "/")) {
        uint32_t child, nl = (uint32_t)strlen(tok);
        memcpy(&child, dm + cur + 8, 4);
        while (child != 0xFFFFFFFFu && child + 0x18 <= *dlen) {
            uint32_t l;
            memcpy(&l, dm + child + 0x14, 4);
            if (l == nl && !strncasecmp((const char *)dm + child + 0x18, tok, nl)) break;
            memcpy(&child, dm + child + 4, 4);
        }
        if (child == 0xFFFFFFFFu || child + 0x18 > *dlen) {  // (missing: made)
            uint64_t size = 0x18 + ((nl + 3) & ~3u);
            if (nl > 255 || *dlen + size > dcap) return -1;
            uint32_t at = (uint32_t)*dlen, sibling, none = 0xFFFFFFFFu, bucket = romfs_hash(cur, tok, nl) % nb, next;
            memcpy(&sibling, dm + cur + 8, 4);
            memcpy(&next, dh + 4 * bucket, 4);
            memset(dm + at, 0, size);
            memcpy(dm + at, &cur, 4);             // parent
            memcpy(dm + at + 4, &sibling, 4);     // next sibling: the parent's first child before
            memcpy(dm + at + 8, &none, 4);        // first child directory
            memcpy(dm + at + 0xC, &none, 4);      // first file
            memcpy(dm + at + 0x10, &next, 4);     // next in the hash bucket
            memcpy(dm + at + 0x14, &nl, 4);
            memcpy(dm + at + 0x18, tok, nl);
            memcpy(dm + cur + 8, &at, 4);
            memcpy(dh + 4 * bucket, &at, 4);
            *dlen += size;
            child = at;
        }
        cur = child;
    }
    return cur;
}

// RomFS mods (runtime/mods.c: the folders in mods/ in the data root, paths as in the game's RomFS): their files replace
// the game's, new ones are added; the game's own image is never changed.
typedef struct { char rel[1024]; char host[1400]; uint64_t size; int mod; uint8_t *mem; } NewFile;  // (mem: built here)

// ---- a mod's loose files as an archive (mods.h ModFile.unpacked: romfs/ObjectData/Mario.szs/ holding Mario.bfres, ...)
// A model or stage mod usually changes one or two files of an archive; a folder of just those files keeps the mod small,
// leaves the rest of the game's archive as it is in the player's version, and lets two tools' outputs sit side by side
// without repacking. The folder's files (any depth: "Sub/File.byml" in the archive) are read here.
typedef struct { SarcFile *f; int n, cap; } LooseFiles;

static void loose_walk(const char *dir, const char *rel, LooseFiles *lf) {
    char p[1800];
    snprintf(p, sizeof p, "%s%s%s", dir, rel[0] ? "/" : "", rel);
    DIR *d = opendir(p);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.') continue;
        char r2[1024], h2[1800];
        snprintf(r2, sizeof r2, "%s%s%s", rel, rel[0] ? "/" : "", e->d_name);
        snprintf(h2, sizeof h2, "%s/%s", dir, r2);
        struct stat sb;
        if (stat(h2, &sb)) continue;
        if (S_ISDIR(sb.st_mode)) { loose_walk(dir, r2, lf); continue; }
        int hf = open(h2, O_RDONLY);
        uint8_t *data = malloc(sb.st_size ? (size_t)sb.st_size : 1);
        bool ok = hf >= 0 && data && pread(hf, data, (size_t)sb.st_size, 0) == (ssize_t)sb.st_size;
        if (hf >= 0) close(hf);
        if (!ok || sb.st_size > 0xFFFFFFFFll) { LOG("[fs] mods: %s: can't be read, left out\n", h2); free(data); continue; }
        if (lf->n == lf->cap) { lf->cap = lf->cap ? lf->cap * 2 : 16; lf->f = realloc(lf->f, sizeof *lf->f * lf->cap); }
        lf->f[lf->n++] = (SarcFile){strdup(r2), data, (uint32_t)sb.st_size};
    }
    closedir(d);
}

// The archive for `rel` from the mod folder `host`: the game's copy (rf; NULL: the game has none) with the folder's files
// in it, Yaz0 as the game reads it. NULL: nothing to serve (logged). ODYSSEY_MOD_UNPACKED=0: such folders are left out.
static bool rom_code_is_v100(void);
static uint8_t *unpacked_archive(int fd, const RomFile *rf, const char *rel, const char *host, size_t *out_n) {
    const char *e = getenv("ODYSSEY_MOD_UNPACKED");
    if (e && !atoi(e)) { LOG("[fs] mods: %s: a folder of loose files, left out (ODYSSEY_MOD_UNPACKED=0)\n", rel); return NULL; }
    LooseFiles lf = {0};
    loose_walk(host, "", &lf);
    uint8_t *raw = NULL, *orig = NULL, *sarc = NULL, *res = NULL;
    size_t orig_n = 0, sarc_n = 0;
    if (rf) {
        raw = malloc(rf->size ? rf->size : 1);
        if (!raw || pread(fd, raw, rf->size, (off_t)rf->off) != (ssize_t)rf->size || !(orig = yaz0_decode(raw, rf->size, &orig_n)))
            LOG("[fs] mods: %s: the game's archive can't be read, the loose files left out\n", rel);
    }
    // (texts made for the other game version, as in a whole archive: mod_archive_fill)
    int tags = lf.n && strstr(rel, "/MessageData/") && game_is_odyssey() ? loose_message_tags(lf.f, lf.n, rom_code_is_v100()) : 0;
    if (tags) LOG("[fs] mods: %s: %d name tags renumbered (texts made for another game version)\n", rel, tags);
    int replaced = 0;
    uint32_t align = 4;
    if (lf.n && (!rf || orig)) sarc = sarc_with_files(orig, orig_n, lf.f, lf.n, &sarc_n, &replaced, &align);
    if (sarc) {
        // Yaz0's header bytes 8..15: the game's own (its data alignment: the buffer the game decompresses into), else -
        // or when a model or texture came into an archive that had none (0x80) - the largest a file needs: a texture in
        // a buffer without it fails to load
        uint8_t like[16] = {0};
        if (raw) memcpy(like, raw, 16);
        uint32_t have = (uint32_t)like[8] << 24 | (uint32_t)like[9] << 16 | (uint32_t)like[10] << 8 | like[11];
        if (!raw || (have && have < 0x1000 && align > 0x1000))
            like[8] = (uint8_t)(align >> 24), like[9] = (uint8_t)(align >> 16), like[10] = (uint8_t)(align >> 8), like[11] = (uint8_t)align;
        res = yaz0_store(sarc, sarc_n, like, out_n);
        LOG("[fs] mods: %s: loose files packed - %d replaced, %d added%s\n", rel, replaced, lf.n - replaced,
            rf ? "" : " (a new archive)");
    } else if (!lf.n) LOG("[fs] mods: %s: an empty folder, left out\n", rel);
    else if (!rf || orig) LOG("[fs] mods: %s: the game's archive isn't one this can add files to, the loose files left out\n", rel);
    for (int i = 0; i < lf.n; i++) free((char *)lf.f[i].name), free((uint8_t *)lf.f[i].data);
    free(lf.f), free(sarc), free(orig), free(raw);
    return res;
}

// the mod files that replace none of the game's (mf[i].used: one that does)
static void add_new_files(int fd, const uint64_t *h, const uint8_t *dmeta, uint64_t dsz, uint64_t fsz,
                          const ModFile *mf, int nmf) {
    int n = 0;
    for (int i = 0; i < nmf; i++) n += !mf[i].used;
    if (!n) return;
    NewFile *nf = malloc(sizeof *nf * n);
    n = 0;
    for (int i = 0; i < nmf; i++) {
        if (mf[i].used) continue;
        strlcpy(nf[n].rel, mf[i].rel, sizeof nf[n].rel);
        strlcpy(nf[n].host, mf[i].host, sizeof nf[n].host);
        nf[n].size = mf[i].size, nf[n].mod = mf[i].mod, nf[n].mem = NULL;
        if (mf[i].unpacked) {  // (an archive the game hasn't: made of the loose files alone)
            size_t sz = 0;
            if (!(nf[n].mem = unpacked_archive(fd, NULL, mf[i].rel, mf[i].host, &sz))) { mods_tally(mf[i].mod, MOD_SKIPPED); continue; }
            nf[n].size = sz;
        }
        n++;
    }
    if (!n) { free(nf); return; }
    rom_files = realloc(rom_files, sizeof(RomFile) * (rom_nfiles + n));
    uint64_t hoff = h[5], hsz = h[6], dhoff = h[1], dhsz = h[2];
    uint64_t dcap = dsz, dlen = dsz;
    for (int i = 0; i < n; i++) dcap += strlen(nf[i].rel) + 0x1C * 16;  // (room for the directories it may need)
    uint8_t *dcopy = malloc(dcap), *hcopy = malloc(hsz), *head = malloc(0x50), *dhcopy = malloc(dhsz);
    memcpy(dcopy, dmeta, dsz);
    if (pread(fd, hcopy, hsz, (off_t)hoff) != (ssize_t)hsz || pread(fd, head, 0x50, 0) != 0x50 ||
        pread(fd, dhcopy, dhsz, (off_t)dhoff) != (ssize_t)dhsz)
        return;
    // the directories the new files need that the game's RomFS doesn't have
    int new_dirs = 0;
    for (int i = 0; i < n; i++) {
        char dirp[1024];
        strlcpy(dirp, nf[i].rel, sizeof dirp);
        char *slash = strrchr(dirp, '/');
        if (!slash) continue;
        *slash = 0;
        if (dir_lookup(dcopy, dlen, dirp) >= 0) continue;
        if (dir_ensure(dcopy, &dlen, dcap, dhcopy, (uint32_t)(dhsz / 4), dirp) >= 0) {
            LOG("[fs] mod directory %s: made (the game's RomFS hasn't one)\n", dirp);
            new_dirs++;
        }
    }
    // the file-meta table to extend: the override-patched copy if there is one
    const uint8_t *base_meta = ov_meta;
    uint8_t *tmp = NULL;
    if (!base_meta) { tmp = malloc(fsz); pread(fd, tmp, fsz, (off_t)h[7]); base_meta = tmp; }
    uint64_t extra = 0;
    for (int i = 0; i < n; i++) {
        const char *name = strrchr(nf[i].rel, '/');
        name = name ? name + 1 : nf[i].rel;
        extra += 0x20 + ((strlen(name) + 3) & ~3u);
    }
    uint64_t nsz = fsz + extra;
    uint8_t *meta = calloc(1, nsz);
    memcpy(meta, base_meta, fsz);
    free(tmp);
    if (!ov_end) {
        struct stat rs;
        fstat(fd, &rs);
        ov_end = (rs.st_size + 0xF) & ~0xFull;
    }
    uint64_t meta_at = ov_end;  // the new table first, then (with new directories) the directory table, then the data
    uint64_t dmeta_at = (meta_at + nsz + 0xF) & ~0xFull;
    uint64_t data_at = new_dirs ? (dmeta_at + dlen + 0xF) & ~0xFull : dmeta_at;
    uint32_t nb = (uint32_t)(hsz / 4);
    uint64_t o = fsz;
    int added = 0;
    for (int i = 0; i < n; i++) {
        char dirp[1024];
        strlcpy(dirp, nf[i].rel, sizeof dirp);
        char *slash = strrchr(dirp, '/');
        const char *name = slash ? slash + 1 : nf[i].rel;
        if (slash) *slash = 0; else dirp[0] = 0;
        int64_t dir = dir_lookup(dcopy, dlen, dirp);
        if (dir < 0) {
            LOG("[fs] mod file %s: directory not in the game's RomFS, skipped\n", nf[i].rel);
            mods_tally(nf[i].mod, MOD_SKIPPED);
            free(nf[i].mem);
            continue;
        }
        mods_tally(nf[i].mod, MOD_ADDED);
        uint32_t nl = (uint32_t)strlen(name), d32 = (uint32_t)dir, entry = (uint32_t)o, child;
        memcpy(&child, dcopy + dir + 0xC, 4);  // dir's first file -> becomes our sibling
        uint64_t rel = data_at - rom_data_off, size = nf[i].size;
        uint32_t bucket = romfs_hash(d32, name, nl) % nb, prev;
        memcpy(&prev, hcopy + 4 * bucket, 4);
        memcpy(meta + o, &d32, 4);
        memcpy(meta + o + 4, &child, 4);
        memcpy(meta + o + 8, &rel, 8);
        memcpy(meta + o + 0x10, &size, 8);
        memcpy(meta + o + 0x18, &prev, 4);
        memcpy(meta + o + 0x1C, &nl, 4);
        memcpy(meta + o + 0x20, name, nl);
        memcpy(dcopy + dir + 0xC, &entry, 4);
        memcpy(hcopy + 4 * bucket, &entry, 4);
        o += 0x20 + ((nl + 3) & ~3u);
        if (ov_n == ov_cap) { ov_cap = ov_cap ? ov_cap * 2 : 256; ov = realloc(ov, sizeof *ov * ov_cap); }
        ov[ov_n++] = (Overlay){data_at, size, nf[i].mem ? NULL : strdup(nf[i].host), -1, nf[i].mem, nf[i].mem};
        rom_files[rom_nfiles++] = (RomFile){data_at, size, strdup(nf[i].rel), entry};
        data_at = (data_at + size + 0xF) & ~0xFull;
        added++;
    }
    // the new tables go before the new data (keep the overlay list sorted by start)
    int tables = new_dirs ? 2 : 1;
    while (ov_n + tables > ov_cap) { ov_cap = ov_cap ? ov_cap * 2 : 256; ov = realloc(ov, sizeof *ov * ov_cap); }
    memmove(ov + (ov_n - added) + tables, ov + (ov_n - added), sizeof *ov * added);
    ov[ov_n - added] = (Overlay){meta_at, nsz, NULL, -1, meta};
    if (new_dirs) ov[ov_n - added + 1] = (Overlay){dmeta_at, dlen, NULL, -1, dcopy};
    ov_n += tables;
    ov_end = data_at;
    uint64_t fmeta_off = meta_at, fmeta_size = o;
    memcpy(head + 7 * 8, &fmeta_off, 8);
    memcpy(head + 8 * 8, &fmeta_size, 8);
    if (new_dirs) {  // (the directory table moved past the image: it grew; its hash table changed in place)
        memcpy(head + 3 * 8, &dmeta_at, 8);
        memcpy(head + 4 * 8, &dlen, 8);
        patches[npatches++] = (Patch){dhoff, dhsz, dhcopy};
    } else {
        patches[npatches++] = (Patch){h[3], dsz, dcopy};
        free(dhcopy);
    }
    patches[npatches++] = (Patch){0, 0x50, head};
    patches[npatches++] = (Patch){hoff, hsz, hcopy};
    free(nf);
    LOG("[fs] mods: %d new romfs files\n", added);
}

static int rom_update_files;  // (rom_index: files only an update's romfs has)

// Odyssey 1.0.0's game code with an update's game files (a romfs that isn't 1.0.0's: a dump with the update merged
// in, or 1.4.1's romfs next to 1.0.0's exefs). The code and its data don't match, and the game breaks where they
// differ: TitleMenuScene::exeAppear (1.0.0) waits for the menu layout's "Boot" animation, which later versions'
// Menu.szs doesn't have (BootAppear / BootWait / BootEnd instead), so it asks about the title Mario's animation one
// tick into the title, before it has one: a null read in al::AnimPlayerSkl::isSklAnimEnd (exception at 0x8; a
// 0.5.2 crash report, docs/crash-title-100-mixed-files.md). Said once, before the game runs, instead.
static bool rom_code_is_v100(void) {
    static const uint8_t v100[8] = {0x3c, 0xa1, 0x2d, 0xfa, 0xaf, 0x9c, 0x82, 0xda};
    const Module *main = loader_module("main");
    return game_is_odyssey() && main && !memcmp(main->build_id, v100, sizeof v100);
}

static void rom_check_version(void) {
    if (!rom_code_is_v100() || !rom_update_files) return;
    if (getenv("ODYSSEY_ALLOW_MIXED_FILES")) {  // (tests)
        LOG("[fs] 1.0.0 game code with an update's game files (ODYSSEY_ALLOW_MIXED_FILES: going on)\n");
        return;
    }
    char msg[900];
    snprintf(msg, sizeof msg,
             "The game files don't match: the game code (exefs) is Super Mario Odyssey 1.0.0, but its romfs holds files "
             "of a later update (%d files; 1.0.0's romfs has 4,636). The game crashes at the title screen this way.\n\n"
             "Extract the game again from one version: the base game 1.0.0 alone, or 1.4.1 (the base game with the 1.4.1 "
             "update applied, code and romfs).\n\nThen delete the folder \"extracted\" in %s and start Super Odyssey PC "
             "Recomp again: the setup asks for the game files again, and builds the game code (a code mod on: it needs "
             "1.0.0, so it doesn't run with 1.4.1).",
             rom_nfiles, rt_data_root());
    rt_fail(msg);
}

// A mod's archive (.szs) missing files the game's own copy has: those files from the game's copy (romfs_read.c,
// sarc_fill_missing) - a mod made for another game version, such as the JumpManClub Brasil translation on 1.0.0
// (no SelectBalloonListParts.msbt: a crash at start-up). NULL: the mod's file as it is. ODYSSEY_MOD_ARCHIVE_FILL=0: off.
static uint8_t *mod_archive_fill(int fd, const RomFile *rf, const ModFile *m, size_t *out_n) {
    static int on = -1;
    if (on < 0) { const char *e = getenv("ODYSSEY_MOD_ARCHIVE_FILL"); on = !e || atoi(e) != 0; }
    size_t pl = strlen(rf->path);
    if (!on || pl < 4 || strcasecmp(rf->path + pl - 4, ".szs") || m->size > (64u << 20) || rf->size > (64u << 20)) return NULL;
    // (the game's text and layout archives only, where a translation made for another game version lacks files the game
    // needs. A model's or a stage's archive stays as the mod made it: a mod may leave a file out on purpose - #124's
    // InitDitherAnim taken out of a model came back from the game's copy. ODYSSEY_MOD_ARCHIVE_FILL=all: every archive)
    static int all = -1;
    if (all < 0) { const char *e = getenv("ODYSSEY_MOD_ARCHIVE_FILL"); all = e && !strcmp(e, "all"); }
    const char *p = rf->path[0] == '/' ? rf->path + 1 : rf->path;
    if (!all && strncasecmp(p, "LocalizedData/", 14) && strncasecmp(p, "LayoutData/", 11)) return NULL;
    uint8_t *mraw = malloc(m->size ? m->size : 1), *oraw = malloc(rf->size ? rf->size : 1), *res = NULL;
    int hf = open(m->host, O_RDONLY);
    bool ok = hf >= 0 && pread(hf, mraw, m->size, 0) == (ssize_t)m->size && pread(fd, oraw, rf->size, (off_t)rf->off) == (ssize_t)rf->size;
    if (hf >= 0) close(hf);
    size_t mn = 0, odn = 0, sn = 0;
    uint8_t *md = ok ? yaz0_decode(mraw, m->size, &mn) : NULL, *od = md ? yaz0_decode(oraw, rf->size, &odn) : NULL;
    int added = 0, tags = od && strstr(p, "/MessageData/") && game_is_odyssey() ? sarc_message_tags(md, mn, rom_code_is_v100()) : 0;
    uint8_t *sarc = od ? sarc_fill_missing(md, mn, od, odn, &sn, &added) : NULL;
    if (tags) LOG("[fs] mods: %s: %d name tags renumbered (texts made for another game version)\n", rf->path, tags);
    if (tags && !sarc) res = yaz0_store(md, mn, mraw, out_n);
    if (sarc) {
        res = yaz0_store(sarc, sn, mraw, out_n);
        LOG("[fs] mods: %s: %d file%s from the game's own copy (not in the mod's: made for another game version)\n",
            rf->path, added, added == 1 ? "" : "s");
    }
    free(sarc), free(od), free(md), free(oraw), free(mraw);
    return res;
}

// The data of file `i` replaced: its entry in the file-meta table (in a copy) points past the end of the image, where
// `mem` (owned from here on) or, NULL, the host file `path` is served from.
static void rom_replace(int fd, const uint8_t *fmeta, uint64_t foff, uint64_t fsz, int i, uint8_t *mem, const char *path, uint64_t size) {
    if (!ov_meta) {
        ov_meta = malloc(fsz);
        memcpy(ov_meta, fmeta, fsz);
        ov_meta_off = foff;
        ov_meta_size = fsz;
        struct stat rs;
        fstat(fd, &rs);
        ov_end = (rs.st_size + 0xF) & ~0xFull;
    }
    uint64_t rel = ov_end - rom_data_off;
    memcpy(ov_meta + rom_files[i].meta + 8, &rel, 8);
    memcpy(ov_meta + rom_files[i].meta + 0x10, &size, 8);
    if (ov_n == ov_cap) { ov_cap = ov_cap ? ov_cap * 2 : 256; ov = realloc(ov, sizeof *ov * ov_cap); }
    ov[ov_n++] = (Overlay){ov_end, size, mem || !path ? NULL : strdup(path), -1, mem, mem};
    ov_end = (ov_end + size + 0xF) & ~0xFull;
}

// Shadow distance High and up: from some 60 m on the game shows people as simpler stand-ins (ObjectData/<X>Low: New Donk
// City, Shiveria) that aren't on its list of what casts a shadow (their InitExecutor.byml lacks the drawer the full model
// <X> has). Such a stand-in gets the full model's list, out of the player's own game files. Characters only: the city's
// buildings have stand-ins too, but the full ones' list asks for a collision theirs lack, and the game stops there.
// Each has room in the file table from the start; which of the two archives it is, is decided when the game reads it: the
// setting applies from the next area loaded. A mod that brings the stand-in keeps its own. ODYSSEY_FAR_SHADOWS=0/1
// overrides the setting (tests).
struct StandIn {
    char *path;
    uint64_t off, size, full_off, full_size, room;  // (in the image: the stand-in's archive, the full model's)
    uint8_t *made;                                  // the changed archive, from the first read that wants it
    size_t made_n;
    bool tried, casts;
};
enum { STAND_IN_LIST = 32768 };  // (room for the longer list, and for the archive aligned anew: 8 KB in the game's)
static uint8_t *rom_archive(int fd, uint64_t off, uint64_t size, uint8_t head[16], size_t *n) {
    uint8_t *raw = malloc(size), *d = NULL;
    if (raw && size > 16 && pread(fd, raw, size, (off_t)off) == (ssize_t)size) {
        memcpy(head, raw, 16);
        d = yaz0_decode(raw, size, n);
    }
    free(raw);
    return d;
}
static bool lists_shadow(const uint8_t *byml, size_t n) {
    static const char drawer[] = "デプスシャドウ[キャラクター]";  // (the game's name for it: depth shadow [character])
    for (size_t i = 0; i + sizeof drawer - 1 <= n; i++) if (!memcmp(byml + i, drawer, sizeof drawer - 1)) return true;
    return false;
}
static void stand_in_make(int fd, StandIn *s) {
    uint8_t head[16], other[16], *res = NULL;
    size_t low_n = 0, full_n = 0, old_n = 0, list_n = 0, sarc_n = 0, res_n = 0;
    uint8_t *low = rom_archive(fd, s->off, s->size, head, &low_n), *full = rom_archive(fd, s->full_off, s->full_size, other, &full_n);
    const uint8_t *old = low ? sarc_find(low, low_n, "InitExecutor.byml", &old_n) : NULL;
    const uint8_t *list = full ? sarc_find(full, full_n, "InitExecutor.byml", &list_n) : NULL;
    if (old && list && !lists_shadow(old, old_n) && lists_shadow(list, list_n)) {
        SarcFile f = {"InitExecutor.byml", list, (uint32_t)list_n};
        int replaced = 0;
        uint32_t align = 4;
        uint8_t *sarc = sarc_with_files(low, low_n, &f, 1, &sarc_n, &replaced, &align);
        if (sarc && replaced == 1) res = yaz0_store(sarc, sarc_n, head, &res_n);
        free(sarc);
        if (res && res_n > s->room) free(res), res = NULL;
        LOG("[fs] shadow distance: %s %s\n", s->path, res ? "casts a shadow" : "can't be changed, left as it is");
    }
    free(low), free(full);
    s->made = res, s->made_n = res_n;
}
static void stand_in_free(StandIn *s) { if (s) free(s->path), free(s->made), free(s); }
static ssize_t stand_in_read(int fd, StandIn *s, uint8_t *dst, uint64_t n, uint64_t in) {
    static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
    pthread_mutex_lock(&lock);
    if (!in) {  // (decided at its start, so that the rest of the same read is the same file)
        const char *e = getenv("ODYSSEY_FAR_SHADOWS");
        s->casts = e && *e ? atoi(e) != 0 : g_settings.shadow_distance > 0;
        if (s->casts && !s->tried) s->tried = true, stand_in_make(fd, s);
    }
    bool made = s->casts && s->made;
    pthread_mutex_unlock(&lock);
    uint64_t size = made ? s->made_n : s->size;
    if (in >= size) return 0;
    if (n > size - in) n = size - in;
    if (!made) return pread(fd, dst, n, (off_t)(s->off + in));
    memcpy(dst, s->made + in, n);
    return (ssize_t)n;
}
static void stand_ins(int fd, const uint8_t *fmeta, uint64_t foff, uint64_t fsz, ModFile *mf, int nmf) {
    if (!game_is_odyssey()) return;
    static const char dir[] = "ObjectData/", end[] = "Low.szs";
    for (int i = 0, n = rom_nfiles; i < n; i++) {
        const char *p = rom_files[i].path;
        size_t l = strlen(p);
        uint8_t h[16];
        if (strncmp(p, dir, sizeof dir - 1) || l < sizeof dir + sizeof end || strcmp(p + l - (sizeof end - 1), end) || (nmf && mods_find(mf, nmf, p))) continue;
        int full = 0;
        while (full < n && (strncmp(rom_files[full].path, p, l - (sizeof end - 1)) || strcmp(rom_files[full].path + l - (sizeof end - 1), ".szs"))) full++;
        if (full == n || rom_files[i].size < 16 || pread(fd, h, sizeof h, (off_t)rom_files[i].off) != (ssize_t)sizeof h || memcmp(h, "Yaz0", 4)) continue;
        uint64_t raw = ((uint64_t)h[4] << 24 | h[5] << 16 | h[6] << 8 | h[7]) + STAND_IN_LIST, room = 16 + raw + (raw + 7) / 8;
        StandIn *s = calloc(1, sizeof *s);
        *s = (StandIn){.path = strdup(p), .off = rom_files[i].off, .size = rom_files[i].size, .full_off = rom_files[full].off,
                       .full_size = rom_files[full].size, .room = room > rom_files[i].size ? room : rom_files[i].size};
        rom_replace(fd, fmeta, foff, fsz, i, NULL, NULL, s->room);
        ov[ov_n - 1].stand_in = s;
    }
}

static void rom_index(int fd) {
    uint64_t h[10];
    if (pread(fd, h, sizeof h, 0) != (ssize_t)sizeof h) return;
    // header: size, dir hash (off,size), dir meta (off,size), file hash (off,size), file meta (off,size), data off
    uint64_t doff = h[3], dsz = h[4], foff = h[7], fsz = h[8];
    rom_data_off = h[9];
    uint8_t *dmeta = malloc(dsz), *fmeta = malloc(fsz);
    if (pread(fd, dmeta, dsz, (off_t)doff) != (ssize_t)dsz || pread(fd, fmeta, fsz, (off_t)foff) != (ssize_t)fsz) return;
    int cap = 4096;
    rom_files = malloc(sizeof(RomFile) * cap);
    for (uint64_t o = 0; o + 0x20 <= fsz;) {
        uint32_t parent, namelen;
        uint64_t data, size;
        memcpy(&parent, fmeta + o, 4);
        memcpy(&data, fmeta + o + 8, 8);
        memcpy(&size, fmeta + o + 0x10, 8);
        memcpy(&namelen, fmeta + o + 0x1C, 4);
        char dir[1024], name[256];
        rom_dir_path(dmeta, (uint32_t)dsz, parent, dir, sizeof dir);
        uint32_t nl = namelen > 255 ? 255 : namelen;
        memcpy(name, fmeta + o + 0x20, nl);
        name[nl] = 0;
        if (rom_nfiles == cap) { cap *= 2; rom_files = realloc(rom_files, sizeof(RomFile) * cap); }
        char *path = malloc(strlen(dir) + nl + 1);
        strcpy(path, dir);
        strcat(path, name);
        rom_files[rom_nfiles++] = (RomFile){rom_data_off + data, size, path, (uint32_t)o};
        // (files an update added: 1.4.1 has 336 files 1.0.0 doesn't, 1.0.0 none 1.4.1 doesn't - rom_check_version)
        if (!strcmp(path, "EffectData/EffectPtclPatch.szs") || !strcmp(path, "EventData/BalloonGame.szs")) rom_update_files++;
        o += 0x20 + ((namelen + 3) & ~3u);
    }
    // Mods: replacement files are served from their mod's folder. The file-meta table is patched (in a copy) to point
    // them at data appended past the end of the image; reads there go to host files.
    ModFile *mf = NULL;
    int nmf = mods_files(&mf), replaced = 0;
    for (int i = 0; nmf && i < rom_nfiles; i++) {
        ModFile *m = mods_find(mf, nmf, rom_files[i].path);
        if (!m) continue;
        m->used = true;
        size_t merged_n = 0;
        uint8_t *merged = m->unpacked ? unpacked_archive(fd, &rom_files[i], rom_files[i].path, m->host, &merged_n)
                                      : mod_archive_fill(fd, &rom_files[i], m, &merged_n);
        if (m->unpacked && !merged) { mods_tally(m->mod, MOD_SKIPPED); continue; }  // (the game's own copy stays)
        mods_tally(m->mod, MOD_REPLACED);
        replaced++;
        rom_replace(fd, fmeta, foff, fsz, i, merged, m->host, merged ? merged_n : m->size);
    }
    if (replaced) LOG("[fs] mods: %d romfs files replaced\n", replaced);
    stand_ins(fd, fmeta, foff, fsz, mf, nmf);
    if (ov_meta) { patches[npatches++] = (Patch){ov_meta_off, ov_meta_size, ov_meta}; }
    add_new_files(fd, h, dmeta, dsz, fsz, mf, nmf);
    mods_files_free(mf, nmf);
    qsort(rom_files, rom_nfiles, sizeof *rom_files, rom_cmp);
    free(dmeta);
    free(fmeta);
    LOG("[fs] romfs index: %d files\n", rom_nfiles);
    // Odyssey 1.0.0's RomFS has 4,636 files (5.2 GB). A player's had 1,247 (1.2 GB: an update's RomFS, which holds only
    // the files it changes) and the game stopped at boot (sead::PrimitiveDrawMgrNvn, a file it needs missing).
    if (game_is_odyssey() && rom_nfiles < 4000) {
        char msg[700];
        snprintf(msg, sizeof msg,
                 "The game files are incomplete: their romfs has %d files, Super Mario Odyssey 1.0.0's has 4,636 "
                 "(5.2 GB).\n\nThis is probably the romfs of an update (it holds only the files the update changes). "
                 "Extract the base game, version 1.0.0 (or 1.4.1 with the update applied).\n\nThen delete the folder \"extracted\" in %s "
                 "and start Super Odyssey PC Recomp again: the setup asks for the game files again.",
                 rom_nfiles, rt_data_root());
        rt_fail(msg);
    }
    rom_check_version();
}

// Virtual RomFS image read: original bytes, with the patched file table and appended replacement files.
static ssize_t romfs_read(int fd, uint8_t *dst, uint64_t size, uint64_t off) {
    if (!ov_n) return pread(fd, dst, size, (off_t)off);
    uint64_t done = 0;
    while (done < size) {
        uint64_t o = off + done, n = size - done;
        if (o >= ov[0].start) {  // appended region (ov[].start is monotonically increasing: binary search)
            int lo = 0, hi = ov_n;
            while (lo + 1 < hi) {
                int mid = (lo + hi) >> 1;
                if (ov[mid].start <= o) lo = mid; else hi = mid;
            }
            int i = (o >= ov[lo].start && o < ov[lo].start + ((ov[lo].size + 0xF) & ~0xFull)) ? lo : ov_n;
            if (i == ov_n) { memset(dst + done, 0, n); done += n; break; }
            uint64_t in = o - ov[i].start, avail = ((ov[i].size + 0xF) & ~0xFull) - in;
            if (n > avail) n = avail;
            ssize_t r;
            if (ov[i].mem) {  // in-memory blob (the extended file table)
                r = in < ov[i].size ? (ssize_t)(n < ov[i].size - in ? n : ov[i].size - in) : 0;
                memcpy(dst + done, ov[i].mem + in, (size_t)r);
            } else if (ov[i].stand_in) {
                r = stand_in_read(fd, ov[i].stand_in, dst + done, n, in);
            } else {
                static pthread_mutex_t ov_fd_lock = PTHREAD_MUTEX_INITIALIZER;
                int ofd = ov[i].fd;
                if (ofd < 0) {
                    pthread_mutex_lock(&ov_fd_lock);
                    if (ov[i].fd < 0 && ov[i].path) ov[i].fd = open(ov[i].path, O_RDONLY);
                    ofd = ov[i].fd;
                    pthread_mutex_unlock(&ov_fd_lock);
                }
                r = (ofd >= 0 && in < ov[i].size) ? pread(ofd, dst + done, n < ov[i].size - in ? n : ov[i].size - in, (off_t)in) : 0;
            }
            if (r < 0) r = 0;
            if ((uint64_t)r < n) memset(dst + done + r, 0, n - r);
        } else {
            if (o + n > ov[0].start) n = ov[0].start - o;
            ssize_t r = pread(fd, dst + done, n, (off_t)o);
            if (r < 0) r = 0;
            if ((uint64_t)r < n) memset(dst + done + r, 0, n - r);
            // overlay the patched tables (file meta, and with added files: header, dir meta, file hash)
            for (int k = 0; k < npatches; k++) {
                uint64_t a = o > patches[k].off ? o : patches[k].off;
                uint64_t b = o + n < patches[k].off + patches[k].size ? o + n : patches[k].off + patches[k].size;
                if (a < b) memcpy(dst + done + (a - o), patches[k].data + (a - patches[k].off), b - a);
            }
        }
        done += n;
    }
    return (ssize_t)done;
}

// Path of the RomFS file containing image offset `off` (NULL if none).
const char *romfs_file_at(uint64_t off) {
    int lo = 0, hi = rom_nfiles - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (off < rom_files[mid].off) hi = mid - 1;
        else if (off >= rom_files[mid].off + rom_files[mid].size) lo = mid + 1;
        else return rom_files[mid].path;
    }
    return NULL;
}

// ------------------------------------------------------------------ objects and their host handles
// Every object fs.c hands out keeps its host handle (an fd, a DIR) on the Service's state until the guest's last
// reference goes: runtime/ipc.c service_release calls on_close then. A close can come while a request on the object
// runs (a domain object's id closed from another session), so the state is not freed under that request: the request
// takes it (busy++), the close marks it (closed), and the last one out frees it.
typedef struct HostObj {
    int busy;     // requests using it now
    bool closed;  // the guest closed it: the last request frees it (or the close does, when none runs)
    struct HostObj *next;                 // every live object with a host handle (fs_reset closes them)
    void (*close_host)(struct HostObj *);  // closes the handle, leaving it -1 / NULL
} HostObj;

static pthread_mutex_t hostobj_lock = PTHREAD_MUTEX_INITIALIZER;
static HostObj *hostobjs;  // (guarded by hostobj_lock)

// A new IFile / IDirectory: tracked so an in-place reboot closes its host handle even though kernel_reset leaks the
// Service that owns it (no on_close then).
static void hostobj_track(HostObj *o, void (*close_host)(HostObj *)) {
    o->close_host = close_host;
    pthread_mutex_lock(&hostobj_lock);
    o->next = hostobjs;
    hostobjs = o;
    pthread_mutex_unlock(&hostobj_lock);
}

static void hostobj_untrack(HostObj *o) {
    pthread_mutex_lock(&hostobj_lock);
    for (HostObj **p = &hostobjs; *p; p = &(*p)->next)
        if (*p == o) {
            *p = o->next;
            break;
        }
    pthread_mutex_unlock(&hostobj_lock);
}

// Free a state no request uses any more (its host handle already closed, or closed here).
static void hostobj_free(HostObj *o, void (*free_state)(HostObj *)) {
    hostobj_untrack(o);
    free_state(o);
}

// A request takes its state for its length; NULL: the guest has closed the object.
static HostObj *hostobj_take(Service *s) {
    pthread_mutex_lock(&hostobj_lock);
    HostObj *o = s->state;
    if (o && !o->closed) o->busy++;
    else o = NULL;
    pthread_mutex_unlock(&hostobj_lock);
    return o;
}

// The end of a request: the last user of a closed object frees it.
static void hostobj_put(HostObj *o, void (*free_state)(HostObj *)) {
    pthread_mutex_lock(&hostobj_lock);
    bool free_now = --o->busy <= 0 && o->closed;
    pthread_mutex_unlock(&hostobj_lock);
    if (free_now) hostobj_free(o, free_state);
}

// on_close: no new request can take it; a request still inside frees it when it returns.
static void hostobj_close(Service *s, void (*free_state)(HostObj *)) {
    pthread_mutex_lock(&hostobj_lock);
    HostObj *o = s->state;
    s->state = NULL;
    bool free_now = false;
    if (o) {
        o->closed = true;
        free_now = o->busy == 0;
    }
    pthread_mutex_unlock(&hostobj_lock);
    if (free_now) hostobj_free(o, free_state);
}

// Reboot (RT_ON_RESET, after every guest thread stopped): close the host handles the objects still hold. The state
// itself stays allocated - a leaked Service still points at it - marked closed, so a later on_close frees it without
// closing the handle a second time (that fd number may be a new file's by then).
static void hostobjs_close_all(void) {
    pthread_mutex_lock(&hostobj_lock);
    for (HostObj *o = hostobjs; o; o = o->next) {
        if (o->closed) continue;
        o->closed = true;
        if (o->busy == 0 && o->close_host) o->close_host(o);  // (busy: that request's put closes it)
    }
    hostobjs = NULL;
    pthread_mutex_unlock(&hostobj_lock);
}

// ------------------------------------------------------------------ IStorage (raw RomFS image)
typedef struct { HostObj o; int fd; uint64_t size; } Storage;

// (the fd is romfs_fd, the service's own: fs_reset closes it, a Storage object never does)
static void storage_free(HostObj *o) { free(o); }

static void storage_close(Service *s) { hostobj_close(s, storage_free); }

static void storage(Service *s, IpcReq *req, IpcResp *resp) {
    Storage *st = (Storage *)hostobj_take(s);
    if (!st) {
        resp->result = FS_INVALID_HANDLE;  // (the guest closed it while this request ran)
        return;
    }
    switch (req->cmd) {
    case 0: {  // Read(offset, size) -> B buffer
        uint64_t off = IN(uint64_t, 0), size = IN(uint64_t, 8);
        IpcBuf *b = out_buf(req, 0);
        if (!b) { resp->result = MAKE_RESULT(2, 6001); break; }
        if (size > b->size) size = b->size;
        ssize_t n = romfs_read(st->fd, (uint8_t *)(uintptr_t)b->addr, size, off);
        if (n < 0) LOG("[fs] storage read failed at %llx: %s\n", off, strerror(errno));
        {
            const char *path = romfs_file_at(off);
            static const char *last;
            if (path && path != last) {
                last = path;
                if (getenv("ODYSSEY_LOG_FILES")) LOG("[fs] read %s\n", path);
            }
        }
        static uint64_t reads, bytes;
        reads++;
        bytes += size;
        if ((reads & (reads - 1)) == 0) LOG("[fs] romfs reads: %llu (%llu KB)\n", reads, bytes >> 10);
        break;
    }
    case 4: OUT(uint64_t, 0) = ov_n ? ov_end : st->size; resp_size(resp, 8); break;  // GetSize
    default: LOG("[fs] IStorage cmd %u (ok)\n", req->cmd);
    }
    hostobj_put(&st->o, storage_free);
}

static Service *open_romfs_storage(void) {
    if (romfs_fd < 0) {
        char path[1024];
        // extracted/romfs.bin (ODYSSEY_TEST_CRASH=missing-file, tests of the crash report: a name that isn't there)
        const char *test = getenv("ODYSSEY_TEST_CRASH");
        snprintf(path, sizeof path, "%s%s.bin", g_romfs_dir, test && !strcmp(test, "missing-file") ? "-missing" : "");
        romfs_fd = open(path, O_RDONLY);
        if (romfs_fd < 0) FATAL("cannot open %s (the game files: README.md)\n", path);
        rom_index(romfs_fd);
    }
    Storage *st = calloc(1, sizeof *st);
    st->fd = romfs_fd;
    struct stat sb;
    fstat(romfs_fd, &sb);
    st->size = sb.st_size;
    Service *svc = service_new("IStorage(romfs)", storage, st);
    svc->on_close = storage_close;
    return svc;
}

// ------------------------------------------------------------------ host-directory filesystem
typedef struct { HostObj o; char root[1024]; } HostFs;
typedef struct { HostObj o; int fd; char path[1100]; } HostFile;
typedef struct { HostObj o; DIR *d; char path[1024]; int mode; } HostDir;

static void hostfs_free(HostObj *o) { free(o); }  // (a path, no host handle)

static void hostfile_close_host(HostObj *o) {
    HostFile *f = (HostFile *)o;
    if (f->fd >= 0) close(f->fd);
    f->fd = -1;
}

static void hostdir_close_host(HostObj *o) {
    HostDir *d = (HostDir *)o;
    if (d->d) closedir(d->d);
    d->d = NULL;
}

static void hostfile_free(HostObj *o) {
    hostfile_close_host(o);
    free(o);
}

static void hostdir_free(HostObj *o) {
    hostdir_close_host(o);
    free(o);
}

static void hostfs_close(Service *s) { hostobj_close(s, hostfs_free); }

static void hostfile_close(Service *s) { hostobj_close(s, hostfile_free); }

static void hostdir_close(Service *s) { hostobj_close(s, hostdir_free); }

// tests/fs_hostfs_test.c and tests/win_fs_test.c drive these handlers directly and need the host fd the guest never
// sees, and the reboot hook (RT_ON_RESET's fs_reset is static).
int test_fs_file_fd(Service *s) {
    HostFile *f = s->state;
    return f ? f->fd : -1;
}

void test_fs_reset(void) { fs_reset(); }

static const char *in_path(IpcReq *req, int i) {
    if (i < req->nx) return (const char *)(uintptr_t)req->x[i].addr;
    if (i < req->na) return (const char *)(uintptr_t)req->a[i].addr;
    return "";
}

static void host_path(HostFs *fs, const char *p, char *out, size_t n) {
    snprintf(out, n, "%s%s%s", fs->root, p[0] == '/' ? "" : "/", p);
}

static uint32_t errno_result(void) {
    if (errno == ENOENT || errno == ENOTDIR) return FS_PATH_NOT_FOUND;
    if (errno == EEXIST) return FS_PATH_EXISTS;
    if (errno == ENOTEMPTY) return FS_NOT_EMPTY;
    // Windows reports a file still open elsewhere (or one it can't share) as EACCES on unlink / rename; the console
    // says the target is locked. A file the guest read and then deletes or rewrites answered the catch-all 0x1f4002,
    // which the SDK's nn::fs::DeleteFile turns into an abort. EPERM / EBUSY are the same case elsewhere.
    if (errno == EACCES || errno == EPERM || errno == EBUSY) return FS_TARGET_LOCKED;
    return MAKE_RESULT(2, 4000);
}

static void file(Service *s, IpcReq *req, IpcResp *resp) {
    HostFile *f = (HostFile *)hostobj_take(s);
    if (!f) {
        resp->result = FS_INVALID_HANDLE;  // (the guest closed it while this request ran)
        return;
    }
    switch (req->cmd) {
    case 0: {  // Read(option, offset, size) -> B
        int64_t off = IN(int64_t, 8), size = IN(int64_t, 16);
        IpcBuf *b = out_buf(req, 0);
        if ((uint64_t)size > b->size) size = (int64_t)b->size;
        ssize_t n = pread(f->fd, (void *)(uintptr_t)b->addr, (size_t)size, off);
        if (strstr(f->path, "savedata"))
            LOG("[save] read %s off %lld size %lld -> guest %llx\n", f->path, (long long)off, (long long)size, (unsigned long long)b->addr);
        OUT(int64_t, 0) = n < 0 ? 0 : n;
        resp_size(resp, 8);
        break;
    }
    case 1: {  // Write(option, offset, size) <- A
        int64_t off = IN(int64_t, 8), size = IN(int64_t, 16);
        IpcBuf *a = in_buf(req, 0);
        if (strstr(f->path, "savedata"))
            LOG("[save] write %s off %lld size %lld <- guest %llx\n", f->path, (long long)off, (long long)size, (unsigned long long)a->addr);
        if (pwrite(f->fd, (void *)(uintptr_t)a->addr, (size_t)size, off) < 0) resp->result = errno_result();
        break;
    }
    case 2: {  // Flush (save data: the game's autosave)
        uint64_t t0 = plat_now_ns();
        fsync(f->fd);
        uint64_t ms = (plat_now_ns() - t0) / 1000000;
        if (ms >= 20) LOG("[fs] flush %s took %llu ms\n", f->path, (unsigned long long)ms);
        break;
    }
    case 3: if (ftruncate(f->fd, IN(int64_t, 0))) resp->result = errno_result(); break;
    case 4: {
        struct stat sb;
        fstat(f->fd, &sb);
        OUT(int64_t, 0) = sb.st_size;
        resp_size(resp, 8);
        break;
    }
    default: LOG("[fs] IFile cmd %u (ok)\n", req->cmd);
    }
    hostobj_put(&f->o, hostfile_free);
}

static void directory(Service *s, IpcReq *req, IpcResp *resp) {
    HostDir *d = (HostDir *)hostobj_take(s);
    if (!d) {
        resp->result = FS_INVALID_HANDLE;  // (the guest closed it while this request ran)
        return;
    }
    switch (req->cmd) {
    case 0: {  // Read -> B buffer of 0x310-byte entries
        IpcBuf *b = out_buf(req, 0);
        uint8_t *out = (uint8_t *)(uintptr_t)b->addr;
        int64_t max = (int64_t)(b->size / 0x310), n = 0;
        struct dirent *e;
        while (n < max && (e = readdir(d->d))) {
            if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
#ifdef _WIN32  // no d_type
            char full[2048];
            struct stat es;
            snprintf(full, sizeof full, "%s/%s", d->path, e->d_name);
            bool isdir = !stat(full, &es) && S_ISDIR(es.st_mode);
#else
            bool isdir = e->d_type == DT_DIR;
#endif
            if ((isdir && !(d->mode & 1)) || (!isdir && !(d->mode & 2))) continue;
            uint8_t *ent = out + n * 0x310;
            memset(ent, 0, 0x310);
            strncpy((char *)ent, e->d_name, 0x300);
            ent[0x304] = isdir ? 0 : 1;
            if (!isdir) {
                char p[2048];
                struct stat sb;
                snprintf(p, sizeof p, "%s/%s", d->path, e->d_name);
                if (!stat(p, &sb)) *(int64_t *)(ent + 0x308) = sb.st_size;
            }
            n++;
        }
        OUT(int64_t, 0) = n;
        resp_size(resp, 8);
        break;
    }
    case 1: {  // GetEntryCount
        long pos = telldir(d->d);
        rewinddir(d->d);
        int64_t n = 0;
        struct dirent *e;
        while ((e = readdir(d->d)))
            if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) n++;
        seekdir(d->d, pos);
        OUT(int64_t, 0) = n;
        resp_size(resp, 8);
        break;
    }
    }
    hostobj_put(&d->o, hostdir_free);
}

static int rm_rf(const char *p, bool keep_root) {
    DIR *d = opendir(p);
    if (!d) return unlink(p);
    struct dirent *e;
    while ((e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        char c[2048];
        snprintf(c, sizeof c, "%s/%s", p, e->d_name);
        rm_rf(c, false);
    }
    closedir(d);
    return keep_root ? 0 : rmdir(p);
}

static void filesystem(Service *s, IpcReq *req, IpcResp *resp) {
    HostFs *fs = (HostFs *)hostobj_take(s);
    if (!fs) {
        resp->result = FS_INVALID_HANDLE;  // (the guest closed it while this request ran)
        return;
    }
    char p[2048], p2[2048];
    host_path(fs, in_path(req, 0), p, sizeof p);
    switch (req->cmd) {
    case 0: {  // CreateFile(option, size)
        int fd = open(p, O_CREAT | O_EXCL | O_RDWR, 0644);
        if (fd < 0) { resp->result = errno_result(); break; }
        if (ftruncate(fd, IN(int64_t, 8))) resp->result = errno_result();
        close(fd);
        break;
    }
    case 1: if (unlink(p)) resp->result = errno_result(); break;
    case 2: if (mkdir(p, 0755)) resp->result = errno_result(); break;
    case 3: if (rmdir(p)) resp->result = errno_result(); break;
    case 4: if (rm_rf(p, false)) resp->result = errno_result(); break;
    case 5: case 6:
        host_path(fs, in_path(req, 1), p2, sizeof p2);
        if (rename(p, p2)) resp->result = errno_result();
        break;
    case 7: {  // GetEntryType
        struct stat sb;
        if (stat(p, &sb)) { resp->result = FS_PATH_NOT_FOUND; break; }
        OUT(uint32_t, 0) = S_ISDIR(sb.st_mode) ? 0 : 1;
        resp_size(resp, 4);
        break;
    }
    case 8: {  // OpenFile(mode)
        uint32_t mode = IN(uint32_t, 0);
        int fd = open(p, (mode & 2) ? O_RDWR : O_RDONLY);
        if (fd < 0) { resp->result = errno_result(); break; }
        HostFile *f = calloc(1, sizeof *f);
        f->fd = fd;
        strlcpy(f->path, p, sizeof f->path);
        hostobj_track(&f->o, hostfile_close_host);
        Service *svc = service_new("IFile", file, f);
        svc->on_close = hostfile_close;
        ipc_return_object(resp, svc);
        break;
    }
    case 9: {  // OpenDirectory(mode)
        DIR *d = opendir(p);
        if (!d) { resp->result = errno_result(); break; }
        HostDir *hd = calloc(1, sizeof *hd);
        hd->d = d;
        hd->mode = (int)IN(uint32_t, 0);
        snprintf(hd->path, sizeof hd->path, "%s", p);
        hostobj_track(&hd->o, hostdir_close_host);
        Service *svc = service_new("IDirectory", directory, hd);
        svc->on_close = hostdir_close;
        ipc_return_object(resp, svc);
        break;
    }
    case 10: break;  // Commit
    case 11: case 12: OUT(int64_t, 0) = 0x40000000; resp_size(resp, 8); break;
    case 13: rm_rf(p, true); break;
    case 14: memset(resp->data, 0, 0x20); resp_size(resp, 0x20); break;
    default: LOG("[fs] IFileSystem cmd %u (ok)\n", req->cmd);
    }
    hostobj_put(&fs->o, hostfs_free);
}

// The save files' folder: save/, or another profile's, save/profile-<n>/ (Save profile, #312; inside save/, so that what
// backs that folder up - the RecompLauncher, a player - has them all). Chosen at the first use and kept until the
// game starts again: a profile picked while playing must not take the running game's next autosave.
//
// "Own saves for mods" (save_per_mods): with mods on, each set of them has a folder of its own in the profile's,
// mods-<hash of the set>, begun as a copy of the profile's saves; mods.txt in it names them. With none on: the profile's.
// 1.7.0 began it with hard links, one file under both names: what the game wrote for the mods was in the profile's saves
// too. Such a folder's files are given copies of their own before the game has them. One that can't be copied stays shared
// until a later start can: the folder is used all the same, for what was played since may be in its other files.
static const char *mods_save_dir(const char *base) {
    static char dir[96];
    uint32_t h = 2166136261u;
    int on = 0;
    for (int i = 0; i < mods_count(); i++) {
        const ModInfo *m = mods_get(i);
        if (!m->on) continue;
        on++;
        for (const char *q = m->id;; q++) { h = (h ^ (uint8_t)*q) * 16777619u; if (!*q) break; }
    }
    if (!on) return base;
    snprintf(dir, sizeof dir, "%s/mods-%08x", base, h);
    struct stat st;
    if (!stat(dir, &st)) {
        if (!save_own_files(dir)) LOG("[fs] %s still shares files with other saves: they couldn't be copied, the next start tries again\n", dir);
        LOG("[fs] this set of mods' own saves (%s)\n", dir);
        return dir;
    }
    char tmp[112], from[128], to[144];  // (made beside it and renamed when whole)
    snprintf(tmp, sizeof tmp, "%s.new", dir);
    rm_rf(tmp, false);
    mkdir(base, 0755);
    if (mkdir(tmp, 0755)) { LOG("[fs] %s can't be made: the profile's saves\n", tmp); return base; }
    static const char *const parts[] = {"save_0", "save_1", "sdcard"};
    for (int i = 0; i < 3; i++) {
        snprintf(from, sizeof from, "%s/%s", base, parts[i]);
        snprintf(to, sizeof to, "%s/%s", tmp, parts[i]);
        if (stat(from, &st)) continue;
        if (save_copy_tree(from, to)) continue;
        LOG("[fs] %s couldn't be copied: the profile's saves\n", from);
        rm_rf(tmp, false);
        return base;
    }
    snprintf(to, sizeof to, "%s/mods.txt", tmp);
    FILE *f = fopen(to, "w");
    for (int i = 0; f && i < mods_count(); i++) if (mods_get(i)->on) fprintf(f, "%s\n", mods_get(i)->name);
    if (f) fclose(f);
    if (rename(tmp, dir)) { LOG("[fs] %s can't be renamed: the profile's saves\n", tmp); return base; }
    LOG("[fs] this set of mods' own saves, begun with the profile's (%s)\n", dir);
    return dir;
}

const char *fs_save_dir(void) {
    static char profile[32];
    if (g_save_dir) return g_save_dir;
    const char *e = getenv("ODYSSEY_SAVE_DIR");  // (test runs use a scratch copy)
    int n = g_settings.save_profile;
    if (n > 1) snprintf(profile, sizeof profile, "save/profile-%d", n);
    g_save_dir = e && *e ? e : n > 1 ? profile : "save";
    if (n > 1) LOG("[fs] save profile %d (%s)\n", n, g_save_dir);
    if (g_settings.save_per_mods && !(e && *e)) g_save_dir = mods_save_dir(g_save_dir);
    return g_save_dir;
}

static Service *open_host_fs(const char *sub) {
    HostFs *fs = calloc(1, sizeof *fs);
    snprintf(fs->root, sizeof fs->root, "%s/%s", fs_save_dir(), sub);
    char cmd[1200];
    snprintf(cmd, sizeof cmd, "%s", fs->root);
    for (char *q = cmd + 1; *q; q++)
        if (*q == '/') { *q = 0; mkdir(cmd, 0755); *q = '/'; }
    mkdir(cmd, 0755);
    LOG("[fs] mounted host directory %s\n", fs->root);
    Service *svc = service_new("IFileSystem", filesystem, fs);
    svc->on_close = hostfs_close;
    return svc;
}

// ------------------------------------------------------------------ fsp-srv
SERVICE("fsp-srv", fsp_srv) {
    (void)s;
    switch (req->cmd) {
    case 1: break;  // SetCurrentProcess
    case 18: ipc_return_object(resp, open_host_fs("sdcard")); break;
    case 22: break;  // CreateSaveDataFileSystem
    case 51: case 53: {  // OpenSaveDataFileSystem(space, attribute)
        uint8_t type = IN(uint8_t, 0x8 + 0x18);  // attribute.type
        char sub[64];
        snprintf(sub, sizeof sub, "save_%u", type);
        ipc_return_object(resp, open_host_fs(sub));
        break;
    }
    case 200: ipc_return_object(resp, open_romfs_storage()); break;  // OpenDataStorageByCurrentProcess
    case 202:  // OpenDataStorageByDataId (system data archives)
        LOG("[fs] OpenDataStorageByDataId %llx (not available)\n", IN(uint64_t, 8));
        resp->result = MAKE_RESULT(2, 1001);
        break;
    case 1005: OUT(uint32_t, 0) = 0; resp_size(resp, 4); break;  // GetGlobalAccessLogMode
    case 1003: case 1004: case 1006: break;
    case 1011: memset(resp->data, 0, 0x10); resp_size(resp, 0x10); break;
    default: LOG("[fs] fsp-srv cmd %u (ok)\n", req->cmd);
    }
}
