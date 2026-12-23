# Steam Deck work, from 2026-12-22 (state note)

What was measured and changed on 2026-12-22 and 2026-12-23, for version 1.6.0. The goals: go through all open pull requests and
issues, and get at least 60 real FPS at 10 W on the Steam Deck through the whole game, without hitches. First on the Deck
alone, then on Windows (RTX 4090, and the AMD graphics built into the Ryzen 9 9950X3D). The names in brackets (`c7_dock`) are test runs. The update makes every
player rebuild the game code once.

## Windows (2026-12-23, RTX 4090)

- Updating the game code: 187 s on 1.4.1, 280 s on 1.0.0 (252 / 254 s once #360 was in, beside other work); both play (Sand Kingdom, hit sensors 600 frames, 0 differences).
- An install prepared by 1.5.2 keeps its shaders: only a short pass (7.5 s) for the new variants.

- All 17 kingdoms against 1.5.2, picture by picture (`tools/kingdom_tour.py`): the same but for what moves by itself.
  1.5.2 found ~250 prepared libraries per kingdom and compiled ~2,800 (below); the new build compiled 4.
- DLSS and FSR 3.1 (Quality, 4K, 120 FPS), and 1.0.0 with a second player: run and quit cleanly.

### Prepared shaders the driver could no longer read (fixed; also in 1.5.2 and before)

At most starts on this PC ~80 % of the prepared libraries were compiled again while playing ("made by the driver" in the
`[census] libraries` line): 576 of 758 earlier runs on this card. The keys in `cache/vk_pipelines.bin` were all there, the
contents not readable: NVIDIA's driver packs every entry with a zstd dictionary it trains itself (entry `_NVDICT_`, one
per file; the id is in each frame's header) and goes by the dictionary in its own shader cache
(`%LOCALAPPDATA%\NVIDIA\GLCache`), which all programs share. That cache started afresh twice in one hour of tests, each
time with another dictionary; one full preparation writes ~660 MB into it. From then on our file was useless, for good.

Now `cache/driver` is the driver's cache for this game (`vk_driver_cache_here` in device.c: `__GL_SHADER_DISK_CACHE_PATH`,
`_SIZE`, `_SKIP_CLEANUP`, set before the driver is loaded; documented for Linux, the Windows driver (610.x) reads path and
size too). With an empty one the driver takes the dictionary from our file, so worn-out installs work again at once. The
folder has to exist, foreign letters are fine. `ODYSSEY_DRIVER_CACHE=0` turns it off.

The same worn-out install, Metro -> Sand, in turns:

| | libraries found | compiled while playing | long frames logged |
|---|---|---|---|
| off | 648 / 528 | 3,152 (96.6 s) / 2,572 (12.9 s) | 1 / 13, worst 34 / 49 ms |
| on | 3,188 / 3,388 | 12 (0.04 s) / 12 (0.02 s) | 0 / 0 |

Fresh install: 1,001 of 1,001 found at the second start. Not tested: NVIDIA on Linux.

### AMD on Windows: crash at the start (fixed; only ever in this work, not in a release)

Freeing a program's shader modules once its pipeline libraries are made (`prog_modules_drop`, 409 MB less on the Deck) is
allowed by Vulkan and works on RADV and NVIDIA. AMD's Windows driver (`ODYSSEY_GPU=1`) failed to link afterwards
(-1, -3, -13) and crashed in `amdvlk64.dll` 3 to 14 s after the start, 6 of 6 runs; it probably still reads them. With
`ODYSSEY_KEEP_MODULES=1` 4 of 4 were fine, and 1.5.2 never did it. They are now freed only on the two drivers it was tried
on (`g_vk.modules_free`, device.c); Intel, AMD on Windows and all others keep them. After that: 4 of 4 starts, Metro and
Sand at 60 FPS (720p), and nothing compiled at the second start (1.5.2: 300).

### Speed and memory against 1.5.2 (RTX 4090, nothing else running, 1.5.2 with a driver cache that works)

| | 1.5.2 | this work |
|---|---|---|
| 60 FPS, Metro -> Sand -> Luncheon -> Wooded, longest frame | 22 / 31 ms | 19 / 20 ms |
| the same, RAM in use | 5,862 / 5,835 MB | 5,362 / 5,476 MB |
| limit 240, 4K, no upscaler, Metro -> Sand (one run each) | 160.4 FPS | 172.0 FPS |
| limit 240, 4K, FSR 3 Quality (three each) | 159.1 / 161.1 / 159.1 | 155.9 / 155.4 / 155.3 |

