#include "profiles.h"

#include <stddef.h>
#include <stdio.h>

#include "log.h"
#include "sig.h"

namespace caramel {
namespace {

// A signature that pins fewer bytes than this is not treated as evidence.
constexpr int kMinFixedBytes = 8;

bool read_matches(const Reader& reader, const void* address, const char* signature) {
  Pattern pattern;
  if (!parse_pattern(signature, &pattern)) {
    return false;
  }
  uint8_t bytes[kMaxPatternBytes];
  if (!reader_read(reader, address, bytes, pattern.length)) {
    return false;
  }
  return pattern_matches(bytes, pattern.length, pattern, kMinFixedBytes);
}

}  // namespace

Target target_of(const ProfileSlot& slot, const char* name, const void* base) {
  Target target;
  target.name = name;
  target.address = reinterpret_cast<const void*>(reinterpret_cast<uintptr_t>(base) + slot.rva);
  target.signature = slot.signature;
  return target;
}

bool verify_target(const Reader& reader, const Target& target) {
  return read_matches(reader, target.address, target.signature);
}

const Profile* select_profile(const Reader& reader, const void* base) {
  if (base == nullptr) {
    return nullptr;
  }
  for (int index = 0; index < kProfileCount; index += 1) {
    const Profile& candidate = kProfiles[index];
    const Target render = target_of(candidate.render, "render", base);
    const Target bindings = target_of(candidate.bindings, "bindings", base);
    // Both, not just `render`: the compositor prologue is byte-identical in the
    // 26.33 and 26.60.4 builds, so it identifies the *code*, not the *build*.
    // What differs is where it sits and what `OnReadyForBindings` looks like.
    const bool render_ok = verify_target(reader, render);
    const bool bindings_ok = render_ok && verify_target(reader, bindings);
    logf(Level::kInfo, "profile %s: render %s at %p, bindings %s at %p", candidate.label,
         render_ok ? "matches" : "does not match", render.address,
         bindings_ok ? "matches" : "does not match", bindings.address);
    if (render_ok && bindings_ok) {
      return &candidate;
    }
  }
  return nullptr;
}

int describe_profiles(char* out, int capacity) {
  if (out == nullptr || capacity <= 0) {
    return -1;
  }
  out[0] = '\0';
  int written = 0;
  for (int index = 0; index < kProfileCount; index += 1) {
    const int added = snprintf(out + written, static_cast<size_t>(capacity - written), "%s%s",
                               index == 0 ? "" : ", ", kProfiles[index].label);
    if (added < 0 || added >= capacity - written) {
      return -1;
    }
    written += added;
  }
  return written;
}

}  // namespace caramel
