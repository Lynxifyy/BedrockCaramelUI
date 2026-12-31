#include "ui_gate.h"

#include <string.h>

namespace caramel {
namespace {

struct Wanted {
  const char* name;
  int slot;
};

bool confirmed_contains(const Theme::UiApi& ui_api, int slot) {
  for (int index = 0; index < ui_api.confirmed_count; index += 1) {
    if (ui_api.confirmed[index] == slot) {
      return true;
    }
  }
  return false;
}

GateDecision refuse(GateReason reason, const char* detail) {
  GateDecision decision;
  decision.allowed = false;
  decision.reason = reason;
  decision.detail = detail;
  return decision;
}

}  // namespace

const UiSlot* ui_slot_find(const char* version, const char* name) {
  if (version == nullptr || name == nullptr) {
    return nullptr;
  }
  for (int index = 0; index < kUiSlotCount; index += 1) {
    const UiSlot& entry = kUiSlots[index];
    if (strcmp(entry.version, version) == 0 && strcmp(entry.name, name) == 0) {
      return &entry;
    }
  }
  return nullptr;
}

GateDecision ui_gate_evaluate(const Theme::UiApi& ui_api, const char* version) {
  if (!ui_api.enabled) {
    return refuse(GateReason::kDisabled, "draw.ui_api is off");
  }
  if (version == nullptr) {
    return refuse(GateReason::kBuildNotInMap, "no build selected");
  }
  const Wanted wanted[3] = {{"fillRectangle", ui_api.fill_slot},
                            {"drawText", ui_api.text_slot},
                            {"flushImages", ui_api.flush_slot}};
  for (const Wanted& item : wanted) {
    if (item.slot < 0) {
      return refuse(GateReason::kSlotUnset, item.name);
    }
    const UiSlot* entry = ui_slot_find(version, item.name);
    if (entry == nullptr) {
      return refuse(GateReason::kSlotNotInMap, item.name);
    }
    if (entry->slot != item.slot) {
      return refuse(GateReason::kSlotMismatch, item.name);
    }
    if (!confirmed_contains(ui_api, item.slot)) {
      return refuse(GateReason::kSlotNotConfirmed, item.name);
    }
  }
  GateDecision decision;
  decision.allowed = true;
  decision.reason = GateReason::kAllowed;
  decision.detail = "all three slots are in the map, match it, and are confirmed";
  return decision;
}

const char* gate_reason_text(GateReason reason) {
  switch (reason) {
    case GateReason::kAllowed:
      return "allowed";
    case GateReason::kDisabled:
      return "draw.ui_api is off";
    case GateReason::kBuildNotInMap:
      return "this build is not in the generated slot map";
    case GateReason::kSlotUnset:
      return "a slot index is not configured";
    case GateReason::kSlotNotInMap:
      return "the generated slot map does not name this function";
    case GateReason::kSlotMismatch:
      return "the configured index disagrees with the generated slot map";
    case GateReason::kSlotNotConfirmed:
      return "no probe run has confirmed this slot";
  }
  return "unknown";
}

}  // namespace caramel
