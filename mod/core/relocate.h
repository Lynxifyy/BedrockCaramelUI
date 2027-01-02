#pragma once

#include <stdint.h>

// Moving AArch64 instructions to another address.

namespace caramel {

/**
 * Copies `count` instructions from `source` to `destination`, fixing every
 * instruction whose meaning depends on where it is: B, BL, B.cond, CBZ/CBNZ,
 * TBZ/TBNZ, ADR, ADRP and the literal loads.
 *
 * Returns false and names the instruction in `problem` when one cannot be moved
 * (out of range, or a form not handled). A refused hook leaves the target
 * untouched, which is the only acceptable failure: a mis-relocated prologue
 * crashes the game instead of reporting itself.
 */
bool relocate_prologue(const uint32_t* source, uint32_t* destination, int count, uint64_t from,
                       uint64_t to, const char** problem);

}  // namespace caramel
