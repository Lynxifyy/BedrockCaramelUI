#!/bin/sh
# Builds and runs the host tests for the portable half of the native mod.
#
#   sh mod/run-host-tests.sh            # -O1 with ASan + UBSan
#   CXX=clang++ sh mod/run-host-tests.sh
#
# The device half (ShadowHook, GLES, the PLMod entry points) needs a phone; this
# covers everything that can be decided without one.
set -eu

CXX=${CXX:-g++}
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
OUT=${OUT:-/tmp/caramel-host-tests}

"$CXX" -std=c++17 -O1 -g \
  -fsanitize=address,undefined -fno-omit-frame-pointer \
  -Wall -Wextra -Werror \
  -I "$ROOT/mod/core" -I "$ROOT/mod/android" \
  "$ROOT"/mod/core/*.cpp "$ROOT"/mod/android/ui_draw.cpp "$ROOT"/mod/tests/host_main.cpp \
  -o "$OUT"

"$OUT"
