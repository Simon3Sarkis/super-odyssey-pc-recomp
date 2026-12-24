#include "localization.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "code_patches.h"  // code_patches_held_back
#include "codemod.h"       // the game version (codemod_main_build_id)
#include "mods.h"
#include "nxcrypto.h"
#include "settings.h"
#include "utf8file.h"

// Identidade do pacote separado da JumpManClub Brasil v1.1; nenhum asset e incorporado.
static const LocalizationFile ptbr_files[] = {
    {"romfs/LocalizedData/USen/LayoutData/FontData.szs",
     "b5f0c5eabdba5dbb6d9432d8c124cfe30733968580ab2267423cd87f91911ae7", 579765},
    {"romfs/LocalizedData/USen/MessageData/LayoutMessage.szs",
     "1a661766c2e4cb22552e1da57b37732a7f6988e31a00745e26c4704bbb37320e", 14583},
    {"romfs/LocalizedData/USen/MessageData/StageMessage.szs",
     "694c588babce792625182398d2fc303bb056f2d229ef677c891f08ec5f3f1046", 190394},
    {"romfs/LocalizedData/USen/MessageData/SystemMessage.szs",
     "3660c091415a65067561fa9364d8b4d5290f1d62a19bcdadc1049373a0556450", 279530},
};

// Arabic_Hesham (docs/ARABIC.md), made for 1.4.1. The .ips is part of it: the text is stored in the order it is drawn,
// and the patch has the message window write each line from the right.
static const LocalizationFile ar_files[] = {
    {"exefs/B424BE150A8E7D78701CBE7A439D9EBF00000000000000000000000000000000.ips",
     "1ab76e546f8e38b7c66445f48b17559c9e0553ccaa8a6e5f42e2652d2cc7ecb1", 822},
    {"romfs/LayoutData/BalloonSpeak.szs",
     "79027bacfaa0cfaae2f9de7fe2937611a724f94d1b3153718e36afed1c096208", 4154},
    {"romfs/LayoutData/CinemaCaption.szs",
     "a0c2ce186fdc5d6c82f285748fd1fde0277b2d09675525b47aa92332adfc7ff6", 1990},
    {"romfs/LayoutData/FooterLanguageParts.szs",
     "da481cec3b1f7ec8342ded0130a9d22f2b7bdce9b25a987728ab3ac34132bf4a", 2460},
    {"romfs/LayoutData/ListLanguageParts.szs",
     "81006ca97d54956d481f23a037f539301828f38055222c69b8721cef10ae7068", 7099},
    {"romfs/LayoutData/Map.szs",
     "b468c375a88dbd6314380b1f530e56fb89acc951cf2e02d45ee0bd5bd0a8234f", 293617},
    {"romfs/LayoutData/Menu.szs",
     "74b6f10c628c34119a156b01d3fdde4942ffaef980d84e2426719b02b2c1dffd", 6345},
    {"romfs/LayoutData/OptionLanguage.szs",
     "d96cb55b2d3c59d65e1bd0bf8277148b20491fcbca4883335787637ad0a4ee97", 3850},
    {"romfs/LayoutData/PlayGuideMap.szs",
     "615727f31a5b5041884d7072e0d4a90e7757d56e8d48e78980f6306cb40e88a9", 1275},
    {"romfs/LayoutData/ResultGrandGet.szs",
     "96998107ab20d6515215a2df5833090e3831dd10d2a527a87337e7a0e454d62b", 2168},
    {"romfs/LayoutData/ResultMainGet.szs",
     "37d51c573d675649e1ba762ce7e353b443911ef6519ed25b37111ea2030cd73a", 2215},
    {"romfs/LayoutData/ResultNormal.szs",
     "ded54f0d9b6318d92779805ff902045e43d77b5f0dd7e79dd500706731b2145c", 3654},
    {"romfs/LayoutData/SelectCommonLanguageParts.szs",
     "cac1bbb8d287dd5f80d9460310c05f44a2c5ff7563f0178788cfffe7ba68d4d3", 4617},
    {"romfs/LayoutData/TalkMessage.szs",
     "5f90e15e471d9c0aa5d08d25428c63083f4cf347b1c98496f1acc0a39275e1c5", 5934},
    {"romfs/LayoutData/TalkMessageInfo.szs",
     "abb11874972947db9383ebb0b293bd25011dc3f5216dafdfc6d8dae30a38b079", 790664},
    {"romfs/LayoutData/TalkMessageOver.szs",
     "55d116cdbe8f68e3cbcff97a32d229c945b75b3a747b3cf091d6253daad6f2ad", 4791},
    {"romfs/LayoutData/TalkMessageShop.szs",
     "dba09e7c94e16563f276388859edc2e904b6e02e42f0bd95d09b2f5417220f94", 4013},
    {"romfs/LayoutData/TitleLogoParts.szs",
     "67d186a488392d00fa618b00421e55bba9ab0c973579c0f265c6f69c6db14f63", 202614},
    {"romfs/LayoutData/TitleLogoSmallParts.szs",
     "327e3c1f2527f968100c945b5b9ee06f917172f4e0bc1d858b5a0f0425e2da40", 25932},
    {"romfs/LayoutData/WindowConfirmLanguage.szs",
     "43105f81927a38230791e18bd63b68efd745d6a323c5f660617159f6b3d91144", 3496},
    {"romfs/LocalizedData/USen/LayoutData/FontData.szs",
     "5c126d34f7b4e3da4cc7d890d9b23fb25e770e389facff1e0fc64a403d16617b", 1092350},
    {"romfs/LocalizedData/USen/MessageData/LayoutMessage.szs",
     "fbeb3d341489a21cdcee661d4089274cb39ba7353548e2fead2b4ca23d975a69", 8848},
    {"romfs/LocalizedData/USen/MessageData/StageMessage.szs",
     "ae5c8b8f05502ce21d79aefe4906fde36eb55b35807b47cc03de08ffb400f323", 109127},
    {"romfs/LocalizedData/USen/MessageData/SystemMessage.szs",
     "5835f7bca51f925c875fe90217a2469073706fcf491d44b13e226d82191ef8f9", 165955},
};

