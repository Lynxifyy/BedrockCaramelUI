# Where the offsets come from

`offsets/mcpe-26.60.4.json` is a curated cut of the UI pack produced by
[Lynxifyy/Bedrock-Offsets](https://github.com/Lynxifyy/Bedrock-Offsets) from a
genuine Minecraft Bedrock **1.26.60.04** (`26.60.4`) arm64-v8a build.

## The build

| | |
| --- | --- |
| package | `com.mojang.minecraftpe` |
| version | `1.26.60.04` (shown as v26.60) |
| ABI | `arm64-v8a` |
| library | `lib/arm64-v8a/libminecraftpe.so`, 342,231,392 bytes |
| sha256 | `86311ef13fac65cfaa71d04d9d0cccaf45ac9a838879d3e5c362515727666d6e` |

This is **not** the same binary as the older 26.60 build that other packs were
derived from (`b6ffe008…`), so no address from an older pack is valid here. That
is why the payload verifies signatures instead of trusting addresses.

## How the entries were produced

The pack is generated, not typed:

1. **RTTI.** The library's `.data.rel.ro` holds a `type_info` pointer and a
   vtable pointer for every polymorphic class that survived the strip. Walking
   `__class_type_info`/`__si_class_type_info`/`__vmi_class_type_info` records gives
   the class name, the base list and the vtable address.
2. **RELA.** On arm64 the vtable's function pointers are in
   `.rela.dyn` as `R_AARCH64_RELATIVE` relocations, so each slot's value is read
   from the relocation addend — no need to load the library.
3. **Slot rows.** Each slot is written with its index, byte offset (`slot * 8`),
   the function RVA, the file offset and the 64-byte signature at the target.
4. **Ground truth.** `offsetctl ground-truth` re-reads the library and checks every
   exported `type_info` and every virtual slot: **2,005/2,005 type_info** and
   **33,209/33,209 slots** verified with zero wrong addresses on the full run.

The UI pack splits the interface into six groups (`ui_ore`, `ui_render`, `ui_hud`,
`ui_framework`, `ui_screens`, `ui_input`) with host-side rules; the resulting pack
holds 2,005 classes and 34,354 slots. This repository carries the ten classes a
menu skin needs plus all 394 of their slots.

## The three hooks

| class | slot | role | vtable | function | used for |
| --- | ---: | --- | --- | --- | --- |
| `DefaultUIRendererCompositorStage` | 6 | `render` | `0x13a58df0` | `0xac18738` | "the interface rendered this frame" |
| `OreUI::View` | 26 | `OnReadyForBindings` | `0x138d4dc0` | `0x9f3d224` | the active route name |
| `MinecraftUIRenderContext` | — | (42 slots) | `0x13a52f38` | — | reserved: drawing through the game's own context |

`DefaultUIRendererCompositorStage::render` and `OreUI::View::OnReadyForBindings` are
the only two slots in the whole UI pack that carry a **named** role with high
confidence, which is exactly why the overlay leans on them rather than on guessed
slot indices.

## Verifying

```sh
python3 tools/verify_offsets.py --library lib/arm64-v8a/libminecraftpe.so
```

Checks, for every entry:

* the vtable lands in a readable, non-executable segment,
* the slot address lands in an executable segment,
* the bytes at the slot match the recorded signature (390 of 394 slots; the other
  four are slots the pack recorded without a signature).

Exit status is non-zero on the first mismatch, and CI runs it whenever a
`libminecraftpe.so` is present.

## Re-deriving for a new Minecraft version

```sh
# 1. pull libminecraftpe.so out of the APK
unzip -o minecraft.apk 'lib/arm64-v8a/libminecraftpe.so' -d lib/

# 2. re-run the engine with the UI rules
BEDROCK_LIB=lib/arm64-v8a/libminecraftpe.so \
BEDROCK_CATEGORIES=tools/offsetctl/data/ui_categories.json \
BEDROCK_OUT=categories-measure \
  cargo test --release --test host_shard_measure -- --ignored --nocapture

# 3. build a pack for that build
offsetctl ui-pack --library lib/arm64-v8a/libminecraftpe.so \
  --output-dir categories-measure/categories-measure \
  --version <versionName> --engine-version 0.1.0 --out offsets/mcpe-<version>.json

# 4. cut it down to what the payload needs and update offsets/*.json
```

The class *names* survive across versions (they come from RTTI), so the same ten
classes exist in the next build at new addresses. Rebuild, run
`tools/verify_offsets.py`, and the payload picks the new file up after a `node
tools/build.js`.

Rule of thumb: never "fix" a failing signature by loosening `minFixedBytes`. The
signature is what keeps a wrong version from being hooked.
