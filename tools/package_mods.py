#!/usr/bin/env python3
"""Package the built loader for the three launchers that can run it.

The same libcaramelui.so is a mod for three hosts, and each host reads a different
package format. This script builds every one of them from dist/<abi>/, checks each
manifest against the rules its loader actually enforces, and writes the release
archives:

  dist/packaged/<abi>/CaramelUI-<version>-<abi>.zip
        Unpacked layout: manifest.json + libcaramelui.so + gadget.bin + payload.js.
        This is the bare `.zip` CaramelClient imports (ModPackageFormat.LEGACY_ZIP).

  dist/packaged/<abi>/CaramelUI.levipack
        The same layout in one archive for LeviLauncher, which accepts `.levipack`
        and `.zip` (FileHandler.isZipModPackageFile).

  dist/packaged/<abi>/CaramelUI-<version>-LeviLauncher-<abi>.zip
        The `.levipack` beside the loose `libcaramelui.so` and `manifest.json`, for
        someone who wants the single-file pack and the plain mod in one download.
        Nothing else goes in: the archive is a carrier for the two routes, not a
        third layout.

  dist/packaged/<abi>/CaramelUI-<version>-<abi>.universe
        The `.universe` package for CaramelClient's engine mods — the format
        SweetLoader and RustyLoader both implement (universe-core).

The APK route is served by dist/<abi>/ itself: libcaramelui.so, libgadget.so and
libgadget.script.so, the names a patched APK needs because only `lib*.so` entries in
lib/<abi>/ survive packaging.

CaramelClient deliberately does NOT accept `.levipack` (FileHandler says so in a
comment: the name is gone and now reports as unsupported), which is why the
`.universe` and the `.zip` exist next to it rather than instead of it.

    python3 tools/package_mods.py                  # build every package for arm64-v8a
    python3 tools/package_mods.py --abi armeabi-v7a
    python3 tools/package_mods.py --check          # validate only, write nothing
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import sys
import zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

LOADER = "libcaramelui.so"

# The loader stages the gadget and the script and writes the gadget's config itself, so
# a package needs only those two files. They are named so that the entry stays the only
# .so in it: a preload-native package with a second .so is refused by LeviLauncher, and
# CaramelClient's zip importer counts them the same way.
GADGET = "gadget.bin"
SCRIPT = "payload.js"
# Where they come from in dist/<abi>/, under the names the APK route needs.
DIST_GADGET = "libgadget.so"
DIST_SCRIPT = "libgadget.script.so"

# Both preloaders are arm64-v8a only: LeviLauncher ships one preloader .so per ABI
# and CaramelClient's `.universe` engines are cross-compiled for arm64-v8a alone
# (rust/ in SweetLoader and RustyLoader). The plain zip is still built per ABI.
UNIVERSE_ABI = "arm64-v8a"

# A mod id / folder name: LeviLauncher's MOD_NAME for .mcmod packages, and the same
# rule universe-core::manifest::validate_id applies to a `.universe` id (a single
# path segment, no leading dot, no spaces).
SAFE_SEGMENT = re.compile(r"^[A-Za-z0-9][A-Za-z0-9._-]*$")

# universe-core::permission::Permission::parse — an unknown name is a manifest error.
KNOWN_PERMISSIONS = {
    "read_memory",
    "write_memory",
    "render_hook",
    "network",
    "file_system",
    "ui",
    "entities",
    "world",
    "audio",
}

# universe-core::version::Version::parse — dotted numeric, optional leading v/V.
DOTTED_VERSION = re.compile(r"^[vV]?[0-9]+(\.[0-9]+)*$")

# A ZIP timestamp fixed at 1980-01-01 so rebuilding the same inputs gives the same
# bytes: a release archive that changes only because it was built on another day is
# a release archive nobody can verify.
FIXED_TIMESTAMP = (1980, 1, 1, 0, 0, 0)


class PackageError(Exception):
    """A manifest or an input file would be refused by the loader it targets."""


def read_json(path: str) -> dict:
    with open(path, "r", encoding="utf-8") as handle:
        return json.load(handle)


def sha256_file(path: str) -> str:
    digest = hashlib.sha256()
    with open(path, "rb") as handle:
        for block in iter(lambda: handle.read(1 << 20), b""):
            digest.update(block)
    return digest.hexdigest()


def write_sidecar(path: str) -> str:
    """Writes `<path>.sha256` in the format `sha256sum -c` reads, and returns it.

    One sidecar per archive rather than a SHA256SUMS per directory: the release job
    merges every ABI's artifacts into one folder, and the ABIs would overwrite each
    other's file.
    """
    sidecar = path + ".sha256"
    with open(sidecar, "w", encoding="utf-8") as handle:
        handle.write(f"{sha256_file(path)}  {os.path.basename(path)}\n")
    return sidecar


def validate_preload_native(manifest: dict) -> None:
    """The `preload-native` rules, from LeviLauncher's ModManifest + FileHandler.

    The loader checks the type, resolves `entry` inside the mod directory, and takes
    `name` as the folder name, so all three are checked here before an archive is
    written rather than after a user reports "this mod will not import".
    """
    if manifest.get("type") != "preload-native":
        raise PackageError('manifest.json: "type" must be "preload-native"')
    name = manifest.get("name", "")
    if not isinstance(name, str) or not SAFE_SEGMENT.match(name):
        raise PackageError(
            'manifest.json: "name" must be a folder name (letters, digits, ".", "_" '
            f'or "-", starting with a letter or digit), got {name!r}'
        )
    version = manifest.get("version", "")
    if not isinstance(version, str) or not version.strip():
        raise PackageError('manifest.json: "version" is empty')
    entry = manifest.get("entry", "")
    if not entry.endswith(".so") or entry.startswith("/") or ".." in entry.split("/"):
        raise PackageError(f'manifest.json: "entry" must be a relative .so, got {entry!r}')
    versions = manifest.get("minecraft_versions", [])
    if not isinstance(versions, list):
        raise PackageError('manifest.json: "minecraft_versions" must be a list')
    for pattern in versions:
        if not isinstance(pattern, str) or not re.match(r"^[0-9*][0-9.*]*$", pattern):
            raise PackageError(
                f'manifest.json: "minecraft_versions" entry {pattern!r} is not a '
                "version or a * wildcard"
            )
    for field in ("overwrite_files", "overwrite_folders"):
        value = manifest.get(field, [])
        if not isinstance(value, list) or not all(isinstance(v, str) for v in value):
            raise PackageError(f'manifest.json: "{field}" must be a list of paths')
    icon = manifest.get("icon")
    if icon is not None:
        if not isinstance(icon, str) or icon.startswith("/") or ".." in icon.split("/"):
            raise PackageError('manifest.json: "icon" must be a relative path')
        if not icon.lower().endswith((".png", ".jpg", ".jpeg", ".webp")):
            raise PackageError('manifest.json: "icon" must be a png, jpg or webp')


def validate_universe(manifest: dict) -> None:
    """The `.universe` rules, from universe-core::{manifest,permission,version}.

    Every check here mirrors one the Rust loader performs, so a package that passes
    is one the engine will accept: the id is a safe path segment, both versions are
    dotted numeric, the ABI is the one the engine loads, and each native_libs entry
    is a relative `.so` that stays inside the package.
    """
    mod_id = manifest.get("id", "")
    if not isinstance(mod_id, str) or not SAFE_SEGMENT.match(mod_id) or mod_id.startswith("."):
        raise PackageError(f'manifest.json: "id" must be a safe path segment, got {mod_id!r}')
    for field in ("version", "min_client_version"):
        value = manifest.get(field, "")
        if not isinstance(value, str) or not DOTTED_VERSION.match(value.strip()):
            raise PackageError(f'manifest.json: "{field}" must be dotted numeric, got {value!r}')
    abi = manifest.get("abi", "")
    if abi != UNIVERSE_ABI:
        raise PackageError(f'manifest.json: "abi" must be {UNIVERSE_ABI}, got {abi!r}')
    libs = manifest.get("native_libs")
    if not isinstance(libs, list) or not libs:
        raise PackageError('manifest.json: "native_libs" must list at least one .so')
    for path in libs:
        if not isinstance(path, str) or not path.lower().endswith(".so"):
            raise PackageError(f'manifest.json: native lib {path!r} is not a .so')
        if path.startswith("/") or "\\" in path or ".." in path.split("/"):
            raise PackageError(f'manifest.json: native lib {path!r} must stay inside the package')
    permissions = manifest.get("permissions", [])
    if not isinstance(permissions, list):
        raise PackageError('manifest.json: "permissions" must be a list')
    for permission in permissions:
        if permission not in KNOWN_PERMISSIONS:
            raise PackageError(f'manifest.json: unknown permission {permission!r}')
    for hook in manifest.get("hooks", []):
        if not isinstance(hook, dict) or not str(hook.get("signature", "")).strip():
            raise PackageError('manifest.json: every hook needs a "signature"')


# A packaged library is opened with dlopen, so the entry has to be executable:
# an archive entry with 0600 or 0644 extracts to a file the loader will not map
# as code ("is not accessible for read/exec"). Python's ZipInfo defaults to 0600.
LIBRARY_MODE = 0o755
FILE_MODE = 0o644


def entry_mode(name: str) -> int:
    return LIBRARY_MODE if name.endswith(".so") else FILE_MODE


def check_modes(path: str) -> list[str]:
    """Every `.so` in the archive must carry the executable bit; others must not."""
    problems = []
    with zipfile.ZipFile(path) as archive:
        for info in archive.infolist():
            mode = (info.external_attr >> 16) & 0o777
            if info.filename.endswith(".so"):
                if mode & 0o111 != 0o111:
                    problems.append(f"{info.filename} is {mode:04o}, needs 0755")
            elif mode not in (0, FILE_MODE):
                problems.append(f"{info.filename} is {mode:04o}, expected 0644")
    return problems


def write_zip(path: str, entries: list[tuple[str, str | bytes]]) -> None:
    """Write a deterministic zip: fixed timestamps, deflate, sorted entry order."""
    os.makedirs(os.path.dirname(path) or ".", exist_ok=True)
    with zipfile.ZipFile(path, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=9) as archive:
        for name, source in sorted(entries, key=lambda item: item[0]):
            info = zipfile.ZipInfo(name, date_time=FIXED_TIMESTAMP)
            info.compress_type = zipfile.ZIP_DEFLATED
            info.external_attr = entry_mode(name) << 16
            if isinstance(source, bytes):
                archive.writestr(info, source)
            else:
                with open(source, "rb") as handle:
                    archive.writestr(info, handle.read())


def zip_names(path: str) -> set[str]:
    with zipfile.ZipFile(path) as archive:
        return set(archive.namelist())


def check_archive(path: str, required: list[str]) -> None:
    """Every file a manifest names must be in the archive it was written into, and the
    entry must be the only .so — LeviLauncher refuses a package that carries a second
    one, which is why the gadget and the script travel under names that are not .so."""
    present = zip_names(path)
    missing = [name for name in required if name not in present]
    if missing:
        raise PackageError(f"{os.path.basename(path)} is missing {', '.join(missing)}")
    shared_objects = sorted(name for name in present if name.lower().endswith(".so"))
    for problem in check_modes(path):
        raise PackageError(f"{os.path.basename(path)}: {problem}")
    if len(shared_objects) != 1:
        raise PackageError(
            f"{os.path.basename(path)} carries {len(shared_objects)} .so files "
            f"({', '.join(shared_objects)}); a preload-native package must carry one"
        )


def build(abi: str, check_only: bool) -> list[str]:
    source = os.path.join(ROOT, "dist", abi)
    required = [LOADER, DIST_GADGET, DIST_SCRIPT]
    missing = [name for name in required if not os.path.isfile(os.path.join(source, name))]
    if missing:
        raise PackageError(
            f"dist/{abi} is missing {', '.join(missing)}; run native/build.sh and "
            "tools/fetch_gadget.sh first"
        )

    preload = read_json(os.path.join(ROOT, "manifest.json"))
    validate_preload_native(preload)
    version = preload["version"]
    icon = os.path.join(ROOT, preload["icon"]) if preload.get("icon") else None
    if icon is not None and not os.path.isfile(icon):
        raise PackageError(f"manifest.json names icon {preload['icon']!r}, which does not exist")

    universe_manifest = read_json(os.path.join(ROOT, "packaging", "universe.manifest.json"))
    validate_universe(universe_manifest)
    if universe_manifest["version"] != version:
        raise PackageError(
            "packaging/universe.manifest.json and manifest.json disagree on the version: "
            f"{universe_manifest['version']} != {version}"
        )
    if preload["name"].lower() != universe_manifest["id"]:
        # Not a loader rule — the two ids are free to differ — but a release where they
        # do is a release where two launchers show two different names for one mod.
        raise PackageError(
            f"manifest.json name {preload['name']!r} and .universe id "
            f"{universe_manifest['id']!r} should name the same mod"
        )

    common = [
        (LOADER, os.path.join(source, LOADER)),
        (GADGET, os.path.join(source, DIST_GADGET)),
        (SCRIPT, os.path.join(source, DIST_SCRIPT)),
    ]
    if icon is not None:
        common.append((preload["icon"], icon))

    engines = abi == UNIVERSE_ABI
    out_dir = os.path.join(ROOT, "dist", "packaged", abi)
    plain_zip = os.path.join(out_dir, f"CaramelUI-{version}-{abi}.zip")
    levipack = os.path.join(out_dir, "CaramelUI.levipack")
    launcher_zip = os.path.join(out_dir, f"CaramelUI-{version}-LeviLauncher-{abi}.zip")
    universe = os.path.join(out_dir, f"CaramelUI-{version}-{abi}.universe")

    install = install_text(abi, version).encode()

    if check_only:
        payload = [preload["entry"], GADGET, SCRIPT]
        expected = [(plain_zip, payload)]
        if engines:
            expected += [
                (levipack, payload),
                (launcher_zip, [LOADER, "manifest.json", "CaramelUI.levipack"]),
                (universe, universe_manifest["native_libs"]),
            ]
        for path, names in expected:
            if not os.path.isfile(path):
                raise PackageError(f"{os.path.relpath(path, ROOT)} has not been built yet")
            check_archive(path, names)
        return [path for path, _ in expected]

    # 1. The unpacked layout CaramelClient imports as a bare .zip: the manifest at the
    #    root, beside the entry, with the gadget and the script under names that are
    #    not .so so the entry stays the only one.
    write_zip(
        plain_zip,
        [("manifest.json", os.path.join(ROOT, "manifest.json")), *common,
         ("INSTALL.txt", install)],
    )
    check_archive(plain_zip, [preload["entry"], GADGET, SCRIPT])
    if not engines:
        return [plain_zip]

    # 2. LeviLauncher's single-file form: same layout, .levipack extension.
    write_zip(
        levipack,
        [("manifest.json", os.path.join(ROOT, "manifest.json")), *common],
    )
    check_archive(levipack, [preload["entry"], GADGET, SCRIPT])

    # 3. One download with both routes in it: the pack to import, and the entry with
    #    its manifest to copy into a mod folder by hand. The gadget and the script
    #    stay inside the .levipack — unpacked beside a loader that never reads them
    #    they would only be two files the user is told to look after.
    write_zip(
        launcher_zip,
        [("manifest.json", os.path.join(ROOT, "manifest.json")),
         (LOADER, os.path.join(source, LOADER)),
         ("CaramelUI.levipack", levipack)],
    )
    check_archive(launcher_zip, [LOADER, "manifest.json", "CaramelUI.levipack"])

    # 4. The `.universe` package: manifest at the root, native libraries under lib/.
    #    The gadget is not in native_libs — the loader dlopens only what is listed,
    #    and this mod loads its own gadget from beside itself.
    universe_entries: list[tuple[str, str | bytes]] = [
        ("manifest.json", os.path.join(ROOT, "packaging", "universe.manifest.json")),
        ("INSTALL.txt", install),
    ]
    universe_entries += [
        (f"lib/{LOADER}", os.path.join(source, LOADER)),
        (f"lib/{GADGET}", os.path.join(source, DIST_GADGET)),
        (f"lib/{SCRIPT}", os.path.join(source, DIST_SCRIPT)),
    ]
    write_zip(universe, universe_entries)
    check_archive(universe, [*universe_manifest["native_libs"], f"lib/{GADGET}", f"lib/{SCRIPT}"])

    return [plain_zip, levipack, launcher_zip, universe]


def install_text(abi: str, version: str) -> str:
    return f"""CaramelUI {version} ({abi})

