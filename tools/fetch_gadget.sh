#!/bin/sh
# Packages the payload as a drop-in Frida gadget, so no frida-server is needed:
#
#   dist/libgadget.so          the gadget itself (rename of libfrida-gadget.so)
#   dist/libgadget.config.so   JSON config that loads the script below
#   dist/libgadget.script.so   the built payload (JavaScript, .so name so it can
#                              live in lib/arm64-v8a/ next to the gadget)
#
# The three files are what you drop into the APK's lib/arm64-v8a/ when you repack
# it (docs/INSTALL.md, "No root: patched APK"), or push next to the game in a
# rooted setup that loads libraries from a directory.
#
#   tools/fetch_gadget.sh                 # latest known-good version
#   tools/fetch_gadget.sh 16.7.19         # or a specific Frida release
set -eu

VERSION="${1:-16.7.19}"
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
DIST="$ROOT/dist"
ARCHIVE="frida-gadget-$VERSION-android-arm64.so.xz"
URL="https://github.com/frida/frida/releases/download/$VERSION/$ARCHIVE"

mkdir -p "$DIST"

if ! command -v node >/dev/null 2>&1; then
  echo "node is required to build the payload" >&2
  exit 1
fi
node "$ROOT/tools/build.js"

echo "fetching $URL"
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT INT TERM
if command -v curl >/dev/null 2>&1; then
  curl -fsSL "$URL" -o "$TMP/$ARCHIVE"
else
  wget -q "$URL" -O "$TMP/$ARCHIVE"
fi

if command -v xz >/dev/null 2>&1; then
  xz -dc "$TMP/$ARCHIVE" > "$DIST/libgadget.so"
else
  python3 -c 'import lzma,sys; sys.stdout.buffer.write(lzma.open(sys.argv[1]).read())' \
    "$TMP/$ARCHIVE" > "$DIST/libgadget.so"
fi

cat > "$DIST/libgadget.config.so" <<'JSON'
{
  "interaction": {
    "type": "script",
    "path": "libgadget.script.so",
    "on_change": "reload"
  }
}
JSON

cp "$DIST/caramelui.js" "$DIST/libgadget.script.so"

cat <<EOF

wrote:
  $DIST/libgadget.so          ($(wc -c < "$DIST/libgadget.so") bytes, Frida $VERSION)
  $DIST/libgadget.config.so
  $DIST/libgadget.script.so   ($(wc -c < "$DIST/libgadget.script.so") bytes)

next: docs/INSTALL.md — "No root: patched APK" explains where these three files go
and what has to call System.loadLibrary("gadget").
EOF
