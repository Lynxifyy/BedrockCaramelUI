#!/bin/sh
# Fetches ShadowHook (bytedance/android-inline-hook) at a pinned commit.
#
#   sh tools/fetch_shadowhook.sh              # into third_party/shadowhook
#   SHADOWHOOK_DIR=/path sh tools/fetch_shadowhook.sh
#
# It is vendored, not downloaded by the build: an inline-hook engine is code that
# patches the prologue of functions in a process, so the exact revision that was
# reviewed is the one that builds. `native/build_mod.sh` compiles its sources into
# this mod's own library, so the package still holds exactly one .so.
set -eu

VERSION=${SHADOWHOOK_VERSION:-6db881581301733d1a305d21f37b6596a3bf5912}
DEST=${SHADOWHOOK_DIR:-$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)/third_party/shadowhook}

if [ -f "$DEST/shadowhook/src/main/cpp/include/shadowhook.h" ]; then
  echo "shadowhook already at $DEST"
  exit 0
fi

mkdir -p "$(dirname -- "$DEST")"
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT

git -C "$TMP" init --quiet repo
git -C "$TMP/repo" remote add origin https://github.com/bytedance/android-inline-hook.git
git -C "$TMP/repo" fetch --quiet --depth 1 origin "$VERSION"
git -C "$TMP/repo" checkout --quiet FETCH_HEAD
# The submodules are the syscall shim (lss) and xdl; both are needed at compile time.
git -C "$TMP/repo" submodule update --quiet --init --recursive --depth 1

rm -rf "$DEST"
mkdir -p "$DEST"
cp -R "$TMP/repo/shadowhook" "$DEST/"
cp "$TMP/repo/LICENSE" "$DEST/LICENSE"
echo "shadowhook $VERSION at $DEST"