static const Localization localizations[LOCALIZATIONS] = {
    [LOC_PTBR] = {
        .language = LANG_PT_BR, .folder = "JumpManClub Brasil",
        .files = ptbr_files, .nfiles = sizeof ptbr_files / sizeof *ptbr_files,
        .page = "https://www.jumpmanclubbrasil.com.br/post/mario-odyssey",
        .url = "https://drive.usercontent.google.com/download?id=1EBq0PjkNvrnDSqRN7Ku_PyWPBBYu-_HG&export=download",
        .sha = "c282c43894796cb629f8668b2aec3fee50ddad88fcb7a92a5fc63f570c4409d3", .size = 773795,
        .archive = "package.rar", .version = "v1.1", .strip = "5", .into = "/romfs",
        .messages = {
            [LOC_READY] =
                "JumpManClub Brasil v1.1 detected. Portuguese uses the US English slot and the mod's font. "
                "Restart to apply. To restore original English, switch this mod off in Mods and restart.",
            [LOC_DISABLED] =
                "Portuguese (Brazil): translation disabled. Enable the JumpManClub Brasil mod in Mods, then restart.",
            [LOC_INCOMPLETE] =
                "Portuguese (Brazil): incomplete or modified translation. Install all four original v1.1 files, "
                "including FontData.szs, then restart. See docs/PT-BR.md.",
            [LOC_CONFLICT] =
                "Portuguese (Brazil): another enabled mod overrides translation files. Check the alphabetical "
                "priority in Mods, disable the conflicting mod and restart.",
            [LOC_CODE] =
                "Portuguese (Brazil): this package also contains unsupported code patches. Use the official "
                "RomFS-only Atmosphere v1.1 package and restart.",
            [LOC_MISSING] =
                "Portuguese (Brazil): translation not installed or unrecognized. Obtain JumpManClub Brasil v1.1 "
                "separately; see docs/PT-BR.md. The game uses the English slot until it is installed.",
        },
    },
    [LOC_AR] = {
        .language = LANG_AR, .folder = "Arabic_Hesham",
        .files = ar_files, .nfiles = sizeof ar_files / sizeof *ar_files,
        .own_patch = true, .game_buildid = CODEMOD_GAME_141_MAIN_BUILDID,
        .page = "https://github.com/7akeem0/Arabic_Hesham-Downloads/releases/tag/localizations-2026-09",
        .url = "https://github.com/7akeem0/Arabic_Hesham-Downloads/releases/download/localizations-2026-09/"
               "Arabic_Hesham_Super_Mario_Odyssey_PC_v1.0.zip",
        .sha = "c0823a69d6f4270c455a23e759c203ecff4abde9e5e204476b95af101bf8e424", .size = 2412241,
        .archive = "package.zip", .version = "1.0", .member = "Arabic_Hesham", .strip = "1", .into = "",
        .messages = {
            [LOC_READY] =
                "The Arabic translation is installed. It uses the US English slot. To leave it, choose another language: "
                "that switches its mod off.",
            [LOC_DISABLED] =
                "Arabic: the translation's mod is switched off. Switch it on here or in Mods, then restart.",
            [LOC_INCOMPLETE] =
                "Arabic: some of the translation's files are missing or changed. Delete the Arabic_Hesham folder in mods, "
                "then choose Arabic again to download it.",
            [LOC_CONFLICT] =
                "Arabic: another mod that is on replaces some of the translation's files. Switch that mod off in Mods, "
                "then restart.",
            [LOC_GAME] =
                "Arabic: the translation is made for game version 1.4.1, and these game files are another version. "
                "It can't be used with them.",
            [LOC_OTHER_VERSION] =
                "The Arabic translation is installed, in another version than the one this app downloads. It is used as it "
                "is.",
            [LOC_MISSING] =
                "Arabic: the translation isn't installed. The game's text stays in English until it is.",
        },
    },
};

