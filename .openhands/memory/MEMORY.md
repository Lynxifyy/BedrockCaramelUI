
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

## BedrockCaramelUI (2026-12-27)

- Repo `/workspace/BedrockCaramelUI`, MC PE 1.26.60.04 / 1.26.33.1, arm64, Frida gadget mod.
  Releases v1.0.0 then v1.0.1 (fix) each ship exactly two zips: mod folder
  (`manifest.json`+`libcaramelui.so`+`gadget.bin`+`payload.js`+`icon.png`) and
  `CaramelUI.levipack`+`libcaramelui.so`+`manifest.json`. `release` job has no `body:` —
  softprops would overwrite a hand-written description; `gh release create` (API) does not
  trigger the push workflow, but pushing the tag does, so let it run and check the body.
- LeviLauncher loads a preload-native entry **twice** (System.load on its cache copy, then
  the preloader's dlopen of the package + `PLMod_Load`); "Failed to finish native
  initialization" means either step returned false. Loader now defers in the constructor
  inside a package, stages to `<mod root>/data/caramelui` (the folder the launcher's copy
  skips), reuses the gadget via `/proc/self/maps`, and writes `loader.log`. Details in
  `2026-12-27.md`.
- 1.0.1 payload runtime bugs (2026-12-27): profile picked by `render` signature (module
  `size` is a mapped span, never the APK file length); `ptr.readByteArray(len)` not
  `Memory.readByteArray`; `0` not `null` for `uint32` GL args; exactly one EGL swap hook;
  `stringsOn` understands libc++ `std::string` SSO + heap; gles saves/restores
  program/buffer/texture/active-texture/viewport/enable-flags/VAO. Staged gadget is
  `chmod 0444` (Android 14+ dynamic code loading). Test doubles must throw on `null`
  uint32 and report a span ≠ librarySize. Details in `2026-12-27.md`.

## BedrockCaramelUI native mod (2026-12-31)

- `mod/core` portable C++17 (host tests `sh mod/run-host-tests.sh`, 161 checks under
  ASan+UBSan) + `mod/android` (ShadowHook, GLES2 overlay, PLMod/JNI/.universe entry).
- Build `sh native/build_mod.sh /workspace/tools/android-ndk-r27c` (arm64-v8a,
  armeabi-v7a); package `python3 tools/package_native.py`.
- Signature patterns carry an explicit mask — never encode wildcards as negative
  int8 bytes (0xFF became "any byte"). Header tables must be `inline constexpr` or
  each TU gets its own copy.
- 26.33 and 26.60.4 have byte-identical `render` prologues: identify a build by
  *both* recorded slots (`render` + `bindings`).
- NDK extraction needs symlink reconstruction (python zipfile flattens them);
  ShadowHook compiles as C only, and `sh_jni.c` must be excluded.
- Drawing via `MinecraftUIRenderContext`: the flush slot is a ShadowHook
  *replacement* (`shadowhook_hook_sym_addr`), never a read-only interceptor, and
  the context is the live `this` of each flush, not the first one seen.
  `ui_gate_evaluate` and `ui_gate_resolve` both read `-1` as "use the map".
- No liblog import: `-llog` is gone and `log_android.cpp` defines a hidden
  `__android_log_print` so ShadowHook's `SH_LOG_*` calls bind locally.
- CI `native` job builds `mod/` per ABI and asserts the readelf conditions;
  `release` needs it. See `docs/NATIVE.md` and 2026-12-31.md.
- **LeviLauncher load contract (verified 2027-01-02)**: preloader tries
  `PLGetModRegistration` → `PLMod_Load/Enable/Disable/Unload` → `LeviMod_Load`.
  Ground truth = `LiteLDev/preloader-android` (`NativeModLifecycle.cpp`) and the
  strings in `libpreloader.so` from the official APK. The launcher `System.load`s
  the mod in its own process *and* the preloader loads it into the game — hence
  "entry point X, process Y" in `caramel.log`. "ForceCloseOreUI" is an inbuilt
  launcher module, not a preload-native example. Details in 2026-12-31.md.
- **v2.0.2 published** (tag → `4cf448b`): exports pinned by
  `native/libcaramelui.map` + strict `readelf --dyn-syms` CI check.
- **v2.0.8** (tag `77b285a`): trampoline may map anywhere (relocator decides range),
  `ret`/`br`/`blr` stubs refused, probes+flush hook on `inline_engine()` (no ShadowHook
  call anywhere → the vendored lib is GC'd out of the .so, 421008 bytes). `kMaxHooks`
  16.
- **v2.0.7** (tag `4c48fbf`): ShadowHook abandoned (init fails errno 12 in the
  launcher's process). `mod/android/engine_inline.cpp` patches 16 bytes
  (`ldr x16,#8; br x16; .quad`) with a trampoline mmap'd within 1 MB; relocation math
  in `mod/core/relocate.cpp` is host-tested (341 checks). EGL resolved via
  `dlopen("libEGL.so")`+dlsym+`eglGetProcAddress` — `RTLD_DEFAULT` finds nothing there.
  Retries bounded (6, 2 s apart). v7a refuses hooks but logs.
- **v2.0.6** (tag `f1a369f`): log lines are mirrored (flushed) to
  `Android/media/<pkg>/CaramelUI/caramel.log` (FX-visible) and `Download/`; a
  `draw path:` line reports render/swap hook + overlay state. `process_name()` now
  takes argv[0] only — joining cmdline NULs with spaces used to poison path building.
- Slot identities: `render` = `DefaultUIRendererCompositorStage::render` (UI frame,
  classic or OreUI); `bindings` = `OreUI::View::OnReadyForBindings` (route, absent
  when OreUI is off). **v2.0.5** (tag `9ce0739`) made the compositor frame the gate
  (`detect.fallback_to_ui_frame` on by default); the route only refines. `menu from
  frame` in the status line is the healthy case with OreUI off.
- **v2.0.4 published** (tag → `902ce8d`): log also lands in
  `Android/data/<pkg>/mods/CaramelUI` (scoped storage), hooks log target/outcome/
  first-call and a `status:` line at 2/6/15/30 s. `detect.override=on` bypasses
  route detection — the quick test for "overlay broken" vs "routing wrong".
- **v2.0.3 published** (tag → `9050000`): `caramel.log` now opens through an
  ordered candidate chain (loader path → library dir → `Android/media` scan →
  `/data/data/<pkg>`) with every refusal logged, `log_entry()` as the first
  statement of every entry point, and `caramel.ini` seeded from the example. The
  Android log layer can be host-tested with a stub `<android/log.h>`.
- **v2.0.1 published** (tag `v2.0.1` → `ab6bdde`, 12 assets, CI-built). The
  version lives in `mod/core/version.h` and a packaging test pins it to the four
  JSON manifests. `package_native.py` now writes a `.sha256` beside each
  `.levipack` (shared `write_sidecar()` in `package_mods.py`).

## BedrockCaramelUI: offsets verified against real APKs (2026-12-31)

- mcpedl.org download route: POST `file_id` to `https://mcpedl.org/show_file.php`
  (from the version page form), the reply links `file.mcpedl.org/.../minecraft-*.apk`.
- Both packs verify against the shipped libs: 26.60.04 390/394 slots
  (sha256 `86311ef13fac65cf…`), 26.33 366/368.
- `tools/dump_ui_slots.py` → `docs/UI_OFFSETS.md`, `docs/UI_OFFSETS-26.33.md`,
  `offsets/ui-slots-*.json`: every UI vtable slot + verified flag + `ui_*` materials.
- All `ui_*` material names are referenced from one mesh-flush function, so material
  evidence is only meaningful one call down (depth 2 makes every slot look alike).
