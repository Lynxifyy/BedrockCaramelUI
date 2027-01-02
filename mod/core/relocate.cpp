#include "relocate.h"

#include <stdint.h>

// AArch64 prologue relocation: the arithmetic of moving instructions that depend on
// where they are. No architecture-specific header, so the host tests can run it.

namespace caramel {
namespace {

int64_t sign_extend(uint64_t value, int bits) {
  const uint64_t sign = 1ull << (bits - 1);
  return static_cast<int64_t>((value ^ sign) - sign);
}

bool fits(int64_t value, int bits) {
  const int64_t limit = 1ll << (bits - 1);
  return value >= -limit && value < limit;
}

/**
 * Copies `count` instructions from `source` to `destination`, fixing the ones
 * whose meaning depends on where they are. Returns false, naming the instruction,
 * when one cannot be moved — a refused hook leaves the game untouched, which is
 * the only acceptable failure.
 */
bool relocate_impl(const uint32_t* source, uint32_t* destination, int count, uintptr_t from,
              uintptr_t to, const char** problem) {
  for (int index = 0; index < count; index += 1) {
    const uint32_t instruction = source[index];
    const uintptr_t here = from + static_cast<uintptr_t>(index) * 4;
    const uintptr_t there = to + static_cast<uintptr_t>(index) * 4;
    uint32_t out = instruction;

    // A function this short returns (or jumps through a register) inside the 16
    // bytes the patch overwrites. Overwriting there would run into the next
    // function, so it is refused before anything is written.
    if (instruction == 0xD65F03C0u || (instruction & 0xFFFFFC1Fu) == 0xD61F0000u ||
        (instruction & 0xFFFFFC1Fu) == 0xD63F0000u) {
      *problem = "short stub / branch-register in first 4 instructions";
      return false;
    }

    if ((instruction & 0xFC000000u) == 0x14000000u || (instruction & 0xFC000000u) == 0x94000000u) {
      // B / BL: signed 26-bit word offset.
      const int64_t target = static_cast<int64_t>(here) + sign_extend(instruction & 0x03FFFFFFu, 26) * 4;
      const int64_t offset = (target - static_cast<int64_t>(there)) / 4;
      if (!fits(offset, 26)) {
        *problem = "branch out of range";
        return false;
      }
      out = (instruction & 0xFC000000u) | (static_cast<uint32_t>(offset) & 0x03FFFFFFu);
    } else if ((instruction & 0xFF000010u) == 0x54000000u) {
      // B.cond: signed 19-bit word offset.
      const int64_t target = static_cast<int64_t>(here) + sign_extend((instruction >> 5) & 0x7FFFFu, 19) * 4;
      const int64_t offset = (target - static_cast<int64_t>(there)) / 4;
      if (!fits(offset, 19)) {
        *problem = "conditional branch out of range";
        return false;
      }
      out = (instruction & ~(0x7FFFFu << 5)) | ((static_cast<uint32_t>(offset) & 0x7FFFFu) << 5);
    } else if ((instruction & 0x7E000000u) == 0x34000000u) {
      // CBZ / CBNZ: signed 19-bit word offset.
      const int64_t target = static_cast<int64_t>(here) + sign_extend((instruction >> 5) & 0x7FFFFu, 19) * 4;
      const int64_t offset = (target - static_cast<int64_t>(there)) / 4;
      if (!fits(offset, 19)) {
        *problem = "compare-and-branch out of range";
        return false;
      }
      out = (instruction & ~(0x7FFFFu << 5)) | ((static_cast<uint32_t>(offset) & 0x7FFFFu) << 5);
    } else if ((instruction & 0x7E000000u) == 0x36000000u) {
      // TBZ / TBNZ: signed 14-bit word offset.
      const int64_t target = static_cast<int64_t>(here) + sign_extend((instruction >> 5) & 0x3FFFu, 14) * 4;
      const int64_t offset = (target - static_cast<int64_t>(there)) / 4;
      if (!fits(offset, 14)) {
        *problem = "test-bit branch out of range";
        return false;
      }
      out = (instruction & ~(0x3FFFu << 5)) | ((static_cast<uint32_t>(offset) & 0x3FFFu) << 5);
    } else if ((instruction & 0x9F000000u) == 0x10000000u) {
      // ADR: signed 21-bit byte offset.
      const int64_t immediate =
          sign_extend((((instruction >> 5) & 0x7FFFFu) << 2) | ((instruction >> 29) & 0x3u), 21);
      const int64_t target = static_cast<int64_t>(here) + immediate;
      const int64_t offset = target - static_cast<int64_t>(there);
      if (!fits(offset, 21)) {
        *problem = "adr out of range";
        return false;
      }
      const uint32_t immhi = (static_cast<uint32_t>(offset) >> 2) & 0x7FFFFu;
      const uint32_t immlo = static_cast<uint32_t>(offset) & 0x3u;
      out = (instruction & ~((0x7FFFFu << 5) | (0x3u << 29))) | (immhi << 5) | (immlo << 29);
    } else if ((instruction & 0x9F000000u) == 0x90000000u) {
      // ADRP: signed 21-bit page offset, relative to the 4 KB page.
      const int64_t immediate =
          sign_extend((((instruction >> 5) & 0x7FFFFu) << 2) | ((instruction >> 29) & 0x3u), 21);
      const int64_t target_page = static_cast<int64_t>(here & ~0xFFFull) + (immediate << 12);
      const int64_t offset = (target_page - static_cast<int64_t>(there & ~0xFFFull)) >> 12;
      if (!fits(offset, 21)) {
        *problem = "adrp out of range: the trampoline is too far from the target";
        return false;
      }
      const uint32_t immhi = (static_cast<uint32_t>(offset) >> 2) & 0x7FFFFu;
      const uint32_t immlo = static_cast<uint32_t>(offset) & 0x3u;
      out = (instruction & ~((0x7FFFFu << 5) | (0x3u << 29))) | (immhi << 5) | (immlo << 29);
    } else if ((instruction & 0x3B000000u) == 0x18000000u) {
      // LDR (literal) of any width, and LDRSW; opc 11 is PRFM (literal), refused
      // below. Signed 19-bit word offset.
      if ((instruction & 0xC0000000u) == 0xC0000000u) {
        *problem = "prfm (literal) in the prologue";
        return false;
      }
      const int64_t target = static_cast<int64_t>(here) + sign_extend((instruction >> 5) & 0x7FFFFu, 19) * 4;
      const int64_t offset = (target - static_cast<int64_t>(there)) / 4;
      if (!fits(offset, 19)) {
        *problem = "literal load out of range: the trampoline is too far from the target";
        return false;
      }
      out = (instruction & ~(0x7FFFFu << 5)) | ((static_cast<uint32_t>(offset) & 0x7FFFFu) << 5);
    }
    destination[index] = out;
  }
  return true;
}

}  // namespace

bool relocate_prologue(const uint32_t* source, uint32_t* destination, int count, uint64_t from,
                       uint64_t to, const char** problem) {
  return relocate_impl(source, destination, count, static_cast<uintptr_t>(from),
                       static_cast<uintptr_t>(to), problem);
}

}  // namespace caramel
