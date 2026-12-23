// Recomp Achievements: the game's events (runtime/achievements.c sends them to RecompLauncher). Only when the launcher
// started the game (RL_SESSION) or Test Mode is on (RL_ACH_TEST): otherwise nothing here is hooked or run.
//
// From the save (GameDataFile, read every second and when a scene starts; the names as in OdysseyDecomp):
//   kingdom_<k>          the kingdom's main story done (isClearWorldMainScenario; not for the Mushroom Kingdom)
//   story_<k>_<n>        the kingdom's story at step n, from 2 (its scenario number, +0x7d8; 1.4.1 +0x7e0);
//                        a loaded save sends every step up to its number
//   moons_all_<k>        every Power Moon of the kingdom (calcIsGetShineAllInWorld)
//   moons_999            999 moons in all (the per-kingdom counts, +0x858; 1.4.1 +0x8a0)
//   game_clear           the game beaten (isGameClear)
// When a save is loaded (the game's boot load, the title menu's load or a new game), "save_loaded" goes first and what
// the save already has is sent as "earlier"; after that a change is sent as it happens.
//
// From the game's own state machines (the nerves' execute functions, called through their vtables in both versions:
// hooked by address, found by their RTTI names - tools/match141.py's way): each boss fight's start and its defeat,
//   boss_<b>_<k>         <b> beaten in kingdom <k>; once the game is beaten also boss_<b>_postgame (rematches,
//                        wherever they are fought)
//                        (a loaded save with <k>'s story done sends its story fights too, "earlier")
//   ..._nohit            each of those again when Mario's health never went down since the fight (or the scene) started
//   final_escape         out of the Moon's collapsing basement after the wedding-room fight (the ending starts),
//                        once the game is beaten also final_escape_postgame (the encore); "_nohit" as above
// <k>: cap cascade sand lake wooded cloud lost metro snow seaside luncheon ruined bowser moon mushroom dark darker
// <b>: topper harriet rango spewart broode knucklotec torkdrift mecha_wiggler mollusque_lanceur cookatiel
//      lord_of_lightning mecha_broodal bowser
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../hle.h"
#include "../rt.h"
#include "../achievements.h"
#include "../code_patches.h"
#include "../discord.h"

bool loader_main_is_v141(void);
extern uint64_t renderer_present_count(void);
const char *odyssey_stage_name(void);  // runtime/hle/odyssey_warp.c

static bool g_on;
static bool g_v141;

// ---- kingdoms: the WorldList's main stage names -> the events' short names
static const struct { const char *prefix, *key; } k_keys[] = {
    {"CapWorld", "cap"},         {"WaterfallWorld", "cascade"}, {"SandWorld", "sand"},       {"LakeWorld", "lake"},
    {"ForestWorld", "wooded"},   {"CloudWorld", "cloud"},       {"ClashWorld", "lost"},      {"CityWorld", "metro"},
    {"SnowWorld", "snow"},       {"SeaWorld", "seaside"},       {"LavaWorld", "luncheon"},   {"BossRaidWorld", "ruined"},
    {"SkyWorld", "bowser"},      {"MoonWorld", "moon"},         {"PeachWorld", "mushroom"},  {"Special1World", "dark"},
    {"Special2World", "darker"},
};
static const char *key_of(const char *stage) {
    if (!stage) return NULL;
    for (size_t i = 0; i < sizeof k_keys / sizeof *k_keys; i++)
        if (!strncmp(stage, k_keys[i].prefix, strlen(k_keys[i].prefix))) return k_keys[i].key;
    return NULL;
}

// ---- the save's state
#define MAX_WORLD 24
typedef struct {
    bool valid, clear, game_clear, moons999, toad_all;
    bool done[MAX_WORLD], all[MAX_WORLD];
    int scenario[MAX_WORLD], nworld, total, toad_got, toad_total;
    const char *key[MAX_WORLD];
} SaveState;
static SaveState g_save;
static bool g_load_pending = true;  // (the boot's load: the first state read is the save's)
static uint64_t g_file;             // the GameDataFile last read

typedef struct { uint64_t isclear, allmoons, gameclear, hitpoint; int o_scenario, o_worlds, o_list, o_counts, o_world; } Addrs;
static Addrs A;

