#include "probe.h"

#include <stddef.h>
#include <string.h>

#include "engine_shadowhook.h"
#include "log.h"

#if defined(__aarch64__) || defined(__arm__)
#include <shadowhook.h>
#define CARAMEL_PROBE 1
#endif

namespace caramel {
namespace {

constexpr int kMaxProbeSlots = 16;

struct ProbeState {
  int slot;
  void* address;
  void* stub;
  int max_hits;
  unsigned long long hits;
  const void* context;
};

ProbeState g_probes[kMaxProbeSlots];
int g_probe_count = 0;
ProbeHitFn g_hit_callback = nullptr;

#ifdef CARAMEL_PROBE
// The draw hook. `long` rather than void for the return: whatever the original
// returns in x0 is handed straight back, and a void function ignores it.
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
#endif

ProbeState* find_slot(int slot) {
  for (int index = 0; index < g_probe_count; index += 1) {
    if (g_probes[index].slot == slot) {
      return &g_probes[index];
    }
  }
  return nullptr;
}

#ifdef CARAMEL_PROBE
// Runs before the slot's own instructions, with the caller's registers still in
// place. Reading them is all this does; the original then runs untouched.
void intercept(shadowhook_cpu_context_t* context, void* data) {
  ProbeState* state = static_cast<ProbeState*>(data);
  if (state == nullptr || context == nullptr) {
    return;
  }
  state->hits += 1;
  if (state->hits == 1) {
    state->context = reinterpret_cast<const void*>(context->regs[0]);
  }
  if (g_hit_callback != nullptr) {
    g_hit_callback(state->slot, reinterpret_cast<void*>(context->regs[0]),
                   reinterpret_cast<void*>(context->regs[1]));
  }
  if (state->max_hits >= 0 && state->hits > static_cast<unsigned long long>(state->max_hits)) {
    return;
  }
  logf(Level::kInfo,
       "probe slot %d hit %llu: this=%p x1=%p x2=%p x3=%p s0=%.3f s1=%.3f s2=%.3f s3=%.3f",
       state->slot, state->hits, reinterpret_cast<const void*>(context->regs[0]),
       reinterpret_cast<const void*>(context->regs[1]),
       reinterpret_cast<const void*>(context->regs[2]),
       reinterpret_cast<const void*>(context->regs[3]),
       static_cast<double>(context->vregs[0].s[0]), static_cast<double>(context->vregs[0].s[1]),
       static_cast<double>(context->vregs[0].s[2]), static_cast<double>(context->vregs[0].s[3]));
}
#endif

}  // namespace

void probe_set_hit_callback(ProbeHitFn callback) { g_hit_callback = callback; }

int probe_install(const ProbeTarget* targets, int count, int max_hits) {
#ifdef CARAMEL_PROBE
  if (targets == nullptr || count <= 0) {
    return 0;
  }
  int installed = 0;
  for (int index = 0; index < count && g_probe_count < kMaxProbeSlots; index += 1) {
    ProbeState& state = g_probes[g_probe_count];
    memset(&state, 0, sizeof(state));
    state.slot = targets[index].slot;
    state.address = targets[index].address;
    state.max_hits = max_hits;
    void* stub = shadowhook_intercept_func_addr(state.address, intercept, &state,
                                                SHADOWHOOK_INTERCEPT_WITH_FPSIMD_READ_ONLY, nullptr);
    if (stub == nullptr) {
      logf(Level::kError, "probe slot %d: intercepting %p failed (%d: %s)", state.slot,
           state.address, shadowhook_get_errno(), shadowhook_to_errmsg(shadowhook_get_errno()));
      continue;
    }
    state.stub = stub;
    g_probe_count += 1;
    installed += 1;
    logf(Level::kInfo, "probe slot %d: watching %p", state.slot, state.address);
  }
  return installed;
#else
  (void)targets;
  (void)count;
  (void)max_hits;
  return 0;
#endif
}

void probe_uninstall() {
#ifdef CARAMEL_PROBE
  for (int index = 0; index < g_probe_count; index += 1) {
    if (g_probes[index].stub != nullptr) {
      shadowhook_unintercept(g_probes[index].stub);
    }
  }
#endif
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
#ifdef CARAMEL_PROBE
  if (address == nullptr || on_flush == nullptr) {
    return nullptr;
  }
  if (g_flush_stub != nullptr) {
    return g_flush_stub;
  }
  g_flush_callback = on_flush;
  void* original = nullptr;
  void* stub = shadowhook_hook_sym_addr(address, reinterpret_cast<void*>(&flush_replacement),
                                        &original);
  if (stub == nullptr || original == nullptr) {
    logf(Level::kError, "flush hook: replacing %p failed (%d: %s)", address,
         shadowhook_get_errno(), shadowhook_to_errmsg(shadowhook_get_errno()));
    g_flush_callback = nullptr;
    return nullptr;
  }
  g_flush_orig = reinterpret_cast<FlushFn>(original);
  g_flush_stub = stub;
  return stub;
#else
  (void)address;
  (void)on_flush;
  return nullptr;
#endif
}

void flush_hook_uninstall() {
#ifdef CARAMEL_PROBE
  if (g_flush_stub != nullptr) {
    shadowhook_unhook(g_flush_stub);
  }
#endif
  g_flush_stub = nullptr;
  g_flush_orig = nullptr;
  g_flush_callback = nullptr;
}

}  // namespace caramel