WHAT IT IS
  Replaces the Minecraft Bedrock main-menu UI with a colourful RGB skin, drawn
  from the game's own UI offsets. It runs through a Frida gadget, so the game's
  files are never edited.

WHAT IS IN HERE
  libcaramelui.so   the loader: finds the gadget (beside itself, or in the package
                    the launcher names), stages it with a config of its own making,
                    and loads it
  gadget.bin        the Frida gadget (frida-gadget, renamed so this is the only .so)
  payload.js        the payload
  manifest.json     what the launchers read
  icon.png          the icon the launchers show

ROUTE 1 - LEVILAUNCHER
  Import CaramelUI.levipack (or this .zip) in the launcher's mod screen, then
  launch the game. The launcher loads libcaramelui.so, which starts the gadget.

ROUTE 2 - CARAMELCLIENT
  Use the .universe file from the release page: CaramelClient's mod screen imports
  it as an engine mod (SweetLoader / RustyLoader). A bare .zip of this folder also
  imports as a preload-native mod.

ROUTE 3 - REPACKED APK
  The APK layout is dist/{abi}/ in the build, not this zip: aapt keeps only files
  named lib*.so under lib/, so copy libcaramelui.so, libgadget.so and
  libgadget.script.so into lib/{abi}/ — or rename gadget.bin to libgadget.so and
  payload.js to libgadget.script.so — then add one smali line to the game's main
  activity:

      System.loadLibrary("caramelui");

  Sign, install, launch. The loader writes the gadget's config into the app's
  cache directory, so no config file goes in the APK.