static uint64_t call(Cpu *c, uint64_t fn, uint64_t a0, uint64_t a1) {
    Cpu saved = *c;
    c->sp = (c->sp - 0x400) & ~0xFull;
    c->x[0] = a0, c->x[1] = a1;
    guest_call(c, fn);
    uint64_t r = c->x[0];
    *c = saved;
    return r;
}
static bool guest_ptr(uint64_t p) { return p >= GUEST_LO && p < GUEST_HI && !(p & 7); }
static bool guest_str(uint64_t p) { return p >= GUEST_LO && p < GUEST_HI - 256; }  // (strings: any alignment)

static bool read_save(Cpu *c, uint64_t file, SaveState *s) {
    memset(s, 0, sizeof *s);
    uint64_t wl_holder = *(uint64_t *)(uintptr_t)(file + A.o_worlds);
    if (!guest_ptr(wl_holder)) return false;
    uint64_t wl = *(uint64_t *)(uintptr_t)(wl_holder + A.o_list);
    if (!guest_ptr(wl)) return false;
    int n = *(int32_t *)(uintptr_t)wl;  // (WorldList::getWorldNum)
    uint64_t names = *(uint64_t *)(uintptr_t)(wl + 8), scen = *(uint64_t *)(uintptr_t)(file + A.o_scenario);
    uint64_t counts = *(uint64_t *)(uintptr_t)(file + A.o_counts);
    if (n <= 0 || n > MAX_WORLD || !guest_ptr(names) || !guest_ptr(scen) || !guest_ptr(counts)) return false;
    s->nworld = n;
    for (int w = 0; w < n; w++) {
        uint64_t e = *(uint64_t *)(uintptr_t)(names + (uint64_t)w * 8);  // (WorldList::getMainStageName: its first word)
        const char *name = guest_ptr(e) && guest_str(*(uint64_t *)(uintptr_t)e) ? (const char *)(uintptr_t)*(uint64_t *)(uintptr_t)e : NULL;
        s->key[w] = key_of(name);
        s->scenario[w] = ((int32_t *)(uintptr_t)scen)[w];
        s->done[w] = call(c, A.isclear, file, (uint32_t)w) & 1;
        s->all[w] = call(c, A.allmoons, file, (uint32_t)w) & 1;
    }
    for (int w = 0; w < 20; w++) s->total += ((int32_t *)(uintptr_t)counts)[w];  // (GameDataFile::getTotalShineNum)
    s->game_clear = call(c, A.gameclear, file, 0) & 1;
    s->moons999 = s->total >= 999;
    // (a kingdom whose moon list has no entries reads as "all got": only kingdoms with moons in the list count)
    uint64_t hints = *(uint64_t *)(uintptr_t)(file + (g_v141 ? 0x9e8 : 0x9a0));
    if (guest_ptr(hints)) {
        int have[MAX_WORLD] = {0};
        for (int i = 0; i < 1024; i++) {
            uint64_t h = hints + (uint64_t)i * 0x238;
            uint64_t stage = *(uint64_t *)(uintptr_t)(h + 8);
            int w = *(int32_t *)(uintptr_t)(h + 0x1cc);
            if (guest_str(stage) && *(const char *)(uintptr_t)stage && w >= 0 && w < n) have[w]++;
            // Captain Toad's 14 Power Moons: the hint list names their objects "キノピオ隊長" (Captain Toad),
            // including the fish shadow in Sand Kingdom (14 in all; HintInfo::objectName at +0x140).
            uint64_t on = *(uint64_t *)(uintptr_t)(h + 0x140);
            if (guest_str(on) && strstr((const char *)(uintptr_t)on, "\xE3\x82\xAD\xE3\x83\x8E\xE3\x83\x94\xE3\x82\xAA\xE9\x9A\x8A\xE9\x95\xB7")) {
                s->toad_total++;
                if (*(uint8_t *)(uintptr_t)(h + 0x1d1)) s->toad_got++;
            }
        }
        for (int w = 0; w < n; w++) s->all[w] = s->all[w] && have[w] > 0;
    } else
        for (int w = 0; w < n; w++) s->all[w] = false;
    s->toad_all = s->toad_total >= 14 && s->toad_got >= s->toad_total;
    s->valid = true;
    return true;
}

