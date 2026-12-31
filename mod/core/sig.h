#pragma once

#include <stdint.h>

// Byte signatures, in the same "FD ?? A9" form the JS payload uses, so a
// profile's recorded pattern means the same thing in both places.

namespace caramel {

constexpr int kMaxPatternBytes = 96;

/**
 * One parsed signature.
 *
 * `mask` is what decides a match, not the value of `bytes`: storing the pattern
 * as signed bytes and reading "< 0" as "wildcard" silently turns every byte with
 * the high bit set — 0xFF, 0xFD, 0xA9, the first byte of most real prologues —
 * into a wildcard. A computed-jump prologue then "matches" any other function
 * with the same low bytes, which is worse than not hooking at all.
 */
struct Pattern {
  uint8_t bytes[kMaxPatternBytes];
  uint8_t mask[kMaxPatternBytes];  // 1 = compare this byte, 0 = wildcard
  int length;
  int fixed;
};

/** Parses "FD ?? A9"; false when the text is not a hex-byte list. */
bool parse_pattern(const char* text, Pattern* out);

/**
 * True when `bytes` matches `pattern`, with at least `min_fixed` fixed bytes.
 *
 * The fixed-byte floor is what stops a pattern that is mostly wildcards from
 * "matching" an unrelated function: a signature that pins nothing is not
 * evidence.
 */
bool pattern_matches(const uint8_t* bytes, int length, const Pattern& pattern, int min_fixed);

}  // namespace caramel