WHICH GAME BUILDS
  1.26.60.04 and 1.26.33.1, arm64-v8a. The offsets are baked per build; another
  version will not find the UI classes and the skin will not draw.

IF SOMETHING FAILS
  The loader writes a log first and reports second: look for loader.log in this
  folder, and in data/caramelui/ where the gadget is staged. It also goes to
  logcat (adb logcat -s CaramelUI:* frida:*).
  A line saying the gadget loaded means the loader worked; a line saying the UI
  signature was not found means the game build is not one of the two above; a
  failed dlopen carries the linker's own reason for it.
"""


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--abi", default="arm64-v8a,armeabi-v7a,x86_64",
                        help="comma-separated ABIs to package from dist/<abi>; the "
                             ".levipack and .universe are built for arm64-v8a only")
    parser.add_argument("--check", action="store_true",
                        help="validate the manifests and the built archives, write nothing")
    args = parser.parse_args()

    written: list[str] = []
    try:
        for abi in [item.strip() for item in args.abi.split(",") if item.strip()]:
            if not os.path.isdir(os.path.join(ROOT, "dist", abi)):
                print(f"package_mods: dist/{abi} does not exist, skipping", file=sys.stderr)
                continue
            written += build(abi, args.check)
    except PackageError as error:
        print(f"package_mods: {error}", file=sys.stderr)
        return 1
    if not written:
        print("package_mods: nothing to package", file=sys.stderr)
        return 1

    if not args.check:
        for path in list(written):
            written.append(write_sidecar(path))

    for path in written:
        size = os.path.getsize(path)
        print(f"{os.path.relpath(path, ROOT)}  {size:,} bytes")
    return 0


if __name__ == "__main__":
    sys.exit(main())
