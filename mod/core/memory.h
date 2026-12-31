#pragma once

#include <stdint.h>

// Reading the game's memory, behind an interface.
//
// The payload reads through Frida, which throws on a bad pointer; the native mod
// reads directly, which segfaults. Two consequences shape everything below:
// every read goes through a `Reader` that can refuse, and on the device that
// Reader answers "no" for anything outside a mapped region instead of trying.
// Tests substitute a Reader over a byte array they control.

namespace caramel {

struct Reader {
  void* ctx;
  bool (*read)(void* ctx, const void* address, void* out, int length);
};

inline bool reader_read(const Reader& reader, const void* address, void* out, int length) {
  if (reader.read == nullptr || address == nullptr || length <= 0) {
    return false;
  }
  return reader.read(reader.ctx, address, out, length);
}

/** A pointer built from an integer, the way a computed address arrives. */
inline const void* address_of(uintptr_t value) { return reinterpret_cast<const void*>(value); }

}  // namespace caramel
