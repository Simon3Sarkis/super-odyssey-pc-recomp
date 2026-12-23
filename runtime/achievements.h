// Recomp Achievements (runtime/achievements.c): the game's events to RecompLauncher, which shows the toasts, keeps the
// unlocks and checks them against the list it hosts. Written from the channel's documentation (RecompAchievements'
// docs/SPEC.md, version 1); none of its library's code.
#pragma once
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif
// Starts the channel's thread when the launcher started the game (RL_SESSION) or Test Mode is on (RL_ACH_TEST); once.
void ach_start(void);
bool ach_enabled(void);  // (false: every call below does nothing)
// A code event ("kingdom_cap"); earlier: the save already had it when it was loaded. Kept until the launcher has it.
// other: the same event under the name an older list has, or NULL (the launcher ignores the one it does not know).
void ach_event(const char *name, const char *other, bool earlier);
void ach_save_loaded(void);
void ach_casual(const char *reason);   // unlocks from now on can't be Ranked (once per reason)
void ach_presence(const char *text);   // what the player is doing (sent when it changes, at most every 5 s)
#ifdef __cplusplus
}
#endif
