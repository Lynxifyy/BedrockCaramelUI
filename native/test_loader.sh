#!/bin/sh
# Host test for native/caramelui_loader.c.
#
# Builds the shim with the host compiler, puts a stand-in "gadget" next to it that
# drops a marker file when it is loaded, dlopens the shim, and asserts the marker
# exists. This exercises the real code path — dladdr, path building, dlopen — on
# the machine running CI, with no device involved.
#
#   sh native/test_loader.sh
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT INT TERM

CC=${CC:-cc}
command -v "$CC" >/dev/null 2>&1 || { echo "no C compiler ($CC)" >&2; exit 1; }
command -v python3 >/dev/null 2>&1 || { echo "python3 is required" >&2; exit 1; }
command -v readelf >/dev/null 2>&1 || { echo "readelf (binutils) is required" >&2; exit 1; }

# 1. the shim, exactly as built for Android but for this host
"$CC" -std=c11 -Wall -Wextra -Werror -fPIC -shared -fvisibility=hidden \
  -Wl,--no-undefined -o "$WORK/libcaramelui.so" "$ROOT/native/caramelui_loader.c" -ldl

# 2. a stand-in gadget that reports that it was loaded
cat > "$WORK/gadget.c" <<'C'
#include <stdio.h>
#include <stdlib.h>
__attribute__((constructor)) static void gadget_loaded(void) {
  const char *marker = getenv("CARAMELUI_TEST_MARKER");
  if (marker != NULL) {
    FILE *file = fopen(marker, "a");
    if (file != NULL) {
      fputs("gadget loaded\n", file);
      fclose(file);
    }
  }
}
C
"$CC" -std=c11 -Wall -Wextra -Werror -fPIC -shared \
  -o "$WORK/libgadget.so" "$WORK/gadget.c"

# 2b. the script the gadget would run. Its content does not matter here: the shim
#     stages it and points the config at it, which is what the assertions check.
printf 'console.log("stand-in payload");\n' > "$WORK/payload.js"

# 3. the shim must not import anything a native mod loader cannot resolve.
#    A lazy __android_log_print import is what made a real mod loader fail with
#    "cannot locate symbol __android_log_print", so guard it here.
if readelf -sW "$WORK/libcaramelui.so" | awk '$7 == "UND" {print $8}' | grep -q '^__android_log'; then
  echo "FAIL: libcaramelui.so imports a liblog symbol" >&2
  exit 1
fi
if readelf -d "$WORK/libcaramelui.so" | grep -q 'Shared library: \[liblog'; then
  echo "FAIL: libcaramelui.so depends on liblog" >&2
  exit 1
fi

# 4. loading the shim must load the gadget sitting next to it
MARKER="$WORK/marker.txt"
CARAMELUI_TEST_MARKER="$MARKER" python3 - "$WORK" <<'PY'
import ctypes
import sys

ctypes.CDLL(sys.argv[1] + "/libcaramelui.so", mode=ctypes.RTLD_GLOBAL)
PY

if [ ! -f "$MARKER" ]; then
  echo "FAIL: libgadget.so was not loaded by the shim" >&2
  exit 1
fi

# 4b. the gadget was handed a config under the name Frida 17 actually reads — the
#     gadget path with its extension replaced by .config, beside the gadget — pointing
#     at the staged script by absolute path. Without it the gadget listens on a port
#     and never runs the payload, which is the failure this staging exists to avoid.
RUNTIME="$WORK/.caramelui"
for staged in libgadget.so libgadget.config payload.js; do
  if [ ! -f "$RUNTIME/$staged" ]; then
    echo "FAIL: the shim did not stage $staged" >&2
    exit 1
  fi
done
if ! grep -q "$RUNTIME/payload.js" "$RUNTIME/libgadget.config"; then
  echo "FAIL: the staged config does not point at the staged script:" >&2
  cat "$RUNTIME/libgadget.config" >&2
  exit 1
fi
if ! grep -q '"type": "script"' "$RUNTIME/libgadget.config"; then
  echo "FAIL: the staged config is not a script interaction" >&2
  exit 1
