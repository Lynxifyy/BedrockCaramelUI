# The native mod

`mod/` is CaramelUI as a native mod: one `libcaramelui.so`, inline hooks on
libminecraftpe's UI entry points, a GLES2 overlay, no Frida, no script, no gadget.

```
mod/core      portable C++17: signatures, profiles, hook policy, layout, glyphs,
              colours, scene building, route detection, config, memory access
mod/android   the device layer: logcat sink, /proc/self/maps reader, the hook engine
              engine, GLES2 renderer, loader entry points
mod/tests     host tests for everything in core (fake memory, fake hook engine)
```

## What a launcher asks for

A `preload-native` mod is a library that a launcher `dlopen`s and looks up by
name. Which names it looks for is not guesswork: `preloader-android` asks in a
fixed order and stops at the first one it finds, and the same strings are in the
`libpreloader.so` that ships inside LeviLauncher's APK
(`grep -a 'PLMod_\|LeviMod_' libpreloader.so`).

| Symbol | Signature | Asked for by |
| --- | --- | --- |
| `PLGetModRegistration` | `pl::mod::ModRegistration *()` | preloader-android, first |
| `PLMod_Load` | `bool (JavaVM *, const PLModInfo *)` | preloader-android, second |
| `PLMod_Enable` / `PLMod_Disable` / `PLMod_Unload` | `bool ()` | preloader-android, with `PLMod_Load` |
| `LeviMod_Load` | `void (JavaVM *, const PLModInfo *)` | older LeviLauncher builds |
| `JNI_OnLoad` | `jint (JavaVM *, void *)` | `System.load`, which the launcher runs on every mod before the preloader sees it |
| `universe_init` / `universe_tick` / `universe_shutdown` | see `entry.cpp` | CaramelClient's `.universe` engines |

`pl::mod::ModRegistration` is `{void *instance; bool (*load/enable/disable/unload)(void *, ModContext &);}`
(`preloader-android/include/pl/Mod.hpp`). `ModContext` belongs to the preloader and
is only ever passed along here, so `entry.cpp` declares it incomplete and reads no
field of it. `PLModInfo` is `{uint32_t size; …10 char *…}` and only `size` and
`mod_root_path` are read.

All of them end in the same idempotent `start()`, so it does not matter which one
a given launcher finds, and being loaded twice (the launcher `System.load`s the
entry in its own process, then the preloader loads it again in the game) is
harmless. Every entry point opens the log and says who called before it decides
anything, so a launch that reaches this library at all leaves a trace:

```
CaramelUI 2.0.6: PLMod_Load in com.mojang.minecraftpe (pid 12345), log /storage/emulated/0/Android/media/.../caramel.log
```

`tests/exports.test.js` fails if an entry point is added without that first line.

### Where the log and the config live

`caramel.log` is opened on the first entry point, trying these in order until one
takes a write; each failure is reported on logcat with its errno:

1. the directory the loader named — `PLModInfo.mod_root_path`, the package folder
   on shared storage;
2. the directory this library was loaded from — the launcher's cache copy;
3. the package folder found by scanning
   `Android/media/<launcher>/minecraft/<game>/mods/*` for one holding
   `libcaramelui.so` — needed on the `PLGetModRegistration` path, where the
   loader passes no path at all;
4. `<storage>/Android/data/<package>/mods/CaramelUI`, created if missing — the
   app's own external directory. A mod running inside the game cannot write to
   another app's `Android/media` folder, so this is the writable copy that a file
   manager still shows;
5. this app's own data directory, `/data/data/<package>` from
   `/proc/self/cmdline` — the one place an app can always write.

If all five refuse, every line still goes to logcat under the tag `CaramelUI`,
and one `E` line says so.

### The copies a file manager can open

`Android/data` is invisible to file managers on Android 11 and later, and
`/data/data` is invisible to everything, so the primary file can easily be the one
place you cannot reach. Every line is therefore also written, and flushed, to up to
two mirrors, each announced with `mirror log: <path>`:

1. `/storage/emulated/0/Android/media/<package>/CaramelUI/caramel.log` — this app's
   own media directory. Writable with no permission, and browsable in FX File
   Manager and every other file manager, unlike `Android/data`;