- With an upscaler the motion of moving characters takes back what the rest gained. `ODYSSEY_OM_AB=1` in one run, with
  another game loading the card: 12.9 ms a frame with it, 11.0 without (the 0.7 ms in ENGINEERING-NOTES was without that
  load). It matters above 60 FPS only; making it cheaper is open.
- These runs had `ODYSSEY_MEM_TRACE=1`, which in the new build also logs what the memory is made of and holds one frame for
  20-30 ms each time (the 41 ms frames in them). Without it the longest was 14-17 ms, as in 1.5.2 (15). It may have cost the
  new build a little in the table too. A repeat without it at 08:55 was useless: another game had the card at 95 %.
- Vulkan's validation layer over 1,300 frames of Metro and a kingdom change: only AMD's own FSR 3 shaders are reported
  (compute derivatives not enabled; unchanged since 1.5.2). The layer itself then hangs and crashes in the next kingdom,
  with and without `ODYSSEY_VK_PRESENT_WAIT=0`.

### The last round before 1.6.0 (2026-12-23, midday)

- **A crash at the start**, once in ~50 starts, found while testing achievements: a byte lost while the graphics driver
  imported the heap (ENGINEERING-NOTES, Crashes). Since the fix 24 of 24 starts, most of them with every core busy, and a
  restart in place (`ODYSSEY_REBOOT_AT=900`).
- **Every file through the unpacker of ours** (`ODYSSEY_SZS_OWN=1`): Metro -> Sand on 1.4.1 and 1.0.0, ~2,000 files each,
  the picture right.
- **Achievements** with RecompLauncher's own list: a finished save unlocks 64 on both game versions, a new one none.
- **AMD on Windows** (`ODYSSEY_GPU=1`): 60 FPS on both versions, Anti-Lag 2 switches on (its delay not measured).
- **The packages GitHub built**: the AppImage on the Deck built its game code in 575 s and held 60 FPS for two minutes; a
  damaged malloc (`ODYSSEY_TEST_CRASH=heap`) ends with its report after 20 s.

## How it is measured

- `tools/deck_tour.sh <name> [kingdom...]`: through Steam in Gaming Mode, per kingdom the arrival, camera turns and two
  runs; `tools/linux/deck/deck-meter.py` logs chip power (the figure the power limit applies to) and clocks four times
  a second, `deck-report.py` makes the table. `GAME_ENV=ODYSSEY_SAMPLE_AT=1500,ODYSSEY_SAMPLE_SLOW=24,ODYSSEY_SAMPLE_STACK=1,ODYSSEY_SAMPLE_THREAD_NAME=present`
  adds what the game's main thread did in each slow frame (`build/slow_stacks.txt`).
- The Deck sits in its dock on a 4K screen: the game gets 1280x720 there. In the hand it is 1280x800 (11 % more
  pixels): `FULL= ` with `LAUNCH=steam` gives a 1280x800 window.
- No frame generation or in-between frames in any figure. The Deck's own power limit (15 W) and clocks are untouched.

## Baseline (today's branch, game 1.4.1, a player's defaults: Docked, 100 % resolution)

2026-12-22, Gaming Mode, limit 60. Per kingdom the arrival, camera turns and two runs. 1 % low = the slowest 1 % of frames.

| Kingdom | FPS | 1 % low | longest (ms) | watts | GPU MHz / busy | CPU MHz |
|---|---|---|---|---|---|---|
| Cap | 60.0 | 52.2 | 44, 32, 19 | 5.7 | 800 / 48 % | 2062 |
| Cascade | 60.0 | 51.6 | 40, 24, 23 | 5.6 | 691 / 41 % | 2064 |
| Sand | 60.0 | 49.5 | 35, 26, 25 | 6.0 | 788 / 49 % | 2156 |
| Lake | 60.0 | 51.6 | 42, 28, 21 | 5.5 | 772 / 47 % | 2033 |
| Wooded | 60.0 | 47.4 | 43, 29, 25 | 5.9 | 683 / 36 % | 2120 |
| Cloud | 60.0 | 55.8 | 37 | 5.4 | 809 / 51 % | 2009 |
| Lost | 60.0 | 48.7 | 31, 26, 23 | 6.8 | 689 / 44 % | 2428 |
| Metro | 59.9 | 45.2 | 36, 34, 32 | 6.5 | 708 / 46 % | 2395 |
| Snow | 60.0 | 55.6 | 36 | 5.5 | 801 / 45 % | 1991 |
| Seaside | 60.0 | 46.7 | 47, 37, 27 | 5.9 | 699 / 41 % | 2130 |
| Luncheon | 60.0 | 51.2 | 44, 22, 21 | 5.3 | 661 / 39 % | 2057 |
| Ruined * | 60.0 | 56.5 | 36, 17, 17 | 5.8 | 790 / 52 % | 2069 |
| Bowser's * | 60.0 | 54.8 | 40, 21, 18 | 5.6 | 728 / 39 % | 2102 |
| Moon * | 60.0 | 47.7 | 40, 22, 22 | 6.6 | 737 / 45 % | 2379 |
| Mushroom * | 60.0 | 51.9 | 40, 27, 19 | 5.9 | 754 / 46 % | 2143 |
| Dark Side * | 60.0 | 54.0 | 35, 17, 17 | 5.3 | 744 / 45 % | 1999 |
| Darker Side * | 60.0 | 59.1 | 17, 17, 17 | 5.3 | 682 / 33 % | 2093 |

