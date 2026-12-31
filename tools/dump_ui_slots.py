#!/usr/bin/env python3
"""Inventory every UI vtable slot of a real libminecraftpe.so.

The offset pack says where each slot is and what its prologue looks like. This
tool turns that into an inventory a human can work from, and adds two things the
pack does not have:

  * `verified`  — the recorded signature still matches the bytes at that address,
                  checked exactly the way the mod checks it at run time;
  * `materials` — which `ui_*` rendering materials the function mentions. A slot
                  that names `ui_fill_color` is drawing a solid rectangle; one
                  that names `ui_text_smooth` is drawing glyphs. That is evidence
                  for naming a slot, not a name: it says what the code touches.

    python3 tools/dump_ui_slots.py --library lib/arm64-v8a/libminecraftpe.so
    python3 tools/dump_ui_slots.py --library libminecraftpe.so --markdown docs/UI_OFFSETS.md

Writes `offsets/ui-slots-<profile>.json` and, with --markdown, a table.
"""

from __future__ import annotations

import argparse
import json
import pathlib
import re
import struct
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))

from verify_offsets import Elf, check_signature, load_profile, parse_signature  # noqa: E402

ROOT = pathlib.Path(__file__).resolve().parent.parent
MATERIAL_PREFIX = b"ui_"
MATERIAL_RE = re.compile(rb"ui_[a-z0-9_]{3,40}")


def material_addresses(data: bytes, elf: Elf) -> dict[int, str]:
    """Every `ui_*` string in the file, by virtual address."""
    found: dict[int, str] = {}
    for match in MATERIAL_RE.finditer(data):
        start = match.start()
        if start > 0 and data[start - 1] not in (0, ord('"'), ord("'"), ord('/')):
            continue  # inside another string, e.g. "sui_thing"
        if data[match.end():match.end() + 1] != b"\0":
            continue
        for segment in elf.segments:
            if segment["offset"] <= start < segment["offset"] + segment["filesz"]:
                if not segment["flags"] & 2:  # r-- or r-x: string tables, not code
                    found[segment["vaddr"] + (start - segment["offset"])] = match.group().decode()
                break
    return found


def string_refs(data: bytes, elf: Elf, address: int, materials: dict[int, str],
                length: int = 0x600) -> list[str]:
    """Materials a function mentions, from ADRP+ADD pairs inside its first bytes."""
    offset = elf.file_offset(address)
    if offset is None:
        return []
    code = data[offset:offset + length]
    seen: list[str] = []
    for index in range(0, max(0, len(code) - 8), 4):
        word = struct.unpack_from("<I", code, index)[0]
        if (word & 0x9F000000) != 0x90000000:  # ADRP
            continue
        immlo = (word >> 29) & 0x3
        immhi = (word >> 5) & 0x7FFFF
        immediate = (immhi << 2) | immlo
        if immediate & (1 << 20):
            immediate -= 1 << 21
        page = ((address + index) & ~0xFFF) + (immediate << 12)
        register = word & 0x1F
        for cursor in range(index + 4, min(index + 36, len(code) - 4), 4):
            following = struct.unpack_from("<I", code, cursor)[0]
            if (following & 0x7F800000) != 0x11000000:  # ADD (immediate)
                continue
            if ((following >> 5) & 0x1F) != register or (following & 0x1F) != register:
                continue
            low = (following >> 10) & 0xFFF
            if (following >> 22) & 1:
                low <<= 12
            target = page + low
            if target in materials and materials[target] not in seen:
                seen.append(materials[target])
    return seen


