## New

- **Music and sound effects & voices sliders** (#339): the Sound settings now have **Music** and **Sound effects & voices** sliders on top of **Master volume**, each 0-200% (100% is the game's own level). Music covers the soundtrack, title screen and radio; sound effects & voices cover footsteps, menu sounds, hits and characters' voices. Thanks to @GiovanniBorrelli for the pull request.
- **Tutorial videos** (Display, #335): turn this off to hide the game's tutorial video pop-ups in the lower-right corner. The game's tutorial text and button prompts stay.

## Fixed

- **NVIDIA 470 on Linux and other Vulkan 1.2 cards** (#326): the game no longer picks a software renderer over a real graphics card, ignores saved shaders and pipeline caches made for another graphics card or driver, and makes Vulkan 1.2 shaders again for a 1.2 card. I couldn't test on a GTX 765M; please tell me if it starts now.

## First launch

The shader loader changed, so the shaders are prepared once again on the first start after updating (a few minutes at most; shorter where the saved shaders still fit).