\* already with the spare graphics memory block (below). Castle rooms, picture bosses and Revenge stages, once loaded:
60.0, 1 % low 59.3-59.6, longest 17 ms, 4.8-6.1 W. **So the mean is 60 at 5-7 W; what is left are single stutters.**
Not measured yet: 1280x800.

## Handheld mode used 10 W where 5.5 W do (fixed, 2026-12-23)

The first Handheld tour (`b1_hh_part`) held 60 but at 9.7-10.3 W with the processor at 3.2-3.4 GHz; Docked needs 5.7 W
at 2.1 GHz. Nothing of the Deck had changed. Two causes that add up:

- The shader threads lowered their priority for every job set up ahead and raised it again after. On Linux a thread may
  not raise its own: SDL asks the system's rtkit service each time and waits. rtkit refuses more than 25 requests in
  20 s: 4,900 a minute in the system log. The threads stayed at the lowest priority, jobs came at 42 a second instead of
  thousands, and the requests alone (rtkit, polkit, D-Bus) kept the processor at its highest clock.
- In Handheld mode the last draw of a frame leaves `g_draw_relaxed` set, and the threads asked `sync_shaders()`, which
  looks at it, whether a scene is loading. So the 14,000 programs the game sets up at its start came at low priority,
  over the first minutes of play instead of the 4 s of the loading screen.

Now the jobs ahead have threads of their own, lowered once (`own_low_threads`, exec.c), and the threads ask
`builds_block()`. Same build, Cap and Cascade: `ODYSSEY_LOW_THREADS=0` 9.7 / 9.5 W at 3188 / 3100 MHz and 11,035 refused
requests (`c1_hh_off`), with the fix 5.4 / 5.2 W at 2034 / 2083 MHz and none (`c1_hh_on`). 60.0 FPS in both. It has been
there since the first versions, on every Linux PC with rtkit; Windows threads may raise their own priority.

### Handheld mode, the same tour with the fix (`c2_handheld`, 2026-12-23)

| Kingdom | FPS | 1 % low | longest (ms) | watts | CPU MHz |
|---|---|---|---|---|---|
| Cap | 60.0 | 56.8 | 24 | 5.3 | 2057 |
| Cascade | 60.0 | 56.7 | 21 | 5.2 | 2049 |
| Sand | 60.0 | 55.7 | 22 | 5.6 | 2140 |
| Lake | 60.0 | 57.3 | 25 | 5.2 | 2037 |
| Wooded | 60.0 | 51.2 | 27 | 5.5 | 2132 |
| Cloud | 60.0 | 59.5 | 17 | 5.1 | 2029 |
| Lost | 60.0 | 51.9 | 28 | 6.2 | 2374 |
| Metro | 59.9 | 45.8 | 34 | 6.0 | 2327 |
| Snow | 60.0 | 59.3 | 18 | 5.1 | 2018 |
| Seaside | 60.0 | 53.9 | 26 | 5.5 | 2130 |
| Luncheon | 60.0 | 57.0 | 23 | 5.1 | 2054 |

### The rest of Handheld mode, the busy places, game 1.0.0

- Handheld (`c2b_hh`, `c6_darker_hh`): Ruined, Bowser's, Moon, Mushroom, Dark Side, Darker Side: 60.0 at 4.9-6.0 W, 1 %
  low 52.5-59.5, longest 24 ms.
- **Busy places**, both modes (Mario put at the checkpoint flags, camera once around, then a run;
  `tools/deck_spots.sh`): 34 places in 12 kingdoms in Handheld (`c3_spots_hh`, `c6_hh`), 21 in 5 kingdoms Docked
  (`c3_spots_dock`): 60.0 at 4.4-6.8 W, 1 % low 43-59.5, longest 16-26 ms (a fall to the death: 84 and 157 ms).