const Localization *localization_get(int which) {
    return which >= 0 && which < LOCALIZATIONS ? &localizations[which] : NULL;
}

const Localization *localization_for(int language) {
    for (int i = 0; i < LOCALIZATIONS; i++)
        if (localizations[i].language == language) return &localizations[i];
    return NULL;
}

int localization_file(const Localization *l, const char *rel) {
    for (int i = 0; i < l->nfiles; i++)
        if (!strcasecmp(rel, l->files[i].path)) return i;
    return -1;
}

bool localization_matches(const Localization *l, int file, const char *host) {
    if (file < 0 || file >= l->nfiles) return false;
    FILE *f = rt_fopen_utf8(host, "rb");
    if (!f) return false;
    size_t size = l->files[file].size;
    // Limita a leitura mesmo se um pacote desconhecido contiver arquivos muito grandes.
    uint8_t *data = malloc(size);
    bool ok = data && fread(data, 1, size, f) == size && fgetc(f) == EOF && !ferror(f);
    fclose(f);
    if (ok) {
        uint8_t hash[32];
        char hex[65];
        nx_sha256(data, size, hash);
        for (int i = 0; i < 32; i++) snprintf(hex + i * 2, 3, "%02x", hash[i]);
        ok = !strcmp(hex, l->files[file].sha);
    }
    free(data);
    return ok;
}

// Its own folder with every game file the translation has, and code: another release of it, whose hashes this app doesn't
// know. Only one with a patch of its own is taken so (a translation without one keeps to its exact files).
static bool other_version(const Localization *l, const ModInfo *m, unsigned take) {
    size_t n = strlen(l->folder);
    unsigned romfs = 0;
    for (int i = 0; i < l->nfiles; i++)
        if (!strncmp(l->files[i].path, "romfs/", 6)) romfs |= 1u << i;
    return l->own_patch && m->code && (take & romfs) == romfs && !strncasecmp(m->id, l->folder, n) && m->id[n] == '/';
}

// The game files are another version than the one the translation is for. (Read once: the menu asks while it is open.)
static bool other_game(const Localization *l) {
    static int known = -1;
    static uint64_t game;
    if (!l->game_buildid) return false;
    if (known < 0) known = codemod_main_build_id(".", &game);  // (".": the data root, as for mods/)
    return known && game != l->game_buildid;
}

