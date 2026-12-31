#pragma once

// The gate in front of `draw.ui_api`.
//
// Calling a MinecraftUIRenderContext slot means calling an arbitrary function
// through the game's own vtable with the game's own context object: a wrong
// index is not a bad drawing, it is a segfault inside the game. So three things
// must agree before a single call is made:
//
//   1. the build is in the generated slot map (offsets/ui-slot-map-*.json ->
//      mod/core/ui_slot_map.h), which is produced from the real library;
//   2. the slot index configured by hand is the index the map names for that
//      function — a guess that disagrees with the map is refused, not used;
//   3. that slot has been confirmed by a probe run, not merely inferred from the
//      argument shape.
//
// The gate is pure: it makes no calls and touches nothing but its inputs.

#include "theme.h"
#include "ui_slot_map.h"

namespace caramel {

enum class GateReason {
  kAllowed,
  kDisabled,
  kBuildNotInMap,
  kSlotUnset,
  kSlotNotInMap,
  kSlotMismatch,
  kSlotNotConfirmed,
};

struct GateDecision {
  bool allowed;
  GateReason reason;
  const char* detail;  // the function name, or what was missing
};

/** The map entry for `version` and `name`, or null. */
const UiSlot* ui_slot_find(const char* version, const char* name);

/** Evaluates the gate for the configured theme and the selected build. */
GateDecision ui_gate_evaluate(const Theme::UiApi& ui_api, const char* version);

/**
 * The three indices a call would actually use, once the gate has passed.
 *
 * A configured index of -1 means "use the map's index for this build": the map
 * is the only thing that may choose an index, so auto is as strict as typing the
 * number, and it survives a build whose indices moved by one. A configured index
 * that disagrees with the map is still refused.
 */
struct UiResolved {
  bool allowed;
  GateReason reason;
  int fill_slot;
  int text_slot;
  int flush_slot;
};

UiResolved ui_gate_resolve(const Theme::UiApi& ui_api, const char* version);

/** A short reason, for the log line that explains a refusal. */
const char* gate_reason_text(GateReason reason);

}  // namespace caramel
