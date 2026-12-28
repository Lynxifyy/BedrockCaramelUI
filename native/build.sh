#!/bin/sh
# Builds libcaramelui.so for each ABI with the Android NDK.
#
#   sh native/build.sh /path/to/ndk              # arm64-v8a, armeabi-v7a, x86_64
#   ABIS=x86 sh native/build.sh /path/to/ndk     # one ABI
#   ANDROID_API=24 sh native/build.sh            # different minSdk
#
# Output: <out>/<abi>/libcaramelui.so (default out: dist)
set -eu

NDK=${ANDROID_NDK_HOME:-${ANDROID_NDK_ROOT:-${1:-}}}
if [ -z "$NDK" ]; then
  echo "usage: sh native/build.sh <ndk-root> [out-dir]" >&2
  echo "   or: ANDROID_NDK_HOME=/path/to/ndk sh native/build.sh" >&2
  exit 2
fi
OUT=${2:-dist}
ABIS=${ABIS:-"arm64-v8a armeabi-v7a x86_64"}
API=${ANDROID_API:-21}

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)

HOST=""
for candidate in "$NDK"/toolchains/llvm/prebuilt/*; do
  if [ -d "$candidate/bin" ]; then
    HOST=$candidate/bin
    break
  fi
done
if [ -z "$HOST" ]; then
  echo "no toolchain under $NDK/toolchains/llvm/prebuilt" >&2
  exit 1
fi

clang_for_abi() {
  case "$1" in
    arm64-v8a) echo "aarch64-linux-android$API-clang" ;;
    armeabi-v7a) echo "armv7a-linux-androideabi$API-clang" ;;
    x86_64) echo "x86_64-linux-android$API-clang" ;;
    x86) echo "i686-linux-android$API-clang" ;;
    *) echo "" ;;
  esac
}

mkdir -p "$OUT"
built=""
for abi in $ABIS; do
  CC=$(clang_for_abi "$abi")
  if [ -z "$CC" ]; then
    echo "unknown ABI: $abi" >&2
    exit 2
  fi
  # A missing compiler means the NDK is incomplete or not what we expect. Skipping
  # it would let CI report success with no artifact for that ABI.
  if [ ! -x "$HOST/$CC" ]; then
    echo "no compiler for $abi: $HOST/$CC (incomplete NDK?)" >&2
    exit 1
  fi
  mkdir -p "$OUT/$abi"
  # max-page-size=16384: Android 15 devices may use 16 KB pages, and Play
  # requires native libraries to be aligned for them.
  # no-undefined: a symbol we forgot to link (liblog, for instance) must fail the
  # build here instead of failing to load on a user's device.
  "$HOST/$CC" -std=c11 -Wall -Wextra -Werror -O2 -fPIC -shared \
    -fvisibility=hidden -fno-exceptions -fno-unwind-tables \
    -Wl,-z,max-page-size=16384 -Wl,-soname,libcaramelui.so -Wl,--no-undefined \
    -o "$OUT/$abi/libcaramelui.so" "$ROOT/native/caramelui_loader.c" -ldl
  built="$built $abi"
  echo "built $OUT/$abi/libcaramelui.so ($abi, API $API)"
done

echo "abi(s) built:$built"
for abi in $built; do
  if [ ! -s "$OUT/$abi/libcaramelui.so" ]; then
    echo "missing output: $OUT/$abi/libcaramelui.so" >&2
    exit 1
  fi
done
