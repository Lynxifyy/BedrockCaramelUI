#pragma once

#include "theme.h"

// Where everything goes, as fractions of the viewport — a port of src/layout.js.
//
// The overlay draws over the vanilla main menu, so the geometry is expressed in
// fractions taken from the shipped 26.60 menu (297 px wide buttons, 62 tall, 12
// apart, first row at y=478 of 720). Fractions keep that alignment at any
// resolution or GUI scale.

namespace caramel {

struct Rect {
  float x, y, w, h;
};

struct ButtonLayout {
  Rect rect;
  const char* label;
  float pixel;
  int index;
};

struct MenuLayout {
  float width, height;
  Rect title;
  const char* title_text;
  float title_pixel;
  ButtonLayout buttons[kMaxButtons];
  int button_count;
  Rect stripe;
  float footer_x, footer_y;
  const char* footer_text;
  float footer_pixel;
};

/**
 * Computes every rectangle the menu skin draws.
 *
 * False when the viewport is unusable, so a bogus surface size can never turn
 * into NaN geometry that GL then draws all over the screen.
 */
bool menu_layout(MenuLayout* out, float width, float height, const Theme& theme);

struct BadgeLayout {
  Rect rect;
  const char* title;
  char subtitle[80];
  float pixel;
};

/**
 * The corner badge: proof the overlay is alive, plus the route that was last
 * matched — which is what has to go in `detect.menuRoutes` for the full skin.
 */
bool badge_layout(BadgeLayout* out, float width, float height, const char* route);

}  // namespace caramel
