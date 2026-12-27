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

`tools/fetch_gadget.sh` downloads the official Frida gadget and writes three files:

| file | what it is |
| --- | --- |
| `dist/libgadget.so` | `libfrida-gadget.so` renamed — the gadget itself |
| `dist/libgadget.config.so` | JSON config: load `libgadget.script.so` as the script |
| `dist/libgadget.script.so` | the built payload, with a `.so` name so it can live in `lib/` |

The APK has to (a) contain those three files in `lib/arm64-v8a/` and (b) call
`System.loadLibrary("gadget")` early, before the game starts its engine.

```sh
# 1. unpack
apktool d -f -o work minecraft-26-60.apk

# 2. drop the gadget in
cp dist/libgadget.so dist/libgadget.config.so dist/libgadget.script.so work/lib/arm64-v8a/

# 3. load it: add System.loadLibrary("gadget") to the application class
#    (work/smali*/com/mojang/minecraftpe/MainActivity.smali, in <clinit> or the
#    first statement of onCreate, before any native call). Example smali:
#
#      const-string v0, "gadget"
#      invoke-static {v0}, Ljava/lang/System;->loadLibrary(Ljava/lang/String;)V

# 4. point the config at the absolute path if the relative one is not found:
#    "path": "/data/app/…/lib/arm64-v8a/libgadget.script.so" — relative resolves
#    next to the gadget on most installs.

# 5. rebuild and sign with your own key
apktool b -o patched.apk work
zipalign -f 4 patched.apk aligned.apk
apksigner sign --ks my-release.jks --out minecraft-caramelui.apk aligned.apk
adb install -r minecraft-caramelui.apk
```

Notes that save time:

* Keep `android:extractNativeLibs="true"` in the manifest, otherwise the `lib/`
  files stay compressed inside the APK and the gadget config cannot be read.
* A signature change means uninstalling the original app — which deletes worlds.
  Back up `Android/data/com.mojang.minecraftpe` first.
* The gadget writes its log to logcat under the `frida` tag:
  `adb logcat -s frida:* | grep caramel`.

## 3. Emulator with `LD_PRELOAD` (development)

Some emulators let you `adb shell setprop wrap.com.mojang.minecraftpe` or run the
game under a shell with the gadget preloaded:

```sh
adb shell "setprop wrap.com.mojang.minecraftpe 'LD_PRELOAD=/data/local/tmp/libgadget.so'"
```

The gadget then behaves as in option 2, with the config next to it. This is handy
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
