## New

- **Skip arrival flights** (#309): an option in Controls, off by default. It works from your second visit to a kingdom on.
- **Save profiles** (#312): five separate sets of saves, in System > Save files.
- **Swap A and B in menus** (#334): an option in Controls. Only the menus change.
- **Mario's controller** (#368): choose in Controls which controller plays Mario, until you close the game.
- **Sharper moving characters** with DLSS, FSR and XeSS. This costs a little speed: with FSR at 4K on my RTX 4090 the game ran at 155 instead of 160 FPS.
- **Side by side 3D at full width** (#366), in Display > 3D display.
- **Screenshots** (#124) keep the game's own resolution when it's higher than your screen's. Not with HDR or 3D on.
- **Mods with loose files** (#365): a mod can hold just the files it changes instead of a whole archive. Thanks to @jfmherokiller for this one.
- **AMD Anti-Lag 2** (#351), on Windows: in Performance, off by default, for drivers that have it. It switches on with my processor's built-in AMD graphics; I haven't tried it on a graphics card or measured how much delay it saves.
- **Prefer the cores with the big cache** (#367), on Windows: in Performance > Experimental, off by default, for processors with 3D V-Cache on only some of their cores. On my Ryzen 9 9950X3D, New Donk City ran at about 165 instead of 127 FPS (720p, limit 240).

## Fixed

- **RecompLauncher achievements** (#356): they didn't unlock, because the website's list and the game used different names. What your save already has now unlocks when you load it, except the no-hit ones and the fights after the ending.
- **A rare crash while the game starts**, on Windows with an NVIDIA card: a byte of the game's data could get lost while the graphics driver took over the game's memory.
- **Light with DLSS, FSR and XeSS**: Mario was up to 20% too dark, and the ground in the Sand Kingdom glittered.
- **NVIDIA, stutter that came back after a while**: the driver could stop reading the prepared shaders and built them again while you played. This also repairs installs that already have it. Tested on Windows only.
- **Steam Deck, stutter after installing in Desktop Mode**: Gaming Mode needs some shaders in another version. A new setup now prepares those.
- **Memory**: the game keeps less after you leave a kingdom. After a long trip it used about 1 GB less on my Steam Deck.
- **Steam Deck in Handheld mode**: in the first minutes after the start the chip used about twice the power it needs (10 W instead of 5.5 W in my tests).
- **Linux with a slow graphics card**: less delay, and no more short freezes when the card can't keep up.
- **Hitches** after arriving in a kingdom and when the game saves are shorter. Measured on the Steam Deck.
- **Black rooms** (#346): some rooms could stay black until you left them.
- **Cappy in 2-player mode** (#336): a stick that rests slightly off centre kept him from coming back to Mario.
- **Text mods made for 1.4.1 on game version 1.0.0** (#341): no longer crash at names in the text.
- **Crash reports on Linux** (#304): some crashes froze the game instead of ending with a report. I haven't found what causes the crash itself yet.
- **Online** (#359): a connection that breaks off no longer ends the game. Thanks to @mitch030504 for this one.
- **Updates** (#362): a download without a checksum is no longer installed. Thanks to @mitch030504 for this one.
- **Game code** (#360): a few rare processor instructions were translated wrongly. I don't know of a place in the game where it showed. Thanks to @mitch030504 for this one.
- **Mac build** (#363): the version number is handled more safely when a release is built. Thanks to @mitch030504 for this one.