// ---- the names
// The list on the website was written before the game had events, with names of its own ("cap_kingdom_complete" for
// "kingdom_cap"), and the launcher compares whole names: 1.5.0 to 1.5.2 unlocked nothing with it. So each event goes out
// under both names, whichever list a player's launcher has (it only logs a name it doesn't know, and keeps an unlock
// once). A fight's "_nohit" is the list's "_nohitdown" for its "_down".
static const struct { const char *ours, *list; } k_list_names[] = {
    {"boss_bowser_cloud", "boss_bowser_cloud_down"}, {"boss_bowser_moon", "boss_bowser_moon_down"},
    {"boss_bowser_postgame", "boss_bowser_rematch_down"}, {"boss_broode_cascade", "boss_broode_cascade_down"},
    {"boss_broode_moon", "boss_madame_broode_moon_down"}, {"boss_cookatiel_luncheon", "boss_cookatiel_down"},
    {"boss_cookatiel_postgame", "boss_cookatiel_rematch_down"}, {"boss_harriet_bowser", "boss_harriet_bowser_down"},
    {"boss_harriet_dark", "boss_harriet_dark_side_down"}, {"boss_harriet_sand", "boss_harriet_sand_down"},
    {"boss_knucklotec_postgame", "boss_knucklotec_rematch_down"},
    {"boss_knucklotec_sand", "boss_knucklotec_sand_down"},
    {"boss_lord_of_lightning_postgame", "boss_lord_rematch_down"},
    {"boss_lord_of_lightning_ruined", "boss_lord_down"},
    {"boss_mecha_broodal_bowser", "boss_mecha_broodal_bowser_down"},
    {"boss_mecha_broodal_dark", "boss_mecha_broodal_dark_side_down"},
    {"boss_mecha_wiggler_metro", "boss_mecha_metro_down"},
    {"boss_mecha_wiggler_postgame", "boss_mecha_wiggler_rematch_down"},
    {"boss_mollusque_lanceur_postgame", "boss_mollusque_rematch_down"},
    {"boss_mollusque_lanceur_seaside", "boss_mollusque_down"}, {"boss_rango_dark", "boss_rango_dark_side_down"},
    {"boss_rango_lake", "boss_rango_lake_down"}, {"boss_rango_snow", "boss_rango_snow_down"},
    {"boss_spewart_dark", "boss_spewart_dark_side_down"}, {"boss_spewart_luncheon", "boss_spewart_luncheon_down"},
    {"boss_spewart_wooded", "boss_spewart_wooded_down"}, {"boss_topper_bowser", "boss_topper_bowser_down"},
    {"boss_topper_cap", "boss_topper_cap_down"}, {"boss_topper_dark", "boss_topper_dark_side_down"},
    {"boss_torkdrift_postgame", "boss_torkdrift_rematch_down"},
    {"boss_torkdrift_wooded", "boss_torkdrift_wooded_down"}, {"final_escape", "game_complete"},
    {"final_escape_nohit", "game_complete_nohit"}, {"final_escape_postgame", "cave_escape_complete"},
    {"final_escape_postgame_nohit", "cave_escape_nohitcomplete"}, {"kingdom_bowser", "bowser_kingdom_complete"},
    {"kingdom_cap", "cap_kingdom_complete"}, {"kingdom_cascade", "cascade_kingdom_complete"},
    {"kingdom_cloud", "cloud_kingdom_complete"}, {"kingdom_dark", "dark_side_complete"},
    {"kingdom_darker", "darker_side_complete"}, {"kingdom_lake", "lake_kingdom_complete"},
    {"kingdom_lost", "lost_kingdom_complete"}, {"kingdom_luncheon", "luncheon_kingdom_complete"},
    {"kingdom_metro", "metro_kingdom_complete"}, {"kingdom_moon", "moon_kingdom_complete"},
    {"kingdom_ruined", "ruined_kingdom_complete"}, {"kingdom_sand", "sand_kingdom_complete"},
    {"kingdom_seaside", "seaside_kingdom_complete"}, {"kingdom_snow", "snow_kingdom_complete"},
    {"kingdom_wooded", "wooded_kingdom_complete"}, {"moons_999", "999_moons_collected"},
    {"moons_all_bowser", "bowser_all_moons"}, {"moons_all_cap", "cap_all_moons"},
    {"moons_all_cascade", "cascade_all_moons"}, {"moons_all_cloud", "cloud_all_moons"},
    {"moons_all_dark", "dark_all_moons"}, {"moons_all_darker", "darker_all_moons"},
    {"moons_all_lake", "lake_all_moons"}, {"moons_all_lost", "lost_all_moons"},
    {"moons_all_luncheon", "luncheon_all_moons"}, {"moons_all_metro", "metro_all_moons"},
    {"moons_all_moon", "moonk_all_moons"}, {"moons_all_mushroom", "mushroom_all_moons"},
    {"moons_all_ruined", "ruined_all_moons"}, {"moons_all_sand", "sand_all_moons"},
    {"moons_all_seaside", "seaside_all_moons"}, {"moons_all_snow", "snow_all_moons"},
    {"moons_all_toad", "toad_all_moons"}, {"moons_all_wooded", "wooded_all_moons"},
    {"story_metro_4", "metro_festival_complete"}, {"story_mushroom_3", "mushroom_kingdom_complete"},
    {"story_sand_2", "sand_ice_day_complete"}, {"story_sand_3", "sand_night_ice_complete"},
};
static void send(const char *name, bool earlier) {
    char base[96], other[96] = "";
    for (size_t i = 0; i < sizeof k_list_names / sizeof *k_list_names; i++)
        if (!strcmp(name, k_list_names[i].ours)) snprintf(other, sizeof other, "%s", k_list_names[i].list);
    size_t n = strlen(name);
    if (!other[0] && n > 6 && n < sizeof base && !strcmp(name + n - 6, "_nohit")) {
        snprintf(base, sizeof base, "%.*s", (int)(n - 6), name);
        for (size_t i = 0; i < sizeof k_list_names / sizeof *k_list_names; i++) {
            const char *l = k_list_names[i].list;
            size_t m = strlen(l);
            if (!strcmp(base, k_list_names[i].ours) && m > 5 && !strcmp(l + m - 5, "_down"))
                snprintf(other, sizeof other, "%.*s_nohitdown", (int)(m - 5), l);
        }
    }
    ach_event(name, other[0] ? other : NULL, earlier);
}