def call_targets(data: bytes, elf: Elf, address: int, length: int = 0x600) -> list[int]:
    """Direct `bl` targets in a function's first bytes."""
    offset = elf.file_offset(address)
    if offset is None:
        return []
    code = data[offset:offset + length]
    targets: list[int] = []
    for index in range(0, max(0, len(code) - 4), 4):
        word = struct.unpack_from("<I", code, index)[0]
        if (word & 0xFC000000) != 0x94000000:  # BL
            continue
        immediate = word & 0x3FFFFFF
        if immediate & (1 << 25):
            immediate -= 1 << 26
        target = address + index + immediate * 4
        if target not in targets:
            targets.append(target)
    return targets


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--library", required=True)
    parser.add_argument("--pack", default="")
    parser.add_argument("--markdown", default="")
    parser.add_argument("--json", dest="json_path", default="")
    args = parser.parse_args()

    data = pathlib.Path(args.library).read_bytes()
    elf = Elf(data)
    pack_path = load_profile(args.library, data, args.pack)
    pack = json.loads(pack_path.read_text())
    materials = material_addresses(data, elf)
    print(f"{pack_path.name}: {len(materials)} ui_* materials, "
          f"{len(pack['classes'])} classes")

    report = {
        "profile": pack_path.name,
        "game": pack.get("game", {}),
        "library": {"size": len(data), "materials": sorted(materials.values())},
        "classes": {},
    }
    verified_total = 0
    slot_total = 0
    for name, body in pack["classes"].items():
        entry = {"vtable": body["vtable"], "slotCount": body["slotCount"], "slots": []}
        for slot in body["slots"]:
            address = int(slot["address"], 16)
            pattern = parse_signature(slot.get("signature"))
            offset = elf.file_offset(address)
            verified = bool(pattern and offset is not None and
                            check_signature(data, offset, pattern))
            slot_total += 1
            verified_total += 1 if verified else 0
            direct = string_refs(data, elf, address, materials)
            # One level of call: the UI draw path goes through a shared mesh
            # helper that is the only place the material names appear, so a slot
            # that draws a rectangle shows nothing until its callee is checked.
            indirect: list[str] = []
            for callee in call_targets(data, elf, address):
                for name_seen in string_refs(data, elf, callee, materials):
                    if name_seen not in direct and name_seen not in indirect:
                        indirect.append(name_seen)
            entry["slots"].append({
                "slot": slot["slot"],
                "rva": slot["address"],
                "args": slot["args"],
                "role": slot.get("role"),
                "verified": verified,
                "materials": direct,
                "materials_via_call": indirect,
                "signature": slot.get("signature"),
            })
        report["classes"][name] = entry

    report["summary"] = {"slots": slot_total, "verified": verified_total}
    print(f"{verified_total}/{slot_total} slot signatures verified")

    json_path = args.json_path or str(ROOT / "offsets" / f"ui-slots-{pack_path.stem}.json")
    pathlib.Path(json_path).write_text(json.dumps(report, indent=1) + "\n")
    print(f"wrote {json_path}")

    if args.markdown:
        game = pack.get("game", {})
        lines = [
            f"# UI vtable inventory — {game.get('versionName', pack_path.stem)}",
            "",
            f"Generated by `tools/dump_ui_slots.py --library libminecraftpe.so`. "
            f"{verified_total}/{slot_total} slot signatures verified against the library "
            f"this file was made from; `materials` lists the `ui_*` rendering materials a "
            f"function mentions, which is evidence for what a slot draws, not a name.",
            "",
        ]
        for name, entry in report["classes"].items():
            lines += [
                f"## {name} — {entry['slotCount']} slots, vtable `{entry['vtable']}`",
                "",
                "| slot | rva | args | verified | materials (direct) | materials (one call down) |",
                "| ---: | --- | --- | :---: | --- | --- |",
            ]
            for slot in entry["slots"]:
                materials_text = ", ".join(f"`{m}`" for m in slot["materials"]) or ""
                indirect_text = ", ".join(f"`{m}`" for m in slot["materials_via_call"]) or ""
                lines.append(
                    f"| {slot['slot']} | `{slot['rva']}` | `{slot['args']}` | "
                    f"{'yes' if slot['verified'] else 'no'} | {materials_text} | {indirect_text} |")
            lines.append("")
        pathlib.Path(args.markdown).write_text("\n".join(lines) + "\n")
        print(f"wrote {args.markdown}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
