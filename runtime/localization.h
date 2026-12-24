#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Fan translations chosen as a System language (settings.h LANG_*). Each is a mod that replaces the US English slot
// (USen), known by its files' sizes and SHA-256; localization.c has the table. None of their files are in this project:
// runtime/ptbr_install.c downloads the pinned package from its authors' own link when the player agrees.
enum { LOC_PTBR, LOC_AR, LOCALIZATIONS };
enum { LOC_MISSING, LOC_READY, LOC_DISABLED, LOC_INCOMPLETE, LOC_CONFLICT, LOC_CODE,
       LOC_GAME,           // made for another version of the game than these files
       LOC_OTHER_VERSION,  // its own folder with other contents: a newer or older release of it, used as it is
       LOC_STATES };

typedef struct { const char *path, *sha; size_t size; } LocalizationFile;  // path: in the mod's folder, romfs/ or exefs/
typedef struct {
    int language;        // LANG_*
    const char *folder;  // its folder in mods/ when the app installs it
    const LocalizationFile *files;
    int nfiles;          // (at most 32: ModInfo's masks)
    bool own_patch;      // one of the files is a code patch it needs (for the others, code in the mod is unsupported)
    uint64_t game_buildid;  // the only game version it is for: main's build id (codemod.h); 0: any
    // the package: where its authors have it, what it is, and how it unpacks (`member` alone, NULL: all of it; `strip`
    // leading folders dropped; into `into` in the mod's folder)
    const char *page, *url, *sha, *archive, *version, *member, *strip, *into;
    size_t size;
    const char *messages[LOC_STATES];
} Localization;

const Localization *localization_get(int which);         // LOC_PTBR ..
const Localization *localization_for(int language);      // NULL: one of the game's own languages
int localization_file(const Localization *l, const char *rel);  // -1: not one of its files
bool localization_matches(const Localization *l, int file, const char *host);
int localization_status(const Localization *l);
bool localization_usable(const Localization *l);  // READY or OTHER_VERSION
const char *localization_message(const Localization *l);

// A translation with own_patch replaces the English text whichever language is chosen, so its mod goes with the language:
// off when the player leaves it for another one, on when they choose it again (saved; both apply at the next start). For
// the others, and when nothing had to change, false. On: only if the translation is usable with it, else left as it was.
bool localization_switch(const Localization *l, bool on);
// The menu's language went from one to the other (LANG_*): the above for both. Going back before a restart leaves a mod
// that was on before as it was. True: the one left was switched off (on again if the new language isn't taken after all).
bool localization_choose(int from, int to);
void localization_installed(const Localization *l);  // just installed: not in the mods list before the next start

#ifdef __cplusplus
}
#endif
