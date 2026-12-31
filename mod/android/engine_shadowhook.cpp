#include "engine_shadowhook.h"

#include <stdint.h>

#include "log.h"
#include "shadowhook.h"

namespace caramel {
namespace {

void* install(void*, void* target, void* replacement, void** trampoline_out) {
  if (target == nullptr || replacement == nullptr) {
    return nullptr;
  }
  void* original = nullptr;
  // shadowhook_hook_sym_addr resolves through the address it is given, which is
  // what an RVA-derived target is; the "sym" variants are the right ones here.
  void* stub = shadowhook_hook_sym_addr(target, replacement, &original);
  if (stub == nullptr) {
    logf(Level::kError, "shadowhook refused to hook %p (errno %d)", target,
         shadowhook_get_errno());
    return nullptr;
  }
  if (trampoline_out != nullptr) {
    *trampoline_out = original;
  }
  return stub;
}

bool remove(void*, void* handle) {
  if (handle == nullptr) {
    return false;
  }
  return shadowhook_unhook(handle) == 0;
}

}  // namespace

HookEngine shadowhook_engine(bool debuggable) {
  // Shared mode: the same bytes hooked from this library and, later, from another
  // are coordinated instead of fighting over the prologue. Failure here is not
  // fatal to report — install() will say so per hook — but it usually means the
  // process is already broken, so it is logged loudly.
  const int result = shadowhook_init(SHADOWHOOK_MODE_SHARED, debuggable);
  if (result != 0) {
    logf(Level::kError, "shadowhook_init failed: %d (errno %d)", result, shadowhook_get_errno());
  } else {
    logf(Level::kInfo, "shadowhook %s initialised", shadowhook_get_version());
  }
  HookEngine engine{};
  engine.ctx = nullptr;
  engine.install = install;
  engine.remove = remove;
  return engine;
}

void shadowhook_shutdown() {
  // Nothing to iterate here: every stub is unhooked through the handle the mod
  // kept, and ShadowHook frees its own bookkeeping with the process.
}

}  // namespace caramel
