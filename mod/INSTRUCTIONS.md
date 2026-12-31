# CaramelUI (native)

A native Minecraft Bedrock mod: one self-contained `.so`, no Frida, no script.

## Install

1. Copy this folder to `Android/data/<client package>/files/mods/CaramelUI/`
   (LeviLauncher's mods folder). It must contain `manifest.json` and
   `libcaramelui.so`.
2. Enable the mod in the launcher, then start the game.
3. To change colours, labels or geometry, copy `caramel.ini.example` to
   `caramel.ini` in the same folder and edit it.

## If nothing changes

Open `caramel.log` in the same folder (it is written next to `manifest.json`).
It says, in order:

- which profile matched the game library (`using the 1.26.60.04 profile`), or that
  none did, in which case nothing is hooked and nothing is drawn — send that line
  and the `libminecraftpe.so` from your APK and a profile can be added;
- which hooks went in (`3 hook(s) installed`);
- whether GLES2 was found.

The corner badge (`badge.show = on`) draws as soon as the overlay is live. If the
badge appears but the full skin does not, the badge prints the route the detector
last matched: put a word from it in the menu patterns and the skin will show.
