#pragma once

#include "hook_plan.h"

namespace caramel {

/**
 * A HookEngine backed by ShadowHook (bytedance/android-inline-hook).
 *
 * ShadowHook is compiled into this library rather than loaded beside it: a
 * preload-native package holds one .so, and a second one would be a second
 * library for the launcher to stage. It handles what writing a trampoline by
 * hand does not: ARM64 BTI/PAC, thumb/ARM interworking, and restoring bytes.
 *
 * `debuggable` mirrors whether the app is debuggable (ShadowHook saves more
 * state for debugger unwinding when it is).
 */
HookEngine shadowhook_engine(bool debuggable);

/** Releases what ShadowHook allocated for every hook still installed. */
void shadowhook_shutdown();

}  // namespace caramel
