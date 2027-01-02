# CaramelUI

An RGB skin for the Minecraft Bedrock main menu, built from the UI offsets in
[Lynxifyy/Bedrock-Offsets](https://github.com/Lynxifyy/Bedrock-Offsets) and drawn
into the game's own GL context with Frida. Two builds are supported —
**1.26.60.04** (`26.60.4`) and **1.26.33.1** (`26.33`) — from one bundle.

## Two ways to run it

| Route | What it is | Package |
| --- | --- | --- |
| **native mod** — new in 2.0.0 | `libcaramelui.so` hooks the game's own UI entry points and draws through its `MinecraftUIRenderContext`; no Frida, no gadget, no script | `CaramelUI-native-2.0.8-arm64-v8a.levipack` |
| **Frida loader** — the 1.x line, updated here | the loader stages a gadget and runs the JS payload that paints a GLES2 overlay | `CaramelUI-2.0.8-arm64-v8a.zip` |

Both draw the same skin and neither touches input. The native route is the one
being developed: it carries the offsets work in [docs/NATIVE.md](docs/NATIVE.md)
and [docs/UI_OFFSETS.md](docs/UI_OFFSETS.md), and 2.0.0 adds drawing through the
game's own UI context (a test overlay so far). 2.0.1 fixes that path: the flush
call is a replacement hook rather than a read-only interceptor, each flush's own
context is used instead of the first one ever seen, and the native package is
built and checked in CI. 2.0.2 exports the entry points the launchers actually
look up — `PLGetModRegistration` first, then `PLMod_Load` and its lifecycle, then
`LeviMod_Load` — and nothing else, and the log says which one ran and in which
process. 2.0.3 makes that log reachable: it is opened at the first entry point and
falls back through the loader's path, the library's own directory, the package
folder under `Android/media`, and the app's data directory, reporting every refusal
on logcat, and a missing `caramel.ini` is copied from the example instead of
leaving the defaults invisible. 2.0.4 adds the app's own
`Android/data/<package>/mods/CaramelUI` to that list — the one a mod running inside
the game can always write to — and gives every hook a target, an outcome, a first
call and a status line, so the log says whether the hooks fire, whether a route was
matched, and whether the overlay drew. 2.0.5 gates the skin on the UI compositor
frame instead of OreUI's route name, so it draws with OreUI disabled, where
`OnReadyForBindings` never fires. 2.0.8 lets the trampoline live far from the target when the kernel gives no nearby
page (the relocator decides range, not the allocator), refuses to patch a stub that
returns inside the 16 bytes, and routes the probes and the flush hook through the same
engine. 2.0.7 replaces ShadowHook with a trampoline of the mod's own (it failed with errno
12 on device and took every hook with it), resolves `eglSwapBuffers` through
`libEGL.so` instead of the global scope, and stops retrying a refused prologue every
200 ms. 2.0.6 mirrors every log line, flushed, to
`Android/media/<package>/CaramelUI/caramel.log` and to `Download/caramel.log`, so the
log can be read on the tablet without ADB, and logs one `draw path:` line saying
whether the render and swap hooks installed and whether anything stopped the
overlay. The rest of this page describes
the Frida route, which is the one with a device-tested install path.

The target is the title screen: the logo band and the four vanilla buttons
(**Play / Settings / Realms / Marketplace**). CaramelUI paints a rainbow banner
over the logo, opaque RGB panels over the four buttons, an animated colour stripe
and a live badge, aligned to the shipped layout so taps still land on the real
controls.

![The CaramelUI main menu](docs/preview-1280x720.png)

*Rendered by `tools/preview.js` from the same `buildFrame()` the payload feeds to
GL — no device needed. `docs/preview-badge.png` is the corner badge.*

