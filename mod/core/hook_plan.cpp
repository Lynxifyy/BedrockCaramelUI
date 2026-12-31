#include "hook_plan.h"

#include "log.h"

namespace caramel {

const char* outcome_name(HookOutcome outcome) {
  switch (outcome) {
    case HookOutcome::kInstalled:
      return "installed";
    case HookOutcome::kEngineFailed:
      return "engine failed";
    default:
      return "refused";
  }
}

HookOutcome install_export(const HookEngine& engine, const Target& target, void* replacement,
                           void** trampoline_out, void** handle_out) {
  if (engine.install == nullptr || replacement == nullptr || target.address == nullptr) {
    return HookOutcome::kEngineFailed;
  }
  void* trampoline = nullptr;
  void* handle = engine.install(engine.ctx, const_cast<void*>(target.address), replacement,
                                &trampoline);
  if (handle == nullptr) {
    logf(Level::kError, "%s: could not hook the export at %p", target.name, target.address);
    return HookOutcome::kEngineFailed;
  }
  logf(Level::kInfo, "%s: hooked the export at %p (trampoline %p)", target.name, target.address,
       trampoline);
  if (trampoline_out != nullptr) {
    *trampoline_out = trampoline;
  }
  if (handle_out != nullptr) {
    *handle_out = handle;
  }
  return HookOutcome::kInstalled;
}

HookOutcome install_verified(const HookEngine& engine, const Reader& reader, const Target& target,
                             void* replacement, void** trampoline_out, void** handle_out) {
  if (engine.install == nullptr || replacement == nullptr || target.address == nullptr) {
    return HookOutcome::kEngineFailed;
  }
  if (!verify_target(reader, target)) {
    logf(Level::kWarn, "%s: signature mismatch at %p, not hooking", target.name, target.address);
    return HookOutcome::kRefused;
  }
  void* trampoline = nullptr;
  void* handle = engine.install(engine.ctx, const_cast<void*>(target.address), replacement,
                                &trampoline);
  if (handle == nullptr) {
    logf(Level::kError, "%s: verified at %p, but the engine could not hook it", target.name,
         target.address);
    return HookOutcome::kEngineFailed;
  }
  logf(Level::kInfo, "%s: hooked at %p (trampoline %p)", target.name, target.address, trampoline);
  if (trampoline_out != nullptr) {
    *trampoline_out = trampoline;
  }
  if (handle_out != nullptr) {
    *handle_out = handle;
  }
  return HookOutcome::kInstalled;
}

}  // namespace caramel
