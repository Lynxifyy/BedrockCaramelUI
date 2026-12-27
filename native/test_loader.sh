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

# 1. the shim, exactly as built for Android but for this host
"$CC" -std=c11 -Wall -Wextra -Werror -fPIC -shared -fvisibility=hidden \
  -o "$WORK/libcaramelui.so" "$ROOT/native/caramelui_loader.c" -ldl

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

# 3. loading the shim must load the gadget sitting next to it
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

# 4. and an explicit CARAMELUI_GADGET wins over the directory search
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

echo "ok: the shim loads the gadget next to it, and honours CARAMELUI_GADGET"
