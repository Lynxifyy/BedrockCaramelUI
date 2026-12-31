#pragma once

#include "memory.h"

// Reading the strings an OreUI view object holds, without knowing its layout.
//
// Two shapes are tried for every 8-byte-aligned field: a `char *`, and a libc++
// `std::string` living in the object itself. The second is the one that matters:
// libc++ keeps short strings inline (first byte `size << 1` with bit 0 clear, the
// characters from byte 1), so a field holding "oreui:play" contains no pointer at
// all. Scanning only for pointers finds nothing on the real object.

namespace caramel {

constexpr int kMaxViewStrings = 24;
constexpr int kMaxViewStringChars = 96;

/**
 * Fills `out` with up to `capacity` printable strings found on `object`.
 * Returns how many were written; 0 for a null object or unreadable memory.
 */
int view_strings(const Reader& reader, const void* object, int max_slots, char out[kMaxViewStrings][kMaxViewStringChars],
                 int capacity);

/** True when the bytes are printable ASCII, non-empty and NUL-free. */
bool printable_ascii(const char* text, int length);

}  // namespace caramel