2. `/storage/emulated/0/Download/caramel.log`, then `/sdcard/Download/caramel.log` —
   the familiar location. On Android 11 and later this needs all-files access, so it
   is allowed to fail; the errno is logged with `no mirror log:` when nothing opened.

A mirror is skipped when it resolves to the same path as the primary, so the file is
never written twice. Every line is `fflush`ed on every stream, so a crash loses
nothing after the line that killed it. `caramel.ini` is read from the first of (1), (3) that
exists; when there is none, `theme_defaults` is used — which has `draw.ui_api` and
`ui.draw_test` on, so a missing config draws rather than turning the UI off — and
`caramel.ini.example` is copied to `caramel.ini` so the next launch has a file to
edit. The log says which of the three happened:

```
mod root: /storage/.../mods/CaramelUI (named by the loader)
config: /storage/.../mods/CaramelUI/caramel.ini
no caramel.ini at ...: defaults in use (draw.ui_api on, ui.draw_test on); caramel.ini.example was copied to caramel.ini for editing
```

`nm -D --defined-only dist/native/arm64-v8a/libcaramelui.so` is the whole ABI —
ten names and nothing else. `native/libcaramelui.map` is the version script that
makes that true: a preloader loads mods with `RTLD_GLOBAL`, so a stray export
(the engine's own) would be visible to every other mod in the process. The CI
step in `.github/workflows/build.yml` reads `readelf --dyn-syms` and fails on any
difference, because a name that is only in `.symtab` cannot be `dlsym`ed.

## What the log answers on its own

The three questions a "the mod did nothing" report cannot answer are whether the
hooks fired, whether a menu route was ever recognised, and whether the overlay drew.
One line answers "can it draw at all", before any frame arrives:

```
draw path: render hook installed, swap hook installed, overlay ready, overlay_draw errors 0
```

Each hook reports its target, its outcome, and its first call:

```
hook render: target 0x...a2a8198, installed
hook bindings: target 0x...a2a8xxx, installed
hook swap(eglSwapBuffers): target 0x..., installed
hook render: first call (this=0x...)
hook bindings: first call (this=0x...) after 12 ui frame(s)
hook swap: first call (display=0x... surface=0x...)
```

and then a status line at 2, 6, 15 and 30 seconds, which is the line to read first:

```
status: 120 ui frame(s), 0 binding(s), 240 swap(s), 240 overlay draw(s), 0 failure(s), menu from frame, route not matched
```

`menu from` is the signal that decided to draw: `frame` (the UI compositor ran and
nothing else was needed), `route` (OreUI matched a menu route — a refinement), or
`override-on` / `override-off` from `caramel.ini`. `menu from none` is the only state
that draws nothing, and it means no UI frame and no route: the hooks never fired or
the interface was never composed. `0 binding(s)` alongside `menu from frame` is
normal with OreUI off. `detect.override=on` draws regardless, for a build where even
the compositor slot misses.

## The hook engine

Hooks are installed by a trampoline this mod writes itself
(`mod/android/engine_inline.cpp`), not by ShadowHook. ShadowHook's `shadowhook_init`
failed with errno 12 inside `org.levimc.launcher`'s preloaded mod and every hook
failed with it, so the engine with an init step was the engine with a single point of
failure. The built-in one has no init: `install` either has a relocated trampoline or
refuses and names the instruction.

What it does, per target:

1. `mmap` a page within 1 MB of the target, trying hints on both sides — 1 MB is what
   keeps literal loads and `adrp` in range. If no page lands that close, one is taken
   from anywhere in the address space and the relocator decides: the 16-byte jump back
   to the target works at any 64-bit address, so a far page is only fatal for a
   prologue that is PC-relative, and that is the relocator's call to make;
2. copy the first four instructions into it, fixing every PC-relative form (B, BL,
   B.cond, CBZ/CBNZ, TBZ/TBNZ, ADR, ADRP, LDR literal of any width) and refusing
   `prfm (literal)`, anything whose new offset does not fit, and a prologue that
   returns or branches through a register inside those 16 bytes — a stub that short
   would put the patch into the next function. A refusal logs the four words:
   `inline hook: 0x… cannot be relocated (short stub / branch-register in first 4
   instructions): refused; prologue d65f03c0 …`;
3. append `ldr x16, #8; br x16; .quad target+16` so the trampoline returns to the
   instruction after the patch;
4. `mprotect` the target page writable, write `ldr x16, #8; br x16; .quad replacement`,
   clear the instruction cache, and put the page back to read-execute.

The relocation arithmetic lives in `mod/core/relocate.cpp` and is host-tested for
every form, including the range refusals — that is the part that would crash the game
if it were wrong, so it is the part that runs in CI.

The hook table holds 16, so render, bindings, swap, flush and the probe slots never
exhaust it.

Probes and the flush hook go through the same engine (`mod/android/probe.cpp`). A
probe is a replacement that reports the hit and then forwards x0..x3 and s0..s3 to the
slot's own instructions, so the slot runs exactly as it would have; a slot whose
prologue is refused is skipped with a warning instead of being watched halfway. No
path in this mod calls ShadowHook any more, so nothing can report "(2: Not
initialized)", and the vendored library is no longer linked into the output.

