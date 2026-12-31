#pragma once

// Read-only probes on MinecraftUIRenderContext slots.
//
// A probe never calls the slot and never alters it: it is a ShadowHook
// *interceptor*, which runs before the original instruction stream and lets the
// original run afterwards with its registers intact. That is the only way to
// observe a virtual with an unknown signature — an inline hook that replaces the
// function would have to reproduce its argument passing, including stack
// arguments and struct returns, and getting that subtly wrong is a crash in the
// game rather than a bug in the mod.
//
// What a hit reports: the slot index, the hit count, and the first integer and
// float argument registers. x0 is the render context itself, so the first hit
// also yields the pointer a later draw would need — but nothing here uses it.

namespace caramel {

struct ProbeSlotReport {
  int slot;
  unsigned long long hits;
  const void* context;    // x0
  const void* arg1;       // x1
  const void* arg2;       // x2
  const void* arg3;       // x3
  float f0, f1, f2, f3;   // s0-s3
};

struct ProbeTarget {
  int slot;
  void* address;  // absolute: base + rva
};

/**
 * Installs one interceptor per target. `max_hits` bounds the log lines per slot
 * (0 = only the first, <0 = every hit). Returns how many were installed.
 */
int probe_install(const ProbeTarget* targets, int count, int max_hits);

/** Removes every interceptor. Safe to call when none are installed. */
void probe_uninstall();

/** Hits seen for `slot` since probe_install, or 0. */
unsigned long long probe_hits(int slot);

/** The last context pointer seen for `slot`, or null. */
const void* probe_context(int slot);

}  // namespace caramel
