#!/bin/sh
# Packages the payload as a Frida gadget, per ABI, ready to drop into an APK:
#
#   <out>/<abi>/libgadget.so          frida-gadget renamed for lib/ loading
#   <out>/<abi>/libgadget.script.so   the built payload (JS, .so name so it can
#                                     live in lib/<abi>/ next to the gadget)
#   <out>/<abi>/caramelui.js          the same payload for `frida -l`
#
# There is no config file: libcaramelui.so writes one when it stages the gadget. Frida
# 17 reads the config from `<gadget path minus extension>.config` beside the gadget and
# ignores `libgadget.config.so`, so a shipped config was a file the gadget never read.
#
# The native loader (native/build.sh -> libcaramelui.so) dlopens the gadget, so a
# patched APK only needs System.loadLibrary("caramelui"). See docs/INSTALL.md.
#
#   tools/fetch_gadget.sh                          # Frida 17.32.3, arm64-v8a
#   tools/fetch_gadget.sh -v latest -a arm64-v8a,armeabi-v7a
#   FRIDA_VERSION=16.7.19 tools/fetch_gadget.sh --abi x86_64 --out /tmp/gadget
set -eu

VERSION=${FRIDA_VERSION:-17.32.3}
ABIS=${FRIDA_ABIS:-arm64-v8a}
OUT=${FRIDA_OUT:-dist}

need_value() {
  if [ $# -lt 2 ]; then
    echo "missing value for $1" >&2
    exit 2
  fi
}

while [ $# -gt 0 ]; do
  case "$1" in
    -v|--version) need_value "$@"; VERSION=$2; shift 2 ;;
    -a|--abi|--abis) need_value "$@"; ABIS=$2; shift 2 ;;
    -o|--out) need_value "$@"; OUT=$2; shift 2 ;;
    -h|--help)
      sed -n '2,20p' "$0" | sed 's/^# \{0,1\}//'
      exit 0
      ;;
    *) echo "unknown argument: $1" >&2; exit 2 ;;
  esac
done

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)

if ! command -v node >/dev/null 2>&1; then
  echo "node is required to build the payload" >&2
  exit 1
fi

if [ "$VERSION" = "latest" ]; then
  VERSION=$(curl -fsSL https://api.github.com/repos/frida/frida/releases/latest |
    sed -n 's/.*"tag_name": *"\([^"]*\)".*/\1/p' | head -n 1)
  if [ -z "$VERSION" ]; then
    echo "could not resolve the latest Frida release" >&2
    exit 1
  fi
fi

abi_to_frida_arch() {
  case "$1" in
    arm64-v8a) echo arm64 ;;
    armeabi-v7a) echo arm ;;
    x86) echo x86 ;;
    x86_64) echo x86_64 ;;
    *) echo "" ;;
  esac
}

node "$ROOT/tools/build.js"
mkdir -p "$OUT"
# `--out dist` is the default, so the payload can already be in place.
if [ ! -f "$OUT/caramelui.js" ] || ! cmp -s "$ROOT/dist/caramelui.js" "$OUT/caramelui.js"; then
  cp "$ROOT/dist/caramelui.js" "$OUT/caramelui.js"
fi

TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT INT TERM

for abi in $(echo "$ABIS" | tr ',' ' '); do
  arch=$(abi_to_frida_arch "$abi")
  if [ -z "$arch" ]; then
    echo "unknown ABI: $abi (want arm64-v8a, armeabi-v7a, x86 or x86_64)" >&2
    exit 2
  fi

  archive="frida-gadget-$VERSION-android-$arch.so.xz"
  url="https://github.com/frida/frida/releases/download/$VERSION/$archive"
  dir="$OUT/$abi"
  mkdir -p "$dir"

  echo "fetching $url"
  if command -v curl >/dev/null 2>&1; then
    curl -fsSL "$url" -o "$TMP/$archive"
  else
    wget -q "$url" -O "$TMP/$archive"
  fi

  if command -v xz >/dev/null 2>&1; then
    xz -dc "$TMP/$archive" > "$dir/libgadget.so"
  else
    python3 -c 'import lzma,sys; sys.stdout.buffer.write(lzma.open(sys.argv[1]).read())' \
      "$TMP/$archive" > "$dir/libgadget.so"
  fi

  cp "$OUT/caramelui.js" "$dir/libgadget.script.so"
  cp "$OUT/caramelui.js" "$dir/caramelui.js"
  cp "$ROOT/docs/GADGET.txt" "$dir/INSTALL.txt"

  echo "wrote $dir/libgadget.so ($(wc -c < "$dir/libgadget.so") bytes, Frida $VERSION, $abi)"
done

echo
echo "next: native/build.sh builds libcaramelui.so into the same $OUT/<abi>/ folders;"
echo "      docs/GADGET.txt explains where the files go in the APK."