ARM64 only. On armeabi-v7a the engine refuses and logs once: relocating Thumb-2
prologues is a different problem, and a wrong relocation crashes the game instead of
reporting itself. That build still logs everything.

`eglSwapBuffers` is resolved through `libEGL.so` itself — `dlopen` with `RTLD_NOLOAD`
first, then `dlsym`, then `eglGetProcAddress`. `dlsym(RTLD_DEFAULT, ...)` found
nothing inside the launcher's namespace, and libEGL is loaded lazily, so a lookup at
hook time can legitimately be too early.

Retries are bounded: the first attempt logs every hook in full, later attempts are
silent and run every 2 s instead of every 200 ms, and after six the mod says so once
and stops. It stays loaded and keeps logging.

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
| The library builds for arm64-v8a and armeabi-v7a | `native/build_mod.sh`, ~175 KB each, no `libc++_shared.so` |
| The entry points a launcher can ask for are exported | `readelf --dyn-syms` in CI: exactly the ten names in `native/libcaramelui.map`, all `GLOBAL FUNC` |
| Nothing the library needs is missing at load time | every undefined symbol is `@LIBC`; `NEEDED` is `libc.so libdl.so libm.so` |
| The profiles match the shipped game | `tools/verify_offsets.py` against the APKs, below |
| The built-in trampolines work on a real device | **not verified here** — needs a phone |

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
4. `detector_is_menu` is true while a compositor frame is fresh — the UI stage
   renders every frame *any* interface is visible, classic JSON UI or OreUI, so it
   does not depend on OreUI being on. A matched route refines the decision and is
   reported in the log, but never blocks it: with OreUI disabled,
   `OnReadyForBindings` never fires, and 2.0.4 and earlier drew nothing there.
   `detect.override` forces the decision on or off; `detect.fallback_to_ui_frame`
   (on by default) is what makes the frame sufficient, and turning it off restores
   "only a matched route draws".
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

`probe.slots = 17,21,22` in `caramel.ini` installs one *interceptor*
per slot. An interceptor runs before the slot's own instructions with the
caller's registers intact, logs the slot index, hit count and the first integer
and float arguments, and then lets the original run. That is the only safe way to
observe a virtual whose signature is unknown: an inline hook that *replaced* the
function would have to reproduce argument passing — stack arguments, struct
returns, which registers are live — and getting that wrong is a crash inside the
game rather than a bug in the mod. So a probe never calls a slot, and a wrong
guess costs a log line.

The first hit of a slot also records `x0`, the render context itself. That is
evidence for the log only: the draw path takes its context from the flush call it
is running inside, never from a recorded pointer.

### The draw path

`ui.draw_test = on` (the default) draws a tinted rectangle and a label through
the game's own context. The flush slot is a *replacement* hook, not an
interceptor: drawing is a call into the game, and a read-only interceptor runs
inside the engine's trampoline with the game's registers only borrowed — calling
from there is not what that mechanism is for. The replacement owns the call. It
draws first, then hands the original the arguments it was given, so the game
submits a batch that already holds our rectangle and does the flush itself. A
thread-local flag stops a draw that flushes from recursing into the callback.

The context is the `this` of that flush call, checked against `/proc/self/maps`
before anything is dereferenced, and the two vtable entries are re-resolved
whenever it changes: a pointer that was live last frame is not evidence about
this one. Drawing from the swap hook instead would queue geometry into a batch
that has already gone, which is why that version of this never showed anything.

