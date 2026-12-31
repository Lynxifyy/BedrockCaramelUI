#pragma once

// Colour maths for the RGB theme: everything in 0..1 floats, handed to GL as
// vertex colours. A port of src/rgb.js so the native mod paints the same skin.

namespace caramel {

struct Rgb {
  float r, g, b;
};

struct Rgba {
  float r, g, b, a;
};

float clamp01(float value);
Rgb hsv_to_rgb(float hue, float saturation, float value);
Rgb rainbow(int index, int count, float time_seconds, float speed, float saturation);
Rgba rgba_of(Rgb color, float alpha);
Rgb mix(Rgb left, Rgb right, float amount);
Rgb shade(Rgb color, float factor);

/** Bright edge, dark body, travelling sheen: the three stops of a panel. */
void panel_gradient(float hue, float time_seconds, float sheen_speed, Rgb* top, Rgb* middle,
                    Rgb* bottom);

}  // namespace caramel
