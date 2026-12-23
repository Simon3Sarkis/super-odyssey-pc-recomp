# How tests are run: hidden, with recorded pictures, and proven to fail

Written 2026-12-22. **This is the method, not a report: nothing marked "missing" below is built yet, and building it waits for the owner's
go-ahead.** What is said about the code was read in it on that day (1885df0), not run. Building and the Steam Deck loop:
[AI-HANDOFF.md](AI-HANDOFF.md) section 6. The kingdom tour: [KINGDOM-TOUR.md](KINGDOM-TOUR.md).

## 1. Hidden runs are the normal case on the PC

No visible window, no sound, no focus taken, no real mouse, keyboard or controller. Pictures come from the game's own
output, never from a copy of the screen.

What a hidden run sets today (always with a test copy of the game and a copied save, never the owner's install):

| For | Setting |
| --- | --- |
| no window | `ODYSSEY_HIDDEN=1` and `ODYSSEY_WINDOW=1280x720` (its size still decides the picture's) |
| no start page, update check or Discord | `ODYSSEY_NO_CONFIG=1 ODYSSEY_NO_UPDATE_CHECK=1 ODYSSEY_DISCORD=0` |
| input from a script | `ODYSSEY_INPUT` (the game's buttons), `ODYSSEY_HOST_INPUT` (keyboard, clicks, a pretended controller, menus, `<frame>:shot:<name>`), or a recorded ride: `ODYSSEY_INPUT_REPLAY` |
| no real input | `ODYSSEY_NO_USER_INPUT=1` - set it always: it is on by itself only with a script, not with a replayed ride |
| no sound, no vibration | settings file: `volume = 0.00`, `movie_audio = 0`, `vibration = 0` |
| pictures | `ODYSSEY_WINDOW_SHOT=<frame>` + `ODYSSEY_WINDOW_SHOT_PATH`, or `shot` in a script: the finished window image, **with** the port's menus and overlay. `ODYSSEY_SHOT_AT=<frame>,...`: the game's image alone |
| the end | `ODYSSEY_EXIT_AFTER_SHOT=1`, and a time limit on the process |

`tools/kingdom_tour.py` is hidden already (`--visible` shows it), and so are the pictures of `tools/regression.py`, which
come from it. **Still visible, to be changed:** the other runs of `tools/regression.py` (ride, saves, AMD, preparation)
and the game runs of `tools/release.sh`. Hand-written test scripts set `ODYSSEY_HIDDEN=1` from now on.

Missing, found while reading:
- **A real controller still gets in.** `ODYSSEY_NO_USER_INPUT` drops its events, but a controller plugged in at the start
  is opened all the same (`input_handle_event`): it can vibrate, it can change the button icons in a picture, and
  the buttons held on it are read whenever a script uses the pretended controller (`recompute_pad`, `read_pad_host`). Wanted: a run without user input opens no
  controller, and doesn't start the Switch 2 search either.
- **One switch for all of it**, for tests only and off for players, instead of the table above.
- `ODYSSEY_HIDDEN` counts as set even when it is `0`: leave it out to show the window.

To check when it is built, before a hidden picture counts:
1. The same frame of the same script, hidden and visible: is the picture the same?
2. Does the game run on at its full rate without focus and without a shown window? (`[vk] t=` lines. With the monitors
   switched off, visible runs fell to 4-10 FPS and proved nothing; the same may hold for hidden ones.)
3. Do the menus, the overlay and the in-game PC Settings page show in the picture? The system's mouse pointer and
   the 3D display's lens window (leiasr.c) are not part of the window image and never will be.

**Stays visible, few, and the owner is told before:** focus, full screen and changing between window modes, VSync, VRR
and frame pacing, frame generation as shown, HDR on a display, the real mouse, a real controller, and the last speed
figure of a change.

**Hidden is not free.** Such a run uses the processor and the graphics card, so it takes its turn on the PC like any other
(the shared "quiet" lock), and speed is measured with nothing else running. Compare hidden speed only with hidden speed.

On the Steam Deck: `tools/deck_dev.sh bench`, vibration always off, one game at a time (the shared Deck lock).

## 2. Recorded pictures: one frame, drawn again without the game

Save everything the renderer gets for one frame and draw it again in a small program. That takes seconds, not minutes, and is the same
every time, so an old and a new build can be compared pixel by pixel.

**What we have, and why it is not enough**
- Every command list is already a list of plain records in host memory (`CmdRec`, runtime/nvn/cmdbuf.c), and one function
  carries them out (`exec_list`, runtime/nvn/vulkan/exec.c; entry `backend_execute`). That is the place to record at and to play into.
- Frame interpolation draws a frame a second time from its lists and the saved executor state (`renderer_interp_replay`). It is
  the pattern to read first, but not a recorder: it works inside the running game only, and leaves out compute, uploads, copies to
  memory, counters and draws that store to memory. It is off for players because it lost the graphics device.
- `ODYSSEY_INPUT_RECORD` / `_REPLAY` record the player's *input*; the whole game still has to run.
- `ODYSSEY_DUMP_DRAW`, `ODYSSEY_INTERP_DUMP`, `ODYSSEY_DUMP_GLSL` and the F9 debug frame write out parts of a frame, for
  reading. Nothing reads them back.
- `tools/test_vk_pipelines.c` builds shaders.c without the game: a start for the small program.
- No frame recorder was found in the git history either.

**What a recording holds**
- the lists run in the frame, in order, with the lists they call; the executor's state before the first one (`st`);
- the objects the records point to (programs and their shader code, textures, samplers, pools, buffers, the window's
  images), and the guest memory the frame reads, at the same guest addresses: the records and constants hold addresses;
- the content of every image that is read before it is written: last frame's color, depth and shadow maps, exposure,
  the upscaler's history. Those exist only on the graphics card and have to be read back;
- the settings, game version, resolution and graphics card.

Memory can change while a frame is being drawn: the game writes ahead, and the graphics card writes back (the poison and paint
maps, fog). A recording must hold what each draw saw, not what was there at the end of the frame; `plat_written_pages` tells which pages
the processor wrote, but only on Windows, and asking resets its answer for the renderer, which uses it too.

**First proof, before anyone relies on it:** the frame drawn again equals the game's own picture of it, and drawing it twice gives
the same picture twice. Until both hold for a scene, that scene still needs the game.

**Record on both 1.0.0 and 1.4.1:** the title menu, PC Settings, a normal walk (Cap Kingdom), a heavy scene (New Donk City, the power lines),
and every scene that once showed a fault, among them: the Bowser flashback (NVIDIA slowdown), the Sand Kingdom's dust (#103, AMD), the Moon
Kingdom shiver (#124), poison and the paint map, the map in narrow windows (#187), Bloom with anti-aliasing, and Mario's brightness with an upscaler.

**Good for:** renderer and shader-translation changes, scaling, wide screens in the renderer, the settings that change the picture,
the graphics card's time for a frame, and AMD against NVIDIA from the same recording. The upscalers and moving-character vectors need
several frames in a row, recorded as a series.
**Not for:** processor speed, pacing, stutter, loading, sound, game logic, frame rates above 60, or anything that changes the game's own code (it
would send other commands). Those still need the game.

A new library or any download needs the owner's OK. Don't touch the files that make every player prepare the shaders again (`PREP_SRCS` in the
Makefile) for this. The recorder does nothing and costs nothing unless it is asked for.

## 3. Planted mistakes: a test counts once it has been seen to fail

Before a new check is trusted, make the mistake it should catch in a **private copy** of the source, never in the working tree or on a branch
that gets pushed. Run the check, and write down here which mistakes it noticed and which it missed. A check that misses one is
fixed, or its gap is written down.

**A mistake that can hang or reset the graphics card is never run on it**: planted mistakes of that kind can end in dozens of
graphics timeouts and a desktop that is slow until a restart. For us that means shader loops without an end, wrong buffer sizes or
addresses, and missing waits between passes: check those without the card (`spirv-val`, the shader tests), or not at all. A test that
has lost the card before (Multithreaded rendering forced on with AMD) has a switch of its own and is in no default list. After one lost device the series
stops; Windows writes each timeout to its System log as event 153 from `nvlddmkm`, so look there after a series.

Begin with the checks a release rests on. **As of 2026-12-22 that is less than it sounds:** `tools/release.sh` runs `tools/regression.py` only with `FULL=1`
(the owner wants fast releases), so 1.5.2 went out without it, and the folder its test data and accepted results were in
(`bench/`) is gone. A run without accepted results passes the picture and ride checks and only says "no baseline yet". The
data has to be made again before `FULL=1` means anything.

Mistakes worth planting:

| Check | Planted mistake |
| --- | --- |
| kingdom tour, pictures | one texture format wrong; shadows missing; the upscaler's texture bias on lighting again (the 1.5.2 fault: Mario too dark). The tour marks a mean difference above 1%, or one tile above 8%, for a look; a release stops only at a mean above 2% (`PICTURE_MEAN_LIMIT`), so a small, local fault may well pass |
| `regression.py` ride | a 30 ms pause every second |
| `regression.py` saves | a save that never reaches the game |
| `regression.py` AMD | the soft dust shadow switched off (#103) |
| `motion_check.py` | the motion of moving objects reversed |
| recordings, once they exist | one draw left out; one constant changed; last frame's image missing |

Results: none yet.

## 4. Measuring speed, rare faults and high frame rates

**Before the first run, write down** the question, the figure that would decide it, and how many runs are allowed. A difference smaller than the
spread between two equal runs decides nothing: New Donk City's busy views vary by about 5% from run to run.

**Compare old and new inside one run, or in turns (old, new, old, new).** Never with a figure from another day or another folder.
`ODYSSEY_OM_AB=1` is the pattern: the motion pass goes on and off every 100 frames, and the first frames after each change are left out.
**This PC's processor clock was lowered on 2026-12-22: no speed figure of this PC from before that, in any
document here or in an accepted `ride.json`, may be compared with a later one.** Measure the old release again beside the new build.

**Never only the mean.** Give the slowest 1% of the frames and the longest ones too. Two notes on our own tools:
- `ODYSSEY_OM_AB` left frames of 50 ms and more out of its figures without a word until 2026-12-23; its older 0.6-0.75 ms for moving
  characters is a mean of the frames below that. Now it gives the mean of all frames, and beside it without the long ones and their number.
- `regression.py` ride looks at 2-second windows (the slowest tenth) and counts frames over 25 ms; it doesn't give the slowest 1%.

**A rare freeze or crash is a fault, not bad luck.** First make it frequent: two processors (`ODYSSEY_AFFINITY=0x5`, Windows only), other load
beside it, no frame limit. Then fix it. Then at least 64 starts without it. "Couldn't reproduce it" after three starts is not a result.
Every odd start or exit goes on this list, also when the next one works:

| When | What | State |
| --- | --- | --- |
| 2026-12-21 | A run under Vulkan's validation layer with the own FSR 3.1 hung and could not be ended until the PC restarted | cause unknown |
| 2026-12-21 | Report #358, a crash | waiting for the player's log |
| 2026-12-15, 2026-12-23 | A crash as the game sets up its effects, in the first ten seconds (1.0.0, 1.4.1) | fixed: a byte lost while the graphics driver imported the heap ([ENGINEERING-NOTES.md](ENGINEERING-NOTES.md), Crashes); 24 of 24 starts since, on a busy PC |

**Rates above 60 are proven with numbers from the game.** The port draws more pictures between the game's 60 steps a second and leaves the game's
own steps alone, so everything must come out the same at every rate. The check, not run as a fixed test yet: replay one recorded ride
(`ODYSSEY_INPUT_REPLAY`) at 60, 72, 90, 120, 144, 165 and 240 and at a rate the PC can't hold, and compare the `[ride] tick N pos` lines (Mario's
place once a second of play) and the number of steps against the clock. The recording holds the input as often as the game asked for it, which can
differ with the rate: first find out how far two replays at 60 lie apart. Then jumps, cap throws, captures and timers, on 1.0.0 and 1.4.1.

**Which stage sets the rate?** Draw who waits for whom, then slow one stage on purpose: `ODYSSEY_VK_STATE_FILTER=0` does that to the render thread.
If the picture takes just as much longer, that stage is the limit; if not, leave it alone. What was found so far:
[improving-cpu-performance.md](improving-cpu-performance.md).

**A release** is tested from the packed file. Not done yet: in a folder with foreign letters, with an empty PATH, and with files damaged or missing.

**Every report ends with what was not tested**, and good news is checked by somebody who didn't build it. Test output goes to the big drives, not C:.

## 5. Recordings and pictures are game data

Recordings, their pictures, test saves and logs stay on this PC in a git-ignored folder (`build/`, `logs/`), never in the repository, a pull
request, an issue or a release. Look at `git status` before a commit.

## 6. Order of work, once the owner says go

1. The switch for hidden runs, no real controller in them, and the three checks of section 1.
2. `regression.py`'s test data made again (it is gone), its runs and `release.sh`'s hidden, and accepted results from the last release at today's
   processor clock.
3. Planted mistakes for the checks that exist.
4. The recorder: one simple scene (the title menu) up to its first proof, then the scenes listed above.