- Darker Side Docked (`c6_darker`): 60.0 / 59.1 / 17 ms, 5.3 W. So all 17 kingdoms are measured in both modes.
- **The dearest picture of all: New Donk City right after the arrival** (2,900 draws a frame, standing still, `b34_city`):
  59.9 at **9.6 W**, the render thread 94 % busy at 3.1 GHz, 1 % low 49.6. 1.0.0 needs 8.7 W there. A step further or a turn
  of the camera: 5.5-6.5 W.
- Game 1.0.0, Docked (`b24_100`): Wooded, Cascade, Sand 60.0 at 5.4-5.9 W.
- 40 FPS cap (`b25_40`): 40.0, right game speed, 4.8 W. 120 FPS in the Sand Kingdom (`b32_120_two`): 115, right speed,
  7.7 W (the processor is the limit there).

## Linux: the game ran 10 frames ahead of the GPU (fixed, 2026-12-23)

Pictures are presented from a thread of their own on Linux (`async_present`, since 0.2.11). The limit of 3 unfinished
frames sits in `vk_frame_begin`, which that way doesn't pass: whenever the GPU was the slower one, the game ran ahead
until all 24 submission slots were in use, about 10 frames. So 250 ms from a button to the picture at 40 FPS, and a stop
of 200-285 ms whenever the game read a result of the GPU's (the wait is in `renderer_guard_fault`; the log's sign is
"core gate 0: thread 88 waited 250 ms" in play). Not seen in the tours: at 60 FPS and 5 W the GPU is never behind.
Now 2 frames at most (`ODYSSEY_FRAMES_AHEAD`, 0 = as before). Windows and macOS present directly and were never affected.

Sand Kingdom at 200 % resolution, more than the GPU can do (`b32_*`):

| Frames ahead | FPS | 1 % low | longest (ms) | over 50 ms | watts |
|---|---|---|---|---|---|
| no limit (before) | 38.0 | 4.6 | 320, 281, 275 | 22 | 14.7 |
| 3 | 41.6 | 21.1 | 62 | 4 | 13.7 |
| **2** | 41.5 | 26.0 | 44 | 0 | 13.7 |
| 1 | 41.5 | 26.4 | 46 | 0 | 13.6 |

At a 120 FPS limit all of them give the same 115.

## The same tour with everything below in it (2026-12-23, `c7_dock`, `c7b_dock`, `c7c_dock`)

Docked, 100 %, as the baseline above. In brackets the baseline's longest frame.

| Kingdom | FPS | 1 % low | longest (ms) | over 25 ms | watts |
|---|---|---|---|---|---|
| Cap | 60.0 | 58.6 | 19 (44) | 0 | 5.7 |
| Cascade | 60.0 | 56.7 | 22 (40) | 0 | 5.5 |
| Sand | 60.0 | 56.1 | 23 (35) | 0 | 5.7 |
| Lake | 60.0 | 57.9 | 23 (42) | 0 | 5.5 |
| Wooded | 59.9 | 47.1 | 33 (43) | 5 | 5.8 |
| Cloud | 60.0 | 59.5 | 17 (37) | 0 | 5.4 |
| Lost | 60.0 | 50.9 | 30 (31) | 2 | 6.1 |
| Metro | 60.0 | 51.8 | 28 (36) | 1 | 6.0; 9.3 in the view after the arrival |
| Snow | 60.0 | 59.5 | 17 (36) | 0 | 5.4 |
| Seaside | 60.0 | 56.4 | 24 (47) | 0 | 5.8 |
| Luncheon | 60.0 | 57.4 | 23 (44) | 0 | 5.4 |
| Ruined | 60.0 | 59.5 | 17 (36) | 0 | 5.7 |
| Bowser's | 60.0 | 58.4 | 20 (40) | 0 | 5.5 |
| Moon | 60.0 | 52.9 | 25 (40) | 0 | 5.9 |
| Mushroom | 60.0 | 57.6 | 22 (40) | 0 | 5.8 |
| Dark Side | 60.0 | 59.3 | 17 (35) | 0 | 5.2 |
| Darker Side | 60.0 | 59.5 | 17 (17) | 0 | 5.3 |

- As in the hand, 1280x800 (`c7_800`): Metro 59.8 / 41.2 / 49 ms (5 over 25), 6.1 W; Sand 60.0 / 57.1 / 24, 5.8 W; Wooded 59.9 /
  49.0 / 30 (4 over 25), 5.9 W; Cap 60.0 / 58.6 / 20, 5.8 W.
- Handheld mode (`c7_hh`): Metro 59.9 / 48.0 / 38, 5.5 W; Lost 60.0 / 52.6 / 30, 5.6 W; Moon 60.0 / 55.5 / 21, 5.6 W; Ruined
  60.0 / 59.5 / 17, 5.2 W.
