<p align="center"><img src="docs/banner.svg" alt="Super Odyssey PC Recomp" width="100%"></p>

<p align="center">
  <a href="https://github.com/Simon3Sarkis/super-odyssey-pc-recomp/releases/latest"><b>Download</b></a> ·
  <a href="#install">Install</a> ·
  <a href="#features">Features</a> ·
  <a href="#how-it-works">How it works</a> ·
  <a href="#performance">Performance</a> ·
  <a href="#known-issues">Known issues</a> ·
  <a href="docs/STATUS.md">Status</a> ·
  <a href="docs/ENGINEERING-NOTES.md">Engineering notes</a> ·
  <a href="https://github.com/Simon3Sarkis/super-odyssey-pc-recomp/issues">Issues</a>
</p>

<p align="center"><a href="https://recomplauncher.com/game/super-odyssey-pc-recomp"><picture><source media="(prefers-color-scheme: dark)" srcset="https://recomplauncher.com/assets/press/launcher/badge-light.svg"><img alt="Get it on RecompLauncher" src="https://recomplauncher.com/assets/press/launcher/badge-dark.svg" height="48"></picture></a></p>

**Super Odyssey PC Recomp** is a native PC port of *Super Mario Odyssey* (Switch 1.0.0 and 1.4.1) for Windows, Linux
and the Steam Deck - and an experimental Apple Silicon macOS build - built by static recompilation from your own copy
of the game. No emulator runs while you play: the game's code is compiled into a native program and its Switch services
and NVN graphics are reimplemented on Vulkan.

