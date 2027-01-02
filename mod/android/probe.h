#pragma once

// Probes on MinecraftUIRenderContext slots, and the one replacement hook the draw
// path needs. Both go through the built-in engine (engine_inline.h).
//
// A probe is a replacement that reports and then forwards: it declares the four
// integer and four float argument registers the slot map was measured from,
// reports the hit, and calls the slot's own instructions through the trampoline
// with those registers put back. A virtual that takes arguments beyond x0..x3 and
// s0..s3, or returns a struct, is not a probe candidate — a probe is a
// diagnostic, and a wrong forward is a crash in the game rather than a bug here.
//
// Drawing *calls into the game*, from the game's own UI thread, while the batch is
// open, so the flush slot is hooked as a replacement too (flush_hook_install) and
// the callback there owns the call.
//
// What a hit reports: the slot index, the hit count, and the first integer and
// float argument registers — x0..x3 and s0..s3. Those four integers and four
// floats are the whole of the AArch64 argument convention that matters here, and
// they are what the slot map's `actual` column was inferred from.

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
 * Installs one replacement per target. `max_hits` bounds the log lines per slot
 * (0 = only the first, <0 = every hit). Returns how many were installed; a slot
 * whose prologue the engine refuses is skipped with a warning.
 */
int probe_install(const ProbeTarget* targets, int count, int max_hits);

/**
 * Called on every hit, on the game's own thread, before the slot's own
 * instructions run. Only observation belongs here — the font pointer the draw
 * path needs is the one thing it takes from this.
 */
using ProbeHitFn = void (*)(int slot, void* x0, void* x1);

void probe_set_hit_callback(ProbeHitFn callback);

/** Removes every probe hook. Safe to call when none are installed. */
void probe_uninstall();

/** Hits seen for `slot` since probe_install, or 0. */
unsigned long long probe_hits(int slot);

/** The last context pointer seen for `slot`, or null. */
const void* probe_context(int slot);

/**
 * The draw hook: a *replacement* for the flush slot.
 *
 * The signature is the one the slot map measured for both builds — `iii`, the
 * context and two integers — with a fourth integer and four floats declared only
 * so the incoming register file can be read for the log and handed to the
 * original unchanged. Whatever the slot really does with x3 and s0..s3, it sees
 * what its caller put there.
 *
 * The callback runs before the original, which is the point: the geometry goes
 * into the batch the original is about to submit. A thread-local flag stops a
 * draw that itself flushes from recursing into the callback.
 *
 * Returns the engine's handle, or null. One flush hook at a time.
 */
using FlushHitFn = void (*)(void* self, long arg1, long arg2, long arg3, float f0, float f1,
                            float f2, float f3);

void* flush_hook_install(void* address, FlushHitFn on_flush);

/** Removes the flush hook. Safe to call when none is installed. */
void flush_hook_uninstall();

}  // namespace caramel
