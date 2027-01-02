#pragma once

#include "hook_plan.h"

namespace caramel {

/**
 * A HookEngine that writes the prologue patch and the trampoline itself.
 *
 * No initialisation step, so nothing to fail: `install` either has a relocated
 * trampoline or refuses and says why. ARM64 only — on armeabi-v7a it refuses,
 * because relocating Thumb-2 prologues is a different problem and a wrong
 * relocation crashes the game instead of reporting itself.
 */
HookEngine inline_engine();

/** Nothing to release: each handle frees its own page when it is removed. */
void inline_engine_shutdown();

}  // namespace caramel
