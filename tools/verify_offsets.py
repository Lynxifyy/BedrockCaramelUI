#!/usr/bin/env python3
"""Check the offset profiles in this repository against a real libminecraftpe.so.

Every entry of the profile that matches the library is checked twice:

  * the vtable address must land in a readable, non-executable segment (the
    vtables live in .data.rel.ro), and
  * the function address of every slot must land in an executable segment and
    the bytes there must match the recorded signature.

That second check is what the payload relies on at run time: if it fails, the
library is a different build and hooking it would crash the game.

Without `--pack` every `offsets/mcpe-*.json` is considered and the one whose
`librarySize` equals the library's is verified, which is exactly how the payload
picks a profile at run time.

    python3 tools/verify_offsets.py --library libminecraftpe.so
    python3 tools/verify_offsets.py --library lib/arm64-v8a/libminecraftpe.so --quiet
    python3 tools/verify_offsets.py --library libminecraftpe.so --pack offsets/mcpe-26.33.json
"""

import argparse
import hashlib
import json
import pathlib
import struct
import sys

PT_LOAD = 1
PF_X = 1
PF_W = 2
PF_R = 4
ELF_MAGIC = b"\x7fELF"
PROFILE_DIR = pathlib.Path(__file__).resolve().parent.parent / "offsets"


class Elf:
    """Just enough ELF64 parsing to map a virtual address to a file offset."""

    def __init__(self, data):
        if not data.startswith(ELF_MAGIC):
            raise ValueError("not an ELF file")
        if data[4] != 2:
            raise ValueError("not a 64-bit ELF (this pack is for arm64-v8a)")
        (self.e_phoff,) = struct.unpack_from("<Q", data, 0x20)
        (self.e_phentsize, self.e_phnum) = struct.unpack_from("<HH", data, 0x36)
        self.segments = []
        for index in range(self.e_phnum):
            offset = self.e_phoff + index * self.e_phentsize
            (p_type, p_flags, p_offset, p_vaddr, _p_paddr,
             p_filesz, p_memsz, _p_align) = struct.unpack_from("<IIQQQQQQ", data, offset)
            if p_type != PT_LOAD:
                continue
            self.segments.append({
                "flags": p_flags,
                "offset": p_offset,
                "vaddr": p_vaddr,
                "filesz": p_filesz,
                "memsz": p_memsz,
            })

    def segment_for(self, address):
        for segment in self.segments:
            if segment["vaddr"] <= address < segment["vaddr"] + segment["filesz"]:
                return segment
        return None

    def file_offset(self, address):
        segment = self.segment_for(address)
        if segment is None:
            return None
        return segment["offset"] + (address - segment["vaddr"])


def parse_signature(text):
    """'FD ?? 03 A9' -> [0xfd, None, 0x03, 0xa9]."""
    if not isinstance(text, str) or not text.strip():
        return None
    pattern = []
    for token in text.split():
        if token in ("??", "?"):
            pattern.append(None)
        else:
            pattern.append(int(token, 16))
    return pattern


def check_signature(data, offset, pattern):
    for index, byte in enumerate(pattern):
        if byte is None:
            continue
        if offset + index >= len(data) or data[offset + index] != byte:
            return False
    return True


def load_profile(library_path, data, explicit):
    """The profile to verify: the named one, or the one this library's size picks."""
    if explicit:
        return pathlib.Path(explicit)
    candidates = sorted(PROFILE_DIR.glob("mcpe-*.json"))
    if not candidates:
        raise SystemExit("no offsets/mcpe-*.json profiles in %s" % PROFILE_DIR)
    for path in candidates:
        profile = json.loads(path.read_text())
        if profile["game"].get("librarySize") == len(data):
            return path
    listing = ", ".join("%s (%d bytes)" % (path.name, json.loads(path.read_text())["game"].get("librarySize", 0))
                        for path in candidates)
    raise SystemExit("no profile matches a %d-byte library; have: %s" % (len(data), listing))


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--library", required=True, help="path to libminecraftpe.so")
    parser.add_argument("--pack", help="profile to check (default: the one whose librarySize matches)")
    parser.add_argument("--expect-sha256", help="fail unless the library hashes to this value")
    parser.add_argument("--quiet", action="store_true")
    arguments = parser.parse_args()

    library_path = pathlib.Path(arguments.library)
    data = library_path.read_bytes()
    digest = hashlib.sha256(data).hexdigest()
    pack_path = load_profile(library_path, data, arguments.pack)
    pack = json.loads(pack_path.read_text())

    failures = 0

    def report(ok, message):
        nonlocal failures
        if not ok:
            failures += 1
        if not arguments.quiet or not ok:
            print(("  ok   " if ok else "  FAIL ") + message)

    print("library : %s" % library_path)
    print("size    : %d bytes" % len(data))
    print("sha256  : %s" % digest)
    print("pack    : %s (%s %s)" % (pack_path, pack["game"]["package"], pack["game"]["versionName"]))

    expected = arguments.expect_sha256 or pack["game"].get("librarySha256")
    if expected:
        ok = digest == expected
        report(ok, "sha256 matches the pack (%s)" % expected[:16] + "…")
        if not ok:
            print("\nthe library is a different Minecraft build; the pack cannot be trusted for it")
            print("regenerate the pack instead of relaxing this check")

    elf = Elf(data)
    print("\nsegments:")
    for segment in elf.segments:
        flags = "".join([
            "r" if segment["flags"] & PF_R else "-",
            "w" if segment["flags"] & PF_W else "-",
            "x" if segment["flags"] & PF_X else "-",
        ])
        print("  %s vaddr=0x%08x size=0x%x" % (flags, segment["vaddr"], segment["memsz"]))

    total_slots = 0
    matched_slots = 0
    for name, klass in sorted(pack["classes"].items()):
        vtable = int(klass["vtable"], 16)
        segment = elf.segment_for(vtable)
        report(segment is not None and not segment["flags"] & PF_X,
               "%s vtable 0x%x is in a data segment" % (name, vtable))
        for slot in klass["slots"]:
            total_slots += 1
            address = int(slot["address"], 16)
            segment = elf.segment_for(address)
            if segment is None or not segment["flags"] & PF_X:
                report(False, "%s slot %d (0x%x) is not in an executable segment"
                       % (name, slot["slot"], address))
                continue
            pattern = parse_signature(slot.get("signature"))
            if pattern is None:
                continue
            offset = elf.file_offset(address)
            if check_signature(data, offset, pattern):
                matched_slots += 1
            else:
                report(False, "%s slot %d signature mismatch at 0x%x"
                       % (name, slot["slot"], address))

    print("\nslots   : %d checked, %d signatures matched" % (total_slots, matched_slots))
    if failures == 0:
        print("result  : pack verified against this library")
        return 0
    print("result  : %d check(s) failed" % failures)
    return 1


if __name__ == "__main__":
    sys.exit(main())
