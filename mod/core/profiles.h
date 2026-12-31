#pragma once

#include <stdint.h>

#include "memory.h"
#include "profile_table.h"

// Picking the profile for the library that is actually loaded.
//
// The RVA in a profile says where a hook target is *expected*; the recorded
// signature is what proves it. That ordering matters: `Process`/`dl_iterate_phdr`
// report the span the loader mapped, which is page aligned and never the length
// of the file in the APK, so a build can only be identified by its bytes.

namespace caramel {

/** A slot paired with where it would be once the library is loaded. */
struct Target {
  const char* name;
  const void* address;
  const char* signature;
};

/**
 * The profile whose `render` signature matches `base + profile.render.rva`, or
 * nullptr. A candidate whose bytes cannot be read does not match — a read that
 * fails is not evidence of anything.
 */
const Profile* select_profile(const Reader& reader, const void* base);

/** `base + slot.rva`, as a Target, for `verify_target`. */
Target target_of(const ProfileSlot& slot, const char* name, const void* base);

/** True when the bytes at `target.address` match its signature. */
bool verify_target(const Reader& reader, const Target& target);

/** "1.26.33.1, 1.26.60.04" into `out`; returns the length written or -1. */
int describe_profiles(char* out, int capacity);

}  // namespace caramel