| | |
| --- | --- |
| Offsets | two profiles, each verified against its own `libminecraftpe.so` (26.60.4: 390/394 slot signatures, 26.33: 366/368); the loaded build is identified by the bytes at its own `render` address, never by a size |
| Payload | 107 automated tests; the whole bundle runs against a simulated Frida runtime and a GL recorder once per profile |
| Builds | `build.yml` compiles `libcaramelui.so` (NDK) and packages the Frida gadget into one zip per ABI |
| On device | **not yet run on hardware** — everything above is off-device evidence; see [Known limits](#known-limits) |

## What it actually changes

* The menu **looks** like CaramelUI: gradient panels, a hue per button, a rainbow
  title, an animated stripe and an RGB footer, all clocked off the frame time.
* The menus **behave** as before: CaramelUI draws *over* the vanilla widgets and
  never consumes input, so a tap on the CaramelUI "Play" panel is a tap on the
  real Play button underneath.
* Nothing in `libminecraftpe.so` is patched. Three functions are hooked, and each
  one is checked against the byte signature recorded in the offset profile for the
  build that is running before the hook is attached. A different Minecraft build
  is refused with a log line instead of being hooked and crashing.
* The profile is chosen from the loaded library's exact size, so one bundle works
  on every supported build; a library of an unknown size is named and refused.

What it does **not** do (yet): invent new widgets, replace OreUI routes, or change
how the menus work. That is [the roadmap](docs/ROADMAP.md).

## How it works

```
libEGL          eglSwapBuffers ─────────────┐  (a live GL context, once per frame)
                                            │
libminecraftpe  DefaultUIRendererCompositorStage::render ──> "the UI drew this frame"
                OreUI::View::OnReadyForBindings ──────────> "route: oreui:play"
                                            │
                        ┌───────────────────▼───────────────────┐
                        │ detector: is the main menu on screen? │
                        └───────────────────┬───────────────────┘
                                            │ yes
                                GLES2: two draw calls
                                solids (panels, stripe, accents)
                                glyphs (8x8 bitmap font atlas)
```

* **`eglSwapBuffers`** is the safest place to draw: the calling thread owns the
  game's EGL context and it runs once per presented frame, so no knowledge of the
  game's renderer is needed.
* **`RenderStage::render`** (slot 6; `0xac18738` on 26.60.4, `0xb1e55a8` on 26.33)
  tells the detector that the interface was rendered this frame.
* **`OreUI::View::OnReadyForBindings`** (slot 26 on 26.60.4 at `0x9f3d224`, slot
  **25** on 26.33 at `0xa2a8198`) — the view object is scanned for readable ASCII
  strings; one containing `play`, `main_menu`, `menu`, `title` or `start` marks the
  main menu and is shown in the badge. Both roles are read from the demangled
  vtable name of the build's own library, never guessed from an index: the index
  moved between these two builds and the profile followed it.

## Install

### Rooted device or emulator (recommended)

```sh
git clone https://github.com/Lynxifyy/BedrockCaramelUI
cd BedrockCaramelUI
node tools/build.js                      # -> dist/caramelui.js
adb push dist/caramelui.js /data/local/tmp/caramelui.js
adb shell "su -c '/data/local/tmp/frida-server &'"
frida -U -f com.mojang.minecraftpe -l /data/local/tmp/caramelui.js
```

`frida -U -f` spawns Minecraft, loads the script before the engine starts, and
drops you into a REPL where the [`caramel` RPC](#console) is available.

### No root: patched APK or launcher

CI builds the release packages from `build.yml` → Artifacts, or attaches them to a
`v*` tag's release:

| file | what |
| --- | --- |
| `CaramelUI-<version>-<abi>.zip` | the mod folder: `manifest.json`, `libcaramelui.so`, `gadget.bin`, `payload.js`, `icon.png` |
| `CaramelUI.levipack` | the same folder in one file, for LeviLauncher's import button |
| `CaramelUI-<version>-LeviLauncher-<abi>.zip` | `CaramelUI.levipack` + `libcaramelui.so` + `manifest.json`, both routes in one download |
| `CaramelUI-<version>-<abi>.universe` | the engine-mod package for CaramelClient (SweetLoader / RustyLoader) |

The mod folder holds exactly one `.so` — the loader. The gadget and the payload travel
as `gadget.bin` and `payload.js` because a preload-native package with a second `.so` is
refused, and the loader stages them with a config of its own making; see
[docs/GADGET.txt](docs/GADGET.txt) for why the packaged names are not the names the
gadget is given.

Inside a preload-native package the loader waits for the host: LeviLauncher loads the
entry twice — `System.load()` on its own copy of the package, then the preloader's
`dlopen()` of the original and `PLMod_Load` — and two gadgets in one process fight over
the same channel, which surfaces as `Failed to load mod CaramelUI: Failed to finish
native initialization`. So the loader stages into `<mod folder>/data/caramelui`
(`data` is the one folder LeviLauncher's copy step skips), loads exactly one gadget,
and reuses it through `/proc/self/maps` when the second copy of the library asks. It
writes `<mod folder>/loader.log` as it goes, with the linker's own reason for anything
that fails.

For a repacked APK, take the files from `dist/<abi>/` instead: aapt keeps only `lib*.so`
under `lib/`, so copy `libcaramelui.so`, `libgadget.so` and `libgadget.script.so` into
`lib/<abi>/` and add a single line to `MainActivity` — `System.loadLibrary("caramelui")`.
No absolute paths, no smali surgery around the gadget itself, no config file. Steps and
the signing caveats are in [docs/INSTALL.md](docs/INSTALL.md#no-root-patched-apk).

Build them yourself:

```sh
sh native/build.sh "$ANDROID_NDK_HOME" dist   # libcaramelui.so per ABI
sh tools/fetch_gadget.sh --abi arm64-v8a      # libgadget.so + libgadget.script.so
sh native/test_loader.sh                      # host test: the shim really loads a gadget
python3 tools/package_mods.py                 # -> dist/packaged/<abi>/ (every package)
```

## Use

The skin switches itself on when the main menu route is detected. If it does not
appear on a supported build, the corner badge still proves the overlay is alive and
shows the route string that was learned — and the payload logs the result of both
signature checks (`verify render: ok`, `verify bindings: ok`) as it starts:

```js
caramel.override('on')     // force the skin on
caramel.state()            // { menu, route, overlay, stats, broken, ... }
caramel.routes()           // every string learned from OreUI views
caramel.setTheme({ speed: 0.35, saturation: 1, alpha: 0.85 })
caramel.override('auto')   // back to route detection
caramel.unload()           // detach every hook
```

Then add whatever route your build uses to `detect.menuRoutes` in
`payload/config.json` and rebuild.

### Configuration

`payload/config.json` is compiled into the bundle, so it is also where the text and
geometry live. Coordinates are fractions of the viewport, taken from a 1280x720
capture of 26.60:

| key | meaning |
| --- | --- |
| `enabled` | master switch |
| `debug` | log hooks, GL bindings and routes |
| `theme.speed` / `theme.saturation` / `theme.alpha` | how fast the hues travel, how loud they are, how opaque the panels are |
| `menu.title` | banner text, centre, size |
| `menu.buttons.labels` | the labels, in order |
| `menu.buttons.top` / `width` / `height` / `gap` | the stack of panels (auto-lifts when it would leave the screen) |
| `menu.footer` | the RGB badge under the buttons |
| `badge.show` | the corner badge (proof of life and the learned route) |
| `detect.menuRoutes` | route substrings that mean "main menu" |
| `detect.fallbackToUiFrame` | draw whenever the UI stage rendered (also in game — off by default) |
| `minFixedBytes` | how many fixed bytes a signature must pin before it is trusted |

## Offsets

One profile per supported build, each holding the RTTI-verified entries the
payload uses, cut from that build's UI pack: vtables, `type_info`, bases and every
virtual slot with its address, ABI shape and byte signature.

| profile | build | library | classes | slots |
| --- | --- | --- | ---: | ---: |
| `offsets/mcpe-26.60.4.json` | 1.26.60.04 | 342,231,392 B, `86311ef1…` | 10 | 394 |
| `offsets/mcpe-26.33.json` | 1.26.33.1 | 349,243,744 B, `d659c56e…` | 9 | 368 |

Verify a profile against your own copy of the library — the script picks the
profile by the library's size, exactly like the payload does, and runs the same
signature check the payload runs at hook time:

```sh
python3 tools/verify_offsets.py --library lib/arm64-v8a/libminecraftpe.so
# pack    : …/offsets/mcpe-26.60.4.json (com.mojang.minecraftpe 1.26.60.04)
# sha256  : 86311ef1…  (matches the pack)
# slots   : 394 checked, 390 signatures matched
# result  : pack verified against this library
```

Provenance, the RTTI/RELA method, the 26.33 numbers and how to re-derive
everything for a new version: [docs/OFFSETS.md](docs/OFFSETS.md).

## Development

```sh
node tools/build.js            # bundle src/ + every profile -> dist/caramelui.js
node tools/build.js --check    # fail when dist/ is stale (CI gate)
npm test                       # 90 tests, no dependencies
node tools/preview.js          # render docs/preview-1280x720.png without a device
python3 tools/verify_offsets.py --library libminecraftpe.so
python3 tools/make_profile.py --pack caramel/offsets_26.33-ui.json --library libminecraftpe.so \
    --version-name 1.26.33.1 --version-label 26.33 --source '…' --out offsets/mcpe-26.33.json
```

| path | what |
| --- | --- |
| `src/main.js` | Frida wiring: module discovery, signature checks, the three hooks, RPC |
| `src/gles.js` | GLES2 renderer: one program, one font atlas, two draw calls per frame |
| `src/layout.js` | menu geometry as viewport fractions |
| `src/rgb.js` | hue wheel, gradients, panel sheen |
| `src/font.js` | embedded 8x8 bitmap font (public domain) and its atlas |
| `src/detect.js` | "is the menu on screen" state machine |
| `src/profiles.js` | which offset profile describes the loaded library |
| `src/sig.js` | byte-signature parsing and matching |
| `tests/` | unit tests plus `fakedevice.js`, a Frida runtime simulation that runs the real bundle |
| `native/` | `libcaramelui.so`: a two-function gadget loader, its NDK build script and a host test |
| `tools/` | bundler, CPU preview renderer, offset verifier, profile generator, gadget packager |
| `.github/workflows/` | `ci.yml` (tests), `build.yml` (the `.so` build and release) |

## Console

The script exposes `rpc.exports`, which `frida`'s REPL wraps as `caramel`:

| call | does |
| --- | --- |
| `caramel.state()` | game version, GL library, overlay readiness, detector state, frame counters, last error |
| `caramel.routes()` | every string learned from `OreUI::View` objects |
| `caramel.override('on' \| 'off' \| 'auto')` | force the skin or return to detection |
| `caramel.setTheme({...})` | live-tune speed, saturation, alpha |
| `caramel.unload()` | detach every hook |

## The native mod (`mod/`)

`mod/` is the same skin as a native C++ mod — one `libcaramelui.so`, inline hooks
on libminecraftpe's UI entry points, a GLES2 overlay. No Frida, no script, no gadget.

```sh
sh mod/run-host-tests.sh                                # 192 checks, ASan + UBSan
sh tools/fetch_shadowhook.sh                            # only needed for the unused engine
sh native/build_mod.sh /path/to/ndk                     # arm64-v8a + armeabi-v7a
python3 tools/package_native.py                         # .levipack per ABI
```

Everything portable is tested on the host against fake memory and a fake hook
engine: signature matching, build identification, the verify-then-hook policy,
layout maths against `src/layout.js`, the glyph atlas against `src/font.js`,
frame determinism, route detection, and the libc++ `std::string` reader. What is
**not** verified is what needs a phone: the built-in trampolines and GLES itself.

The skin is drawn as an overlay on top of the vanilla menu. Painting the real menu
through `MinecraftUIRenderContext` needs a slot that is *known* to be
`fillRectangle`, not merely guessed:

* `tools/identify_ui_slots.py` names candidates from argument shape plus the
  declared virtual order, and writes `offsets/ui-slot-map-*.json` and
  `mod/core/ui_slot_map.h`. Every entry is a candidate — `partial` or `exact`,
  never `confirmed`.
* `probe.slots = 17,21,22` watches those slots through an interceptor,
  logging what they are called with and forwarding untouched. A probe never calls
  a slot, so a wrong guess costs a log line.
* `draw.ui_api = on` (the default) draws through the game's own context, from
  inside its flush calls: a tinted rectangle and a label. The indices come from
  the generated map (`-1` = "whatever the map says"), so they follow a build whose
  slots moved by one; a hand-typed index that disagrees is refused.
* `ui.require_probe = on` puts the probe round-trip back in front of the call.

`docs/NATIVE.md` has the table and the reasoning. Builds that match no profile
are refused the same way: no hooks, no drawing, a log line naming the builds that
were tried.

## Known limits

* **Not yet on hardware.** The offsets are verified and the payload is exercised
  end to end against a simulated Frida runtime, but the images in this README come
  from the CPU preview, not from a phone. Treat the first run as a smoke test: if
  the badge appears, the pipeline works. On a build that matches no profile nothing
  is drawn at all — no badge, no hooks — and the log says which builds were tried.
* **Draws over, does not reimplement.** Panels are placed from measured fractions
  of the shipped layout, so on an unusual aspect ratio or GUI scale they can sit a
  few pixels off the vanilla buttons. `menu.buttons.*` is the knob.
* **Visual only.** No new behaviour, no new buttons, no OreUI route of its own.
* **GL state.** The overlay reads and puts back `GL_CURRENT_PROGRAM`,
  `GL_ARRAY_BUFFER_BINDING`, `GL_TEXTURE_BINDING_2D`, `GL_ACTIVE_TEXTURE`,
  `GL_VIEWPORT`, the blend/depth/cull/scissor enable flags and (on ES3) the bound VAO,
  and binds buffer 0 before handing GL CPU pointers. The blend *function* is left as
  `SRC_ALPHA, ONE_MINUS_SRC_ALPHA` — bgfx rebinds its own per draw call, but a driver
  that caches state aggressively could show artefacts.
* **Two builds.** `1.26.60.04` and `1.26.33.1`, arm64-v8a only. Another version
  needs a new profile from that build's library; the payload refuses to hook
  rather than guess.
* **Use it on your own copy of the game.** Nothing here ships Mojang code.
* **The loader leaves files behind.** `data/caramelui/` in the mod folder holds the
  staged gadget, its config and `loader.log`; the mod folder holds the log too. They are
  a copy (or a hard link) of `gadget.bin`, not a second download.

## Licence

MIT for the code — see [LICENSE](LICENSE). The 8x8 font is Daniel Hepper's
public-domain `font8x8_basic` — see [NOTICE](NOTICE).
