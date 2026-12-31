# Installing CaramelUI

Three ways in, easiest first. The payload is one JavaScript file
(`dist/caramelui.js`); everything else is about getting it into the Minecraft
process.

## 1. frida-server on a rooted device or emulator

```sh
adb push frida-server /data/local/tmp/frida-server
adb shell "su -c 'chmod 755 /data/local/tmp/frida-server'"
adb shell "su -c '/data/local/tmp/frida-server &'"

node tools/build.js
adb push dist/caramelui.js /data/local/tmp/caramelui.js
frida -U -f com.mojang.minecraftpe -l /data/local/tmp/caramelui.js
```

Keep the `frida` version of the CLI and the gadget/server in step. `-f` spawns the
game with the script already loaded, which is what you want: the hooks must exist
before the first frame is presented.

If Minecraft is already running, attach instead:

```sh
frida -U com.mojang.minecraftpe -l dist/caramelui.js
```

## 2. No root: patched APK

`build.yml` produces one zip per ABI — grab it from the workflow artifacts or from
a `v*` release:

| file | what it is |
| --- | --- |
| `libcaramelui.so` | native loader (`native/build.sh`, NDK): stages the gadget with a config and dlopens it |
| `libgadget.so` | official `frida-gadget` for that ABI |
| `libgadget.script.so` | the built payload, `.so` name so it can live in `lib/` |
| `caramelui.js` | the same payload, for `frida -l` |

There is no config file to place: Frida 17 reads a gadget's config from
`<gadget path minus extension>.config` beside the gadget, so `libgadget.config.so` is
never read, and a gadget without a config listens on a port instead of running the
payload. The loader writes `libgadget.config` itself, into the app's cache directory
when `lib/<abi>/` is read-only.

The APK has to (a) contain those files in `lib/<abi>/` and (b) call
`System.loadLibrary("caramelui")` early, before the engine starts. One line, no
paths, no gadget plumbing:

```sh
# 1. unpack
apktool d -f -o work minecraft-26-60.apk

# 2. drop the loader and the gadget in
cp libcaramelui.so libgadget.so libgadget.script.so work/lib/arm64-v8a/

# 3. load it: one call in the application class
#    (work/smali*/com/mojang/minecraftpe/MainActivity.smali, in <clinit> or as the
#    first statement of onCreate, before any native call). Example smali:
#
#      const-string v0, "caramelui"
#      invoke-static {v0}, Ljava/lang/System;->loadLibrary(Ljava/lang/String;)V

# 4. rebuild and sign with your own key
apktool b -o patched.apk work
zipalign -f 4 patched.apk aligned.apk
apksigner sign --ks my-release.jks --out minecraft-caramelui.apk aligned.apk
adb install -r minecraft-caramelui.apk
```

If the gadget is somewhere else, set `CARAMELUI_GADGET` to its absolute path — the
loader honours it and falls back to "next to me" otherwise. `CARAMELUI_RUNTIME`
chooses where the staged copy and its config go.

Notes that save time:

* Keep `android:extractNativeLibs="true"` in the manifest, otherwise the `lib/`
  files stay compressed inside the APK and cannot be dlopened from `lib/<abi>/`.
* A signature change means uninstalling the original app — which deletes worlds.
  Back up `Android/data/com.mojang.minecraftpe` first.
* The loader and the gadget log to logcat:
  `adb logcat -s CaramelUI:* frida:*` — you should see
  `I/CaramelUI: loaded …/libgadget.so` before any frida line.
* Build the pair yourself: `sh native/build.sh "$ANDROID_NDK_HOME" dist` then
  `sh tools/fetch_gadget.sh --abi arm64-v8a` (both write to `dist/<abi>/`).

### Launchers and native mod loaders

Launchers (CaramelClient and friends) dlopen native mods from their own cache
directory instead of calling `System.loadLibrary`. Two things matter there:

* keep the gadget and the payload inside the mod folder, because the loader looks
  for them next to itself: `mods/caramelui/{libcaramelui.so, gadget.bin, payload.js}`.
  They are not named `.so` because a preload-native package may carry exactly one
  `.so` — the entry — and LeviLauncher refuses the import otherwise.
* the loader must not import anything outside libc/libdl. Older builds linked no
  liblog and left `__android_log_print` lazy, which fails the load with
  `cannot locate symbol "__android_log_print"` in a namespace without liblog.
  Logging now goes through `dlsym("__android_log_print")`, `libcaramelui.so`
  depends on `libc.so` + `libdl.so` only, and CI rejects any other import
  (`-Wl,--no-undefined` plus a `readelf` check, so it cannot come back).
* the loader looks for the gadget in this order: `$CARAMELUI_GADGET`, then
  `libgadget.so` or `gadget.bin` next to itself, then the bare name through the
  dynamic linker (which covers the patched-APK `lib/<abi>/` case). It stages the
  gadget and the script into `.caramelui/` beside itself — or into the app's cache
  directory when that is read-only — writes the config there, and loads the copy.
  If none exists it logs `E/CaramelUI: no gadget found` and the game keeps running
  unmodified.

## 3. Emulator with `LD_PRELOAD` (development)

Some emulators let you `adb shell setprop wrap.com.mojang.minecraftpe` or run the
game under a shell with the gadget preloaded:

```sh
adb shell "setprop wrap.com.mojang.minecraftpe 'LD_PRELOAD=/data/local/tmp/libgadget.so'"
```

The gadget then behaves as in option 2, but it needs a config beside it by hand
(`libgadget.config` next to `libgadget.so`, not `.config.so`), because this route
bypasses the loader that would write one. This is handy
for iterating on the payload, but it only works where the property is honoured.

## Troubleshooting

| symptom | cause |
| --- | --- |
| `libminecraftpe.so is not loaded` | the script was attached before the engine started; use `frida -U -f` |
| `signature mismatch at 0x…` | the game is not 1.26.60.04 — regenerate the pack ([docs/OFFSETS.md](OFFSETS.md)) |
| no badge, no skin | the GL library was not found: run `caramel.state()` and check `gl` |
| badge but no skin | the route never matched: `caramel.routes()`, then add the string to `detect.menuRoutes` or `caramel.override('on')` |
| `overlay disabled: shader compile failed` | the device refused the GLSL; the error text is the driver log, open an issue with it |
| skin appears in game, not just the menu | `detect.fallbackToUiFrame` is on; turn it off or use `override('auto')` |
| game crashes on `unload()` | `unload` detaches hooks but leaves the GL objects; restart the game instead of hot-swapping |

## Uninstall

* frida-server: kill the server, or `unload()` then detach.
* Patched APK: reinstall the untouched APK (with the original signature) — your
  worlds are in `Android/data`, not in the APK, so they survive a reinstall of the
  *same* package.
