#!/usr/bin/env python3
"""Package the native mod for the launchers that read `preload-native` packages.

Reads `mod/manifest.json`, validates it with the same rules the loader enforces
(reused from `package_mods.py`), and writes one archive per built ABI:

    dist/packaged-native/CaramelUI-native-<version>-<abi>.zip
    dist/packaged-native/CaramelUI-native-<version>-<abi>.levipack

Layout inside: manifest.json + libcaramelui.so + caramel.ini.example +
INSTRUCTIONS.md. No `caramel.ini`: a shipped config would be overwritten by the
next update, and the defaults are already the skin.

    python3 tools/package_native.py                 # every ABI built in dist/native
    python3 tools/package_native.py --abi arm64-v8a
"""

from __future__ import annotations

import argparse
import json
import os
import sys
import zipfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from package_mods import PackageError, validate_preload_native  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
MOD = os.path.join(ROOT, "mod")
LIBS = os.path.join(ROOT, "dist", "native")
OUT = os.path.join(ROOT, "dist", "packaged-native")

# The extra files a package carries. The library and the manifest are added per
# ABI; everything else is the same bytes in every archive.
EXTRAS = ["caramel.ini.example", "INSTRUCTIONS.md"]


def build(abi: str, manifest: dict) -> list[str]:
    library = os.path.join(LIBS, abi, "libcaramelui.so")
    if not os.path.isfile(library):
        raise PackageError(f"dist/native/{abi}/libcaramelui.so is missing; build it first")
    name = f"CaramelUI-native-{manifest['version']}-{abi}"
    os.makedirs(OUT, exist_ok=True)
    archive = os.path.join(OUT, f"{name}.zip")
    for path in (archive, archive + ".levipack", os.path.join(OUT, f"{name}.levipack")):
        if os.path.exists(path):
            os.remove(path)
    with zipfile.ZipFile(archive, "w", zipfile.ZIP_DEFLATED) as bundle:
        bundle.write(os.path.join(MOD, "manifest.json"), "manifest.json")
        bundle.write(library, "libcaramelui.so")
        for extra in EXTRAS:
            bundle.write(os.path.join(MOD, extra), extra)
    # LeviLauncher accepts `.levipack` as the same zip with another name.
    os.replace(archive, os.path.join(OUT, f"{name}.levipack"))
    return [os.path.join(OUT, f"{name}.levipack")]


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--abi", default="")
    args = parser.parse_args()

    with open(os.path.join(MOD, "manifest.json"), encoding="utf-8") as handle:
        manifest = json.load(handle)
    try:
        validate_preload_native(manifest)
    except PackageError as error:
        print(f"mod/manifest.json: {error}", file=sys.stderr)
        return 1

    abis = [args.abi] if args.abi else [n for n in os.listdir(LIBS)
                                       if os.path.isdir(os.path.join(LIBS, n))]
    if not abis:
        print("nothing to package: run sh native/build_mod.sh first", file=sys.stderr)
        return 1
    for abi in sorted(abis):
        for path in build(abi, manifest):
            print(f"{path} ({os.path.getsize(path)} bytes)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