> [!IMPORTANT]
> **Bring your own game.** Nothing from Nintendo ships here - no game files, code, assets or fonts. You need the
> extracted **`exefs`** and **`romfs`** folders of your own copy of Super Mario Odyssey (1.0.0, or 1.4.1 with the
> update's full `romfs`). Instructions for obtaining game files are not provided.

> [!NOTE]
> **AI-made, human-tested.** AI agents write the code - mostly **Claude** (Anthropic), with fixes and features from
> OpenAI **Codex**, **DeepSeek V4.1 Flash** and human contributors. The maintainer directs the work, tests every build
> on a Windows PC and a Steam Deck, reproduces reports and runs releases. Prompt and rules: [How this was made](#how-this-was-made).

> [!WARNING]
> **Early preview.** The whole game is playable, but some places still have trouble ([Known issues](#known-issues)).
> Above 60 FPS is less smooth than 60; if something breaks at a high frame rate, set **Performance > Frame rate** to 60
> for that moment and report it.

## Features

- **The whole game, 1.0.0 and 1.4.1**, from your own files, 1:1 with the Switch in picture, physics, timing, audio and
  behaviour; enhancements are optional and off unless they only add speed or resolution.
- **Fast everywhere**: 60 FPS on a Steam Deck and integrated graphics (a Ryzen 9 9950X3D's Radeon went from 54-55 to
  60 FPS in 1.4.12); caps 30-240 FPS plus **Match display** (frames above 60 are really drawn); up to 4x the Switch's
  resolution (4K and beyond); 16:9, 16:10, 21:9, 32:9, 4:3 or **Fill window** with more at the sides.
- **Image options**: DLSS / DLAA, FSR 1 / 2 / 3.1 / 4 (FSR 4 on RX 9000 only), XeSS, FSR and DLSS frame generation
  (beta), Reflex; HUD at full resolution after upscaling; FXAA / SMAA; 2x / 4x shadows, shadow quality and distance;
  texture detail and 16x AF; bloom, motion blur, smooth gradients, ambient occlusion, native HDR with grading, field of
  view, sharper HUD, Snapshot Mode at full rate / Clean Snapshot Mode, Docked / Handheld mode, dynamic resolution.
- **Stereoscopic 3D** (Display, off by default): the scene drawn from two cameras every frame, side by side or over /
  under for 3D TVs and projectors, or woven for Acer SpatialLabs and Samsung Odyssey 3D screens through their LeiaSR
  runtime (Windows; Linux x86-64 with Leia's runtime, not yet tried on a 3D screen there), with auto convergence ([docs/STEREO-3D.md](docs/STEREO-3D.md)).
- **Weak-PC ready**: shaders prepared before first play and re-prepared automatically after updates; an unseen effect
  builds once and is kept. First start on integrated graphics or a discrete card with <=2.5 GB VRAM picks the **low-end
  preset** (50% internal resolution, dynamic resolution, gradients off) and Low memory under 12 GB RAM. The menu has
  **Apply low-end PC preset**, Low GPU memory mode, opt-in 8 GB Extended memory for HD texture packs, and catch-up so
  the game stays real time below 60 FPS.
- **Controllers, keyboard, mouse and motion**: Xbox, PlayStation, Switch Pro, Joy-Cons and Steam Deck; mouse camera,
  Shift walk modifier (30% stick), every button/key/mouse bind rebindable. Prompts follow the device/controller you use
  (keys/mouse, Xbox, PlayStation, Switch) or lock in **Controls > Button prompts**. Gyro on PlayStation, Switch,
  Joy-Con, 8BitDo and Deck (also with Steam Input on) or DSU server; shake button, down throw, controller type;
  vibration, DualSense HD haptics via [RenHDrum](https://github.com/trzz1214/RenHDrum) (Windows), Switch 2 controllers
  over Bluetooth (Windows, off by default).
- **A settings UI drawn by the game**: **Options > PC Settings** in the game's own menus has every setting with
  the game's own layout, cursor, sounds and prompts; the **F1 / F8** menu adds tabs, presets, search (Ctrl+F), live
  picture, descriptions, recommendations and dark mode, by controller, mouse or keyboard.
- **Extras**: built-in updates, RomFS mods, optional [SMOO-Plus](docs/smoo-plus.md) online multiplayer (off by
  default), 5.1 surround, performance overlay, Discord activity (off), readable crash reports with matching signatures,
  Action Guide in your browser, Brazilian Portuguese translation installer and RecompLauncher support.

<p align="center">
  <a href="docs/media/shot-1-metro-street.jpg"><img src="docs/media/shot-1-metro-street.jpg" alt="Metro Kingdom at 4K" width="24%"></a>
  <a href="docs/media/shot-2-cap-moon.jpg"><img src="docs/media/shot-2-cap-moon.jpg" alt="Cap Kingdom at 4K" width="24%"></a>
  <a href="docs/media/shot-4-sand-town.jpg"><img src="docs/media/shot-4-sand-town.jpg" alt="Sand Kingdom at 4K" width="24%"></a>
  <a href="docs/media/shot-5-wooded-forest.jpg"><img src="docs/media/shot-5-wooded-forest.jpg" alt="Wooded Kingdom at 4K" width="24%"></a>
</p>
<p align="center"><sub>Captured in Super Odyssey PC Recomp at 3840 x 2160. More in <a href="docs/media">docs/media</a>.</sub></p>

## How it works

- **Static recompilation.** `tools/gen.py` and `tools/lifter.py` translate the game's ARM64 code (`main`, `sdk`,
  `subsdk` NSO modules) into C, with 1.0.0 / 1.4.1 patches in `tools/odyssey_patches.py`. The installer compiles that C
  on your PC with Zig / Clang into `extracted\odyssey_game.dll`. No game code, generated code or assets are in this repo.
- **Runtime and HLE.** `runtime/` provides a small Horizon kernel (threads and core gates, memory, timing), IPC and HLE
  services (files, saves, controllers, applets, audio), SDL3 window/input, FFmpeg movie playback, plus the installer,
  game-code builder and updater.
- **NVN on Vulkan.** `runtime/nvn/` implements the Switch's NVN on Vulkan with a Maxwell shader translator to GLSL /
  SPIR-V, prepared pipeline seed and cache, present-id frame pacing and vsync timer lock, native extra frames above 60,
  guarded GPU writes with a compute-only queue, HUD compositing after upscaling, and runtime hooks that steer game state
  without changing generated code.
- **How the game's own UI is drawn.** `runtime/hle/odyssey_options.c` hooks the Options screen's virtual functions: it
  adds a fifth **PC Settings** row (the list has room for 14), borrows the game's Data page as the category list and its
  Controls page as each settings page. `runtime/ui/game_page.mm` runs the port's option code without drawing to hand the
  game plain rows (headings, roll values, toggles, status lines), and changes go back through the same code, so settings
  apply and save exactly as from the menu. The game draws everything from your files - layout, font, red cap cursor,
  arrows, footer, slide/fade motion, sounds, rumble and button prompts. The F1 / F8 overlay and installer are Dear ImGui
  styled after the game's Options pages (light or dark, game font, live picture, tabs, presets).
- **Prompts.** `runtime/nvn/kbprompts.c` / `texpatch.c` rewrite the game's own button prompts for what you actually use -
  keyboard and mouse icons, or the active controller family's buttons (Xbox, PlayStation, Switch / Deck). PC Settings uses
  the same prompts and footer icons; custom hints (like shake) name your controller or the button to press.

## Performance

Measured with scripted runs on the test PC (Windows 11, Ryzen 9 9950X3D, RTX 4090 and its Radeon integrated graphics)
and a Steam Deck OLED unless labelled; other PCs will differ. Details and switches:
[docs/OPTIMIZATIONS.md](docs/OPTIMIZATIONS.md) and [docs/ENGINEERING-NOTES.md](docs/ENGINEERING-NOTES.md).

| Area | What was done | How | Result |
|---|---|---|---|
| Steam Deck 60 FPS | Present timing, vsync lock, early fences, guarded GPU writes, compute-only queue, direct depth reads, placed guest heap, SPIR-V slimming | `VK_KHR_present_wait` measures shown/dropped/held images and locks the 60 Hz timer to the panel; early fences let the game continue while the GPU works; pages the GPU writes are protected and only a real touch waits; small GPU writes use their own queue; bound depth is read in place; guest heap is mapped at its address; tiny SPIR-V helpers are inlined | Scripted Deck walk **42-46 -> 60 FPS**; first Cap visit **46-49 -> ~60**; guard waits **300-450 -> 0 ms / 2 s**; images held **5-9 -> 0-2** per 50 s; 1.4.12 Deck bench **60.00 FPS**, 0 skipped draws |
| Windows AMD speed and crashes (1.4.12) | Guarded writes and compute queue enabled on Windows for AMD/NVIDIA (Intel opt-in) | `VirtualProtect` pages plus a vectored exception handler: wait for the GPU on result-range faults, trap-flag single-step neighbour touches; compute-only queue | AMD iGPU Cap route **54-55 -> 60.0 FPS**; waits **~1368 -> ~4 ms / 2 s**; submissions **~1085 -> 240 / 2 s**; 12,000 frames at 60 FPS mean, no faults; RTX 4090 60/120 FPS clean; the `dispatch_compute` device-lost reproduced with it off, not with it on (unconfirmed on the reporters' cards, #330/#331) |
| Shader stutter and first start | Precompile every drawn shader, effect and compute shader; packed cache; seed checked each release; auto re-prepare after driver/version change; SPIR-V post-pass; all CPU cores | Pipeline libraries built in setup; cache keyed by the translator's source; trivial helper calls inlined out of SPIR-V; preparation runs on every core | First start **98 -> 44-51 s** (Deck **~6 -> ~3 min**); shader cache **2.2 GB -> under 0.7 GB**; a 3-minute ride translates **10** shaders itself (was thousands); vertex library CPU **175 -> 102 ms**, fragment **60 -> 13 ms**; full prep (RTX 4090) **125 -> 97 s** |
| Memory | Fewer prepared pipelines, no NVIDIA pipeline binaries, packed cache, thread-stack leak fixed, allocator trim, honest numbers | Build only first-frame shaders warm; use the driver pipeline cache on NVIDIA; one zstd file; free alternate stacks; `M_ARENA_MAX` / `malloc_trim`; log committed and resident RAM separately | Six-kingdom route **14.7-15.6 GB -> 5.8-6.6 GB**; new player **6.0-9.1 -> 4.6-6.1 GB**; steady across long sessions |
| Stutter in heavy views and CPU work | Fix port-side per-command-list costs; skip not-yet-built pipelines without holding the frame; no hold for blended/scissored full-screen sprites; flat ordered blocks for branchy GLSL; native Yaz0 unpacking off the core gate; fewer shader workers on small CPUs; gameplay catch-up | Only real full-screen passes freeze for a pipeline; emit flat ordered blocks for small branchy shaders; run decompression outside the emulated core gate; run extra game ticks below 60 | New Donk City power-line ride frames over 17 ms **73 -> 7-18** per ride; Bowser flashback on RTX 4050 Laptop **2-5 -> 60 FPS**; gate waits **11-15 -> 0**; at forced 32 FPS **60 -> 120 ticks / 2 s**; Deck first-visit effects build in the background with no frame held |
| Audio | Bound the mixer's wait by its 4 ms clock with a precise sleep, ending early when the device queue runs low | The old 16 short sleeps stretched to 17-90 ms on a busy PC; the mixer now waits by the clock and starts early when needed | ~100 s recorded walk: first-play volume glitches **425 -> 0**, isolated ticks **138 -> 0**; gap runs **5/5/8/1 -> 1/0/2/0** |
| Resolution and picture | Busy-time GPU counters for dynamic resolution; dynamic resolution switch; low-end first start for integrated and <=2.5 GB cards; glow mip-chain and high-res sampling fixes; upscaler size snapping; HUD layer and HUD quality; screen shapes; FSR 4 only on RX 9000 | Early fences made idle submission gaps look like GPU work, so count real busy time; average the glow's bright pass over the Switch's one-tap footprint; copy/sample the right mip levels; snap temporal upscaler inputs to sizes smaller targets divide into; composite UI after upscaling | Deck no longer stuck at minimum resolution (**960x540 -> 1600x900** at Match display); low-end first start reaches **60 FPS across kingdoms at 1080p** on built-in AMD graphics; glow matches an emulator within 1-2% in average colour, contrast and saturation |

<details>
<summary><b>Milestones since the first releases</b></summary>

- **0.2-0.3:** first playable builds, installer and config pages, shader preparation, Linux AppImage, high-FPS crash
  fixes, Vulkan frame generation, crash signatures, audio counters.
- **0.4:** present timing and frame pacing; memory and shader cache cuts; shadows and ultrawide/16:10; crackling fix.
- **0.5:** shader cache keyed by translator source, shipped pipeline seed, native decompression, Deck hitch fixes,
  gyro through binoculars, lower Windows RAM, crash report summaries, Korean and Portuguese menu.
- **0.6-0.9:** HUD after upscaling, glow and bloom fixes, FSR/DLSS/XeSS, AO, HDR and grading, Snapshot Mode,
  first-person, amiibo, DSU motion, mouse camera, Deck motion and 60 FPS, dynamic resolution overrides, 30/40/45 FPS caps,
  crash/menu input recorder.
- **1.0-1.3:** 1.0 release, settings menu redesign (7 tabs, presets, search, live preview), 30-240 FPS range, validation
  layer fixes, DualSense HD haptics (RenHDrum), PT-BR installer, SMOO-Plus online, Action Guide, compressed game files,
  Switch 2 controllers, HDR / FOV / soft shadows, many Intel/AMD/NVIDIA fixes.
- **1.4.0-1.4.6:** PC Settings in the game's Options, then every page drawn by the game itself; Esc pause/back; game cap
  cursor, fonts, motion and sounds; Buttons and keys page; controller hints; extended 8 GB memory; dynamic resolution
  rate; Vulkan 1.2 mode; low-end preset; crash fixes.
- **1.4.7-1.4.11:** story cutscene shaders prepared; Bowser flashback fixed in the translator (flat ordered blocks);
  depth-buffer copies for bound samples; HDR/Bloom/Motion blur with AA and upscalers; PC Settings scroll crash; Intel and
  NVIDIA 470 dynamic-state fallbacks; macOS setup folder memory.
- **1.4.12:** Windows guarded GPU writes and compute-only queue (AMD/NVIDIA default, Intel opt-in); low-end first start
  for weak discrete cards (2.5 GB or less); Windows and Steam Deck validation; release.

</details>

## How it was tested

The same test tools ship in the source as `ODYSSEY_*` variables: scripted controller, key and mouse input
(`ODYSSEY_INPUT`, `ODYSSEY_HOST_INPUT`), recorded input replays, stage warps (`ODYSSEY_WARP`), screenshots at exact
frames, slow-frame/display/shader/gate logs, sampling and GPU-pass profiles, and `tools/kingdom_tour.py` across all
kingdoms. Tests use copies of game data and saves, never a real install. GitHub CI builds each release from a clean
checkout; the exact Windows zip plays into the first kingdom and the AppImage passes the catalog probe (with and without
a software Vulkan driver) before publishing (`tools/release.sh`). More, including how earlier tests misled us:
[docs/ENGINEERING-NOTES.md](docs/ENGINEERING-NOTES.md).

## Install

**You need:** Windows 10/11 (x64), a Vulkan 1.3 GPU (1.2 experimental), AVX2 CPU recommended (older CPUs work, slower),
8 GB RAM (16 GB recommended), about 12 GB free disk space, and the extracted `exefs` and `romfs` of your own game. On
Linux / Steam Deck (experimental): a Vulkan 1.3 driver, `fuse3` if needed, and the steps in [docs/linux.md](docs/linux.md).

1. Download the latest `...-windows.zip` from [Releases](../../releases) and extract it somewhere you own (for example
   `D:\Games`, **not** Program Files). Start `SuperOdysseyRecomp.exe`; it isn't code-signed, so if SmartScreen warns
   choose **More info** > **Run anyway**.
2. In the installer choose **Your game** (the folder holding `exefs` and `romfs`) and **Install the game to** (about
   12 GB for data, saves and caches).
3. Press **Install**: it copies the data, compiles the game code for your PC (a few minutes) and prepares shaders
   (several minutes, once). Press **Play** when done. The start screen has **Play** (selected: A, Enter or Start),
   **Settings** and **Exit**; untick *Show this screen at every start* to go straight in.

<p align="center"><img src="docs/installer.png" alt="The installer" width="58%"></p>

## Updating

The game checks GitHub in the background and notes when a new version is out (it can be switched off). Open **F1 >
Updates > Download and install**, then **Restart now**. Game files, saves, settings and mods stay; the game code and
shaders are rebuilt or re-prepared once when needed. You can also extract the new zip over your folder, or use the
AppImage updater in [docs/linux.md](docs/linux.md).

## Settings and controls

Open **Options > PC Settings** in the game or the full menu with **F1** / **F8** (controller: Home / Guide button, or Back
+ Start). **Esc** pauses like a native PC game and goes back in the game's menus. In the F1 menu: **L / R** (Q / E) switch
top tabs, Down / A enters a page, B / Esc goes back, Left / Right changes a value; the right side shows the live game
picture and the selected option's description and recommendation. Categories: **Display**, **Graphics**, **Performance**,
**Overlay**, **Audio**, **Controls**, **Language**, **Mods**, **Updates**; PC Settings adds **Buttons and keys**,
**System** and **Mods & Online**.

| Switch | Keyboard | Controller |
|---|---|---|
| Left stick | W A S D | left stick |
| Right stick (camera) | mouse, or Num 8 / 4 / 5 / 6 | right stick |
| A / B / X / Y | K / J / L / I | by position (east = A, south = B) |
| L / R, ZL / ZR | Q / E, 1 / 3 | shoulder / triggers |
| + / - | Enter / Backspace | Start / Back |
| Stick clicks | F / Num 0 | stick clicks |
| D-pad | arrow keys | d-pad |

Fullscreen is **F11** or **Alt+Enter**; everything can be rebound in **Controls**. The mouse turns the camera while you
play and stays in the window until you open the menu (**Esc**) or switch away; sensitivity, invert and off are in
Controls. With keyboard controls every key is all or nothing, so Mario runs - hold **Left Shift** to walk (30% stick) or
change Walk modifier settings.

**Motion and haptics:** gyro works with PlayStation, Switch, Joy-Con, 8BitDo and the Steam Deck's own gyro (also with
Steam Input on; leave gyro unmapped in Steam's layout) or a DSU server, with sensitivity, inversion, calibration, a
**Shake button**, Two Joy-Cons controller type for the down throw, and a virtual **amiibo** figure. **DualSense HD haptics**
(Windows, #247) need the official [RenHDrum 0.7.2 DLL](https://github.com/trzz1214/RenHDrum/releases/tag/v0.7.2) beside
`SuperOdysseyRecomp.exe` and a DualSense / DualSense Edge as Mario's controller (USB or Bluetooth; use it directly if
Steam Input presents a virtual pad); vibration strength is 25-100%, standard SDL rumble is the fallback
(`ODYSSEY_RENHDRUM=0`). **Switch 2 controllers** (Pro Controller 2, Joy-Con 2) over Bluetooth on Windows: turn on
**Controls > Switch 2 controllers**, restart, hold Sync until the lights sweep; don't pair them in Windows Bluetooth.
A left and right Joy-Con 2 pair is one controller; see `runtime/switch2_proto.h` for the map.

## Files and saves

The program folder holds the program; the install folder (same unless you choose another) holds `extracted\` (your game
data plus `odyssey_game.dll`), `save\`, `cache\` (compiled shaders and pipelines), `settings.ini`,
`SuperOdysseyRecomp.log`, `screenshots\`, and `mods\` (optional RomFS mods in `mods\<Mod name>\romfs\...`; Atmosphere
layout works too). Never share `extracted\` or anything built from it - it's Nintendo's game.

**Loose files instead of a whole archive:** a mod can hold a folder named like one of the game's archives in place of
the archive itself - `mods\<Mod name>\romfs\ObjectData\Mario.szs\Mario.bfres` - with only the files it changes. At
start-up they go into your own copy of that archive (files of the same name replaced, others added; a folder for an
archive the game hasn't becomes a new one), so the mod stays small and the rest of the archive is your own game version's.
`ODYSSEY_MOD_UNPACKED=0` leaves such folders out.

**Brazilian Portuguese fan translation:** the separately obtained JumpManClub Brasil v1.1 RomFS mod is selected with
**Controls > System language > Português (Brasil)** and uses the game's US English slot; see [docs/PT-BR.md](docs/PT-BR.md)
for installation, limits and credits. Nothing is bundled and nothing downloads without confirmation.

**Arabic fan translation:** Arabic_Hesham, for game version 1.4.1, is selected with **System > Language > Arabic** in the
same way; see [docs/ARABIC.md](docs/ARABIC.md).

## Report a problem

Open an [issue](../../issues) with what happened and where (a screenshot or short clip helps), your game version (1.0.0
or 1.4.1), port version, OS, CPU, GPU and driver, and `SuperOdysseyRecomp.log` from the install folder (it contains no
game files). After a crash, use **Copy crash report** in the error box (summary, place, stage, settings); for a graphics
glitch press **F9** where it happens to save the frame's details into the log. A save from just before the problem helps.

## Known issues

- **Preview quality**: glitches can appear in untested places; report them with a screenshot.
- **Above 60 FPS** is less smooth than 60 for now: game logic updates 60 times a second and on 1.4.1 only drawn frames go
  faster; the busiest views (New Donk City from high up) can drop frames on any PC; painting transitions play at 60.
- **Rare first-use hitch** from an unseen effect building once; **Draw distance > Very high** is heavy (halved the frame
  rate in New Donk City on a fast PC; High costs little).
- **AMD / Intel**: running dust as black squares on some AMD cards (#103); older Intel integrated graphics limits
  (Vulkan 1.3 recommended; Intel guarded writes opt-in and untested); #330/#331 AMD `dispatch_compute` crashes are
  addressed in 1.4.12 but not confirmed on those cards.
- **Online features** needing Nintendo's servers don't work; **code mods** (exefs patches, IPS/pchtxt, online mods) can't
  work because game code is rebuilt from the original - RomFS mods work, SMOO-Plus too (on both versions). **1.4.1** is newer and less
  tested than 1.0.0.
- **Linux / Steam Deck are experimental** and less tested than Windows (Vulkan 1.3 recommended, 1.2 experimental);
  **macOS** is experimental and untested by the maintainer.
- **Windows Defender** may flag the unsigned program by its ML guess (`!ml`); report it at
  https://www.microsoft.com/wdsi/filesubmission and open an issue with the detection name.

## Building from source

Windows needs MSYS2 UCRT64 (clang, SDL3, FFmpeg, shaderc, Python): `tools\setup_windows.ps1` installs them, and
[docs/BUILD-windows.md](docs/BUILD-windows.md) has details. Linux builds the AppImage in Ubuntu 22.04 containers
(`tools/linux/`, `make appimage`); macOS uses `.github/workflows/macos-build.yml`.

1. Put your extracted `exefs\` and `romfs\` into `extracted\`, or let the built program's installer copy them.
2. From an MSYS2 UCRT64 shell in this folder:

       make gen        # recompile the game from extracted/exefs into generated/
       make -j16       # build/SuperOdysseyRecomp.exe and build/odyssey_game.dll
       make dlls       # copy SDL3 / FFmpeg / shaderc DLLs next to the exe

3. A release: `make deps-windows` (LGPL-only FFmpeg), `make gen-helper`, `tools/fetch_zig.sh`, then `make dist`. The
   zip contains no game code. Debugging switches are `ODYSSEY_*` environment variables, documented where read.

## How this was made

**AI writes the code; the maintainer directs and tests it.** Nearly all of it was written by **Claude** (Anthropic,
through Claude Code): the recompiler patches, runtime, Vulkan renderer, installer, Linux version and release pipeline.
OpenAI **Codex** contributed runtime fixes and features; **DeepSeek V4.1 Flash** did recent performance passes,
including the Windows guarded writes and low-end work in 1.4.12; contributors under [Credits](#credits) added their
parts. The maintainer, [Simon3Sarkis](https://github.com/Simon3Sarkis), doesn't write code: they decide what gets worked
on and shipped, test every build on their PC and a Steam Deck on both game versions, play through the game to find and
reproduce bugs, and run issues and releases. Bug reports are handled the same way: the maintainer tests, an AI writes
the fix.

**The prompt the agents use** is the repository's own instruction set: every agent starts with [AGENTS.md](AGENTS.md)
(or [CLAUDE.md](CLAUDE.md)), which points to [docs/AI-HANDOFF.md](docs/AI-HANDOFF.md). That brief holds the owner's
goals and current state, priorities, the build/test loop (including the fast Steam Deck loop, `tools/deck_dev.sh`), and
the rules: measure first; one change behind one switch; test on copies only and never touch the owner's real install or
saves; report real numbers, not guesses; never push, publish or comment without the owner's say-so. Changes are made in
separate checkouts and brought over by hand. See [CONTRIBUTING.md](CONTRIBUTING.md) for bug reports and pull requests.

## Credits

- **Power Moon Recomp** contributors - the Super Mario Odyssey port this project continues (MIT; original repository no
  longer online). **[LAS Recomp](https://github.com/peiikai/LASRecomp)** by Peiikai and contributors - the static
  recompiler, runtime, renderer and frame interpolation it is built on (MIT).
- **[Odyssey Recomp](https://github.com/rwwo8/OdysseyRecomp)** contributors - the drawn-shader list
  (`known_programs.txt`, merged with ours) and compiling only drawn shaders and effects before first start; thanks to
  Eggtooth for the measurements in [#94](https://github.com/Simon3Sarkis/super-odyssey-pc-recomp/issues/94).
  **[PrimeRecomp](https://github.com/gminustwo/primerecomp)** - GPU ASTC decoder (`runtime/nvn/vulkan/astc_gpu.c`) and
  scratch memory (MIT). **[MacNativeGames](https://github.com/ly05010419/MacNativeGames)** - package reading (MIT,
  `tools/vendor/macnativegames`); **[TotK PC Recomp](https://github.com/valentderah/totk-pc-recomp)** - hactool build
  script.
- **[Savage Wind Recomp](https://github.com/Revivedx/SavageWindRecomp)** by Revivedx and contributors - motion sensor
  orientation for binocular gyro aiming (#53, MIT). **[mkw-recomp](https://github.com/adriadam10/mkw-recomp)** by
  adriadam10 - Switch 2 controller Bluetooth LE support (`runtime/switch2*`, MIT, carried into dkb-pc-recomp with HD
  rumble); SDL's Switch 2 driver for the motion axes (zlib). **Rekarina** - the settings menu layout (top tabs, live
  picture) inspired its menu; no code or artwork used. **[OdysseyDecomp](https://github.com/MonsterDruide1/OdysseyDecomp)**
  - names and structure of the game's code for debugging (no code included). **[Switchbrew](https://switchbrew.org)** and
  **[envytools](https://github.com/envytools/envytools)** - Switch interfaces and Maxwell documentation.
- An MIT-licensed open-source project's audio renderer and shader instruction decoders
  (`third_party/ryujinx/LICENSE.txt`). Libraries: [SDL 3](https://libsdl.org) (zlib), [FFmpeg](https://ffmpeg.org) (LGPL,
  dynamic), [Dear ImGui](https://github.com/ocornut/imgui) (MIT),
  [Vulkan Memory Allocator](https://github.com/GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator) (MIT),
  [shaderc](https://github.com/google/shaderc) (Apache 2.0), [SMAA](https://github.com/iryoku/smaa) (MIT),
  [AMD FSR 1](https://github.com/GPUOpen-Effects/FidelityFX-FSR) (MIT), [Roboto](https://github.com/googlefonts/roboto)
  (Apache 2.0), NVIDIA DLSS (NVIDIA RTX SDK license). In the release: [Zig](https://ziglang.org) (MIT) with
  LLVM/Clang/LLD (Apache 2.0 with LLVM exception), MinGW-w64 headers, [Python](https://www.python.org) (PSF) with
  [Capstone](https://www.capstone-engine.org) (BSD), [Unicorn](https://www.unicorn-engine.org) (GPL 2.0) and
  [LZ4](https://github.com/python-lz4/python-lz4) (BSD); all licenses are in `licenses/`.
- **Contributors:** **[galaxyhf](https://github.com/galaxyhf) (Caio Silva)** - Brazilian Portuguese localization and
  installer, Discord activity, accented Windows paths (#78), mouse in the game's menus (#86); **zzzarathustra-dev** -
  shader precompilation and first Steam Deck defaults; **Codex** (OpenAI) - runtime fixes and features; and everyone who
  sent logs, crash reports, saves, screenshots and videos. The installer's pixel-art background and icon are original
  artwork made for this project.

## For other recomp projects

What went wrong and what fixed it: [Engineering notes](docs/ENGINEERING-NOTES.md) (testing, crashes, memory, pictures,
sound, shader stutter and Steam Deck 60 FPS) and [Performance techniques](docs/OPTIMIZATIONS.md) (frame pacing, not
waiting for the GPU, shader preparation, high frame rates, HUD after upscaling, screen shapes - each with measurements).
The code is MIT licensed: take what helps.

## Legal and license

Fan project; not affiliated with, endorsed by or sponsored by Nintendo. *Super Mario Odyssey* and *Nintendo Switch* are
trademarks of Nintendo. No game files, code, assets or fonts are in this repo or its releases; nothing built from your
game files (`extracted/`, `generated/`, `odyssey_game.dll`) may be shared. You must provide the extracted files of your
own legally obtained copy.

This repository's code is under the [MIT License](LICENSE) (keeping LAS Recomp's and Power Moon Recomp's notices);
third-party components keep their own licenses (above and `third_party/`). This covers this project's code only and
grants nothing for Nintendo's game.