What is called, and why that shape:

| slot | 26.33 / 26.60.04 | call |
| --- | --- | --- |
| `flushImages` | 20 / 21 | the hook point for the rectangle |
| `fillRectangle` | 21 / 22 | `(ctx, float rect[4], Color*, alpha)` |
| `flushText` | 17 / 18 | the hook point for the label |
| `drawText` | 16 / 17 | `(ctx, Font*, string*, Vec3*, Color*, alpha, scale, shadow)` |

The rectangle signature has evidence behind it, from both libraries:

* 1.26.33.1, slot 21: `stp x29, x30, [sp, #-64]!` … `mov x20, x0` (this),
  `mov x21, x1` (the one argument it keeps), then `ldp x23, x19, [x22, #0x98]` —
  a pointer in, nothing in float registers;
* 1.26.60.04, slot 22: same shape, and the geometry is read with
  `ldp s8, s0, [x21]` / `ldp s9, s1, [x21, #8]` — four contiguous floats through
  that one pointer;
* the offsets tool measures both fill slots as `iii`: this plus two integer
  registers, no float spill.

So the call is a rectangle pointer, a colour pointer and an alpha — the geometry
arrives through memory, not in s0..s3. `mod/core/argshape.cpp` re-measures this at
startup and logs it (`fill slot 21 -> 0x… (2 gp, 0 fp)`), and warns if the
measurement contradicts the call (no argument register, or float registers
spilled) — a contradiction draws a wrong rectangle rather than crashing, because
every pointer handed over is checked against the maps first. The
label needs a `Font&`, which cannot be invented, so the first real `drawText`
call is used only to *read* x1; if no font has been seen, the rectangle is drawn
and the label is skipped rather than guessed.

Two things are deliberately cheap to lose: the label (needs a font) and the
rectangle (needs the slot to accept the shape). The log says which of them
happened, in `<mod dir>/caramel.log`, which is flushed after every line so it
survives the process dying mid-frame:

```
CaramelUI native 2.0.2 (with config at …/caramel.ini)
using the 1.26.33.1 profile (…)
draw.ui_api: gate passed (all three slots are in the map and match it)
probe slot 20 hit 1: this=0x… x1=0x… x2=0x… x3=0x… s0=0.000 s1=0.000 s2=0.000 s3=0.000
ui.draw_test: 2 interceptor(s), flush hook installed (fill 21, text 16, flush 20, label "CARAMEL UI")
ui_draw: ctx 0x…, fill slot 21 -> 0x… (1 gp, 0 fp), text slot 16 -> 0x… (5 gp, 1 fp)
ui_draw: font captured at 0x…
ui_draw: fill 0x… rect 40.0,120.0,440.0,260.0 rgba 0.55 0.29 0.55 1.00
ui_draw: drew a rectangle and a label
```

If the game crashes, the last line names the call that was being made, which is
the whole point of logging before the call rather than after it.

The label is the one call whose signature is least certain (eight arguments, a
`std::string` and a `Font&`), so it is drawn on the first three frames and
guarded: a marker file `ui_draw.guard` is written just before the call and
removed just after, and if it is still there on the next launch the label is
skipped for that run and the log says so. A wrong guess therefore costs one
crash, not a crash loop that makes the game unplayable until the ini is edited.
Delete the marker to try the label again.

### The gate

`draw.ui_api = on` is refused unless both of these hold, and the log says which
one failed:

1. the running build is in `mod/core/ui_slot_map.h` (generated from
   `offsets/ui-slot-map-*.json`, which is generated from the real library);
2. `ui.fill_slot`, `ui.text_slot` and `ui.flush_slot` agree with the map. `-1`
   means "whatever the map says for this build", which is the setting to use:
   the indices moved by one between 1.26.33.1 and 1.26.60.04, so a fixed number
   is wrong on one of them. A number that disagrees with the map is refused, not
   used.

`ui.require_probe = on` adds a third requirement — each index must appear in
`ui.confirmed_slots`, which only a probe run justifies. It is off by default, so
the draw path works on first launch; turning it on restores "nothing is called
until it has been seen being called".

`ui_gate.cpp` is pure and has host tests, including the mismatch case (typing
26.60.04's `22` on 26.33 is refused rather than calling slot 22).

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