// The translation's mod: all of it, or what is in its own folder (another release, or an incomplete copy)
static bool is_ours(const Localization *l, const ModInfo *m) {
    int which = (int)(l - localizations);
    size_t n = strlen(l->folder);
    return l->own_patch && (m->loc_matches[which] == (unsigned)((1ull << l->nfiles) - 1) ||
                            (m->loc_paths[which] && !strncasecmp(m->id, l->folder, n) && m->id[n] == '/'));
}

int localization_status(const Localization *l) {
    int which = (int)(l - localizations);
    unsigned all = (unsigned)((1ull << l->nfiles) - 1), paths = 0, matches = 0;
    bool known = false, enabled = false, complete = false, code = false, other = false, whole = !l->own_patch;
    if (other_game(l)) return LOC_GAME;
    // A mesma prioridade de mods_files: o primeiro mod habilitado vence por caminho.
    for (int i = 0; i < mods_count(); i++) {
        const ModInfo *m = mods_get(i);
        unsigned has = m->loc_matches[which];
        bool any = has != 0 || is_ours(l, m);
        known |= any;
        complete |= has == all;
        whole |= has == all || other_version(l, m, m->loc_paths[which]);
        if (!m->on) continue;
        enabled |= any;
        unsigned take = m->loc_paths[which] & ~paths;
        paths |= take;
        matches |= has & take;
        code |= !l->own_patch && m->code && (has & take);
        other |= other_version(l, m, take);
    }
    if (code) return LOC_CODE;
    if (matches == all) return LOC_READY;
    if (other) return LOC_OTHER_VERSION;
    if (!known) return LOC_MISSING;
    if (!enabled && whole) return LOC_DISABLED;
    return complete ? LOC_CONFLICT : LOC_INCOMPLETE;
}

bool localization_usable(const Localization *l) {
    int s = localization_status(l);
    return s == LOC_READY || s == LOC_OTHER_VERSION;
}

static bool g_installed[LOCALIZATIONS];
void localization_installed(const Localization *l) { g_installed[l - localizations] = true; }

bool localization_switch(const Localization *l, bool on) {
    if (!l || !l->own_patch) return false;
    if (g_installed[l - localizations]) {
        char id[600];
        snprintf(id, sizeof id, "%s/romfs", l->folder);
        if (settings_mod_off(id) != on) return false;
        settings_set_mod_off(id, !on);
        settings_save();
        return true;
    }
    if (on && localization_usable(l)) return false;
    bool changed = false;
    for (int i = 0; i < mods_count(); i++) {
        if (!is_ours(l, mods_get(i)) || mods_get(i)->on == on) continue;
        mods_set_on(i, on);
        changed = true;
        if (!on) continue;  // (every copy off, but one on is enough)
        if (localization_usable(l)) return true;
        mods_set_on(i, false);
        changed = false;
    }
    return changed;
}

bool localization_choose(int from, int to) {
    // The language such a translation was chosen from while its mod was on already (one the player added by hand, for
    // instance), and whether leaving it for a third language switched it off: back at the first, it is on as before.
    static int kept_from = -1;
    static bool kept_off;
    const Localization *was = localization_for(from), *l = localization_for(to);
    bool left = false;
    if (from == to) return false;
    if (was && was->own_patch) {
        if (to != kept_from) left = localization_switch(was, false);
        kept_off = left && kept_from >= 0;
    } else if (kept_off && to == kept_from) {
        for (int i = 0; i < LOCALIZATIONS; i++) localization_switch(&localizations[i], true);
        kept_off = false;
    }
    if (l && l->own_patch) {
        if (localization_usable(l)) kept_from = from;
        localization_switch(l, true);
    }
    return left;
}

const char *localization_message(const Localization *l) {
    int s = localization_status(l);
    if (l->own_patch && (s == LOC_READY || s == LOC_OTHER_VERSION) && code_patches_held_back())
        return "The Arabic translation is installed. While Online multiplayer (SMOO-Plus) runs, its code patch is left out: "
               "dialogue appears from the left as it is written, and reads correctly once a line is complete.";
    return l->messages[s] ? l->messages[s] : l->messages[LOC_MISSING];
}
