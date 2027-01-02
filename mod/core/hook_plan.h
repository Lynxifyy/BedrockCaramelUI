#pragma once

#include "memory.h"
#include "profiles.h"

// Installing an inline hook, with the rule that a target is verified first.
//
// The engine is an interface so the decision logic here is testable on a host
// with a fake engine: the part that is mine to get right is "verify the bytes,
// never hook what you did not verify, report what happened", and the part that
// is the engine's is the trampoline.

namespace caramel {

struct HookEngine {
  void* ctx;
  /**
   * Replaces `target`'s prologue with a jump to `replacement`.
   *
   * Returns a handle (nullptr when the engine could not hook) and reports the
   * address to call for the original through `trampoline_out`. Those are two
   * different things: the engine hands back both.
   */
  void* (*install)(void* ctx, void* target, void* replacement, void** trampoline_out);
  /** Undoes `install`; true when the bytes are back. */
  bool (*remove)(void* ctx, void* handle);
};

enum class HookOutcome {
  kRefused,       // the bytes did not match: nothing was touched
  kInstalled,     // the engine hooked it
  kEngineFailed,  // verified, but the engine could not hook it
};

/**
 * Verifies `target`, then hooks it.
 *
 * `trampoline_out` receives the address of the original function, so the
 * replacement can call through; `handle_out` receives the engine's handle, which
 * is what `remove` takes. Both are left untouched unless the outcome is
 * kInstalled.
 */
HookOutcome install_verified(const HookEngine& engine, const Reader& reader, const Target& target,
                             void* replacement, void** trampoline_out, void** handle_out);

/**
 * Hooks a symbol that was resolved by name rather than at a recorded RVA.
 *
 * `dlsym` is the verification available for an export: it either finds the
 * symbol the loader itself would call or it does not. No signature is compared,
 * because a profile only records bytes for the slots it knows, and inventing a
 * pattern for someone else's export would be worse than saying plainly that
 * there is none.
 */
HookOutcome install_export(const HookEngine& engine, const Target& target, void* replacement,
                           void** trampoline_out, void** handle_out);

const char* outcome_name(HookOutcome outcome);

}  // namespace caramel
