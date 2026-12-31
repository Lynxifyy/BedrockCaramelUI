#!/usr/bin/env python3
"""Cut a UI offsets pack into the small profile the payload ships.

The pack from `offsetctl ui-pack` describes every class the build exposes
through RTTI (thirteen hundred classes, tens of thousands of slots). The payload
only hooks two of them and reserves the rest for drawing, so this tool keeps the
documented class list and drops everything else, while copying the game identity
from the real library so a profile can only ever be used against its own build.

    python3 tools/make_profile.py \
        --pack caramel/offsets_26.33-ui.json \
        --library lib/arm64-v8a/libminecraftpe.so \
        --version-name 1.26.33.1 --version-label 26.33 \
        --source "Lynxifyy/Bedrock-Offsets caramel/offsets_26.33-ui.json (RTTI + RELA ground truth)" \
        --out offsets/mcpe-26.33.json

A class the pack does not hold is reported and left out: Minecraft drops and
adds UI classes between builds, and inventing a row for one would hook whatever
happens to sit at that address. The profile says so in its `note`, so a reader
of the JSON never has to guess whether a class was skipped or never existed.
"""

import argparse
import hashlib
import json
import pathlib
import sys

# The classes the payload knows about, in the order the profile lists them.
CLASSES = [
    "MinecraftUIRenderContext",
    "DefaultUIRendererCompositorStage",
    "OreUI::View",
    "UIScene",
    "VisualTree",
    "UIComponent",
    "BitmapFont",
    "HudHeartRenderer",
    "ContainerScreenController",
    "ScreenSettings",
]

# Roles the payload needs. A profile without them cannot drive the overlay.
REQUIRED_ROLES = [
    ("DefaultUIRendererCompositorStage", "render"),
    ("OreUI::View", "OnReadyForBindings"),
]


def flatten(pack):
    """Every class row of a pack, keyed by name, across all six groups."""
    rows = {}
    for group, entries in pack["groups"].items():
        for row in entries:
            rows[row["name"]] = (group, row)
    return rows


def slot_row(slot):
    """The fields the payload reads, in a stable order."""
    return {
        "slot": slot["slot"],
        "offset": slot["offset"],
        "address": slot["address"],
        "args": slot.get("args", ""),
        "role": slot.get("role"),
        "signature": slot.get("signature", ""),
    }


def default_note(missing):
    """What a reader of the profile needs to know about the classes left out."""
    if not missing:
        return "every documented class resolves in this build."
    return "%s has no RTTI record in this build; the other %d classes resolve, and both " \
        "hook roles are present." % (", ".join(missing), len(CLASSES) - len(missing))


def build_profile(pack, library_bytes, version_name, version_label, source, note):
    rows = flatten(pack)
    classes = {}
    missing = []
    for name in CLASSES:
        hit = rows.get(name)
        if hit is None:
            missing.append(name)
            continue
        _group, row = hit
        classes[name] = {
            "vtable": row["rva"],
            "typeInfo": row["type_info"],
            "fileOffset": row["file_offset"],
            "bases": row.get("bases", []),
            "slotCount": row["slot_count"],
            "slots": [slot_row(slot) for slot in sorted(row["slots"], key=lambda s: s["slot"])],
        }

    for name, role in REQUIRED_ROLES:
        klass = classes.get(name)
        if klass is None or not any(slot["role"] == role for slot in klass["slots"]):
            raise SystemExit("pack has no %s::%s; it cannot drive the overlay" % (name, role))

    profile = {
        "schemaVersion": 1,
        "game": {
            "package": "com.mojang.minecraftpe",
            "versionName": version_name,
            "versionLabel": version_label,
            "abi": "arm64-v8a",
            "library": "lib/arm64-v8a/libminecraftpe.so",
            "librarySha256": hashlib.sha256(library_bytes).hexdigest(),
            "librarySize": len(library_bytes),
        },
        "source": source,
        "note": note or default_note(missing),
        "classes": classes,
    }
    return profile, missing, pack["summary"]


def main():
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--pack", required=True, help="UI pack from `offsetctl ui-pack`")
    parser.add_argument("--library", required=True, help="the libminecraftpe.so the pack was made from")
    parser.add_argument("--version-name", required=True, help="versionName from the APK, e.g. 1.26.33.1")
    parser.add_argument("--version-label", required=True, help="short label, e.g. 26.33")
    parser.add_argument("--source", required=True, help="provenance line stored in the profile")
    parser.add_argument("--out", required=True, help="profile to write")
    parser.add_argument("--note", default=None,
                        help="override the generated note (which classes are missing, if any)")
    arguments = parser.parse_args()

    pack = json.loads(pathlib.Path(arguments.pack).read_text())
    library_bytes = pathlib.Path(arguments.library).read_bytes()
    profile, missing, summary = build_profile(
        pack, library_bytes, arguments.version_name, arguments.version_label, arguments.source,
        arguments.note)

    out = pathlib.Path(arguments.out)
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text(json.dumps(profile, indent=2) + "\n")

    slots = sum(len(klass["slots"]) for klass in profile["classes"].values())
    roles = sum(1 for klass in profile["classes"].values()
                for slot in klass["slots"] if slot["role"])
    print("wrote %s: %d classes, %d slots (%d with a role)" % (out, len(profile["classes"]), slots, roles))
    print("pack: %d classes, %d slots across %d groups" % (
        summary.get("total", 0), summary.get("slots", 0), len(pack["groups"])))
    if missing:
        print("not in this build: " + ", ".join(missing))
    return 0


if __name__ == "__main__":
    sys.exit(main())
