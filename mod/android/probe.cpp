#include "probe.h"

#include <stddef.h>
#include <string.h>

#include "engine_inline.h"
#include "log.h"

// Every hook here goes through the built-in engine. ShadowHook is never
// initialised in this mod any more — its init fails with errno 12 inside the
// launcher's process — and calling into an uninitialised engine produced
// "(2: Not initialized)" on every probe slot.
//
// A probe used to be a read-only interceptor, which could observe a virtual
// without knowing its signature. A replacement has to forward the call, so it
// declares the four integer and four float argument registers the slot map was
// measured from — x0..x3 and s0..s3 — and hands them to the slot's own
// instructions unchanged. A slot that takes arguments beyond those registers, or
// returns a struct, is not a probe candidate: a probe is a diagnostic, and a wrong
// forward is a crash in the game rather than a bug here.

namespace caramel {
namespace {

constexpr int kMaxProbeSlots = 16;

struct ProbeState {
  int slot;
  void* address;
  void* orig;    // the slot's own instructions, through the trampoline
  void* handle;  // what the engine needs to remove the hook
  int max_hits;
  unsigned long long hits;
  const void* context;
};

ProbeState g_probes[kMaxProbeSlots];
int g_probe_count = 0;
ProbeHitFn g_hit_callback = nullptr;

/** The argument registers, as one call. */
using SlotFn = long (*)(void* x0, void* x1, void* x2, void* x3, float s0, float s1, float s2,
                        float s3);

long forward(int index, void* x0, void* x1, void* x2, void* x3, float s0, float s1, float s2,
             float s3) {
  ProbeState& state = g_probes[index];
  state.hits += 1;
  if (state.hits == 1) {
    state.context = x0;
  }
  if (g_hit_callback != nullptr) {
    g_hit_callback(state.slot, x0, x1);
  }
  if (state.max_hits < 0 || state.hits <= static_cast<unsigned long long>(state.max_hits)) {
    logf(Level::kInfo,
         "probe slot %d hit %llu: this=%p x1=%p x2=%p x3=%p s0=%.3f s1=%.3f s2=%.3f s3=%.3f",
         state.slot, state.hits, x0, x1, x2, x3, static_cast<double>(s0), static_cast<double>(s1),
         static_cast<double>(s2), static_cast<double>(s3));
  }
  if (state.orig == nullptr) {
    return 0;
  }
  // The slot runs after the report, with the caller's registers put back.
  return reinterpret_cast<SlotFn>(state.orig)(x0, x1, x2, x3, s0, s1, s2, s3);
}

// One wrapper per table position: a replacement hook has to know which slot it is,
// and a compile-time index is the only free way to tell it.
template <int Index>
long thunk(void* x0, void* x1, void* x2, void* x3, float s0, float s1, float s2, float s3) {
  return forward(Index, x0, x1, x2, x3, s0, s1, s2, s3);
}

template <int Count>
struct Thunks {
  static void fill(SlotFn* out) {
    out[Count - 1] = &thunk<Count - 1>;
    Thunks<Count - 1>::fill(out);
  }
};

template <>
struct Thunks<0> {
  static void fill(SlotFn*) {}
};

SlotFn thunk_for(int index) {
  static SlotFn table[kMaxProbeSlots];
  static bool ready = false;
  if (!ready) {
    ready = true;
    Thunks<kMaxProbeSlots>::fill(table);
  }
  return table[index];
}

// The draw hook. `long` rather than void for the return: whatever the slot returns
// in x0 is handed straight back.
using FlushFn = long (*)(void*, long, long, long, float, float, float, float);

FlushFn g_flush_orig = nullptr;
void* g_flush_stub = nullptr;
FlushHitFn g_flush_callback = nullptr;

// __thread rather than thread_local: a POD flag needs no destructor registered,
// and this library must not depend on thread-exit machinery it never linked.
static __thread bool g_in_flush = false;

long flush_replacement(void* self, long arg1, long arg2, long arg3, float f0, float f1, float f2,
                       float f3) {
  if (g_flush_callback != nullptr && !g_in_flush) {
    g_in_flush = true;
    g_flush_callback(self, arg1, arg2, arg3, f0, f1, f2, f3);
    g_in_flush = false;
  }
  if (g_flush_orig == nullptr) {
    return 0;
  }
  // Every declared argument is forwarded, so the original sees the register file
  // its caller set up rather than whatever this function left behind.
  return g_flush_orig(self, arg1, arg2, arg3, f0, f1, f2, f3);
}

ProbeState* find_slot(int slot) {
  for (int index = 0; index < g_probe_count; index += 1) {
    if (g_probes[index].slot == slot) {
      return &g_probes[index];
    }
  }
  return nullptr;
}

}  // namespace

void probe_set_hit_callback(ProbeHitFn callback) { g_hit_callback = callback; }

int probe_install(const ProbeTarget* targets, int count, int max_hits) {
  if (targets == nullptr || count <= 0) {
    return 0;
  }
  const HookEngine engine = inline_engine();
  int installed = 0;
  for (int index = 0; index < count && g_probe_count < kMaxProbeSlots; index += 1) {
    ProbeState& state = g_probes[g_probe_count];
    memset(&state, 0, sizeof(state));
    state.slot = targets[index].slot;
    state.address = targets[index].address;
    state.max_hits = max_hits;
    void* original = nullptr;
    void* handle = engine.install(engine.ctx, state.address,
                                  reinterpret_cast<void*>(thunk_for(g_probe_count)), &original);
    if (handle == nullptr || original == nullptr) {
      logf(Level::kWarn, "probe slot %d: %p was refused, not watched (the inline hook line above "
                         "says why)",
           state.slot, state.address);
      continue;
    }
    state.orig = original;
    state.handle = handle;
    g_probe_count += 1;
    installed += 1;
    logf(Level::kInfo, "probe slot %d: watching %p, forwarding every argument", state.slot,
         state.address);
  }
  return installed;
}

void probe_uninstall() {
  const HookEngine engine = inline_engine();
  for (int index = 0; index < g_probe_count; index += 1) {
    if (g_probes[index].handle != nullptr) {
      engine.remove(engine.ctx, g_probes[index].handle);
    }
  }
  memset(g_probes, 0, sizeof(g_probes));
  g_probe_count = 0;
}

unsigned long long probe_hits(int slot) {
  ProbeState* state = find_slot(slot);
  return state == nullptr ? 0 : state->hits;
}

const void* probe_context(int slot) {
  ProbeState* state = find_slot(slot);
  return state == nullptr ? nullptr : state->context;
}

void* flush_hook_install(void* address, FlushHitFn on_flush) {
  if (address == nullptr || on_flush == nullptr) {
    return nullptr;
  }
  if (g_flush_stub != nullptr) {
    return g_flush_stub;
  }
  const HookEngine engine = inline_engine();
  void* original = nullptr;
  void* handle =
      engine.install(engine.ctx, address, reinterpret_cast<void*>(&flush_replacement), &original);
  if (handle == nullptr || original == nullptr) {
    logf(Level::kError, "flush hook: replacing %p was refused (the inline hook line says why)",
         address);
    return nullptr;
  }
  g_flush_callback = on_flush;
  g_flush_orig = reinterpret_cast<FlushFn>(original);
  g_flush_stub = handle;
  return handle;
}

void flush_hook_uninstall() {
  if (g_flush_stub != nullptr) {
    const HookEngine engine = inline_engine();
    engine.remove(engine.ctx, g_flush_stub);
  }
  g_flush_stub = nullptr;
  g_flush_orig = nullptr;
  g_flush_callback = nullptr;
}

}  // namespace caramel