// The fights a kingdom's story can't be finished without: a loaded save with the kingdom done has won them. Without this
// they stayed locked for everybody who was past them when the events came (no "_nohit": the save doesn't tell).
static const struct { const char *kingdom, *boss; } k_story_fights[] = {
    {"cap", "topper"},        {"cascade", "broode"},     {"sand", "harriet"},       {"sand", "knucklotec"},
    {"lake", "rango"},        {"wooded", "spewart"},     {"wooded", "torkdrift"},   {"cloud", "bowser"},
    {"metro", "mecha_wiggler"}, {"snow", "rango"},       {"seaside", "mollusque_lanceur"}, {"luncheon", "spewart"},
    {"luncheon", "cookatiel"}, {"ruined", "lord_of_lightning"}, {"bowser", "topper"}, {"bowser", "harriet"},
    {"bowser", "mecha_broodal"}, {"moon", "broode"},     {"moon", "bowser"},        {"dark", "topper"},
    {"dark", "harriet"},      {"dark", "spewart"},       {"dark", "rango"},         {"dark", "mecha_broodal"},
};

static void send_changes(const SaveState *was, const SaveState *now, bool earlier) {
    char ev[96];
    for (int w = 0; w < now->nworld; w++) {
        const char *k = now->key[w];
        if (!k) continue;
        bool before = was->valid && w < was->nworld;
        // (not the Mushroom Kingdom's: the game's check reads "done" there from early on, and "not done" in a completed
        // save - it has no story of its own)
        if (now->done[w] && !(before && was->done[w]) && strcmp(k, "mushroom")) snprintf(ev, sizeof ev, "kingdom_%s", k), send(ev, earlier);
        for (size_t i = 0; earlier && now->done[w] && i < sizeof k_story_fights / sizeof *k_story_fights; i++)
            if (!strcmp(k, k_story_fights[i].kingdom)) snprintf(ev, sizeof ev, "boss_%s_%s", k_story_fights[i].boss, k), send(ev, true);
        if (now->all[w] && !(before && was->all[w])) snprintf(ev, sizeof ev, "moons_all_%s", k), send(ev, earlier);
        // (the number the game gives the kingdom's state: it moves as the story goes on, not always one up - a
        // completed save has numbers below a half-played one's. A loaded save has reached every step up to its
        // number, so all of them go (earlier); a change sends the new one or those a jump skipped; 1, every
        // kingdom's at the start, is not)
        int n = now->scenario[w], prev = before ? was->scenario[w] : 0;
        if (n >= 2 && n < 64) {
            int from = !before ? 2 : prev < n ? (prev < 2 ? 2 : prev + 1) : prev == n ? n + 1 : n;
            for (int m = from; m <= n; m++) snprintf(ev, sizeof ev, "story_%s_%d", k, m), send(ev, earlier);
        }
    }
    if (now->moons999 && !(was->valid && was->moons999)) send("moons_999", earlier);
    if (now->toad_all && !(was->valid && was->toad_all)) send("moons_all_toad", earlier);
    if (now->game_clear && !(was->valid && was->game_clear)) {
        send("game_clear", earlier);
        if (earlier) send("final_escape", true);  // (the way to the ending)
    }
}

