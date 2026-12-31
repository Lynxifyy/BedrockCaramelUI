
## CaramelUI launcher packages (2026-12-27, main @ a58146c)

- **Frida 17 gadget config = `<gadget path minus extension>.config` beside the gadget.**
  `libgadget.config.so` / `libgadget.so.config` are never read; no config = gadget listens on
  127.0.0.1:27042 and silently never runs the payload. Proven on real gadget 17.32.3.
- LeviLauncher `preload-native` zips allow **exactly one `.so`**, so packages ship
  `libcaramelui.so` + `gadget.bin` + `payload.js` + `manifest.json` + `icon.png`, and the
  loader stages `libgadget.so` + `libgadget.config` into `.caramelui/` (or app cache when
  read-only) and writes the config itself. No config file ships.
- `tools/package_mods.py` builds zip / `.levipack` / LeviLauncher zip / `.universe`;
  `--check` re-validates. CI builds the NDK `.so` per ABI and attaches all of them to a `v*` release.
- Offsets that drive the UI replacement: `offsets/mcpe-26.60.4.json` (10 classes:
  MinecraftUIRenderContext, DefaultUIRendererCompositorStage, OreUI::View, UIScene, VisualTree,
  UIComponent, BitmapFont, HudHeartRenderer, ContainerScreenController, ScreenSettings) and
  `offsets/mcpe-26.33.json` (9).
- Host quirk: Python `zipfile` loses symlinks, so NDK `bin/clang`/`ld.lld` arrive as text files —
  rewrite them as `exec` wrappers (`ld.lld` needs `-flavor gnu`); keep the NDK bin dir OFF `PATH`
  or host `gcc` breaks with `collect2: Exec format error`.
