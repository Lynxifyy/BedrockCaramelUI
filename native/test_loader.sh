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
    FILE *file = fopen(marker, "w");
    if (file != NULL) {
      fputs("gadget loaded\n", file);
      fclose(file);
    }
  }
}
C
"$CC" -std=c11 -Wall -Wextra -Werror -fPIC -shared \
  -o "$WORK/libgadget.so" "$WORK/gadget.c"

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

# 5. and an explicit CARAMELUI_GADGET wins over the directory search
rm -f "$MARKER"
cp "$WORK/libgadget.so" "$WORK/other-gadget.so"
CARAMELUI_TEST_MARKER="$MARKER" CARAMELUI_GADGET="$WORK/other-gadget.so" python3 - "$WORK" <<'PY'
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

echo "ok: the shim loads the gadget next to it, honours CARAMELUI_GADGET, and survives a missing gadget"