- The Wooded Kingdom's poison (a recorded ride of 2026-11-18, 2 s windows; `d4c_hh`, `d4c_dock`): Handheld mean 60.5,
  lowest 60; Docked mean 59.9, lowest 58 (1.2.4: 60.5, and 59.5 with a lowest of 54-56). The first two runs had 33-55 for
  ten seconds: next section.
- With the memory change (below) the tour is the same: Metro 59.9 / 46.8 / 36 ms, Wooded 60.0 / 52.7 / 25, Sand 60.0 / 55.3 /
  24, Lost 60.0 / 54.1 / 26, Moon 60.0 / 53.5 / 24, 5.7-6.1 W (`e2_dock`).
- The tour's pictures look as before. **So every kingdom holds 60 at 5-6 W; the slow frames left are 0-5 per kingdom, nearly
  all within 10 s of the arrival.** One of 49 ms came while playing on (Metro at 1280x800: "unknown" under Hitches).

## Prepared in Desktop Mode, played in Gaming Mode: half the shaders missing (fixed, 2026-12-23)

Gaming Mode starts every program with `RADV_FORCE_VRS_CONFIG_FILE` (the half-rate shading switch of its quick menu). With it
Mesa compiles each vertex shader another way, so the saved libraries of a preparation in Desktop Mode fit only for the
fragment half. docs/linux.md tells every Deck player to install in Desktop Mode and play in Gaming Mode: about 3,600-4,600
libraries were then built while playing, over the first two sessions. Seen by chance: the ride above is started outside
Steam, with a store prepared in Gaming Mode.

Now a system with a Gaming Mode prepares as that mode asks (`vrs_as_gaming_mode`, device.c: a file of our own that says
"1x1" = off), and the mark `cache/prepared-3` says so (" vrs 1"). A store from before stays as it is: its missing half has
usually been built by playing. Same ride, Docked, the store as the preparation left it:

| | libraries missing | FPS, 2 s windows |
|---|---|---|
| as before (`v0_old`) | 3,627 | 25-51 for 20 s, mean 55.1 |
| **prepared to match (`v1_match`)** | 0 | lowest 59, mean 59.8 |

Tested the other way round (prepared in Gaming Mode, played outside it). And as a new player does it (`e4_prep`, `e5_first`): the
whole preparation outside Steam in an empty data folder, 6.4 minutes for 34,000 libraries, then the first play through Steam:
3,860 libraries loaded, none missing; Wooded 60.0, Metro 59.9 FPS.

### Files not in memory yet (`f1_cold`)

A second run finds the game's 8 GB in the Deck's memory, a player who just switched it on doesn't. `tools/linux/deck/drop-cache.py`
takes a folder's files out of the system's file cache without root. From the SD card, cold: Wooded 59.9 / 46.7 / 33 ms,
Metro 59.9 / 45.4 / 38 ms, 4 frames over 25 ms each - as with everything in memory. Also with an empty driver cache and none of what
a first session writes (`f2_first`): Wooded 59.9 / 46.3 / 41, Metro 59.9 / 47.0 / 36.

## Memory grew by 850 MB over ten kingdoms (fixed, 2026-12-23)

Not a leak, two things kept too long (`tools/linux/deck/heap-sites.c` + `.py`: memory per place in the program, two lists
compared). Display lists stayed until new ones overwrote them, also when the game had given their memory pool back
(`cmd_pool_gone`, cmdbuf.c; `ODYSSEY_POOL_LISTS=0`). And the driver kept the shader code of every program set up at the
start, 409 MB, after its libraries were built (`prog_modules_drop`, exec.c; `ODYSSEY_KEEP_MODULES=1`).

| 24 kingdom changes in a row, game 1.4.1, Docked | before (`b26b_mem`) | after (`e1_mem`) |
|---|---|---|
| memory at the end | 2,307 MB | **1,338 MB** |
| of it display lists | 713 MB | 132 MB |

No stop, no error in either. With the fix also at a 120 FPS limit, 6 kingdom changes (`e3_120`): mostly 120, 58-100 for a
moment at the arrivals, no stop. The shader part is on with RADV and NVIDIA only ("AMD on Windows" above).

## The render thread in a full picture (2026-12-23)

The dearest view (New Donk City after the arrival, 2,900 draws, `b34_city`) had the render thread 90-94 % busy, so it set the
processor's clock and with it the watts. `perf` (with `tools/linux/deck/deck-perf.py`, which names our functions) showed
mostly waits for memory, one per draw and table, not arithmetic. Changed, all without another picture:

- The game's lists are three deep: 1 for the frame, 423 it calls, 3,150 short ones those call, **one a call**. The old
  fetch-ahead looked along the handles of one call and so never did anything here. `Scout` (exec.c) reads a dozen commands
  ahead in the calling lists and asks for what comes: `cmd_list_quick` 4.4 -> 0.3 %, `exec_list`'s wait 6.3 -> 2.5 %.
- What a draw needs of its program, uniforms, textures and descriptor set is asked for when it is bound, not when it is
  read (`prog_coming`, `guest_copy_soon`, `stage_set` / `stage_set_end`).
- `texture_info`'s memo had 1,024 places by the addresses' low bits: now 4,096, spread. The program memo 256 -> 2,048.
- Large textures without write tracking (Linux) are checked for changes every 8 frames. Each check now looks at a quarter
  of its 1,024 places, so all of them within 32 frames; a texture that changed once is still compared whole.

| Same view, Docked | before (`b34`, `b34n`) | chunks (`b36`) | + memos, sets (`b40`) | + lists ahead (`b43`) |
|---|---|---|---|---|
| render thread, ms a second | 945 | 901 | 818 | **787** |
| watts | 9.6-9.7 | 9.7 | 9.4 | **9.3** |
| 1 % low | 49.6 / 47.2 | 48.5 | 48.0 | 51.3 |

What is left of it: the driver 31 %, our own code spread over many places. The next step down would be to record on two
threads (`record_thread`), which loses the GPU on AMD, cause unknown.

## Hitches: causes

