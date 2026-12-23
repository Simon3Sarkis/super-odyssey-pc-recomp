# Online multiplayer: SMOO-Plus

*Super Mario Odyssey: Online* is a fan-made mod that adds online co-op: other players' Marios in your kingdoms, their
name tags, and shared progress. The port can run **SMOO-Plus** (its maintained successor) on Windows, Linux and macOS
(Apple Silicon), and play on the same public servers. It is **off by default**: with **Online multiplayer (SMOO-Plus)**
off the port behaves exactly as without this feature - no network, and no SMOO-Plus.

## Playing

1. Set up the game as usual, from **version 1.0.0 or 1.4.1** game files. There is a build of the mod for each, and the
   app downloads the one for your game. Players on both versions can play together.
2. Open **Settings > Online** and turn **Online multiplayer (SMOO-Plus)** on. Set a **Player name** there too.
3. The app downloads SMOO-Plus from the mod's own GitHub release in the background (about 4 MB), checks it, and keeps
   it next to your game files (`online/SMOO-Plus-recomp-game100/`, or `-game141/`): there is no zip to unzip and nothing to put in `mods/`.
   The row under the switch says when it is installed; if it can't be downloaded, it says why and has **Retry**. With
   the switch on, a start that finds no whole copy (after **Remove the downloaded SMOO-Plus**, or after a copy failed
   its check) and no runnable copy of your own in `mods/` starts the download then too, without opening this page; the
   next time the menu is opened, a corner note says SMOO-Plus is ready (its code applies at the next start).
4. Restart the game. The next start builds the game code once more, with the mod's hooks in it (a few minutes, like the
   first setup).
