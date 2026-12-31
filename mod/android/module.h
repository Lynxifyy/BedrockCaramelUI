#pragma once

#include <stdint.h>

#include "memory.h"

// Finding the game module and reading its memory safely.
//
// There is no Frida here: a bad pointer is a SIGSEGV, not an exception. So the
// Reader this returns answers only for addresses that fall inside a mapped,
// readable region taken from /proc/self/maps, and says no to everything else.

namespace caramel {

struct ModuleInfo {
  uintptr_t base;
  uintptr_t span;
  char path[256];
};

/** Finds a loaded library by file name (e.g. "libminecraftpe.so"). */
bool find_module(const char* name, ModuleInfo* out);

/** A Reader over the process's readable mappings; safe against bad addresses. */
Reader mapped_reader();

/** Drops the cached mapping table, so the next read sees a fresh /proc/self/maps. */
void forget_mappings();

}  // namespace caramel