fi
# 4d. Android 14+ refuses dlopen() of a writable file in app data, so the staged copy
#     must be read-only — and the package's own gadget.bin must keep its mode, which is
#     why a writable source is copied instead of hard-linked (a link shares the inode).
if staged_mode=$(stat -c %a "$RUNTIME/libgadget.so" 2>/dev/null); then
  if [ "$staged_mode" != "444" ]; then
    echo "FAIL: the staged gadget is mode $staged_mode, not 444" >&2
    exit 1
  fi
  source_mode=$(stat -c %a "$WORK/libgadget.so")
  case "$source_mode" in
    *4[24][24]) echo "FAIL: staging chmod'ed the package's own gadget (mode $source_mode)" >&2; exit 1 ;;
  esac
fi

for wrong in libgadget.config.so libgadget.so.config; do
  if [ -e "$RUNTIME/$wrong" ]; then
    echo "FAIL: staged $wrong, a name the gadget does not read" >&2
    exit 1
  fi
done

# 4c. the launcher layout: a package may carry exactly one .so, so the gadget and the
#     script arrive as gadget.bin and payload.js.
mkdir -p "$WORK/launcher"
cp "$WORK/libcaramelui.so" "$WORK/payload.js" "$WORK/launcher/"
cp "$WORK/libgadget.so" "$WORK/launcher/gadget.bin"
rm -f "$MARKER"
CARAMELUI_TEST_MARKER="$MARKER" python3 - "$WORK/launcher" <<'PY'
import ctypes
import sys

ctypes.CDLL(sys.argv[1] + "/libcaramelui.so", mode=ctypes.RTLD_GLOBAL)
PY
if [ ! -f "$MARKER" ]; then
  echo "FAIL: the launcher names (gadget.bin + payload.js) were not picked up" >&2
  exit 1
fi
if [ ! -f "$WORK/launcher/.caramelui/libgadget.config" ]; then
  echo "FAIL: the launcher layout was not staged" >&2
  exit 1
fi

# 4e. a source that is already read-only is hard-linked rather than copied, so the
#     40 MB staging costs nothing — and the link is read-only for free.
RO="$WORK/readonly"
mkdir -p "$RO"
cp "$WORK/libcaramelui.so" "$WORK/payload.js" "$RO/"
cp "$WORK/libgadget.so" "$RO/gadget.bin"
chmod 0444 "$RO/gadget.bin"
rm -f "$MARKER"
CARAMELUI_TEST_MARKER="$MARKER" python3 - "$RO" <<'STAGE'
import ctypes
import sys

ctypes.CDLL(sys.argv[1] + "/libcaramelui.so", mode=ctypes.RTLD_GLOBAL)
STAGE
if [ ! -f "$MARKER" ]; then
  echo "FAIL: a read-only gadget was not staged" >&2
  exit 1
fi
if staged_inode=$(stat -c %i "$RO/.caramelui/libgadget.so" 2>/dev/null); then
  if [ "$staged_inode" != "$(stat -c %i "$RO/gadget.bin")" ]; then
    echo "FAIL: a read-only gadget was copied instead of linked" >&2
    exit 1
  fi
  if [ "$(stat -c %a "$RO/.caramelui/libgadget.so")" != "444" ]; then
    echo "FAIL: the hard-linked gadget is not read-only" >&2
    exit 1
  fi
fi

# 5. and an explicit CARAMELUI_GADGET wins over the directory search, bringing its
#    script from its own directory
rm -f "$MARKER"
mkdir -p "$WORK/elsewhere"
cp "$WORK/libgadget.so" "$WORK/elsewhere/other-gadget.so"
cp "$WORK/payload.js" "$WORK/elsewhere/payload.js"
CARAMELUI_TEST_MARKER="$MARKER" CARAMELUI_GADGET="$WORK/elsewhere/other-gadget.so" python3 - "$WORK" <<'PY'
import ctypes
import sys

ctypes.CDLL(sys.argv[1] + "/libcaramelui.so", mode=ctypes.RTLD_GLOBAL)
PY

if [ ! -f "$MARKER" ]; then
  echo "FAIL: CARAMELUI_GADGET override was ignored" >&2
  exit 1
fi

# 6. JNI_OnLoad must be exported and return JNI 1.6 (0x00010006), which is what
#    System.loadLibrary expects from a jint-returning entry point.
python3 - "$WORK" <<'PY'
import ctypes
import sys

lib = ctypes.CDLL(sys.argv[1] + "/libcaramelui.so")
on_load = lib.JNI_OnLoad
on_load.restype = ctypes.c_int32
on_load.argtypes = [ctypes.c_void_p, ctypes.c_void_p]
version = on_load(None, None)
expected = 0x00010006
if version != expected:
    raise SystemExit("FAIL: JNI_OnLoad returned 0x%08x, wanted 0x%08x" % (version & 0xFFFFFFFF, expected))