5. **Settings > Online > Server** lists the public servers from smoo.it, and takes your own server's address. The game
   joins your pick from its next start. Without one the mod asks for a server the first time. Its own menu can change
   it too (pause menu > the mod's settings), and shows the same list.

**Hide & Seek, Sardines and Freeze Tag**: pause menu > the mod's settings > Game Mode Settings picks the mode. Then
**L + D-pad Left** starts and stops playing it, and **L + D-pad Down** resets the timer. Everyone has to pick the same mode.

**Game 1.4.1's extra outfits**: other players see them only on a server that says it supports 1.4.1, such as the recomp's
own ([Smoo-Plus-Server](https://github.com/mitch030504/Smoo-Plus-Server), branch `recomp`). On any other server, smoo.it's
included, others see plain Mario instead, because a 1.0.0 game doesn't have those outfits.

The copy the app downloads is the recomp fork's **recomp-1.0** build
([mitch030504/SMOO-Plus](https://github.com/mitch030504/SMOO-Plus/releases)), the only known build whose code runs on
Windows, Linux and macOS. The app pins the release's zip and its `subsdk4` by SHA-256 and refuses anything else: a
damaged download, or code that isn't that release's, is never unpacked or used.

Switching it off returns the game to vanilla (no network, no SMOO-Plus); the download is kept, so switching it on again
is instant. **Remove the downloaded SMOO-Plus** deletes it.

### Installing a release yourself (the alternative)

A SMOO-Plus release in `mods/` still works, for a build this port doesn't download - and it **wins** over the downloaded
copy: while it is switched on in **Mods**, the app's own copy isn't used. Put the release's folder in `mods/`
(Mods > Open mods folder), so its code is `mods/<folder>/exefs/subsdk4`, switch it on in **Mods**, and turn **Online
multiplayer (SMOO-Plus)** on. A known build that can't run here - another game version, this system, Online off, a second one
switched on - is left out whole: neither its code nor its files are used, so keep other mods in folders of their own. A build
this version doesn't know has its code refused, but its files still apply: switch it off to play with the downloaded copy.
The known builds:

| Build | Windows | Linux | macOS |
|---|---|---|---|
| SMOO-Plus recomp-1.0 for game 1.0.0 (the one Settings > Online downloads; has the game modes) | yes | yes | yes |
| SMOO-Plus recomp-1.0 for game 1.4.1 (the same, for that version) | yes | yes | yes |
| SMOO-Plus SR-1.0.0, recomp fork build | yes | yes | yes |
| SMOO-Plus SR-1.0.0 (official release) | no - its memory aliases can't be mapped on Windows | yes | no - same reason |
| SMOO-Plus 0.6.0-pre (official release) | no - same reason | yes | no - same reason |

recomp-1.0 is SR-1.0.0 with the three game modes added and with everything it receives checked, so that a bad server or
player can't crash the game. It plays on the same servers. All other builds in this table are for game 1.0.0. The fork's builds map their memory aliases at 64 KB-aligned
addresses, which Windows requires and macOS' 16 KB pages accept.

## How it works

- **The mod's code**: a SMOO-Plus release is a Switch plugin (`subsdk4`, built with LibHakkun). The setup lifts it like
  the game's own modules and loads it as a fourth guest module; where the mod hooks the game (its "sites", listed per
  release in `data/mods/smoo-plus/*.json`, made by `tools/mod_sites.py`), the generated code checks the live
  instruction, so the mod's trampolines run as on the console. With the mod the game code is a second library next to
  the vanilla one (`odyssey_game-<hash>`); switching the mod off loads the vanilla one again, without a rebuild.
- **The download** (`runtime/smoo_install.c`, `runtime/mods.c`): Settings > Online's switch - or a start with it on and
  no whole copy installed (`smoo_install_boot`) - downloads the release
  (`runtime/download.h`, the updater's HTTPS transport), checks the zip's size and SHA-256, unpacks it with bsdtar
  (Windows' system tar) into a temporary folder, checks the unpacked `subsdk4`'s SHA-256 and its `romfs/`, and only then
  renames it into `online/SMOO-Plus-recomp-game100/` (or `-game141/`), and removes an earlier release's copy - so the game's scan only ever sees a whole, checked copy. The scan
  treats it as a switched-on code mod while the switch is on (its `romfs/` layered under the player's own mods'),
  which is what makes the setup build its library at the next start exactly as a `mods/` install does. The release
  itself can't ship with the app: its `romfs/` holds modified copies of the game's own layout files.
- **The OS edges LibHakkun needs** (`runtime/rtld.c`, `runtime/codemod.c`): the module list rtld keeps, the svc calls it
  uses to map its RW aliases (Linux: shared pages; Windows: placeholders and section views; macOS: Mach VM remaps of the
  same pages), the SDK functions it calls by name (nifm, swkbd, NVN's bootstrap get the runtime's own bodies). The game's
  own rtld image loads into a 16 MB slot below main's: on Linux and Windows at 0x6FFF000000, but macOS keeps the range
  below main's for itself (0xFC0000000-0x7000000000, which a fixed allocation there can't have), so on macOS the slot is
  reserved at the highest free 16 MB below 0xF00000000 - and when there is none, the mod doesn't run that boot (the
  reason is in the log) and the game starts without it.
- **The server** (`runtime/main.c` `give_mod_server`, `runtime/smooit.c`): the menu's pick goes to the mod once, as
  `<save>/sdcard/SMOO-Plus/Server.txt`, and smoo.it's list as `ServerList.txt` there (one you wrote yourself is kept). `<save>`
  is the save profile's folder; a change of profile gives the pick once more. Only recomp-1.0 reads `Server.txt`: an older
  build in `mods/` asks in the game, with the pick filled in.
- **The network** (`runtime/services/bsd.c`, `sfdnsres.c`): the Switch's socket and DNS services on the host's sockets,
  only while the setting is on (`nn::nifm` reports no network otherwise, as a Switch without a connection).
- **Without a server** (`runtime/hle/smoo_heap.c`, #288): the mod makes a packet of where Mario is every step and
  never frees it while it isn't connected, which filled its 512 KB heap in about a minute of play. The runtime frees
  those packets on both game versions (recomp-1.0 no longer needs it: two minutes of walking with `ODYSSEY_SMOO_LEAK=1` and no
  server were fine on 1.4.1); its test is `make test-smoo-heap`, and `ODYSSEY_SMOO_LEAK=1` leaves the mod as it is.
- **"Restart game"** closes the sockets, stops the mod with the game and loads it again.

## Testing

`make test-smoo-install SMOO_ZIP=<the release's zip for 1.0.0> SMOO_ZIP141=<the one for 1.4.1>` (the download is checked and unpacked from a local zip copy: a
corrupted zip and a wrong `subsdk4` are refused, no half-installed folder, and the scan's answer with the switch on, off,
and a copy in `mods/` winning), `make test-bsd`, `test-codemod`, `test-codemod-os`, `test-codemod-sites`,
`test-hle-funcs`, `test-smooit`, `test-smoo-heap`,
`test-win-native` (Windows, or Wine), `test-mac-native` (macOS: the guest window's shared pages and aliases). Two clients
on a local server: `tools/smoo/sync_test.sh` (checkpoint sync between them; the mod's own log comes from
`tools/smoo/modlog.py`). Dev switches: `ODYSSEY_ONLINE=0/1` (this run's setting), `ODYSSEY_SMOO_SERVER=host:port`,
`ODYSSEY_PLAYER_NAME`, `ODYSSEY_TRACE_IPC=1`.

Tested: Linux (Radeon RX 9070 XT, RADV) and Windows under Proton-GE, with SR-1.0.0: two clients on a local server and on smoo.it,
Windows + Linux together, checkpoints and regional coins, kingdom changes, Restart game, a server going away and coming
back. Clients with different display settings play together: 120 FPS + 21:9 + 2x resolution against 60 FPS + 16:9 +
handheld + 50% (and swapped), 4:3 - sync, name tags on the right Mario, the mod's menus, and the other player's Mario
moving smoothly at 60 and 120 FPS (the in-between draws included). The Windows-specific runtime parts also run natively
on Windows in CI (`make test-win-native`), as do the SMOO-Plus installer and its WinHTTP download, with Windows' own
`tar.exe` for the unpacking (`make test-smoo-install`). macOS: built and its memory code tested on GitHub's Apple
Silicon CI (`make test-mac-native`); not yet played on a Mac. A Windows PC (RTX 4090, 2026-12-23) with recomp-1.0 on 1.0.0
and 1.4.1: the download, a server by address and by name on this PC, a second player's Mario and name tag (made up by the
test server), Metro to Sand, the server going away, a second save profile, and each of the three game modes started once.
Not yet: two real games together with recomp-1.0 on Windows, frame generation
(Windows only; it can't be judged under Proton), a Steam Deck, playing with Switch or emulator players.
