#pragma once

// The skin's numbers and strings, with the same defaults as payload/config.json.
//
// Configuring a native mod must not require a JSON parser, and it must not
// require rebuilding it either, so `caramel.ini` next to the library overrides
// the defaults: flat `key = value` lines, `#` or `;` for comments. Every key is
// optional; a key that is missing or unreadable keeps its default rather than
// failing the load.

namespace caramel {

constexpr int kMaxButtons = 8;
constexpr int kMaxLabelChars = 32;

struct Theme {
  float speed;
  float saturation;
  float alpha;

  struct Title {
    float center_x, center_y, width, height, pixel;
    char text[kMaxLabelChars];
  } title;

  struct Buttons {
    float center_x, width, height, top, gap, pixel;
    char labels[kMaxButtons][kMaxLabelChars];
    int count;
  } buttons;

  struct Footer {
    float center_x, pixel;
    char text[16];
  } footer;

  struct Stripe {
    float height;
  } stripe;

  bool badge_show;

  struct Detect {
    char override_mode[8];  // auto | on | off
    float route_ttl_ms;
    float frame_ttl_ms;
    bool fallback_to_ui_frame;
  } detect;

  /**
   * Draw with Minecraft's own UI API instead of the GL overlay.
   *
   * `enabled` on its own draws nothing: the gate in ui_gate.cpp also wants all
   * three slot indices named *and* listed in `confirmed`, which only a probe run
   * can justify. A slot index typed in here is a hypothesis, never a licence to
   * call through a vtable.
   */
  struct UiApi {
    bool enabled;
    int fill_slot;
    int text_slot;
    int flush_slot;
    int confirmed[16];
    int confirmed_count;
    // Off by default: the user can decide that a map-matched index is enough.
    // The gate still refuses an index that disagrees with the generated map.
    bool require_probe;
    // Draw a visible test overlay from inside the game's own flush calls.
    bool draw_test;
    float rect[4];   // x1, y1, x2, y2 in UI units
    float color[4];  // r, g, b, a
    char label[32];
  } ui_api;

  /**
   * Pass-through probes: inline interceptors that log a slot's arguments and
   * forward, without the mod ever calling the slot itself.
   */
  struct Probe {
    int slots[16];
    int count;
    int max_hits;
  } probe;
};

void theme_defaults(Theme* out);

/** Loads `path` over the defaults; false when the file cannot be read. */
bool theme_load(Theme* out, const char* path);

/** One `key = value` line applied to `theme`; false when the key is unknown. */
bool theme_apply(Theme* theme, const char* key, const char* value);

}  // namespace caramel
