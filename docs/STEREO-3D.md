# Stereoscopic 3D

[Back to the README](../README.md)

Super Odyssey PC Recomp can show the game in stereoscopic 3D: **Display > 3D display** in the menu (F1, or the
configuration page before the game), or **3D display** under Display in RecompLauncher's settings. The scene is drawn
twice every frame, once from each eye, by the game's own renderer - a real second camera, not a picture pushed around
by its depth buffer - and the two pictures are shown in the format the display takes.

## Output formats

| Mode | What the window shows | For |
|---|---|---|
| **Side by side** | the left eye's picture squeezed into the left half, the right eye's into the right half | 3D TVs and projectors (choose their *side by side* input), head-mounted viewers that take SBS |
| **Side by side, full width** | both eyes' pictures side by side, neither squeezed: each is as wide as half the window | a window or screen twice as wide: 3D glasses in their 3840x1080 mode, programs that take full SBS. With **Aspect ratio** on 16:9 a 3840x1080 window has two whole 1920x1080 pictures |
| **Over / under** | the left eye's picture in the top half, the right eye's in the bottom half | 3D TVs and projectors with a *top and bottom* input |
| **LeiaSR (SpatialLabs, Odyssey 3D)** | the 3D picture, woven for the lenticular screen by the display's runtime (Windows: laid over the game's own window, which stays flat) | Acer SpatialLabs screens and laptops, Samsung Odyssey 3D monitors. Windows: their software - SpatialLabs Experience Center / Odyssey 3D Hub - must be running; use borderless or windowed mode. Linux (x86-64): Leia's [LeiaSR runtime](https://github.com/LeiaInc/LeiaSR-Runtime) 1.39 or later, see below. |

With a format the display doesn't take you see two pictures; nothing else changes.

## Settings

- **3D depth** (0.1 - 6 %, default 1.5): how far apart the two eyes' pictures are, as the parallax of the far distance in
  percent of the picture's width. 1.5 % suits a monitor at arm's length; a TV across the room takes 2-3 %. Keep the far
  distance under your own eyes' separation on the screen (6.5 cm), or it strains.
- **Auto convergence** (on by default): the screen plane - the depth at which things sit exactly on the screen - follows
  what the camera looks at: Mario in play, whatever a cutscene's camera frames. It eases over about a third of a second
  through zooms and dollies and snaps at once at a camera cut, so the depth doesn't slide after a cut or jerk during a
  camera move. **Screen depth** (50 - 200 %) places the plane at that share of the target's distance: 100 % puts Mario
  on the screen, less brings him and the ground near him out in front of it, more sits everything behind it (the most
  restful for long sessions).
- **Screen distance**: with Auto convergence off, a fixed distance in the game's units (Mario is about 160 tall; the
  camera usually follows him from 800-1500 away).
- **Swap eyes**: for a display that expects the eyes the other way round. If far things look nearer than near things,
  turn it on.

While a 3D mode is on the temporal upscalers (DLSS, FSR 2/3/4, XeSS) are off - their history would mix the two eyes'
pictures - and the plain upscaler, FSR 1 and SMAA / FXAA anti-aliasing stay. Frame rates above 60 work in 3D as in 2D
(each visual frame is a pair of draws). The 30 / 40 / 45 FPS caps and scenes without extra-draw preparation (the painting
warp, loading) show flat for the moment.

## How it works

- **Two cameras from the game's own camera.** At the point where `StageScene::drawMain` makes its private copy of the
  camera for the frame (the hook the 120 FPS mode uses too, `runtime/hle/odyssey_120.c odyssey_camera_draw`), each
  draw's eye and target are moved half the eyes' separation along the camera's right vector and the view matrix is made
  again by the game's `sead::LookAtCamera`. The convergence is an asymmetric frustum: the scene
  projection's own horizontal offset (x' = x + k z; "The fog" below says why not in the view matrix): the point at the convergence distance lands on the same screen column in
  both eyes, the far distance a fixed parallax apart. Everything the game derives from its camera - frustum culling,
  the deferred lighting's position reconstruction, fog, the sun's shadow cascades, screen-space effects, the lens flare's
  occlusion test - uses the same matrix, so each eye is self-consistent. (`runtime/hle/odyssey_stereo.c`)
