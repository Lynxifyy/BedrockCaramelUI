#!/usr/bin/env python3
"""Name MinecraftUIRenderContext's drawing slots from the code itself.

Two independent kinds of evidence, combined:

  * shape — what a function's prologue *does* with its argument registers. A
    `fillRectangle(Vec3 const&, float, float, Color const&, float)` reads two
    integer registers (this, the Vec3, the Color) and three float registers. A
    `drawText(...)` reads four pointers and two floats. A getter reads one.
    This is measured here, from the bytes, by tracking which registers are read
    before they are written.
  * order — the declaration order of the virtuals, which the vtable preserves.
    The order below is the one the community headers (MinecraftUIRenderContext)
    declare and is used as a prior only: a shape that contradicts it wins a
    lower score, never a free pass.

The result is a *candidate* map with a confidence per slot:

    exact    shape matches the declaration exactly and the order is consistent
    partial  shape is compatible but under-determined (two slots could be it)
    none     nothing matches; the slot is left unnamed

Nothing here confirms a name. Only a probe run (see `mod/android/probe.cpp`)
turns a candidate into `confirmed`, and the mod refuses to call a slot that is
not confirmed.

    python3 tools/identify_ui_slots.py --library libminecraftpe.so
    python3 tools/identify_ui_slots.py --library lib.so --header mod/core/ui_slot_map.h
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
CLASS = "MinecraftUIRenderContext"

# The virtuals a render context declares, in declaration order, with the shape
# the declaration implies: 'i' for an integer or pointer argument, 'f' for a
# float, 'o' for an optional trailing argument that a build may drop.
#
# `None` marks a slot whose declaration this tool does not know; the alignment
# still has to pass over it, and a slot that lands on one is left unnamed.
VIRTUALS: list[tuple[str, str | None]] = [
    ("~MinecraftUIRenderContext", "i"),                 # deleting destructor, 1 int
    ("drawText", "iiiiffi"),                            # Font&, string&, Vec3&, Color&, float, float, bool
    ("flushText", "if"),                                # float timeSinceLastFrame
    ("drawImage", "iiiiiiii"),                          # TexturePtr&, ImageInfo, ... pointers
    ("drawImageQuad", "iiiiiiii"),
    ("drawNineslice", "iiiiiii"),
    ("flushImages", "iiif"),                            # Color&, float, HashedString&, ImageMode
    ("fillRectangle", "iiffif"),                        # Vec3&, float, float, Color&, float
    ("fillRectangle", "iiif"),                          # IntRectangle, Color, float
    ("fillRectangleTextured", "iiffifii"),              # + texture, uv
    ("drawRectangle", "iiif"),
    ("drawRectShadow", "iiif"),
    ("drawMesh", "iiii"),
    ("drawMeshImmediate", "iiii"),
    ("drawMeshInstanced", "iiiii"),
    ("drawDebug", "iiiii"),
    ("drawVignette", "ii"),
    ("setScreenSize", "iff"),
    ("getScreenSize", "i"),
    ("setCursorPosition", "iff"),
    ("getCursorPosition", "i"),
    ("getFont", "i"),
    ("setFont", "ii"),
    ("getTextureAtlas", "i"),
    ("getMeshHelper", "i"),
    ("getImmediateBuffer", "i"),
    ("getScreenContext", "i"),
    ("setScreenContext", "ii"),
    ("getCamera", "i"),
    ("getShaderColor", "i"),
    ("setShaderColor", "ii"),
    ("getBatchDefaults", "i"),
    ("getTextAlignment", "i"),
    ("setTextAlignment", "ii"),
    ("renderEnterpriseOverlay", "ii"),
    ("renderUiVignette", "ii"),
    ("flushMesh", "i"),
    ("getClientInstance", "i"),
    ("getUIShader", "i"),
    ("setUIShader", "ii"),
    ("captureScreen", "ii"),
    ("getScissor", "i"),
]

FLOAT_REGS = 8
INT_REGS = 8


def read_u32(data: bytes, elf: Elf, address: int) -> int | None:
    offset = elf.file_offset(address)
    if offset is None or offset + 4 > len(data):
        return None
    return struct.unpack_from("<I", data, offset)[0]


def is_write_to(word: int, register: int) -> bool:
    """Does this instruction define Wn/Xn (or Dn/Sn) without reading it first?"""
    rd = word & 0x1F
    if rd != register:
        return False
    # LDR / LDRB / LDRH / LDP (loads define), MOV/MOVZ/MOVK/MOVN, ADD/SUB immediate
    # with the same source, ADR/ADRP, MRS, and vector loads all qualify.
    top = word >> 24
    if top in (0xB9, 0xB8, 0x79, 0x39, 0xF9):  # LDR family, 32/64-bit
        return True
    if (word & 0x7F800000) == 0x11000000 and ((word >> 5) & 0x1F) == register:  # ADD xN,xN,#imm
        return True
    if (word & 0x7F800000) == 0x51000000 and ((word >> 5) & 0x1F) == register:  # SUB xN,xN,#imm
        return True
    if (word & 0x7FE00000) == 0x2A000000:  # ORR/MOV with same source
        return True
    if (word & 0x9F000000) == 0x90000000:  # ADRP
        return True
    if (word & 0xFFE00000) == 0xD2800000:  # MOVZ
        return True
    if (word & 0xFC000000) == 0x94000000:  # BL: writes x30 only
        return False
    return False


def is_read_of(word: int, register: int, is_fp: bool) -> bool:
    """Does this instruction read the register as a source operand?"""
    rn = (word >> 5) & 0x1F
    rm = (word >> 16) & 0x1F
    rt = word & 0x1F
    if is_fp:
        # Vector: FMOV/FADD/FMUL/... use n and m; STR Dn uses t.
        top = word >> 24
        if top in (0xFD, 0xBD, 0x6D, 0xAD):  # STR/STP of d registers
            return rt == register or (top in (0x6D, 0xAD) and (word >> 10) & 0x1F == register)
        if (word & 0x1F000000) in (0x1E000000, 0x1F000000) or (word >> 24) in (0x1E, 0x1F):
            return rn == register or rm == register
        return False
    return rn == register or rm == register


def shape_of(data: bytes, elf: Elf, address: int, limit: int = 160) -> dict:
    """Which argument registers a function reads, and whether it does float work."""
    ints = {0}  # x0 is `this`, always read
    floats: set[int] = set()
    tail_calls = False
    saved_fp = False
    instructions = 0
    for index in range(limit):
        word = read_u32(data, elf, address + index * 4)
        if word is None:
            break
        instructions += 1
        if word == 0xD65F03C0:  # ret
            break
        if (word & 0xFC000000) == 0x14000000:  # b: tail call
            tail_calls = True
            break
        # callee-saved float spills mean real float arithmetic
        if (word >> 24) in (0x6D, 0xAD) and (word >> 22) & 1 == 0:
            saved_fp = True
        for register in range(INT_REGS):
            if register in ints:
                continue
            if is_read_of(word, register, False) and not is_write_to(word, register):
                ints.add(register)
        for register in range(FLOAT_REGS):
            if register in floats:
                continue
            if is_read_of(word, register, True) and not is_write_to(word, register):
                floats.add(register)
    int_args = len(ints) - 1  # x0 is this
    return {
        "int_args": int_args,
        "float_args": len(floats),
        "saved_fp": saved_fp,
        "tail_calls": tail_calls,
        "instructions": instructions,
    }


def shape_string(int_args: int, float_args: int) -> str:
    return "i" * int_args + "f" * float_args


def shape_from_pack(args: str) -> tuple[int, int, bool]:
    """The recorded argument shape: 'this,integer,pointer+3i+1f' -> (5, 1, False).

    The pack's annotation is the shape the offsets tool recovered with real
    dataflow, and the signature check pins that annotation to bytes that are
    really at the address, so it is the shape evidence this tool starts from.
    A naive register scan of the prologue is far noisier: it counts a store's
    base register as a read and a pair store as two arguments.
    """
    ints = 0
    floats = 0
    sret = False
    for token in args.replace(' ', '').split('+'):
        for part in token.split(','):
            if part == 'this':
                continue
            match = re.fullmatch(r'(integer|pointer|unknown)(\d*)i?', part)
            if match:
                ints += int(match.group(2) or 1)
                continue
            match = re.fullmatch(r'(\d*)f', part)
            if match:
                floats += int(match.group(1) or 1)
                continue
            if part == 'sret':
                sret = True
                continue
            if part.endswith('i') and part[:-1].isdigit():
                ints += int(part[:-1])
                continue
            if part.isdigit():
                continue
    # 'integer+2i' means "one integer argument plus two more integers".
    if re.match(r'^(integer|pointer|unknown)\d*$', args.split('+')[0].split(',')[0]):
        pass
    return ints, floats, sret


def score(declared: str | None, actual: str) -> tuple[int, str]:
    """How well an actual shape fits a declaration, and the confidence label."""
    if declared is None:
        return 0, "none"
    want_i = declared.count("i")
    want_f = declared.count("f")
    have_i = actual.count("i")
    have_f = actual.count("f")
    if (want_i, want_f) == (have_i, have_f):
        return 3, "exact"
    # A declaration with an optional trailing argument scores as a partial fit.
    if "o" in declared and (want_i - 1, want_f) in ((have_i, have_f), (have_i, have_f - 1)):
        return 2, "partial"
    if abs(want_i - have_i) <= 1 and abs(want_f - have_f) <= 1:
        return 1, "partial"
    return 0, "none"


def build_report(profile_name: str, game: dict, slots: list[dict]) -> dict:
    """Score every slot and align the declared virtuals to them in order."""
    measured = []
    for slot in slots:
        int_args, float_args, sret = shape_from_pack(slot["args"])
        measured.append({
            "slot": slot["slot"],
            "rva": slot["rva"] if slot["rva"].startswith("0x") else hex(int(slot["rva"])),
            "pack_args": slot["args"],
            "verified": bool(slot.get("verified", False)),
            "actual": shape_string(int_args, float_args),
            "sret": sret,
        })

    names: list[dict | None] = [None] * len(measured)
    cursor = 0
    for declared_name, declared in VIRTUALS:
        best = None
        for index in range(cursor, len(measured)):
            points, confidence = score(declared, measured[index]["actual"])
            if points == 0:
                continue
            if best is None or points > best[0] + 1:
                best = (points, confidence, index)
                if points == 3:
                    break
        if best is None:
            continue  # an overload this build does not have
        points, confidence, index = best
        names[index] = {"name": declared_name, "declared": declared,
                        "confidence": confidence, "points": points}
        cursor = index + 1

    report = {
        "profile": profile_name,
        "game": game,
        "class": CLASS,
        "method": "argument shape recorded by the offsets tool, aligned to the declared "
                  "virtual order; candidates only, never confirmations",
        "slots": [],
    }
    named = 0
    for index, facts in enumerate(measured):
        entry = dict(facts)
        candidate = names[index]
        if candidate:
            entry["candidate"] = candidate["name"]
            entry["declared"] = candidate["declared"]
            entry["confidence"] = candidate["confidence"]
            named += 1
        else:
            entry["candidate"] = None
            entry["confidence"] = "none"
        entry["confirmed"] = False
        report["slots"].append(entry)
    report["summary"] = {"slots": len(measured), "named": named,
                        "exact": sum(1 for e in report["slots"] if e["confidence"] == "exact")}
    return report


def write_header(reports, header_path: str) -> str:
    lines = [
        "// Generated by tools/identify_ui_slots.py. Do not edit.",
        "//",
        "// Candidate names for MinecraftUIRenderContext's virtual slots, with the",
        "// evidence that produced them: the recorded argument shape, aligned to the",
        "// declared virtual order. Nothing here is confirmed until a probe run says",
        "// so, and `draw.ui_api` refuses to call a slot that is not confirmed.",
        "#pragma once",
        "",
        "#include <stdint.h>",
        "",
        "namespace caramel {",
        "",
        "enum class SlotConfidence { kNone, kPartial, kExact, kConfirmed };",
        "",
        "struct UiSlot {",
        "  const char* version;",
        "  const char* name;",
        "  int slot;",
        "  uint32_t rva;",
        "  SlotConfidence confidence;",
        "};",
        "",
        "inline constexpr UiSlot kUiSlots[] = {",
    ]
    if isinstance(reports, dict):
        reports = [reports]
    for report in reports:
        for entry in report["slots"]:
            if not entry["candidate"]:
                continue
            version = report["game"].get("versionName", "unknown")
            confidence = "SlotConfidence::k" + entry["confidence"].capitalize()
            rva = int(entry["rva"], 16)
            lines.append(f'    {{"{version}", "{entry["candidate"]}", {entry["slot"]}, {rva}u, '
                         f'{confidence}}},')
    lines.extend(["};", "",
                  "constexpr int kUiSlotCount = sizeof(kUiSlots) / sizeof(kUiSlots[0]);", "",
                  "} // namespace caramel", ""])
    header = "\n".join(lines)
    pathlib.Path(header_path).write_text(header)
    return header


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--library", default="",
                        help="the libminecraftpe.so to measure (or use --from-json)")
    parser.add_argument("--pack", default="")
    parser.add_argument("--header", default="")
    parser.add_argument("--json", dest="json_path", default="")
    parser.add_argument("--from-json", default="",
                        help="regenerate the header from a stored report, no library needed")
    parser.add_argument("--from-inventory", default="",
                        help="build a report from a committed offsets/ui-slots-*.json")
    parser.add_argument("--check", action="store_true",
                        help="fail when --header is stale (used by CI)")
    args = parser.parse_args()

    if args.from_inventory:
        inventory = json.loads(pathlib.Path(args.from_inventory).read_text())
        body = inventory["classes"][CLASS]
        report = build_report(inventory["profile"], inventory.get("game", {}), body["slots"])
        print(f"{report['summary']['named']}/{report['summary']['slots']} slots got a candidate")
        json_path = args.json_path or str(
            ROOT / "offsets" / f"ui-slot-map-{pathlib.Path(inventory['profile']).stem}.json")
        pathlib.Path(json_path).write_text(json.dumps(report, indent=1) + "\n")
        print(f"wrote {json_path}")
        if args.header:
            write_header(report, args.header)
            print(f"wrote {args.header}")
        return 0

    if not args.from_json and not args.library:
        parser.error("--library is required unless --from-json or --from-inventory is given")

    if args.from_json:
        # One path per supported build, comma separated: the header carries them all.
        reports = [json.loads(pathlib.Path(item).read_text())
                   for item in args.from_json.split(',') if item]
        header = write_header(reports, args.header)
        if args.check:
            return 0 if pathlib.Path(args.header).read_text() == header else 1
        print(f"wrote {args.header}")
        return 0

    data = pathlib.Path(args.library).read_bytes()
    elf = Elf(data)
    pack_path = load_profile(args.library, data, args.pack)
    pack = json.loads(pack_path.read_text())
    if CLASS not in pack["classes"]:
        print(f"{pack_path.name} has no {CLASS}", file=sys.stderr)
        return 1

    records = []
    for slot in pack["classes"][CLASS]["slots"]:
        pattern = parse_signature(slot.get("signature"))
        offset = elf.file_offset(int(slot["address"], 16))
        verified = bool(pattern and offset is not None and check_signature(data, offset, pattern))
        records.append({"slot": slot["slot"], "rva": slot["address"], "args": slot["args"],
                        "verified": verified})

    report = build_report(pack_path.name, pack.get("game", {}), records)
    print(f"{report['summary']['named']}/{report['summary']['slots']} slots got a candidate "
          f"({report['summary']['exact']} exact shape matches)")

    json_path = args.json_path or str(ROOT / "offsets" / f"ui-slot-map-{pack_path.stem}.json")
    pathlib.Path(json_path).write_text(json.dumps(report, indent=1) + "\n")
    print(f"wrote {json_path}")

    if args.header:
        write_header(report, args.header)
        print(f"wrote {args.header}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