// ---- fights
enum { B_TOPPER, B_HARRIET, B_RANGO, B_SPEWART, B_BROODE, B_KNUCKLOTEC, B_TORKDRIFT, B_WIGGLER, B_MOLLUSQUE, B_COOKATIEL,
       B_LIGHTNING, B_MECHA_BROODAL, B_BOWSER, B_COUNT };
static const char *const k_boss[B_COUNT] = {"topper", "harriet", "rango", "spewart", "broode", "knucklotec", "torkdrift",
                                            "mecha_wiggler", "mollusque_lanceur", "cookatiel", "lord_of_lightning",
                                            "mecha_broodal", "bowser"};
enum { H_START, H_END, H_LOAD, H_ENDING };
typedef struct { uint64_t a100, a141; int what, boss; const char *name; } Hook;
// (each nerve's execute: 1.0.0's branches to the exe function named; 1.4.1's is the same nerve's vtable slot 0)
static const Hook k_hooks[] = {
    {0x70000bdea4ull, 0x70000b0f00ull, H_START, B_TOPPER, "Stacker DemoBattleStart"},
    {0x70000bdeacull, 0x70000b0f10ull, H_END, B_TOPPER, "Stacker DemoBattleEnd"},
    {0x700000e804ull, 0x700000ceb0ull, H_START, B_HARRIET, "BombTail BattleStartDemo"},
    {0x700000e80cull, 0x700000cec0ull, H_END, B_HARRIET, "BombTail BattleEndDemo"},
    {0x7000052648ull, 0x7000048f80ull, H_START, B_RANGO, "CapThrower BattleStartDemo"},
    {0x70000526c8ull, 0x7000049000ull, H_END, B_RANGO, "CapThrower BattleEndDemo"},
    {0x700005d9c0ull, 0x7000053d20ull, H_START, B_SPEWART, "FireBlower BattleStartDemo"},
    {0x700005d9c8ull, 0x7000053d30ull, H_END, B_SPEWART, "FireBlower BattleEndDemo"},
    {0x700004b7fcull, 0x70000432e0ull, H_START, B_BROODE, "Breeda DemoBattleStart"},
    {0x700004b804ull, 0x70000432f0ull, H_END, B_BROODE, "Breeda DemoBattleEnd"},
    {0x700002718cull, 0x7000023ed0ull, H_START, B_KNUCKLOTEC, "BossKnuckle DemoBattleStart"},
    {0x70000271f4ull, 0x7000023fb0ull, H_END, B_KNUCKLOTEC, "BossKnuckle DemoBattleEnd"},
    // (Torkdrift: its states' appear, vtable slot 4)
    {0x70000200a0ull, 0x700001d670ull, H_START, B_TORKDRIFT, "BossForestStateDemoBattleStart::appear"},
    {0x700001f96cull, 0x700001cf70ull, H_END, B_TORKDRIFT, "BossForestStateDemoBattleEnd::appear"},
    {0x7000067100ull, 0x700005d2e0ull, H_START, B_WIGGLER, "GiantWanderBoss DemoBattleStart"},
    {0x7000067110ull, 0x700005d300ull, H_END, B_WIGGLER, "GiantWanderBoss DemoBattleEnd"},
    {0x70000b1c54ull, 0x70000a60c0ull, H_START, B_MOLLUSQUE, "Mofumofu DemoOpening1"},
    {0x70000b203cull, 0x70000a65e0ull, H_END, B_MOLLUSQUE, "Mofumofu DemoBattleEnd"},
    {0x700003286cull, 0x700002dea0ull, H_START, B_COOKATIEL, "BossMagma StartDemo"},
    {0x70000326d4ull, 0x700002dcb0ull, H_END, B_COOKATIEL, "BossMagma Die"},
    {0x700003e80cull, 0x7000038480ull, H_START, B_LIGHTNING, "BossRaid DemoBattleStart"},
    {0x700003e764ull, 0x70000383c0ull, H_END, B_LIGHTNING, "BossRaid DemoBattleEnd"},
    {0x7000075ac4ull, 0x700006cb10ull, H_START, B_MECHA_BROODAL, "GolemClimb DemoBattleStart"},
    {0x7000075b94ull, 0x700006cbf0ull, H_END, B_MECHA_BROODAL, "GolemClimb DemoBattleEnd"},
    {0x7000096ca8ull, 0x700008bc40ull, H_START, B_BOWSER, "KoopaLv1 DemoStart"},
    {0x7000096eacull, 0x700008beb0ull, H_END, B_BOWSER, "KoopaLv1 DeadAndDemoEnd"},
    {0x700009e3f4ull, 0x7000091c10ull, H_START, B_BOWSER, "KoopaStateDemoBattleStart Start"},
    {0x700009de48ull, 0x7000091750ull, H_END, B_BOWSER, "KoopaStateDeadAndDemoBattleEnd Start"},
    // a save loaded: at boot, the title menu's load, the sequence's loads, a new game
    {0x7000510c58ull, 0x70004b6d50ull, H_LOAD, -1, "HakoniwaSequence BootLoadData"},
    {0x7000510f18ull, 0x70004b70b0ull, H_LOAD, -1, "HakoniwaSequence WaitLoadData"},
    {0x7000510f20ull, 0x70004b70f0ull, H_LOAD, -1, "HakoniwaSequence WaitLoadDataModeChange"},
    {0x7000510e94ull, 0x70004b7020ull, H_LOAD, -1, "HakoniwaSequence FadeToNewGame"},
    {0x70005067c4ull, 0x70004a7f40ull, H_LOAD, -1, "TitleMenuScene LoadWait"},
    {0x7000510cacull, 0x70004b6db0ull, H_ENDING, -1, "HakoniwaSequence DemoEnding"},
};
#define NHOOK (int)(sizeof k_hooks / sizeof *k_hooks)