print("JNI_OnLoad: 0x%08x" % version)
PY

# 7. with no gadget anywhere the library must still load and say why, not crash
mkdir -p "$WORK/empty"
cp "$WORK/libcaramelui.so" "$WORK/empty/"
output=$(python3 - "$WORK/empty" 2>&1 <<'PY'
import ctypes
import sys

ctypes.CDLL(sys.argv[1] + "/libcaramelui.so")
print("still loaded")
PY
)
case "$output" in
  *"no gadget found"*) ;;
  *) echo "FAIL: expected a 'no gadget found' message, got: $output" >&2; exit 1 ;;
esac
case "$output" in
  *"still loaded"*) ;;
  *) echo "FAIL: the shim did not survive a missing gadget" >&2; exit 1 ;;
esac

# 8. the mod-loader entry points are exported with the shapes their loaders dlsym.
#    LeviLauncher's preloader resolves bool PLMod_Load(JavaVM*, const PLModInfo*) and
#    bool PLMod_Enable/Disable(void), plus void PLMod_Unload(void); the .universe
#    engines resolve int32_t universe_init(const universe_host_t*),
#    void universe_tick(uint64_t, float) and void universe_shutdown(void). A wrong
#    arity would not fail to link, it would bind and then corrupt the call, so the
#    return types and the table handshake are checked here.
for symbol in PLMod_Load PLMod_Enable PLMod_Disable PLMod_Unload universe_init universe_tick universe_shutdown; do
  if ! nm -D --defined-only "$WORK/libcaramelui.so" | awk '{print $3}' | grep -qx "$symbol"; then
    echo "FAIL: $symbol is not exported" >&2
    exit 1
  fi
done

rm -f "$MARKER"
CARAMELUI_TEST_MARKER="$MARKER" python3 - "$WORK" <<'PY'
import ctypes
import sys

lib = ctypes.CDLL(sys.argv[1] + "/libcaramelui.so")

# The host table the .universe engines build: two u32s then eight pointers, with
# log last. The shim reads size and abi_version, then the log slot.
LOG_SLOT = 7
TABLE_SIZE = 2 * 4 + 8 * 8

log_fn = ctypes.CFUNCTYPE(None, ctypes.c_int, ctypes.c_char_p)
logged = []
sink = log_fn(lambda level, message: logged.append(message.decode() if message else ""))

class Host(ctypes.Structure):
    _fields_ = [("size", ctypes.c_uint32),
                ("abi_version", ctypes.c_uint32),
                ("fields", ctypes.c_void_p * 8)]

host = Host(TABLE_SIZE, 1)
host.fields[LOG_SLOT] = ctypes.cast(sink, ctypes.c_void_p)

init = lib.universe_init
init.restype = ctypes.c_int32
init.argtypes = [ctypes.c_void_p]
if init(ctypes.byref(host)) != 0:
    raise SystemExit("FAIL: universe_init refused a well-formed host table")
if not any("gadget is up" in line for line in logged):
    raise SystemExit("FAIL: universe_init did not use the host log slot: %r" % (logged,))

# A table from another ABI must be refused by number, not called through.
stale = Host(TABLE_SIZE, 99)
if init(ctypes.byref(stale)) == 0:
    raise SystemExit("FAIL: universe_init accepted an ABI version it does not speak")

short = Host(16, 1)
if init(ctypes.byref(short)) == 0:
    raise SystemExit("FAIL: universe_init accepted a table too small to hold its log slot")

lib.universe_tick.argtypes = [ctypes.c_uint64, ctypes.c_float]
lib.universe_tick(7, 0.016)
lib.universe_shutdown()

load = lib.PLMod_Load
load.restype = ctypes.c_bool
load.argtypes = [ctypes.c_void_p, ctypes.c_void_p]
if not load(None, None):
    raise SystemExit("FAIL: PLMod_Load returned false with a gadget present")
for name in ("PLMod_Enable", "PLMod_Disable"):
    function = getattr(lib, name)
    function.restype = ctypes.c_bool
    function.argtypes = []
    if not function():
        raise SystemExit("FAIL: %s returned false with a gadget present" % name)
lib.PLMod_Unload()
PY

if [ ! -f "$MARKER" ]; then
  echo "FAIL: the mod-loader entry points did not load the gadget" >&2
  exit 1
fi

