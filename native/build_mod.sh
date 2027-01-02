#!/bin/sh
# Builds the native CaramelUI mod for each ABI with the Android NDK.
#
#   sh native/build_mod.sh /path/to/ndk            # arm64-v8a, armeabi-v7a
#   ABIS=x86_64 sh native/build_mod.sh             # (no ShadowHook support: see below)
#   sh native/build_mod.sh /path/to/ndk out
#
# Output: <out>/<abi>/libcaramelui.so — one self-contained library per ABI. The
# C++ runtime and ShadowHook are linked in; nothing else has to be shipped, which
# matters because a preload-native package may hold exactly one .so.
#
# ShadowHook supports arm64/armv7a only, so those are the default ABIs: an x86_64
# emulator build would need a different hook engine, and a mod that silently
# cannot hook is worse than a mod that is not offered for that ABI.
set -eu

NDK=${ANDROID_NDK_HOME:-${ANDROID_NDK_ROOT:-${1:-}}}
if [ -z "$NDK" ]; then
  echo "usage: sh native/build_mod.sh <ndk-root> [out-dir]" >&2
  echo "   or: ANDROID_NDK_HOME=/path/to/ndk sh native/build_mod.sh" >&2
  exit 2
fi
OUT=${2:-dist/native}
ABIS=${ABIS:-"arm64-v8a armeabi-v7a"}
API=${ANDROID_API:-24}

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
SHADOWHOOK=${SHADOWHOOK_DIR:-$ROOT/third_party/shadowhook}
HOOK_ROOT=$SHADOWHOOK/shadowhook/src/main/cpp

if [ ! -f "$HOOK_ROOT/include/shadowhook.h" ]; then
  echo "shadowhook is not vendored; run sh tools/fetch_shadowhook.sh first" >&2
  exit 1
fi
for generated in "$ROOT/mod/core/glyph_data.h" "$ROOT/mod/core/profile_table.h"; do
  if [ ! -f "$generated" ]; then
    echo "missing generated header $generated; run the tools/make_native_*.py scripts" >&2
    exit 1
  fi
done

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
    *) echo "" ;;
  esac
}

hook_sources() {
  abi=$1
  case "$abi" in
    arm64-v8a) arch=arm64 ;;
    armeabi-v7a) arch=arm ;;
    *) arch="" ;;
  esac
  if [ -z "$arch" ]; then
    return 0
  fi
  # sh_jni.c defines JNI_OnLoad, which this mod defines itself (and with a
  # different job): ShadowHook is initialised through shadowhook_init, not by a
  # Java System.load of its own.
  find "$HOOK_ROOT" -maxdepth 1 -name '*.c' ! -name 'sh_jni.c' -print
  find "$HOOK_ROOT/arch/$arch" -name '*.c' -o -name '*.S' | sort
  find "$HOOK_ROOT/common" -name '*.c' -print
  find "$HOOK_ROOT/third_party" -name '*.c' -print
}

for abi in $ABIS; do
  CLANG=$(clang_for_abi "$abi")
  CXX="$CLANG++"
  if [ -z "$CLANG" ] || [ ! -x "$HOST/$CLANG" ] || [ ! -x "$HOST/$CXX" ]; then
    echo "skipping $abi: no $CLANG/$CXX in $HOST" >&2
    continue
  fi
  mkdir -p "$OUT/$abi"
  echo "building $abi"

  # ShadowHook is C and must be compiled as C: its sources rely on C semantics
  # (implicit void* conversions, goto over declarations) that a C++ front end
  # rejects. Each translation unit is compiled to an object, then linked with
  # this mod's C++ sources into one library.
  ARCH=arm64
  [ "$abi" = "armeabi-v7a" ] && ARCH=arm
  OBJECTS=$(mktemp -d)
  trap 'rm -rf "$OBJECTS"' EXIT
  index=0
  for source in $(hook_sources "$abi"); do
    index=$((index + 1))
    case "$source" in
      *.S) driver="$CLANG" ;;
      *) driver="$CLANG" ;;
    esac
    "$HOST/$driver" -c "$source" \
      -O2 -fPIC -std=c11 -fvisibility=hidden -fno-stack-protector \
      -I "$HOOK_ROOT" -I "$HOOK_ROOT/include" -I "$HOOK_ROOT/arch/$ARCH" \
      -I "$HOOK_ROOT/common" -I "$HOOK_ROOT/third_party/xdl" \
      -I "$HOOK_ROOT/third_party/bsd" -I "$HOOK_ROOT/third_party/lss" \
      -o "$OBJECTS/$(printf '%02d' "$index")-$(basename "$source").o" || {
        echo "shadowhook failed to compile: $source" >&2
        exit 1
      }
  done

  # -fno-exceptions/-fno-rtti and a static libc++ keep the library free of a
  # libc++_shared.so dependency; --exclude-libs hides ShadowHook's symbols so the
  # mod exports its entry points and nothing else. No -llog: logging is resolved
  # with dlsym at run time, so this library has no liblog import to satisfy and
  # loads in a namespace that does not provide one.
  "$HOST/$CXX" \
    -std=c++17 -O2 -fPIC -shared -fno-exceptions -fno-rtti \
    -fvisibility=hidden -fvisibility-inlines-hidden \
    -Wall -Wextra -Wno-unused-parameter \
    -static-libstdc++ \
    -Wl,--exclude-libs,ALL -Wl,--gc-sections -Wl,-z,max-page-size=16384 \
    -Wl,-soname,libcaramelui.so -Wl,--version-script="$ROOT/native/libcaramelui.map" \
    -I "$ROOT/mod/core" -I "$ROOT/mod/android" -I "$HOOK_ROOT/include" \
    "$ROOT"/mod/core/*.cpp "$ROOT"/mod/android/*.cpp "$OBJECTS"/*.o \
    -ldl \
    -o "$OUT/$abi/libcaramelui.so"
  echo "  $OUT/$abi/libcaramelui.so ($(stat -c %s "$OUT/$abi/libcaramelui.so") bytes)"
done
