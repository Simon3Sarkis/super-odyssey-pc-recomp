## New

- **Achievements on RecompLauncher**: when RecompLauncher starts the game, it can unlock the game's achievements there: kingdoms done, every moon of a kingdom, 999 moons, each boss, rematches after the ending, the final escape, and the "without taking damage" ones. Progress already in your save counts when it loads. Started any other way, nothing changes. I tested it on game versions 1.0.0 and 1.4.1 with saves and test runs, not a full playthrough, so please tell me if one doesn't unlock.

## Fixed

- **Saved shaders after a graphics driver update**: a driver update is now noticed even when the driver keeps its version number, so shaders saved for the old driver aren't used with the new one. This doesn't make you prepare the shaders again.
- **Video memory with dynamic resolution**: when the resolution changes, the old pictures' memory is handed back before new memory is asked for.