# 8. the launcher sequence: LeviLauncher copies the package into a cache directory,
#    System.load()s the entry from that copy, and then has its preloader dlopen the
#    entry *from the package* and call PLMod_Load with a PLModInfo whose mod_root_path
#    is the package. Two copies of the shim in one process, one gadget, and the staged
#    files in the package under `data` — the one folder the launcher's copy step skips.
PACKAGE="$WORK/package"
mkdir -p "$PACKAGE"
cp "$WORK/libcaramelui.so" "$WORK/payload.js" "$PACKAGE/"
cp "$WORK/libgadget.so" "$PACKAGE/gadget.bin"
cat > "$PACKAGE/manifest.json" <<'JSON'
{
  "type": "preload-native",
  "name": "CaramelUI",
  "version": "1.0.0",
  "entry": "libcaramelui.so",
  "minecraft_versions": ["1.26.60.04", "1.26.33.1"]
}
JSON
CACHE="$WORK/cache/mods/CaramelUI"
mkdir -p "$CACHE"
cp "$PACKAGE/libcaramelui.so" "$PACKAGE/gadget.bin" "$PACKAGE/payload.js" \
   "$PACKAGE/manifest.json" "$CACHE/"

# 8a. PLMod_Load in a process that has not loaded a gadget yet: the mod root is where
#     the gadget is found and `data/caramelui` is where it is staged.
rm -f "$MARKER"
CARAMELUI_TEST_MARKER="$MARKER" python3 - "$PACKAGE" <<'PY'
import ctypes
import os
import sys

package = sys.argv[1]
lib = ctypes.CDLL(os.path.join(package, "libcaramelui.so"), mode=ctypes.RTLD_GLOBAL)


class PLModInfo(ctypes.Structure):
    _fields_ = [
        ("size", ctypes.c_uint32),
        ("mod_id", ctypes.c_char_p),
        ("display_name", ctypes.c_char_p),
        ("author", ctypes.c_char_p),
        ("version", ctypes.c_char_p),
        ("entry_path", ctypes.c_char_p),
        ("entry_file_name", ctypes.c_char_p),
        ("library_path", ctypes.c_char_p),
        ("icon_path", ctypes.c_char_p),
        ("manifest_path", ctypes.c_char_p),
        ("mod_root_path", ctypes.c_char_p),
    ]


def mod_info(package):
    info = PLModInfo()
    info.size = ctypes.sizeof(PLModInfo)
    info.mod_id = b"CaramelUI"
    info.display_name = b"CaramelUI"
    info.version = b"1.0.0"
    info.entry_path = b"libcaramelui.so"
    info.entry_file_name = b"libcaramelui.so"
    info.library_path = os.path.join(package, "libcaramelui.so").encode()
    info.manifest_path = os.path.join(package, "manifest.json").encode()
    info.mod_root_path = package.encode()
    return info


load = lib.PLMod_Load
load.restype = ctypes.c_bool
load.argtypes = [ctypes.c_void_p, ctypes.c_void_p]
info = mod_info(package)
if not load(None, ctypes.byref(info)):
    raise SystemExit("FAIL: PLMod_Load returned false with a mod root")
PY

if [ ! -f "$PACKAGE/data/caramelui/libgadget.config" ]; then
  echo "FAIL: PLMod_Load did not stage into <package>/data/caramelui" >&2
  find "$PACKAGE" -name 'libgadget*' >&2
  exit 1
fi
if [ -e "$PACKAGE/.caramelui" ]; then
  echo "FAIL: the package's constructor staged a second copy beside the entry:" >&2
  ls -l "$PACKAGE/.caramelui" >&2
  exit 1
fi
if ! grep -q "PLMod_Load" "$PACKAGE/loader.log"; then
  echo "FAIL: no PLMod_Load line in the package's loader.log:" >&2
  cat "$PACKAGE/loader.log" >&2
  exit 1
fi

# 8b. and the full sequence, gadget already mapped by the cache copy: the second copy
#     of the shim must reuse it rather than stage and start a second gadget.
rm -f "$MARKER"
CARAMELUI_TEST_MARKER="$MARKER" python3 - "$PACKAGE" "$CACHE" <<'PY'
import ctypes
import os
import sys

package, cache = sys.argv[1], sys.argv[2]

