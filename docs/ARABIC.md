# Arabic fan translation

Super Mario Odyssey has no Arabic. The **Arabic** setting uses the game's **US English (`USen`)** slot with
**Arabic_Hesham**, a separate fan translation by Hesham ([7akeem0](https://github.com/7akeem0)). As with
[Brazilian Portuguese](PT-BR.md), nothing of it is in this project or in a release: the app downloads it from its
author's own release page when the player agrees.

It is made for **game version 1.4.1**. With another version of the game files the setting says so and offers no download.

## Choose it

1. Open **F1 > System > Language** and pick **Arabic**.
2. If the translation isn't installed, the app asks before it downloads it (2.4 MB).
3. Choose **Restart now** when it is done (save your progress first), or restart later.

The first start after that takes a little longer: the translation has a code patch, so part of the game code is rebuilt.
The choice is saved as `language = ar` in `settings.ini` and also applies to an existing save.

To play in another language, pick it in the same list and restart. The translation takes the place of the US English text,
so leaving **Arabic** also switches its mod off, and picking **Arabic** again switches it on without a new download. Each
of these rebuilds that part of the game code at the next start.

**By hand:** put the package's `Arabic_Hesham` folder in the `mods` folder (F1 > Mods & Online > Open mods folder), start
the game, and pick **Arabic** (or **English**: the slot is the same). While **Arabic** was never picked, the list leaves
the mod alone: it is on or off as you set it in **Mods & Online**.

The download works on Windows and Linux, like the pt-BR one; on macOS use the second way.

## The code patch

The text is stored already joined and in the order it is drawn, so no text shaping happens at run time. The game writes a
message letter by letter from the left; the translation's `exefs/B424BE15...ips` has it write each line from the right.
So this translation is not complete without its patch, and the rule for pt-BR (a package with code is unsupported) doesn't
apply to it: the `.ips` is one of the files its fingerprint covers (`own_patch` in `runtime/localization.c`).

While Online multiplayer (SMOO-Plus) runs, IPS patches are left out. The translation still works then: a line of dialogue
appears from the left as it is written, and reads correctly once it is complete.

The F1 menu and the configuration screen stay in English (or the language chosen for them): their text drawing has no
Arabic letters, joining or right-to-left order.

## What the app checks

- The download: size and SHA-256 of the whole package, before it is unpacked. Version 1.0 is
  `Arabic_Hesham_Super_Mario_Odyssey_PC_v1.0.zip` (2,412,241 bytes, SHA-256
  `c0823a69d6f4270c455a23e759c203ecff4abde9e5e204476b95af101bf8e424`).
- Each of the mod's 24 files after unpacking, and again when the mods are scanned at the start.
- It unpacks in a temporary folder and renames it to `mods/Arabic_Hesham` at the end. A folder that is already there is
  never replaced.

A mod in a folder named `Arabic_Hesham` that has all the game files and a patch, but other contents, is taken as another
release of the translation and used as it is. So a player can install a newer release by hand before the app knows it.

## A new release of the translation

The package is pinned, and its version is in the file's name, so an earlier app's download stays as it is. For a new one,
change the `ar_files` table and the `LOC_AR` entry's `url`, `sha`, `size` and `version` in `runtime/localization.c`. Players who have the earlier release keep it; to change
to the new one they delete `mods/Arabic_Hesham` and pick Arabic again.

## Tests

```sh
make test-localization test-ptbr-installer
```

They need no game files. `AR_TEST_MOD=/path/to/Arabic_Hesham` and `AR_TEST_ARCHIVE=/path/to/the/package.zip` add the
cases with the real package, and `AR_TEST_NETWORK=1` one real download. Keep the package out of Git.
