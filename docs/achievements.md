# Achievements (RecompLauncher)

When RecompLauncher starts the game, the game tells it what happens: a kingdom done, a boss beaten, all the moons of a
kingdom. RecompLauncher shows the toasts and keeps the unlocks; the list of achievements lives on its website
(recomplauncher.com, the game's Achievements page). Started any other way, the game does none of this.

The code: `runtime/achievements.c` (the channel, written from RecompAchievements' `docs/SPEC.md`) and
`runtime/hle/odyssey_achievements.c` (what the game does). It works the same on game versions 1.0.0 and 1.4.1.

## The events

| Event | When |
| --- | --- |
| `kingdom_<k>` | The kingdom's story is done (not for the Mushroom Kingdom) |
| `story_<k>_<n>` | The kingdom's story has reached step n (2 and up). The game moves it as the story goes on, not always one up; a loaded save sends every step up to its number |
| `moons_all_<k>` | Every Power Moon of the kingdom |
| `moons_all_toad` | All 14 of Captain Toad's Power Moons |
| `moons_999` | 999 moons in all |
| `game_clear` | The game beaten |
| `boss_<b>_<k>` | Boss b beaten in kingdom k |
| `boss_<b>_postgame` | Boss b beaten after the game was beaten (rematches, wherever they are) |
| `final_escape` | Out of the Moon's collapsing cave after the wedding-room fight |
| `final_escape_postgame` | The same after the game was beaten (the encore) |
| `..._nohit` | Each boss and escape event again when Mario's health never went down in that fight |

The list on the website has names of its own for the same events, from before the game had any (`cap_kingdom_complete`
for `kingdom_cap`, `boss_topper_cap_down` / `_nohitdown` for `boss_topper_cap` / `_nohit`). RecompLauncher compares whole
names, so 1.5.0 to 1.5.2 unlocked nothing with that list. Since 1.6.0 each event of the list is sent under both names
(`k_list_names` in `runtime/hle/odyssey_achievements.c`); the launcher ignores the one its list doesn't have.

Kingdoms (k): `cap` `cascade` `sand` `lake` `wooded` `cloud` `lost` `metro` `snow` `seaside` `luncheon` `ruined`
`bowser` `moon` `mushroom` `dark` `darker`.

Bosses (b): `topper` `harriet` `rango` `spewart` `broode` `knucklotec` `torkdrift` `mecha_wiggler` `mollusque_lanceur`
`cookatiel` `lord_of_lightning` `mecha_broodal` `bowser`.

When a save is loaded, what it already has is sent as "earlier" (kept, but not Ranked): the kingdoms done with the fights
their story can't be finished without, the moons, and the final escape once the game is beaten. The save doesn't tell
whether a fight was won without a hit. Code mods and test switches
(`ODYSSEY_WARP`, `ODYSSEY_SAVE_COMPLETE`, `ODYSSEY_TEST_BOSS_END`) make the session Casual.

## Trying a list without the launcher

```
set RL_ACH_TEST=C:\path\to\achievements-list.json
SuperOdysseyRecomp.exe
```

Every event goes to the game's log and to `rl_achievements_test.log` next to it, under the name the list has. An event that
isn't on the list under either name is marked PROBLEM. `RL_ACH_TEST=1` works without a list.

## The current list

[achievements-list.json](achievements-list.json) is the website's list with an event for each achievement that has
one. "Tested" means checked with saves and test switches, not by playing through.

| Id | Achievement | Event | State | Note |
| --- | --- | --- | --- | --- |
| 1 | Missing a Cap? | `kingdom_cap` | tested |  |
| 2 | Take that, Topper! | `boss_topper_cap` | built, not played |  |
| 3 | Topper topped | `boss_topper_cap_nohit` | built, not played |  |
| 4 | Careful, Dinosaurs ahead! | `kingdom_cascade` | tested |  |
| 5 | Freezing Desert | `story_sand_2` | built, not played | Sand's scenario 1 is the first daytime visit with ice; beating Hariet (its first Multi Moon) makes it 2 and brings the night |
| 6 | Who turned off the Sun? | `story_sand_3` | built, not played | Sand's scenario 2 is the night with ice; beating Knucklotec (its second Multi Moon) makes it 3, the main clear (`ClearMainScenario`), and melts the ice |
| 7 | Hot Desert | `kingdom_sand` | tested |  |
| 8 | Freezing Lake | `kingdom_lake` | tested |  |
| 9 | Overgrown Infrastructure | `kingdom_wooded` | tested |  |
| 10 | Cloudy with a chance of Turtles | `kingdom_cloud` | tested |  |
| 11 | Are you lost? | `kingdom_lost` | tested |  |
| 12 | Tourist jumping by! | `kingdom_metro` | tested |  |
| 13 | Snowy Village | `kingdom_snow` | tested |  |
| 14 | Relaxing at the beach | `kingdom_seaside` | tested |  |
| 15 | Want some Lunch? | `kingdom_luncheon` | tested |  |
| 16 | This place looks ruined.. | `kingdom_ruined` | tested |  |
| 17 | Overthrowing them all in his domain | `kingdom_bowser` | tested |  |
| 18 | Plumbing job on the Moon | `kingdom_moon` | tested |  |
| 19 | Home sweet home | `story_mushroom_3` | built, not played | the Mushroom Kingdom's post-game story state (a completed save has it) |
| 20 | Dark, Darker | `kingdom_dark` | tested |  |
| 21 | Dark, Darker, yet Darker | `kingdom_darker` | tested |  |
| 22 | Walk in the Park | `boss_broode_cascade` | built, not played |  |
| 23 | Chain Chomp Unleashed | `boss_broode_cascade_nohit` | built, not played |  |
| 24 | UFO Spotted! | `boss_harriet_sand` | built, not played |  |
| 25 | No thank you, Mistress! | `boss_harriet_sand_nohit` | built, not played |  |
| 26 | Don't bring fists to a Cap fight! | `boss_knucklotec_sand` | built, not played |  |
| 27 | Stop hitting yourself! | `boss_knucklotec_sand_nohit` | built, not played |  |
| 28 | Step right up, Jump right up | `boss_rango_lake` | built, not played |  |
| 29 | No hit KO | `boss_rango_lake_nohit` | built, not played |  |
| 30 | Jumping over Poison | `boss_spewart_wooded` | built, not played |  |
| 31 | Cleanup Crew | `boss_spewart_wooded_nohit` | built, not played |  |
| 32 | Go little root go! | `boss_torkdrift_wooded` | tested |  |
| 33 | Excuse me, this is a protected Zone! | `boss_torkdrift_wooded_nohit` | tested |  |
| 34 | Battle over the Clouds | `boss_bowser_cloud` | built, not played |  |
| 35 | Punch that turtle! | `boss_bowser_cloud_nohit` | built, not played |  |
| 36 | Mechatronic Caterpillar | `boss_mecha_wiggler_metro` | built, not played |  |
| 37 | Go back to sleep! | `boss_mecha_wiggler_metro_nohit` | built, not played |  |
| 38 | Back for another round | `boss_rango_snow` | built, not played |  |
| 39 | No Hit KO 2 | `boss_rango_snow_nohit` | built, not played |  |
| 40 | Giant Octopus ahead | `boss_mollusque_lanceur_seaside` | built, not played |  |
| 41 | Who's hungry for Calamari? | `boss_mollusque_lanceur_seaside_nohit` | built, not played |  |
| 42 | Hungry Spewart | `boss_spewart_luncheon` | built, not played |  |
| 43 | Don't poison the soup! | `boss_spewart_luncheon_nohit` | built, not played |  |
| 44 | Chef Cookatiel in the Sky! | `boss_cookatiel_luncheon` | built, not played |  |
| 45 | Dinner's ready! | `boss_cookatiel_luncheon_nohit` | built, not played |  |
| 46 | Rise of the Dragon | `boss_lord_of_lightning_ruined` | built, not played |  |
| 47 | Fall of the Dragon | `boss_lord_of_lightning_ruined_nohit` | built, not played |  |
| 48 | Round Two VS Topper | `boss_topper_bowser` | built, not played |  |
| 49 | Topped again, Topper! | `boss_topper_bowser_nohit` | built, not played |  |
| 50 | Round two VS Harriet | `boss_harriet_bowser` | built, not played |  |
| 51 | Well excuse me, Mistress | `boss_harriet_bowser_nohit` | built, not played |  |
| 52 | Target Sighted | `boss_mecha_broodal_bowser` | built, not played |  |
| 53 | One small bird, one big peck | `boss_mecha_broodal_bowser_nohit` | built, not played |  |
| 54 | Madame Broode in the Cave! | `boss_broode_moon` | built, not played |  |
| 55 | Chain Chomp Unleashed #2 | `boss_broode_moon_nohit` | built, not played |  |
| 56 | Marriage Crash | `boss_bowser_moon` | built, not played |  |
| 57 | Rescued the Bride | `boss_bowser_moon_nohit` | built, not played |  |
| 58 | Final Escape | `final_escape` | built, not played |  |
| 59 | Jump Up, Superstar! | `final_escape_nohit` | built, not played |  |
| 60 | Rematch - Dark Side Topper | `boss_topper_dark` | built, not played |  |
| 61 | Topper got Topped! | `boss_topper_dark_nohit` | built, not played |  |
| 62 | Rematch - Dark Side Harriet | `boss_harriet_dark` | built, not played |  |
| 63 | UFO Crashed! | `boss_harriet_dark_nohit` | built, not played |  |
| 64 | Rematch - Dark Side Spewart | `boss_spewart_dark` | built, not played |  |
| 65 | Cleanup Crew on the Moon! | `boss_spewart_dark_nohit` | built, not played |  |
| 66 | Final Ring Match | `boss_rango_dark` | built, not played |  |
| 67 | Final Hit KO | `boss_rango_dark_nohit` | built, not played |  |
| 68 | Rebuilt and ready for action | `boss_mecha_broodal_dark` | built, not played |  |
| 69 | Target Terminated | `boss_mecha_broodal_dark_nohit` | built, not played |  |
| 70 | Rematch - Knucklotec | `boss_knucklotec_postgame` | built, not played |  |
| 71 | Stop Hitting Yourself! Again! | `boss_knucklotec_postgame_nohit` | built, not played |  |
| 72 | Rematch - Torkdrift | `boss_torkdrift_postgame` | tested |  |
| 73 | Stop stealing our Flowers! | `boss_torkdrift_postgame_nohit` | tested |  |
| 74 | Rematch - Mecha Wiggler | `boss_mecha_wiggler_postgame` | built, not played |  |
| 75 | Shutdown! | `boss_mecha_wiggler_postgame_nohit` | built, not played |  |
| 76 | Rematch - Mollusque-Lanceur | `boss_mollusque_lanceur_postgame` | built, not played |  |
| 77 | Calamari up for grab! | `boss_mollusque_lanceur_postgame_nohit` | built, not played |  |
| 78 | Rematch - Cookatiel | `boss_cookatiel_postgame` | built, not played |  |
| 79 | Tasty Chicken Soup | `boss_cookatiel_postgame_nohit` | built, not played |  |
| 80 | Rematch - Lord of Lightning | `boss_lord_of_lightning_postgame` | built, not played |  |
| 81 | Dragon Tamer | `boss_lord_of_lightning_postgame_nohit` | built, not played |  |
| 82 | Rematch - Bowser | `boss_bowser_postgame` | built, not played |  |
| 83 | So long, King Bowser! | `boss_bowser_postgame_nohit` | built, not played |  |
| 84 | Encore - Final Escape | `final_escape_postgame` | built, not played |  |
| 85 | Saving the Bride one more time | `final_escape_postgame_nohit` | built, not played |  |
| 86 | Moon Collector - Cap Kingdom | `moons_all_cap` | tested |  |
| 87 | Moon Collector - Cascade Kingdom | `moons_all_cascade` | tested |  |
| 88 | Moon Collector - Sand Kingdom | `moons_all_sand` | tested |  |
| 89 | Moon Collector - Lake Kingdom | `moons_all_lake` | tested |  |
| 90 | Moon Collector - Wooded Kingdom | `moons_all_wooded` | tested |  |
| 91 | Moon Collector - Cloud Kingdom | `moons_all_cloud` | tested |  |
| 92 | Moon Collector - Lost Kingdom | `moons_all_lost` | tested |  |
| 93 | Moon Collector - Metro Kingdom | `moons_all_metro` | tested |  |
| 94 | Moon Collector - Snow Kingdom | `moons_all_snow` | tested |  |
| 95 | Moon Collector - Seaside Kingdom | `moons_all_seaside` | tested |  |
| 96 | Moon Collector - Luncheon Kingdom | `moons_all_luncheon` | tested |  |
| 97 | Moon Collector - Ruined Kingdom | `moons_all_ruined` | tested |  |
| 98 | Moon Collector - Bowser's Kingdom | `moons_all_bowser` | tested |  |
| 99 | Moon Collector - Moon Kingdom | `moons_all_moon` | tested |  |
| 100 | Star Collector - Mushroom Kingdom | `moons_all_mushroom` | tested |  |
| 101 | Moon Collector - Dark Side | `moons_all_dark` | tested |  |
| 102 | Moon Collector - Darker Side | `moons_all_darker` | tested |  |
| 103 | I'll be your 1-Up Girl! | `story_metro_4` | built, not played | the first festival (scenario 3) is completed at scenario 4 (peace, the main clear); was the same event as #12 |
| 104 | Thanks, Captain Toad! | `moons_all_toad` | tested | all 14 of the hint list's Captain Toad moons (`キノピオ隊長` objects) |
| 105 | 999 Moons! That's a lotta Moons! | `moons_999` | tested |  |
