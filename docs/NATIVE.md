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
| The profiles match the shipped game | `tools/verify_offsets.py` against the APKs, below |
| ShadowHook's trampolines work on a real device | **not verified here** — needs a phone |

Run the host tests with `sh mod/run-host-tests.sh`.

### Verified against the real game libraries

Downloaded from the 1.26 branch of mcpedl.org (`/minecraft-pe-26-60-apk/` and
`/minecraft-pe-26-33-apk/`), arm64-v8a `lib/arm64-v8a/libminecraftpe.so` out of each
APK, then `python3 tools/verify_offsets.py --library <lib>`:

| build | library size | sha256 (first 16) | slots | signatures matched |
| --- | ---: | --- | ---: | ---: |
| 1.26.60.04 | 342 231 392 | `86311ef13fac65cf` | 394 | 390 |
| 1.26.33 | 349 243 744 | — | 368 | 366 |

The four unmatched slots in each build are the ones the pack records without a
signature (replacements, thunks); everything the mod actually hooks is in the
matched set. The 26.60.04 sha256 is the pack's own `librarySize`/`sha256`, so the
profile was made from exactly this file.

`tools/dump_ui_slots.py --library <lib> --markdown docs/UI_OFFSETS.md` turns a pack
into an inventory of every UI vtable slot: index, RVA, argument shape, whether the
signature still matches, and which `ui_*` rendering materials the function mentions.
That is the list of offsets that touch Minecraft's interface — see
[`UI_OFFSETS.md`](UI_OFFSETS.md) (26.60.04) and [`UI_OFFSETS-26.33.md`](UI_OFFSETS-26.33.md).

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
`MinecraftUIRenderContext`, 42 slots in 26.60.04, 41 in 26.33), and that is the API that would let the mod
*paint* the real menu: recolour the buttons it already draws, or add widgets that
the game lays out and hits.

That route is not taken yet, and it is gated so that it cannot be taken by
accident.

### Naming the UI slots

`tools/identify_ui_slots.py` puts a *candidate* name on the slots of
`MinecraftUIRenderContext`, from two kinds of evidence:

* **shape** — what the function does with its argument registers. A
  `fillRectangle(Vec3 const&, float, float, Color const&, float)` reads three
  integer registers and one float; `drawText` reads four pointers and two floats;
  a getter reads one. The shape used is the one the offset pack recorded and the
  signature check pins to bytes that are really at that address.
* **order** — the declaration order of the virtuals, which a vtable preserves and
  which the published `MinecraftUIRenderContext` headers list.

The candidates land in the order the header predicts, in both builds, and the
indices differ between them — which is the whole reason a hand-typed index is
worth nothing:

| function | 1.26.60.04 | 1.26.33.1 | confidence |
| --- | ---: | ---: | --- |
| `drawText` | 17 | 16 | partial |
| `flushText` | 18 | 17 | partial |
| `flushImages` | 21 | 20 | partial |
| `fillRectangle` | 22 | 21 | partial |

13 of 42 slots get a name in 26.60.04 and 12 of 41 in 26.33; the rest are
`none`, because their shape matches no declaration this tool knows. Every entry
is `partial` or `exact`, never `confirmed` — a shape match is not a name, and two
slots with the same shape (every three-integer slot in the class) cannot be told
apart statically. Note that `flushImages` and `fillRectangle` have the *same*
shape: the order is the only thing separating them, which is exactly why they
must be probed rather than assumed.

What this is *not*: a search for `ui_fill_color` in the binary. That was tried
first and it does not work. The draw path goes through a shared mesh helper, so
the slot that fills a rectangle names no material at all, while a dozen
unrelated slots name `ui_fill_color` one call down. The tool that did that
(`tools/dump_ui_slots.py`) no longer tries.

### Probes: watching without calling

`probe.slots = 17,21,22` in `caramel.ini` installs one ShadowHook *interceptor*
per slot. An interceptor runs before the slot's own instructions with the
caller's registers intact, logs the slot index, hit count and the first integer
and float arguments, and then lets the original run. That is the only safe way to
observe a virtual whose signature is unknown: an inline hook that *replaced* the
function would have to reproduce argument passing — stack arguments, struct
returns, which registers are live — and getting that wrong is a crash inside the
game rather than a bug in the mod. So a probe never calls a slot, and a wrong
guess costs a log line.

The first hit of a slot also records `x0`, the render context itself, because
that is the pointer any later draw would need.

### The gate

`draw.ui_api = on` is refused unless all three of these hold, and the log says
which one failed:

1. the running build is in `mod/core/ui_slot_map.h` (generated from
   `offsets/ui-slot-map-*.json`, which is generated from the real library);
2. `ui.fill_slot`, `ui.text_slot` and `ui.flush_slot` each equal the index the
   map names — a hand-typed index that disagrees with the map is a guess and is
   refused, not used;
3. each of those indices appears in `ui.confirmed_slots`, which only a probe run
   justifies.

`ui_gate.cpp` is pure and has host tests, so the refusals are tested even though
the draw call they guard is not written yet. When it is written, its inputs are
already here: the confirmed indices and the captured context pointer.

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