typedef struct { bool active, hurt; uint64_t fired; } Fight;
static Fight g_fight[B_COUNT];
static bool g_scene_hurt;         // Mario's health went down in this scene
static int g_hp = -1;             // last frame's
static const char *g_kingdom;     // the kingdom the current stage belongs to (its key)
static bool g_escape, g_escape_postgame;  // in the final escape (from the wedding room into the basement)
static char g_last_stage[128];

// base, base_nohit; once the game is beaten also post, post_nohit (rematches: wherever they are fought)
static void fire(const char *base, const char *post, bool nohit, bool postgame) {
    char ev[128];
    send(base, false);
    if (nohit) snprintf(ev, sizeof ev, "%s_nohit", base), send(ev, false);
    if (postgame) {
        send(post, false);
        if (nohit) snprintf(ev, sizeof ev, "%s_nohit", post), send(ev, false);
    }
}

static void escape_done(const char *how) {
    if (!g_escape) return;
    g_escape = false;
    LOG("[ach] final escape done (%s)%s\n", how, g_scene_hurt ? ", Mario was hit" : ", no hit");
    fire("final_escape", "final_escape_postgame", !g_scene_hurt, g_escape_postgame);
}

static uint64_t g_seen_frame[NHOOK], g_seen_keeper[NHOOK];
// In-place reboot (Restart from the menu): forget the last boot's save, fights and scene before the hooks run again.
RT_ON_RESET(achievements_reset) {
    memset(&g_save, 0, sizeof g_save);
    g_load_pending = true, g_file = 0;
    memset(g_fight, 0, sizeof g_fight);
    memset(g_seen_frame, 0, sizeof g_seen_frame), memset(g_seen_keeper, 0, sizeof g_seen_keeper);
    g_scene_hurt = false, g_hp = -1, g_kingdom = NULL;
    g_escape = g_escape_postgame = false;
    g_last_stage[0] = 0;
}
static void on_nerve(Cpu *c, int i) {  // (no guest calls here: what the frames read is used)
    const Hook *h = &k_hooks[i];
    uint64_t now = renderer_present_count(), keeper = c->x[1];
    bool entered = g_seen_keeper[i] != keeper || now > g_seen_frame[i] + 2;  // (a nerve runs every frame it is the state)
    g_seen_frame[i] = now, g_seen_keeper[i] = keeper;
    if (!entered) return;
    if (h->what == H_LOAD) {
        if (!g_load_pending) LOG("[ach] a save is loading (%s)\n", h->name);
        g_load_pending = true;
        return;
    }
    if (h->what == H_ENDING) { escape_done("the ending"); return; }
    Fight *f = &g_fight[h->boss];
    if (h->what == H_START) {
        if (!f->active) LOG("[ach] fight: %s starts (%s)\n", k_boss[h->boss], h->name);
        f->active = true, f->hurt = false;
        return;
    }
    if (f->fired && now - f->fired < 1800) return;  // (one defeat, however many of its states end it)
    bool nohit = f->active ? !f->hurt : !g_scene_hurt;
    LOG("[ach] fight: %s beaten in %s (%s)%s%s\n", k_boss[h->boss], g_kingdom ? g_kingdom : "?", h->name,
        nohit ? ", no hit" : ", Mario was hit", f->active ? "" : " (its start not seen: since the scene started)");
    f->fired = now, f->active = false;
    char base[96], post[96];
    snprintf(base, sizeof base, "boss_%s_%s", k_boss[h->boss], g_kingdom ? g_kingdom : "unknown");
    snprintf(post, sizeof post, "boss_%s_postgame", k_boss[h->boss]);
    fire(base, post, nohit, g_save.valid && g_save.game_clear);
}

