## New

- **Stereoscopic 3D** (Display > 3D display, off by default): the scene is drawn from two cameras, one for each eye, for 3D TVs and projectors (side by side or over / under) and for Acer SpatialLabs and Samsung Odyssey 3D screens through LeiaSR (Windows, or Linux x86-64 with Leia's runtime). Options cover 3D depth, auto convergence, screen depth / distance, 3D at the full frame rate and swapping eyes. Temporal upscalers (DLSS, FSR 2 / 3 / 4, XeSS) are off while 3D is on. Thanks to @victoria4dx for the pull request. I checked side by side and the split menu on Windows; I couldn't test LeiaSR on a 3D screen or 3D on Linux, and it hasn't had a full playthrough in 3D, so please tell me if you find a place that looks wrong.
- **Distant animation** (Graphics, 1.0.0; off by default): **Switch** / **Medium** / **Smooth**. Faraway characters whose animation the game steps every 2nd to 15th frame (New Donk City's citizens, for example) can move smoothly instead. No clear cost was measured in New Donk City. On 1.4.1 the game's own setting is left as it is. Thanks to @FunnyMonkey12 for the pull request.

## Fixed

- **AMD graphics cards on Windows** (#345, #342, #348): ordered shader blocks are now off by default on AMD's Windows driver, where they made the Vulkan device stop responding during level loads on RX 6800, RX 6550M, RX 6650 XT and RX 6900 XT cards. NVIDIA and Linux / Steam Deck are unchanged. Thanks to @meishuguo, who reproduced the crash on an RX 6800 and played through the scene with this change.

## Improved

- **Seaside Kingdom on 1.0.0**: the hit sensors' overlap test now runs as host code, taking about 3.4-3.9 ms of the game thread a frame down to 0.5 ms; on the contributor's PC the Seaside coast went from 72 to 104 FPS. 1.4.1 keeps the game's own code. Thanks to @FunnyMonkey12 for the pull request.
- **AVX-512 render-thread paths**: on CPUs with AVX-512 (AMD Zen 4 and later, recent Intel), three render-thread hot spots in busy scenes use AVX-512 paths; other CPUs run the code they ran before. In the contributor's New Donk City test the frame rate went from about 124-128 to 146-151 FPS. `ODYSSEY_AVX512=0` turns it off. Thanks to @victoria4dx for the pull request.

## First launch

The game code is rebuilt once on the first start after updating (1.0.0's hit sensor test is now replaced by host code). No shader preparation.
