#pragma once
// Reading the game's files on the host, outside the guest: a file of the RomFS image (extracted/romfs.bin) by its path,
// and unpacking Nintendo's archives (Yaz0, SARC). For the shader precompile (nvn/vulkan/exec.c), which reads the game's
// shader archives before the game runs.
#include <stddef.h>
#include <stdbool.h>
#include <stdint.h>

uint8_t *romfs_read_file(const char *image, const char *path, size_t *size);  // malloc'd; NULL: not there
uint8_t *yaz0_decode(const uint8_t *in, size_t n, size_t *out_n);            // malloc'd; NULL: not Yaz0 / broken
const uint8_t *sarc_find(const uint8_t *d, size_t n, const char *name, size_t *size);  // inside d; NULL: not there
typedef bool (*RomfsFileVisitor)(const uint8_t *data, size_t size, void *arg);
bool romfs_visit_files(const char *image, RomfsFileVisitor visit, void *arg);
extern const char *romfs_visit_name;  // (during romfs_visit_files) the file's name, without its folder: "EffectPtcl.szs"
// (romfs_visit_files) when set, a file is read and visited only if this says so - by its name and size (the shader
// preparation's short pass: only the archives holding the programs it makes)
extern bool (*romfs_visit_want)(const char *name, uint64_t size);
bool sarc_visit_files(const uint8_t *data, size_t size, RomfsFileVisitor visit, void *arg);
bool nso_visit_segments(const char *path, RomfsFileVisitor visit, void *arg);
// (mods) a new SARC: the mod's files, then the files only the game's own archive has; NULL with *added 0: none missing
uint8_t *sarc_fill_missing(const uint8_t *mod, size_t mod_n, const uint8_t *orig, size_t orig_n, size_t *out_n, int *added);
// (mods) texts made for the other game version: their String tags renumbered in place, returns how many (#341)
int sarc_message_tags(uint8_t *mod, size_t mod_n, bool v100);
// (mods) the game's archive with files replaced and added (orig NULL: an archive of just these files) - a mod's loose
// files (fs.c). *replaced: how many were the game's; *align: the largest alignment a file in it needs (for Yaz0's header)
typedef struct { const char *name; const uint8_t *data; uint32_t size; } SarcFile;
uint8_t *sarc_with_files(const uint8_t *orig, size_t orig_n, const SarcFile *files, int nfiles, size_t *out_n,
                         int *replaced, uint32_t *align);
int loose_message_tags(const SarcFile *files, int n, bool v100);  // (sarc_message_tags for a mod's loose text files)
uint8_t *yaz0_store(const uint8_t *d, size_t n, const uint8_t *like, size_t *out_n);  // d as Yaz0 (literals only)
