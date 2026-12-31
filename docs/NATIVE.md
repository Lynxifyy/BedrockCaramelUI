# The native mod

`mod/` is CaramelUI as a native mod: one `libcaramelui.so`, inline hooks on
libminecraftpe's UI entry points, a GLES2 overlay, no Frida, no script, no gadget.

```
mod/core      portable C++17: signatures, profiles, hook policy, layout, glyphs,
              colours, scene building, route detection, config, memory access
mod/android   the device layer: logcat sink, /proc/self/maps reader, ShadowHook
              engine, GLES2 renderer, loader entry points
mod/tests     host tests for everything in core (fake memory, fake hook engine)
```

## What is verified, and how

| Claim | Evidence |
| --- | --- |
| Signatures parse and match, high-bit bytes included | `mod/tests/host_main.cpp`, ASan+UBSan, 161 checks |
| A build is identified before anything is hooked | same, with fake memory and a fake engine |
| A refused target never reaches the engine | same |
| Geometry matches `src/layout.js` at 1280×720 | same, values taken from the JS itself |
| The glyph atlas, UVs and text fitting match `src/font.js` | same |
| Frame building is pure and cannot overflow its buffers | same, byte-for-byte determinism |
| Route detection, TTLs, override | same |
| libc++ `std::string` reading (SSO, heap, `char *`) | same |
| The library builds for arm64-v8a and armeabi-v7a | `native/build_mod.sh`, ~170 KB each, no `libc++_shared.so` |
| ShadowHook's trampolines work on a real device | **not verified here** — needs a phone |

Run the host tests with `sh mod/run-host-tests.sh`.

## How it decides to draw

1. `PLMod_Load` (or `JNI_OnLoad`, or `universe_init`) starts a watcher. A
   preload-native mod is loaded before the game library is mapped, so there is
   nothing to hook at that moment: Load reports healthy and returns true.
2. The watcher finds `libminecraftpe.so` through `dl_iterate_phdr`, then asks every
   profile whether *both* of its recorded signatures are at their RVAs. The
   compositor prologue is byte-identical in 26.33 and 26.60.4 — it identifies the
   code, not the build — so `OnReadyForBindings` is what actually separates them.
3. Hooks go in one at a time, each after its own signature check:
   `DefaultUIRendererCompositorStage::render` (a UI frame happened),
   `OreUI::View` bindings (the route name), and `eglSwapBuffers` (where to draw).
4. `detector_is_menu` is true while a menu-looking route is fresh. `detect.override`
   forces it on or off; `detect.fallback_to_ui_frame` falls back to "the compositor
   ran recently".
5. `scene_menu` builds two vertex batches, `overlay_draw` saves the game's GL state,
   draws them with client-side vertex arrays, and puts the state back — viewport,
   program, active texture, texture/array bindings, and the four enables.

## Drawing instead of overlaying

The skin is currently drawn as a GL overlay on top of the vanilla menu. Minecraft
itself draws with `MinecraftUIRenderContext` (the class the offsets file calls
`MinecraftUIRenderContext`, 41 slots), and that is the API that would let the mod
*paint* the real menu: recolour the buttons it already draws, or add widgets that
the game lays out and hits.

That route is deliberately not taken yet, and `draw.ui_api` defaults to off:

* the offset profile records the vtable slots by *shape* (`args`, `role`,
  `signature`), not by name — nothing in it says which slot is `fillRectangle`
  or `drawText`;
* calling an unverified slot means calling an arbitrary function through a
  vtable with the game's own context object, which is a crash in the best case;
* the context pointer would have to be captured from a hook whose `this` has been
  verified, and no profile records that verification.

What it would take: a profile that names `MinecraftUIRenderContext::fillRectangle`
by matching a signature at its slot *and* has a reason to believe the slot number
(offset from a known neighbouring function, or a symbol table from an unstripped
build). Until then, `draw.ui_api = on` logs a refusal rather than guessing.

## Adding a game build

`tools/make_native_profiles.py` already emits `mod/core/profile_table.h` from
`offsets/*.json`. For a new build: add its offset file, confirm the `render` and
`bindings` signatures still start with at least 8 fixed bytes, re-run the tool,
rebuild. A build whose signatures do not match logs which profile failed and
refuses to hook — that is the intended behaviour, not a bug to work around.

## Extending the UI

Change `caramel.ini`. Everything the skin draws is a number in the theme: title
text, label list, geometry fractions, pixel sizes, colours' speed/saturation/alpha,
and whether the badge shows. `caramel.ini.example` documents every key.