| What | Seen as | State |
|---|---|---|
| Memory for the game's draw commands: a malloc for every display list, thousands in the frames after an arrival | 3-7 ms of the game thread in one frame, `rq_idle 12-17` in the `[hitch]` line | blocks of up to 256 KB come from chunks of their own (`block_small`, cmdbuf.c). First second in New Donk City: 48 -> 13 ms. Metro, Wooded, Sand in Handheld mode with the chunks off / on (`b38_old` / `b39_chunks`): frames over 25 ms 4, 3, 1 / 1, 1, 1 |
| 2,800 draws at once right after the arrival in New Donk City | 5 frames of 24-32 ms | the render thread needs 19 ms for them; not solved |
| A new 64 MB block of graphics memory, on the render thread | 26-38 ms, `tex_new 9-20` or `prefetch 14-22` | `spare_block.c` keeps one ready on another thread. On the Deck: the driver took up to 20 ms for a block, now off the render thread; no such hitch in the first two kingdoms of the run with it |
| The autosave: once per arrival, probably at every Power Moon and checkpoint | 32-48 ms, `rq_idle 19-36`, about 60 frames before the save file is flushed | the drawing thread waits for the game's main thread meanwhile. Proven by sampling the main thread (`b3_castle`, frame 2920, 45.6 ms): the save's text table, a sorted list searched from its start for every text. `odyssey_save.c` does it by halving; it needs hooks in the game code library (every player rebuilds it). Measured on the Deck, same run with it off / on (`b11_old` / `b11_new`): Cascade 43.3 / 23.5 ms, Sand 39.2 / 22.6 ms. `ODYSSEY_SAVE_TABLE=2` runs both ways and compares: no difference |
| The hit sensors' check, every frame (1.4.1; 1.0.0 had it already) | 0.30-0.55 ms per frame | native now: 0.05-0.08 ms; 1800 frames compared with the game's own, 0 differences |
| Loading screens' last frame | 72-98 ms | not looked at: nothing moves there |
| The game's own work in the frames after an arrival: thousands of display lists and models set up | 25-33 ms for 3-5 frames, `rq_idle 13-22` | spread over hundreds of the game's functions, none over 5 %: nothing to replace. The Deck's hardware picks its clock itself (amd-pstate-epp), so the game can't ask for more in advance |
| Unknown: the render thread standing still once | 44 ms in `c7_800` (frame 3829), 30 ms in `c2_handheld`, 60 ms in `e5_first` (frame 5804), everything measured at 0 | rare, not repeatable, cause open. Not the SD card (cold runs don't have more of them) and not the memory trim. Two kingdoms in turn, 17 arrivals, 24,600 frames (`f3_city`): none. The log's new line `[hitch] ... this thread ran ... ms, was ready but had no processor ..., waited ...` (Linux) tells the next time which it was |

## Pull requests (all read completely; 359, 360, 362, 363 merged 2026-12-23)

| PR | What | Verdict | Tested |
|---|---|---|---|
| 359 | sockets, 1.0.0's keyboard | take | `make test-bsd` on the Deck: 87 checks, 0 failed; the Windows part not tested |
| 360 | generator: CAS / LSE instructions | right, but every player rebuilds the game code: only together with another game-code change | `tools/test_lift_new_insns.py` on the Deck: 32 of 32 |
| 361 | code mods that can't run | code is fine, changes intended behaviour (a mod's files no longer apply with Online off): open | its test needs the SMOO-Plus download |
| 362 | updater: no update without a checksum | take; its 600 s limit also applies to the server list and the translation: add a stall limit | - |
| 363 | macOS workflow input | take | can't be tested here |
| 364 | Online: new modes, 1.4.1 (#301) | reads well; pins two new third-party programs that run as game code: open | needs their downloads |
| 365 | loose files in a folder named like an archive | take | `make test-fs-hostfs` on the Deck: 46 checks, 0 failed. Merged with the work here (both sides kept in romfs_read.c/.h and the test) and played: a mod of one loose text file in a folder named like the archive changes the title menu (`d6_loose`); the same on Windows (`ls365`), `make test-win-native` passes with the stub |

## Issues

Fixed here (`make test-message-tags test-save-table` pass on the Deck, with both versions' real texts):
- **#341** crash at Toadette's achievements (1.0.0): a text mod made for 1.4.1 (1.4.1 has one name tag more, so
  "AchievementName" is 9 there and 8 in 1.0.0; 1.0.0 reads a null name). `sarc_message_tags` renumbers the tags of such a
  mod's texts. That the reporter had such a mod on is a conclusion from the code, their log's start is missing.
- **#334** `menu_swap_ab` (Controls > "Swap A and B in menus"): A and B change places in the menus only, the icons follow. In
  the game on the Deck with a virtual controller (`d1_swap` / `d1_off`): on, the bottom button confirms at the title and
  starts the save, the icon says so; off, it doesn't.

- **#346** black rooms in the Mushroom Kingdom's castle: a lost shader job (`libs_from_cache` in exec.c, since 0.1.0). A
  worker that picked up a program's job while the draw itself looked in the cache dropped it, and the program was never
  queued again: black for 36 s on entering the courtyard, its draws missing until the area was left. Seen by chance in
  `b3_castle` (frames 4369-4488, ~28 % of one core busy: nothing was being built). Provoke it with
  `ODYSSEY_TEST_LIBS_DELAY=10`; `ODYSSEY_LIBS_REQUEUE=0` is the old behaviour. Also new: a program that waits 2 s with
  nobody working on it is queued again (log "queued again"), and one build holds the picture 10 s at most
  (`ODYSSEY_HOLD_MAX_MS`). It may be behind other "something is missing until I come back" reports.

- **#336** Cappy doesn't come back by himself with two players: reproduced and fixed (`input_players.c` read_pad). The
  game lets him return only while player two does nothing at all (`PlayerInput::isNoInputSeparateCap`), and a controller's
  left stick rests at 5-12 % on many PCs. Under 15 % his left stick is now exactly 0. `ODYSSEY_CAPPY_TEST=drift` (8 % from
  frame 2500), Mario throws at 2900: `b15_old` (`ODYSSEY_CAPPY_REST=0`) Cappy still spins out there 300 frames later,
  `b13_new` he is back after 30. The same drift from the start also blocked the title menu (2 of 2 runs), with the fix it
  doesn't (2 of 2). On 1.0.0 with the fix he comes back as well (`d2b_100`). That the reporter's stick drifts is a
  conclusion: ask them.

- **#304** "stall" after a map warp (1.4.5, Linux): its log says `malloc(): smallbin double linked list corrupted` just
  before. So a crash, and then the crash report hung: after a fault inside malloc its lock stays held, and the report's
  next malloc on that thread waits for ever. The end of the report now runs on a thread of its own
  (`plat_fatal_apart`, linux.c; `ODYSSEY_TEST_CRASH=heap`: reason, report file and box come, `b28_heap`). **What damaged
  the memory is not found**: a block of 25-40 bytes, 0.2 s after the scene change. `tools/linux/deck/heap-watch.c` keeps
  freed blocks aside and names who writes into one: 5 area changes at 120 FPS, 2.35 million freed blocks, no finding
  (`b29_old`). Next: a long run under it.

Built here, state in brackets:
- **#368** Mario's controller can be chosen (Controls; `ODYSSEY_CONTROLLER=<number or part of the name>` per shortcut)
  [the start choice works on the Deck, the row is in Controls (`d3b_row`); two pads not tried].
- **#351** AMD Anti-Lag 2 (`antilag.c`, `low_latency`), on Windows only. Mesa has it as a layer of its own and it started on
  the Deck, but there the picture is presented by a thread of its own, which the wait held up instead of the game's next
  frame (`ODYSSEY_ANTI_LAG=1` still turns it on for tests).
- **#124** a screenshot has the game's own resolution when that is larger than the window [`b18_shot`: 1440p drawn on the
  1280x720 screen, the PNG is 2560x1440 with anti-aliasing and HUD]. Making the PNG stopped the game for 1.1 s: every
  screenshot of a player is now written on a thread of its own.
