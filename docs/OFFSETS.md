# Where the offsets come from

Each `offsets/mcpe-<version>.json` is a curated cut of the UI pack produced by
[Lynxifyy/Bedrock-Offsets](https://github.com/Lynxifyy/Bedrock-Offsets) from a
genuine Minecraft Bedrock arm64-v8a build. Two builds are supported:

| profile | version | library size | library sha256 |
| --- | --- | ---: | --- |
| `mcpe-26.60.4.json` | `1.26.60.04` | 342,231,392 | `86311ef13fac65cfaa71d04d9d0cccaf45ac9a838879d3e5c362515727666d6e` |
| `mcpe-26.33.json` | `1.26.33.1` | 349,243,744 | `d659c56ebae1dd22a7014a70a293e3d68d26938f18dd88dfe4ee9e34eea9c8c1` |

The payload picks a profile by that size (see `src/profiles.js`) and then still
verifies every hook target's bytes, so a repacked library of the same length is
refused instead of hooked.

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
   **33,209/33,209 slots** verified with zero wrong addresses on the full 26.60.4
   run, and 1,343/1,343 plus 24,356/24,356 on 26.33.

The UI pack splits the interface into six groups (`ui_ore`, `ui_render`, `ui_hud`,
`ui_framework`, `ui_screens`, `ui_input`) with host-side rules; the resulting pack
holds 2,005 classes and 34,354 slots. This repository carries the ten classes a
menu skin needs (nine of them on 26.33) plus every one of their slots.

## 26.60.4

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

## 26.33

| | |
| --- | --- |
| source | <https://mcpedl.org/downloading/> → <https://file.mcpedl.org/uploads_files/10-07-2026/minecraft-26-33.apk> |
| APK size / sha256 | 495,354,173 bytes / `238de0bcf196eec73a90738a0b9e56b4e2991c9f020203e4c5bd798024fccb02` |
| package / version | `com.mojang.minecraftpe`, `1.26.33.1` (versionCode `982603301`) |
| ABIs | `arm64-v8a`, `armeabi-v7a` |
| ZIP check | 36,515 entries, CRC of every entry verified |
| APK signature | v2 digest and RSA signature verified, v3 digest matched |
| signing certificate SHA-256 | `B3:69:92:2E:E3:E7:20:F3:59:B9:EE:C1:3A:F5:54:DC:87:A0:EC:09:F3:AC:49:E7:E1:23:BC:94:FB:98:58:90` (the same Mojang key as 26.60.4) |
| extracted library | `lib/arm64-v8a/libminecraftpe.so`, 349,243,744 bytes |
| library sha256 | `d659c56ebae1dd22a7014a70a293e3d68d26938f18dd88dfe4ee9e34eea9c8c1` |
| UI pack | 1,343 classes, 25,264 slots in six groups (1,253 named slots, 46 roles) |
| ground truth | 1,343/1,343 `type_info`, 24,356/24,356 virtual slots, 0 wrong |
| profile | 9 classes, 368 slots (102 roles), 366 signatures verified by `tools/verify_offsets.py` |

`UIComponent` has no RTTI record in this build, so the profile carries nine of the
ten classes and says so in its `note`. The payload never touches `UIComponent`;
both hook roles are present, which is what the overlay needs.

The `OnReadyForBindings` slot moved: it is slot 26 in 26.60.4 and slot **25** in
26.33. Both were resolved from the demangled vtable name
(`OreUI::View::OnReadyForBindings()`), not from an index carried over between
builds, and both are marked `high` confidence in the pack.

### How this profile was produced

The engine runs on the host against the extracted library, with the same
classify-as-you-write path the app uses:

```sh
BEDROCK_LIB=lib/arm64-v8a/libminecraftpe.so \
BEDROCK_CATEGORIES=tools/offsetctl/data/ui_categories.json \
BEDROCK_OUT=/tmp/engine-26.33 \
  cargo test --release --test host_shard_measure -- --ignored --nocapture   # 111 s, peak 2.3 GB

offsetctl ui-pack --library lib/arm64-v8a/libminecraftpe.so \
  --output-dir /tmp/engine-26.33/categories-measure \
  --version 26.33 --engine-version 0.1.0 --out caramel/offsets_26.33-ui.json

offsetctl ground-truth --library lib/arm64-v8a/libminecraftpe.so \
  --output-dir /tmp/engine-26.33/ui-only      # the six ui_*.json documents
```

`ground-truth` also compares the number of functions it saw against the
`.eh_frame_hdr` FDE count; that check only holds for an all-functions run, so it
reports a difference when pointed at a UI-only subset. The two checks that matter
for a profile — every `type_info` and every slot — came back exact.

## The three hooks

| class | role | slot (26.60.4 / 26.33) | function (26.60.4 / 26.33) | used for |
| --- | --- | --- | --- | --- |
| `DefaultUIRendererCompositorStage` | `render` | 6 / 6 | `0xac18738` / `0xb1e55a8` | "the interface rendered this frame" |
| `OreUI::View` | `OnReadyForBindings` | 26 / **25** | `0x9f3d224` / `0xa2a8198` | the active route name |
| `MinecraftUIRenderContext` | — | 42 / 41 slots | — | reserved: drawing through the game's own context |

`RenderStage::render` and `OreUI::View::OnReadyForBindings` are the only two slots
in the whole UI pack that carry a **named** role with high confidence, which is
exactly why the overlay leans on them rather than on guessed slot indices. The
names come from the demangled vtable, so the index is free to move between builds
and did: `OnReadyForBindings` is slot 26 on 26.60.4 and slot 25 on 26.33.

## Verifying

```sh
python3 tools/verify_offsets.py --library lib/arm64-v8a/libminecraftpe.so
```

The profile is picked by the library's size, the same way the payload picks one;
`--pack` overrides that. Checks, for every entry of that profile:

* the library's sha256 equals the profile's,
* the vtable lands in a readable, non-executable segment,
* the slot address lands in an executable segment,
* the bytes at the slot match the recorded signature (26.60.4: 390 of 394 slots,
  26.33: 366 of 368; the rest are slots the pack recorded without a signature).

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
  --version <label> --engine-version 0.1.0 --out offsets_<label>-ui.json

# 4. cut it down to what the payload needs (keeps the ten known classes, reports
#    any the build no longer exposes, and refuses a pack without both hook roles)
python3 tools/make_profile.py --pack offsets_<label>-ui.json \
  --library lib/arm64-v8a/libminecraftpe.so \
  --version-name <versionName from aapt2> --version-label <label> \
  --source "Lynxifyy/Bedrock-Offsets offsets_<label>-ui.json (RTTI + RELA ground truth)" \
  --out offsets/mcpe-<label>.json

# 5. verify, rebuild the bundle, run the suite
python3 tools/verify_offsets.py --library lib/arm64-v8a/libminecraftpe.so
node tools/build.js && npm test
```

The bundle inlines every `offsets/mcpe-*.json`, so a new profile needs no code
change: `tools/build.js` fails if two profiles claim the same library size.

The class *names* survive across versions (they come from RTTI), so the same ten
classes exist in the next build at new addresses. Rebuild, run
`tools/verify_offsets.py`, and the payload picks the new file up after a `node
tools/build.js`.

Rule of thumb: never "fix" a failing signature by loosening `minFixedBytes`. The
signature is what keeps a wrong version from being hooked.
