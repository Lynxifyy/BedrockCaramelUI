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

UiResolved ui_gate_resolve(const Theme::UiApi& ui_api, const char* version) {
  UiResolved out{};
  out.fill_slot = -1;
  out.text_slot = -1;
  out.flush_slot = -1;
  const Wanted wanted[3] = {{"fillRectangle", ui_api.fill_slot},
                            {"drawText", ui_api.text_slot},
                            {"flushImages", ui_api.flush_slot}};
  int* into[3] = {&out.fill_slot, &out.text_slot, &out.flush_slot};
  out.reason = GateReason::kAllowed;
  if (!ui_api.enabled) {
    out.reason = GateReason::kDisabled;
    return out;
  }
  if (version == nullptr) {
    out.reason = GateReason::kBuildNotInMap;
    return out;
  }
  for (int index = 0; index < 3; index += 1) {
    const UiSlot* entry = ui_slot_find(version, wanted[index].name);
    if (entry == nullptr) {
      out.reason = GateReason::kSlotNotInMap;
      return out;
    }
    // -1 means "whatever the map says": an index never comes from anywhere else.
    if (wanted[index].slot >= 0 && wanted[index].slot != entry->slot) {
      out.reason = GateReason::kSlotMismatch;
      return out;
    }
    if (ui_api.require_probe && !confirmed_contains(ui_api, entry->slot)) {
      out.reason = GateReason::kSlotNotConfirmed;
      return out;
    }
    *into[index] = entry->slot;
  }
  out.allowed = true;
  return out;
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
    const UiSlot* entry = ui_slot_find(version, item.name);
    if (entry == nullptr) {
      return refuse(GateReason::kSlotNotInMap, item.name);
    }
    // -1 is not "unset": it is "the map decides", exactly as in the resolver. A
    // configured index that disagrees with the map is still refused.
    if (item.slot >= 0 && item.slot != entry->slot) {
      return refuse(GateReason::kSlotMismatch, item.name);
    }
    if (ui_api.require_probe && !confirmed_contains(ui_api, entry->slot)) {
      return refuse(GateReason::kSlotNotConfirmed, item.name);
    }
  }
  GateDecision decision;
  decision.allowed = true;
  decision.reason = GateReason::kAllowed;
  decision.detail = ui_api.require_probe
                        ? "all three slots are in the map, match it, and are confirmed"
                        : "all three slots are in the map and match it";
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