- **Shadows and lighting stay right.** The shadow maps are drawn from the light's camera, which the hook never touches,
  and are looked up from world positions the shaders reconstruct through the eye's own matrices. The classic artefacts of
  a driver-level stereo (shadows and lighting at half the depth, screen-space effects at the wrong eye) don't arise
  because no shader is modified: the game computes the second view itself. The HUD and the game's menus are drawn by
  their own orthographic projections and sit at the screen's depth.
- **Two draws a frame.** The draw loop runs twice per game frame, the second as an *extra draw* like the 120 FPS mode's
  (no gameplay tick, the game's temporary texture allocator reset, controller input not consumed), with the VI vsync at
  twice the visual rate. The renderer is told which eye each draw is for; the left eye's present keeps its finished
  picture (post-processed, with the HUD layer) and the right eye's present draws both into the window
  (`runtime/nvn/vulkan/exec.c vk_present_draw_eyes`). The eyes alternate strictly draw by draw, so a slow frame lowers
  the rate but never breaks a pair. Frame counts, pacing, screenshots and scripted inputs go by visual frames. In the
  side by side and over / under modes the settings menu and the overlays are drawn into both halves, squeezed, so they
  read on the 3D display (the live picture through the menu's hole is each half's own eye).
- **LeiaSR on Windows.** The Leia SR runtime the displays' software installs weaves for Direct3D and OpenGL, not Vulkan, so `runtime/nvn/vulkan/leiasr.c` makes a
  Direct3D 11 device on the same adapter, a texture shared between the two APIs (`VK_KHR_external_memory_win32`) into
  which the Vulkan side composes both eyes side by side at full size, and the runtime's `PredictingDX11Weaver` (with its
  eye tracking) renders the woven picture into a DXGI swapchain on a child window laid over the game's. The runtime is
  loaded from where the SpatialLabs / Odyssey 3D software installs it (`C:\Program Files\LeiaSR\Platform\bin`,
  `C:\Program Files\Acer\SpatialLabs\Platform\bin`; `ODYSSEY_LEIASR_DIR` for another place), its C++ members by their
  decorated names, its exceptions caught: without the SR service or an SR display the mode shows the flat picture and the
  menu says why. The child window hides while the menu is open, and the lens is asked to go to 2D for it (the menu is
  flat). The picture composed in one frame is woven in the next (one frame of latency on the 3D display), so neither API
  waits on the other.
  - The shared texture is one **without a keyed mutex** (`SHARED | SHARED_NTHANDLE`, else a legacy handle): neither side
    locks it, the CPU orders their work. A keyed-mutex texture reads as black in Direct3D unless the mutex is held -
    the first build fell back to one and the Odyssey 3D showed a black screen. Where a driver offers only that, Direct3D
    takes the mutex around the weave. `ODYSSEY_LEIASR_SHARE=nt|kmt|keyed` forces one (all three checked on an RTX 5090).
  - The compose sets its own scissor: the frame's is the window's, half the shared picture, and cut the right eye off.
  - The weaver shows the **left eye's picture alone** while the eye tracker sees no viewer (it then reports both eyes at
    0, 100, 600 mm), and while another window covers the game's (the taskbar over a window that isn't in front counts):
    not a fault. The runtime's own log says which: `C:\ProgramData\Simulated Reality\Applications\Super Odyssey PC
    Recomp\Log` ("Weaving is needed / not needed: ...").
- **LeiaSR on Linux** (`runtime/nvn/vulkan/leiasr_linux.c`). Leia's Linux runtime has a C API with a Vulkan weaver, so
  there is no second device or window: both eyes go side by side into one picture, the weaver records its pass into the
  frame's command buffer, and the woven image is drawn pixel for pixel into the window, by the presenter thread or a
  direct present. The library is loaded at run time, found as Leia's loader finds it (`SR_RUNTIME_PATH`, then the
  `library_path` in `/etc/leia/sr/1/active_runtime.json`, then the library path); nothing of Leia's is in this repo or
  needed for the build. With the menu open, without an SR display or without the runtime the window shows the flat picture.
  - X11 and XWayland: the weaver reads the window's place from its X11 id. With a fractional desktop scale under XWayland
    the window isn't in the panel's own pixels and the weave can't be right: use native Wayland full screen there
    (`SDL_VIDEO_DRIVER=wayland`).
  - Native Wayland doesn't tell a program where its window is: only a window that fills the 3D screen is woven.
  - Not with HDR output. No arm64 (Leia has no runtime for it).
  - **Not tried with Leia's runtime or a 3D screen yet**: our side of the API was run on Windows against a stand-in
    library with the same functions (a test build, `-DLEIASR_VK_TEST`), with Vulkan validation on; Linux is built by CI.
    `ODYSSEY_LOG_LEIASR=1` logs the steps, the pictures woven per two seconds and the tracked eyes.

## Scenes that aren't stages, and cameras without a target

- **The flight between kingdoms and the opening** (`DemoChangeWorldScene`, `DemoScene`) hand the scene's own camera
  straight to the view renderer - no copy to place for an eye, and the camera hook sits in `StageScene::drawMain` only -
  so they were drawn as pairs from one camera: no depth at all. `live_eye_begin` / `live_eye_end` (hle/odyssey_120.c)
  place that camera for the draw's eye before the scene's draw and put it back after it (`al::getLookAtCamera`, 1.4.1
  `0x70005b3d60`). The opening is the same code path and is untested (it needs a new game).
- **Convergence from the picture's depth.** A cutscene camera often looks at a point a unit ahead of itself (the
  Odyssey's cabin in the flight): the target's distance says nothing, and the whole room sat at the far parallax. Or
  its target is far behind what fills the picture (a close-up of the hull came 1.5% of the width out of the screen).
  Once a window frame the renderer copies 96 depth texels of the finished scene (a 12 x 8 grid over the middle of the
  picture, `stereo_depth_sample` in vulkan/exec.c; read when the copy's submission is done, no wait) and publishes the
  nearer quartile of their distances. `convergence_update` uses it in place of a target under 200 units, and blends to
  it when it is under 0.9 of the target's distance (fully at 0.7). In play the two agree (0.98 - 1.15 of the target's
  distance in the Sand Kingdom, 1.27 - 1.55 at the Lake Kingdom's arrival: never engaged in 16 of 16 log lines), so play
  is as before. Measured in the flight to the Lake Kingdom, 640-pixel eyes: the cabin - wall +3 px, Mario 0, the rack
  in front -4 (before: everything near +10); the hull close-up -7 px settling to -1 (before -10).

## Menus with Mario in them

The Odyssey's wardrobe and the pause menu draw a 3D Mario over a flat picture (`StageScene::drawMain`'s chromakey
drawing). The scene itself isn't drawn, so there is no depth to go by, and the plane stayed at the room's distance (1134
in the cabin) with Mario at 340 (wardrobe) or 500 (pause menu): 4 % of the width apart. `odyssey_stereo_menu` asks the
game's own state functions whether such a menu is on show; the plane is then at Mario's distance, at once, and back where
the scene had it when the menu goes. The shops' clerks are drawn the same way, but there the camera's target is the
clerk: nothing to do (0.2 % at most).

Test: `ODYSSEY_WARP=HomeShipInsideStage@1500 ODYSSEY_TEST_PLACE=1900:357:20:-1068`, then A (wardrobe) or PLUS (pause).

## Water: the eye before the game's graphics preparation

Some of what a stage draws takes its view not from the draw's camera but from what the game's graphics preparation
(`al::updateGraphicsPrev`) made of the scene's own camera. The water's surface is one: its vertex shader projects with a
view-projection of its own (uniform block 13: `gl_Position = cb13 * world`, the waves' height from textures by world
position). With the eye placed in `StageScene::drawMain`'s copy of the camera alone, the whole surface was drawn from
the one camera for both eyes - its waves at the same place on the screen in each, at the screen's depth, in front of
the lake they belong to ("jarring" in the Lake Kingdom).

So in a stage the scene's own camera is placed for the draw's eye **before** the preparation, and the preparation runs
for both eyes (`stage_eye_begin` / `stage_draw`, hle/odyssey_120.c; the tick's own run of it saw the game's camera). In
order: the in-between camera (on the same camera object as the hook used), the eye, the preparation, the shadow
director's camera (after the preparation: its update would overwrite it), the draw - whose copy of the camera is the
eye's already, so the hook has nothing to do - and the camera as the game made it back. `ODYSSEY_STEREO_PRE=0`: the eye
in the copy, as before.

**The extra preparation and the render thread.** The left eye's preparation is one more than the game makes in a
tick, and the game keeps what a preparation writes for the draw (the water's view-projection block) in two buffers,
written in turn. The tick's own preparation takes one; the left eye's takes the other - the one the previous picture's
right eye was drawn from, while the render thread may still be a draw behind (`rq_present_throttle`: one frame at
most). The right eye's water then came out with the left eye's matrices in some frames: a shimmer on every water
surface, in the right eye only (the Seaside Kingdom's sea, camera still: 2 to 8 right-eye jumps in 40 consecutive
frames, none in the left; none at all with the eye in the copy). `stage_draw` now runs the queued lists (`rq_drain`)
before that preparation: 0 jumps in 160 frames at 82.5 pairs and 40 at 60, 1.0.0 the same, the rate unchanged. Two
preparations per eye made it worse the other way round (the left eye read the right's), which is what gave the
two-buffer model away. `renderer_stereo_eye` also drops the guest-memory copies that draws of one submission share.

How it was found, for the next such thing: `ODYSSEY_STEREO_DEPTH=0` (both eyes from the one camera) gave identical
halves, so nothing was drawn differently in the second draw; a block-wise comparison of the eyes (fine detail matched
at zero shift where the picture's own shift is 8 px or more) marked the water and nothing else; `ODYSSEY_DEBUG_FRAME`
in a 3D frame dumps both eyes' passes at full size, and the same comparison per pass pair put the first such blocks
at the water's pass (17-19 of ~620 blocks with depth, 1.4.1; 21 on 1.0.0; after: 5 and 4). `ODYSSEY_DUMP_GLSL` with
`ODYSSEY_VK_NO_SPIRV_CACHE=1` gave the water's vertex shader to read.

## The sun's shadows: one fit for both eyes

The game fits the sun's shadow map to the view's camera in every draw (`al::GraphicsSystemInfo::updateViewGpu` ->
`al::ShadowDirector::updateViewGpu(view, camera, projection)`, 1.0.0 `0x7000a1e0d4`, 1.4.1 `0x700079e2c0`), so each eye
had a map of its own.
Where a shadow texel is about as wide as the eyes are apart the two maps rasterise a shadow differently - there in one
eye, gone in the other, changing as the camera turns. That is Shadow distance Very high in a large kingdom: the Sand
Kingdom's one map reaches 13,000 units, 52,000 at Very high (about 25 units a texel at Shadow quality High; the eyes
~35 apart). At the Switch's distance both eyes agreed.

The shadow director has a camera and projection of its own (a `sead::LookAtCamera` at +0x38, a
`sead::PerspectiveProjection` at +0x98) which it fits the map to instead while one of its graphics parameters is set
(a test camera of the game's: its tick fills it from other parameters while the flag is set, and leaves it alone
otherwise). `shadow_fit_shared` (hle/odyssey_stereo.c) puts the camera as the game made it - before the eye - and the
scene's projection there and sets the flag for the length of the draw: the map's fit and contents are the same in both
eyes and the same as in 2D, and each eye still looks it up through its own view matrix. Checked: with that camera moved
200,000 units aside every sun shadow goes (it alone decides the fit); 14 camera angles around the Odyssey in the Sand
Kingdom, matched 2D and 3D runs (`ODYSSEY_HOST_INPUT` shots after `RSTICK_LEFT` steps), at Very high and at the Switch's
distance; a shop, the cabin and the flight to the Wooded Kingdom. Both game versions: the director's layout is the same
in 1.0.0 and 1.4.1, only its place in the graphics system differs (+0xb0 / +0xb8). `ODYSSEY_STEREO_SHADOW_FIT=0`: each
eye its own fit, as before.

What else was tried, for the next reader: the eye in the projection instead of the view matrix (it never reaches the
draw - `StageScene::drawMain` builds its projection anew from the scene projection's near, far, angle, aspect and
offset); the right eye reusing the left eye's maps (`ODYSSEY_SHADOW_REUSE`: the lookups still use the right eye's own
fit, and the shadows shift); less depth bias on the map (no effect). At Very high the Odyssey's shadow also thins out
at some angles in 2D - the map is simply coarse there - and 3D now does exactly the same.

## The fog: the convergence in the projection

Until 2026-12-19 the convergence was a shear of the view matrix (row 0 += k x row 2). The picture was right, but parts of
the game take the view matrix for a pure rotation and invert it by transposing it. The full-screen fog does (fragment
shader `a115b903a03c36b9`, its block 12: the world's up axis in view space and the camera's height), and the height came
out wrong by k x (the z row's y) x (the view matrix's x translation) - up in one eye, down in the other, and more the
further a place is from the stage's origin. Read from the draws in the Lake Kingdom's zipper room (`FastenerExStage`),
the camera at height 3904.6: 3855.5 in the left eye, 3953.7 in the right. The fog's upper edge there is only some 140
units deep, so at a height near it the left eye had thick fog and the right eye none (seen on a Samsung Odyssey 3D).

Now the eye's offset goes into the scene's `sead::PerspectiveProjection` (its offset, +0xb4; k x P00 / 2) for the length
of the draw (`projection_offset`, `projection_restore`, hle/odyssey_stereo.c) and the view matrix stays a rotation and a
translation. `StageScene::drawMain` builds its own projection from the scene projection's fields, the offset included;
editing that projection's finished *matrices* is what never reached a draw. The shadow director still gets the
projection as the game made it. DLSS / FSR's camera and the ambient occlusion read the same projection (gtao.c has the
off-centre terms). Both eyes now have the height 3904.57.

Measured with the camera turned in steps on the room's lower ledge (Mario at 5800, 400, -6800), matched runs, blocks of
each eye matched to the 2D picture and counted where the brightness is off by more than 4 of 255: with the shear 48 % of
the blocks in the left eye and 46 % in the right, now 0.8 % and 0.7 %; left against right up to 71 % before, 0 % now. The
same on 1.0.0 (left against right 0 %; against 2D the drifting fog pattern itself is at another moment there). The Sand
Kingdom's town and the flight to the Lake Kingdom: as before. `ODYSSEY_STEREO_SHEAR=1`: the shear, as before.

## The mirror

The Odyssey's cabin has a mirror (`HomeMirror`). `al::ShaderMirrorDirector` reflects the scene's camera in it once a
tick; `al::ViewRenderer::drawMirror` draws the room from there with the *draw's* projection; the glass looks that picture
up through projection x mirror camera, a matrix `al::MirrorActorBase::control` writes into the mirror's material, once a
tick too. In 3D the picture was drawn with the eye's off-centre projection and looked up with the centred one: the
reflection slid sideways, the other way in each eye and past the picture's edge in the right one, and both eyes had the
one reflection, with no depth of its own.

`odyssey_stereo_mirror` (hle/odyssey_stereo.c) runs for each eye's draw, the scene's camera and projection being the
eye's: the game's own function makes the mirror's camera again, the scene's view 1 (where the lookup takes its projection
from) gets the eye's projection for as long, the mirror's `control` runs again and its material is written to the GPU's
buffers again (`nn::g3d::ModelObj::CalculateMaterial` - the game does that once a tick, so without it the new matrix never
arrived). Both eyes' draws read the same buffer, so the render thread has to run what is queued first (`rq_drain`).
Doing so for every eye cost the cabin 165 -> 148 FPS (4K, a pair a frame), so that is done once for a mirror's model:
the place of the matrix in the material's buffers is found then, and from the next draw on the render thread writes the
eye's matrix there, in order with the lists (`RQ_GUEST_WRITE`). Scenes without a mirror return first. The functions' addresses are in the code for both game versions; the director's
layout is the same in both. `ODYSSEY_STEREO_MIRROR=0`: as before.

The mirror's picture is small and its edges are hard, so it also showed a wobble of the auto convergence (0.1 % from frame
to frame, from the picture's depth) as flickering edges: at rest the screen plane now holds until its target is 2 % away
(`convergence_update`).

Test: `ODYSSEY_WARP=HomeShipInsideStage@1500`, the mirror is at the right of the cabin's fixed view.

## A new scene

Pairs need the frame's second draw, and on 1.4.1 extra draws are held off while a scene sets itself up (an extra draw
before the scene's first tick faulted in `TextureDataEx::reset`). The other modes keep that hold for 120 frames after
the scene's first tick; with 3D on it ends two frames after it (`odyssey_scene_starting`, hle/odyssey_warp.c) - two
seconds of a flat picture after every door, pipe and load were plain to see. Measured with `ODYSSEY_LOG_STEREO=1`
(`[stereo] pairs from / flat from window frame N`) and `ODYSSEY_LOG_STAGES=1` (`[warp] stage scene ... running at frame
N`): pairs 3 frames after the scene's start instead of 121, over the Sand Kingdom's load, a shop, the Odyssey's cabin
and the flights to the Wooded, Lake, Metro and Cap Kingdoms (`ODYSSEY_WARP`, an A press every 2 s to pass the
flights), none faulting - nor with no window at all (`ODYSSEY_STEREO_WARMUP=0`; `=120`: as the other modes). Still
flat: loading screens, and scenes without extra-draw preparation (on 1.4.1 the title screen among them).

## Frame rate with pairs

A pair is two scene draws, and a busy view is limited by the draws themselves - the game's draw code and the renderer's
translation of it (the Sand Kingdom's town at 4K: ~3,000 draws an eye, ~450,000 a second all told on an RTX 5090 PC).
With a pair for every frame of the chosen rate (165: 330 scene draws a second) the rate held only in light views and
swung between 75 and 165 while walking and turning, where 2D held 165 throughout. So by default **the eyes share the
frame rate's draws**: one loop per frame of the chosen rate, an eye each, a pair every second one - 165: 82.5 pairs a
second, each shown for two refreshes - and never under 120 loops (60 pairs, the game's own rate). The same draws a
second as 2D, so the rate holds wherever 2D's does. Measured, the same walk and camera turns at 4K with LeiaSR: 81 - 84
FPS throughout, frame spacing 12.0 ms median / ~14.5 ms 99th percentile, 0 dropped (before: 75 - 161 FPS).
Display > "3D at the full frame rate" (`stereo_full_rate`) gives a pair every frame, as before.

`stereo_loops_hz` (hle/odyssey_120.c) is the loops a second; slots and leads go by the left eye's loop at that rate,
which needn't be even. A pair's two draws always take the one camera by the lead (`camera_draw_90`), also at 120: the
120 FPS path gave a tick's first draw the half step and left the extra draw - the right eye - at the tick.

## Cost

A 3D frame is two scene draws: about twice the GPU work of a 2D frame and about twice the game's draw-loop CPU work
(the gameplay tick itself runs once). Measured on 2026-12-18 (RTX 5090, game 1.4.1, the Sand Kingdom's town from the
scripted run below, a hidden 3840 x 2160 window, the same settings but the 3D mode):

| | 2D | Side by side |
|---|---|---|
| 1280 x 720 internal, VSync, 60 FPS | 60 FPS, ~2,050 draw calls a frame | 60 FPS, ~4,100 draw calls a frame (two draws) |
| 1280 x 720 internal, Match display (165 Hz), VSync | 60 FPS (the display's pacing) | 124-128 pairs a second (~250 draws a second: the CPU's limit here) |
| 8K internal (4x), VSync off, 120 FPS setting | 100-103 FPS, 9.6 ms of GPU work a frame (`ODYSSEY_GPUPROF_AT`) | 66-70 FPS shown, 14.1 ms of GPU work a visual frame (both eyes) |

So where the GPU is the limit a 3D frame costs 1.5x a 2D frame's GPU time here (the second eye's draw finds the
first's data in the GPU's caches, and the game's own per-frame work that isn't a view - particle updates, the compute
passes - runs once), and the frame rate shown falls accordingly; where the CPU is the limit the game's draw loop runs
twice per frame, so the rate halves. Either way the budget to plan for is about twice a 2D frame's.

## Testing

`ODYSSEY_LOG_STEREO=1` logs the convergence, eye offset and off-axis amount every 2 s, every change between pairs and flat
frames and, every 600 window frames, how many were pairs; `ODYSSEY_STEREO_DEPTH=<percent>` overrides the depth (0: both
eyes from one camera - what still differs between the halves is not parallax); `ODYSSEY_LOG_LEIASR=1` the weaver's steps, per-second counts and the tracked eye positions;
`ODYSSEY_LEIASR_DUMP=<n>` writes, from the nth weave and for three in a row, what Direct3D sees - `leiasr-eyes-0..2.bmp`
(both eyes side by side) and `leiasr-woven-0..2.bmp` (the weaver's output) - into the working folder. A window shot (`ODYSSEY_WINDOW_SHOT=<frame>`)
shows the window as the display gets it - both halves. A matched pair of shots with and without 3D at the same frame,
from the same save and inputs, is the picture check: the right half of the SBS shot and the 2D shot should differ only
by the eye's offset, and Mario (the convergence target with Auto convergence at 100 %) should sit at the same column in
both halves.