# System.load() of the launcher's cache copy, and the preloader's dlopen of the
# package copy: two instances of the shim in one process, as on a device.
cache_lib = ctypes.CDLL(os.path.join(cache, "libcaramelui.so"), mode=ctypes.RTLD_GLOBAL)
lib = ctypes.CDLL(os.path.join(package, "libcaramelui.so"), mode=ctypes.RTLD_GLOBAL)


class PLModInfo(ctypes.Structure):
    _fields_ = [
        ("size", ctypes.c_uint32),
        ("mod_id", ctypes.c_char_p),
        ("display_name", ctypes.c_char_p),
        ("author", ctypes.c_char_p),
        ("version", ctypes.c_char_p),
        ("entry_path", ctypes.c_char_p),
        ("entry_file_name", ctypes.c_char_p),
        ("library_path", ctypes.c_char_p),
        ("icon_path", ctypes.c_char_p),
        ("manifest_path", ctypes.c_char_p),
        ("mod_root_path", ctypes.c_char_p),
    ]


info = PLModInfo()
info.size = ctypes.sizeof(PLModInfo)
info.mod_id = b"CaramelUI"
info.display_name = b"CaramelUI"
info.version = b"1.0.0"
info.entry_path = b"libcaramelui.so"
info.entry_file_name = b"libcaramelui.so"
info.library_path = os.path.join(package, "libcaramelui.so").encode()
info.manifest_path = os.path.join(package, "manifest.json").encode()
info.mod_root_path = package.encode()

for handle in (cache_lib, lib):
    load = handle.PLMod_Load
    load.restype = ctypes.c_bool
    load.argtypes = [ctypes.c_void_p, ctypes.c_void_p]
    if not load(None, ctypes.byref(info)):
        raise SystemExit("FAIL: PLMod_Load returned false in the launcher sequence")
    enable = handle.PLMod_Enable
    enable.restype = ctypes.c_bool
    enable.argtypes = []
    if not enable():
        raise SystemExit("FAIL: PLMod_Enable returned false in the launcher sequence")
PY

if [ ! -f "$MARKER" ]; then
  echo "FAIL: the launcher sequence never loaded a gadget" >&2
  exit 1
fi
loaded=$(wc -l < "$MARKER")
if [ "$loaded" -ne 1 ]; then
  echo "FAIL: the launcher sequence loaded $loaded gadgets, expected 1" >&2
  exit 1
fi
if ! grep -q "already loaded in this process" "$PACKAGE/loader.log"; then
  echo "FAIL: the second copy of the shim did not reuse the gadget:" >&2
  tail -5 "$PACKAGE/loader.log" >&2
  exit 1
fi

echo "ok: the shim loads the gadget next to it, honours CARAMELUI_GADGET, survives a missing gadget, answers all three loaders' entry points, and survives the launcher's load-it-twice sequence with one gadget"


# 9. optional, and the only test that proves the config naming against a real gadget:
#    point CARAMELUI_REAL_GADGET at a Frida gadget built for this host
#    (frida-gadget-<version>-linux-x86_64.so, renamed or not) and the shim must make it
#    run the payload. A gadget that cannot find its config still loads and listens on
#    127.0.0.1:27042, so "the library loaded" proves nothing on its own — the payload
#    writing a marker file is the assertion.
if [ -n "${CARAMELUI_REAL_GADGET:-}" ]; then
  REAL="$WORK/real"
  mkdir -p "$REAL"
  cp "$WORK/libcaramelui.so" "$REAL/"
  cp "$CARAMELUI_REAL_GADGET" "$REAL/gadget.bin"
  # The marker path is written into the script: the gadget's JS runtime has no
  # Process.env to read it from.
  printf 'const file = new File("%s", "w");\nfile.write("the real gadget ran the real payload\\n");\nfile.flush();\nfile.close();\n' \
    "$WORK/real-marker.txt" > "$REAL/payload.js"
  rm -f "$WORK/real-marker.txt"
  python3 - "$REAL" <<'PY'
import ctypes
import os
import sys
import time

ctypes.CDLL(sys.argv[1] + "/libcaramelui.so", mode=ctypes.RTLD_GLOBAL)
marker = os.path.join(sys.argv[1], "..", "real-marker.txt")
for _ in range(60):
    time.sleep(0.5)
    if os.path.exists(marker):
        break
PY
  if [ ! -f "$WORK/real-marker.txt" ]; then
    echo "FAIL: the real gadget never ran the payload (it probably listened instead)" >&2
    exit 1
  fi
  echo "ok: a real Frida gadget loaded through the shim ran the staged payload"
fi