static GuestFn g_orig[NHOOK];
#define W(i) static void w##i(Cpu *c) { on_nerve(c, i); g_orig[i](c); }
W(0) W(1) W(2) W(3) W(4) W(5) W(6) W(7) W(8) W(9) W(10) W(11) W(12) W(13) W(14) W(15) W(16) W(17) W(18) W(19) W(20) W(21)
W(22) W(23) W(24) W(25) W(26) W(27) W(28) W(29) W(30) W(31) W(32) W(33) W(34) W(35) W(36) W(37) W(38) W(39)
static void (*const k_wrap[])(Cpu *) = {w0,  w1,  w2,  w3,  w4,  w5,  w6,  w7,  w8,  w9,  w10, w11, w12, w13,
                                        w14, w15, w16, w17, w18, w19, w20, w21, w22, w23, w24, w25, w26, w27,
                                        w28, w29, w30, w31, w32, w33, w34, w35, w36, w37, w38, w39};
_Static_assert(sizeof k_wrap / sizeof *k_wrap >= sizeof k_hooks / sizeof *k_hooks, "a wrapper per hook");

void odyssey_achievements_boot(void) {
    ach_start();
    g_on = ach_enabled();
    if (!g_on) return;
    g_v141 = loader_main_is_v141();
    if (g_v141)
        A = (Addrs){0x70004cfbd0ull, 0x70004d0080ull, 0x70004c7a60ull, 0x70004d38f0ull, 0x7e0, 0x898, 0x1a0, 0x8a0, 0xa38};
    else
        A = (Addrs){0x7000524cb4ull, 0x70005250ccull, 0x700051c71cull, 0x7000528678ull, 0x7d8, 0x850, 0x190, 0x858, 0x9f0};
    if (!dispatch_lookup(A.isclear) || !dispatch_lookup(A.allmoons) || !dispatch_lookup(A.gameclear) || !dispatch_lookup(A.hitpoint)) {
        LOG("[ach] the game's save functions not found: no achievements from this game version\n");
        g_on = false;
        return;
    }
    int hooked = 0;
    for (int i = 0; i < NHOOK; i++) {
        uint64_t a = g_v141 ? k_hooks[i].a141 : k_hooks[i].a100;
        if (!(g_orig[i] = dispatch_lookup(a))) { LOG("[ach] %s: no function at %llx\n", k_hooks[i].name, (unsigned long long)a); continue; }
        hle_override(a, k_wrap[i], k_hooks[i].name);
        hooked++;
    }
    LOG("[ach] watching the save and %d of the game's states (%s)\n", hooked, g_v141 ? "1.4.1" : "1.0.0");
    const char *cp = code_patches_id();
    if (cp && *cp) ach_casual("code mods");
    if (getenv("ODYSSEY_WARP") || getenv("ODYSSEY_SAVE_COMPLETE") || getenv("ODYSSEY_TEST_BOSS_END")) ach_casual("test switches");
}

