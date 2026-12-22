## New

- **FSR 3.1 on Linux and the Steam Deck** (Graphics > Upscale method): AMD's FSR 3.1.4 now runs there next to FSR 2. In docked mode on my Steam Deck, 720p to 1080p took about 6.7 ms a frame, against 7.3-9.1 ms for FSR 2. Like the other temporal upscalers, it doesn't work in Handheld mode yet.
- **Mouse pointer in the game's look** (Controls, on by default): a red arrow with Mario's cap. Turn it off for the normal system arrow.
- **DLSS 310.9.16**: NVIDIA's newest version, with bug fixes. The picture and speed looked the same in my tests.
- **Achievements on RecompLauncher**: a loaded save now also counts the story steps you already passed. Five more achievements (two in the Sand Kingdom, one each in the Mushroom and Metro Kingdoms, and all of Captain Toad's moons) are ready in the game, but can't unlock until RecompLauncher's list is updated.

## Fixed

- **AMD graphics cards on Windows** (#345, #348): only the one shader rule behind the crashes is now off on AMD's Windows driver, instead of the whole feature. Thanks to @meishuguo for this one.
- **Black ground in the Cap Kingdom** (#352): it could appear with dynamic resolution on when the window size wasn't an exact multiple of the game's own, such as 1365x768.
- **HDR and Bloom Off** (#307): both could stop working when anti-aliasing or an upscaler was used with dynamic resolution or Handheld mode.
- **Dark line at the right or bottom edge** with FSR and XeSS on AMD graphics cards on Windows. I could only test this on a Radeon 780M.
- **Shader stutter**: more shaders are prepared ahead, from a tour of every kingdom.
- **Steam Deck**: a few percent less work for the processor in busy places such as New Donk City.
- **Mac download**: 1.5.1 didn't get one because the Mac version failed to build. It builds again, and is added to this release a little after the others.
