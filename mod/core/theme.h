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
   * Off, and it stays off until the profile knows which MinecraftUIRenderContext
   * slot is fillRectangle: the recorded slots carry inferred shapes, not names,
   * so guessing would mean calling an arbitrary function through a vtable with
   * the game's own context. See docs/NATIVE.md.
   */
  bool ui_api_draw;
};

void theme_defaults(Theme* out);

/** Loads `path` over the defaults; false when the file cannot be read. */
bool theme_load(Theme* out, const char* path);

/** One `key = value` line applied to `theme`; false when the key is unknown. */
bool theme_apply(Theme* theme, const char* key, const char* value);

}  // namespace caramel
