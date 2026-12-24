// Parser, persistencia e descoberta reais; os testes usam pastas temporarias.
// Arguments, in order: what the player does in the menu before the game is closed - language=<code> (System > Language),
// <mod id>=on / off (Mods), installed=<code> (the download's end). The state printed is the one after them.
#include <stdio.h>
#include <stdint.h>
#include <string.h>

#include "settings.h"
#include "mods.h"
#include "code_patches.h"
#include "localization.h"

static int language(const char *code) {
    for (int i = 0; i < N_LANGUAGES; i++)
        if (!strcmp(code, g_language_codes[i])) return i;
    return -1;
}

static int act(const char *arg) {
    const char *eq = strrchr(arg, '=');
    if (!eq) return 0;
    static int installed = -1;
    if (!strncmp(arg, "installed=", 10)) {  // (as ptbr_save_preference)
        if ((installed = language(eq + 1)) < 0) return 0;
        g_settings.language = installed;
        localization_installed(localization_for(installed));
        settings_save();
        return 1;
    }
    if (!strncmp(arg, "language=", 9)) {  // (as runtime/ui/menu.mm's tab_system; its question answered with Cancel)
        int from = g_settings.language, to = language(eq + 1);
        if (to < 0) return 0;
        const Localization *l = localization_for(to);
        g_settings.language = to;
        bool left = localization_choose(from, to);
        if (l && !localization_usable(l) && installed != to) {
            g_settings.language = from;
            if (left) localization_switch(localization_for(from), true);
        }
        settings_save();
        return 1;
    }
    for (int i = 0; i < mods_count(); i++)
        if (strlen(mods_get(i)->id) == (size_t)(eq - arg) && !strncmp(mods_get(i)->id, arg, eq - arg)) {
            mods_set_on(i, !strcmp(eq + 1, "on"));
            return 1;
        }
    return 0;
}

int main(int argc, char **argv) {
    settings_load();
    ModFile *files = NULL;
    int n = mods_files(&files);
    code_patches_id();  // (the game code is checked at the start)
    for (int i = 1; i < argc; i++)
        if (!act(argv[i])) { fprintf(stderr, "?? %s\n", argv[i]); return 2; }
    const Localization *l = localization_for(g_settings.language);
    printf("{\"language\":%d,\"code\":\"%s\",\"name\":\"%s\",\"status\":%d,\"usable\":%d,\"message\":\"%s\",\"mods\":%d,\"files\":%d,"
           "\"changed\":%d,\"rebuild\":%d}\n",
           g_settings.language, settings_language(), settings_language_name(), l ? localization_status(l) : -1,
           l && localization_usable(l), l ? localization_message(l) : "", mods_count(), n, mods_changed(), code_patches_changed());
    mods_files_free(files, n);
    settings_save();
    return 0;
}