- **#309** `skip_arrivals`: the arrival flight left out but on the first visit (`odyssey_arrival.c`, one hook in the game
  code) [1.4.1 `b16_on` / `b16_off`, 1.0.0 `b20_100`: skipped as soon as the picture has faded in, about 6 s earlier in play].
- **#312** `save_profile` 1-5: 1 is save/ as before, the others save/profile-<n>/ (inside save/, so the RecompLauncher's
  backup has them) [`make test-fs-hostfs`; `d5_prof`: profile 2 starts a new game from save/profile-2, the menu row shows it].
- **#366**, its first half: `sbs_full`, side by side with each eye at the full width [`b27_sbs`: both halves right on the
  Deck; no 3D display here].
- **#367** `big_cache_cores` (Windows, processors with a big L3 cache on some cores only; the row shows only there)
  [Ryzen 9 9950X3D + RTX 4090, 2026-12-23, New Donk City at the start, 720p, limit 240, in turns: off 129.0 / 130.7 / 122.1 FPS,
  on 169.7 / 167.8 / 157.8. A fourth pair is left out: something else stopped both runs for ~120 ms].

**The "sead halt" of the scripted tours** (SceneHeapResource, 512 KB; known since docs/test-0.4.0.md) is the test's own: a
warp asked for while Mario is dying. The game then takes its death path and skips the flight scene, which would have
loaded the next kingdom's files. `b4_die` gives it every time, `b6_diefly` (dies once, stands still, then flies) doesn't.
A player can't take off while dying.

#355 (Extended memory halves the rate on Linux; the option's text says so since 1.5.2's branch): with the option the
heap is 8 GB, more than one GPU buffer may have on AMD, so it is imported in windows, and the pages of an import can't
be guarded: every compute write makes the game wait for the GPU. Keeping only the first 3.25 GB as the GPU's own memory
doesn't help, since the resource heaps lie first and the scene's buffers above. What would: windows of the GPU's own
memory swapped in place of the game's pages (16 MB each, guarded during the swap), a day of risky work for an option that
only HD texture packs need. Left as it is. #203, #300 and #284 need the reporters' cards, #277 their retest.

Wishes left, and what each would take:

| Issue | What it takes |
|---|---|
| #311 mods before the start | possible already (start page > Settings > Mods, then Play): reply |
| #366 stereo 3D: a history per eye | FSR's and DLSS's state would have to exist twice (fsr31.c, dlss_probe.c); FSR could be tried on the Deck, DLSS only on the PC. Its author offers a patch (MIT) and tests. Full-width side by side is built (above) |
| #249, #333 randomizer | it is a program that runs inside the game: like Online, it must be built into the game code per version, by its authors' source. Big |
| #320 local co-op mod | the same kind; its download is a file host's archive: not opened |
| #324 a container as the source | the setup would have to read one more kind of file: open |
| #278 the newer console's update | another program for another console: a port of its own |
| #261, #262 Steam Controller (2026) with Steam Input on | its reports have to be read directly; nobody here has one |
| #280 a second achievements service | not now; RecompLauncher's are in |
| #277 frame generation on Linux | shipped; the freezes left are the reporter's to retest |
| #335, #293, #130, #279 | shipped, wait for a yes or can be closed |

#332 (FPS drops after a while, RTX 4050): its log shows Windows taking the memory away, 6.6 GB in RAM at the start, 0.9 GB
after 50 minutes with 9.6 GB in use, on a 16 GB PC: short of memory, probably. The memory fix above helps a little; ask for
"Memory use" Low (draft written).

Waiting for the reporter: #358, #316, #325, #329, #331, #342, #315, #303, #319, #294, #302, #337, #338, #332, #256, #322, #328 (both fixed in 1.4.11).
Other hardware: #347, #326, #95 (Vulkan 1.2 NVIDIA), #258, #183 (Intel), #297 (AMD on Windows), #231 (Mac), #306.
Confirmed by the reporter, can be closed: #348, #307, #318, #279, #168. #352: one of the two who see it says it works.
Waits for the website: #356 (the achievement names in RecompLauncher's list). #275 is the discussion thread.
All 63 issues open on 2026-12-23 have a place in this note.