// Each frame of a stage (StageScene::control, runtime/hle/odyssey_warp.c); fresh: the scene's first frame
void odyssey_achievements_frame(Cpu *c, uint64_t holder, bool fresh) {
    if (!g_on || !guest_ptr(holder)) return;
    uint64_t file = *(uint64_t *)(uintptr_t)(holder + 0x20);  // (GameDataFunction::getGameDataFile)
    if (!guest_ptr(file)) return;
    uint64_t now = renderer_present_count();
    if (fresh) {
        const char *stage = odyssey_stage_name(), *k = key_of(stage);
        if (k) g_kingdom = k;
        bool basement = !strcmp(stage, "MoonWorldBasementStage");
        if (g_escape && !basement) escape_done("left the basement");
        if (basement && !strcmp(g_last_stage, "MoonWorldWeddingRoomStage")) {
            g_escape = true, g_escape_postgame = g_save.valid && g_save.game_clear;
            LOG("[ach] final escape starts%s\n", g_escape_postgame ? " (an encore)" : "");
        }
        snprintf(g_last_stage, sizeof g_last_stage, "%s", stage);
        g_scene_hurt = false, g_hp = -1;
        for (int b = 0; b < B_COUNT; b++) g_fight[b].active = false;  // (a new scene, or the same after a miss: a new try)
    }
    int hp = (int32_t)call(c, A.hitpoint, holder, 0);
    if (fresh) LOG("[ach] scene %s: Mario's health %d\n", odyssey_stage_name(), hp);
    if (g_hp >= 0 && hp < g_hp) {
        if (!g_scene_hurt) LOG("[ach] Mario hit (health %d -> %d)\n", g_hp, hp);
        g_scene_hurt = true;
        for (int b = 0; b < B_COUNT; b++) if (g_fight[b].active) g_fight[b].hurt = true;
    }
    g_hp = hp;
    static uint64_t next_read;
    if (file != g_file) g_load_pending = true, g_file = file;
    if (!fresh && !g_load_pending && now < next_read) return;
    next_read = now + 60;
    SaveState s;
    if (!read_save(c, file, &s)) return;
    if (g_load_pending) {
        g_load_pending = false;
        ach_save_loaded();
        SaveState none = {0};
        send_changes(&none, &s, true);
    } else
        send_changes(&g_save, &s, false);
    if (s.total != g_save.total || !g_save.valid || fresh) {
        const char *kname = discord_kingdom_of(odyssey_stage_name());
        static const char *last_kname;
        if (kname) last_kname = kname;
        char text[160];
        if (last_kname) snprintf(text, sizeof text, "%s, %d Power Moons", last_kname, s.total);
        else snprintf(text, sizeof text, "%d Power Moons", s.total);
        ach_presence(text);
    }
    g_save = s;
}
