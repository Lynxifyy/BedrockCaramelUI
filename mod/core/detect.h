#pragma once

#include "theme.h"

// Decides whether the overlay should draw. Port of src/detect.js.
//
// Two independent signals say "the interface is on screen":
//  * the UI compositor stage renders every frame any interface is visible — classic
//    JSON UI or OreUI, it is the same stage — and
//  * OreUI publishes a route name when a view binds, which says *which* screen it
//    is but only exists while OreUI is driving the UI.
//
// The compositor frame is the gate. The route only refines it, so a build where
// OnReadyForBindings never fires (OreUI off, or a screen OreUI does not own) still
// draws. `detect.override` forces the decision either way.

namespace caramel {

constexpr int kMaxPatterns = 8;
constexpr int kMaxPatternChars = 24;
constexpr int kMaxRoutes = 128;
constexpr int kMaxRouteChars = 64;

enum class Override { kAuto, kOn, kOff };

struct Detector {
  char patterns[kMaxPatterns][kMaxPatternChars];
  int pattern_count;
  float route_ttl_ms;
  float frame_ttl_ms;
  bool fallback_to_ui_frame;
  Override override_mode;

  double last_frame_ms;
  double last_route_ms;
  double last_match_ms;
  bool has_frame;
  bool has_route;
  char last_route[kMaxRouteChars];

  char routes[kMaxRoutes][kMaxRouteChars];
  int route_count;
};

void detector_init(Detector* detector, const Theme& theme);

/** The interface rendered this frame: called from the compositor hook. */
void detector_note_ui_frame(Detector* detector, double now_ms);

/**
 * Called from the OreUI view hook with the strings found on the view. Returns
 * the route that matched the menu patterns, or nullptr.
 */
const char* detector_note_strings(Detector* detector, const char* const* strings, int count,
                                  double now_ms);

/** What put the overlay in (or out of) the menu state. */
enum class MenuSource { kNone, kOverrideOn, kOverrideOff, kRoute, kFrame };

MenuSource detector_menu_source(const Detector& detector, double now_ms);

/** "override-on", "override-off", "route", "frame" or "none", for the log. */
const char* menu_source_name(MenuSource source);

bool detector_is_menu(const Detector& detector, double now_ms);

/** True when `text` contains any menu pattern, case-insensitively. */
bool detect_matches(const Detector& detector, const char* text);

bool detector_set_override(Detector* detector, const char* mode);

}  // namespace caramel
