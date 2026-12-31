#include "color.h"

namespace caramel {
namespace {

float wrap01(float value) {
  float wrapped = value - static_cast<float>(static_cast<int>(value));
  if (wrapped < 0) {
    wrapped += 1;
  }
  return wrapped;
}

}  // namespace

float clamp01(float value) {
  if (!(value > 0)) {  // also catches NaN
    return 0;
  }
  return value > 1 ? 1 : value;
}

Rgb hsv_to_rgb(float hue, float saturation, float value) {
  const float h = wrap01(hue);
  const float s = clamp01(saturation);
  const float v = clamp01(value);
  const float sector = h * 6;
  const int index = static_cast<int>(sector) % 6;
  const float fraction = sector - static_cast<float>(static_cast<int>(sector));
  const float p = v * (1 - s);
  const float q = v * (1 - s * fraction);
  const float t = v * (1 - s * (1 - fraction));
  switch (index) {
    case 0:
      return {v, t, p};
    case 1:
      return {q, v, p};
    case 2:
      return {p, v, t};
    case 3:
      return {p, q, v};
    case 4:
      return {t, p, v};
    default:
      return {v, p, q};
  }
}

Rgb rainbow(int index, int count, float time_seconds, float speed, float saturation) {
  const int steps = count > 0 ? count : 1;
  const float hue = static_cast<float>(index) / static_cast<float>(steps) + time_seconds * speed;
  return hsv_to_rgb(hue, saturation, 1);
}

Rgba rgba_of(Rgb color, float alpha) {
  return {clamp01(color.r), clamp01(color.g), clamp01(color.b), clamp01(alpha)};
}

Rgb mix(Rgb left, Rgb right, float amount) {
  const float t = clamp01(amount);
  return {left.r + (right.r - left.r) * t, left.g + (right.g - left.g) * t,
          left.b + (right.b - left.b) * t};
}

Rgb shade(Rgb color, float factor) {
  if (factor <= 1) {
    return {color.r * factor, color.g * factor, color.b * factor};
  }
  const float boost = factor - 1;
  return {color.r + (1 - color.r) * boost, color.g + (1 - color.g) * boost,
          color.b + (1 - color.b) * boost};
}

void panel_gradient(float hue, float time_seconds, float sheen_speed, Rgb* top, Rgb* middle,
                    Rgb* bottom) {
  const Rgb bright = hsv_to_rgb(hue, 0.85f, 0.98f);
  const Rgb body = hsv_to_rgb(hue + 0.02f, 0.82f, 0.66f);
  const Rgb dark = hsv_to_rgb(hue + 0.04f, 0.78f, 0.42f);
  const float sheen = wrap01(time_seconds * sheen_speed);
  const Rgb glint = hsv_to_rgb(hue + sheen * 0.5f, 0.35f, 1);
  *top = mix(bright, glint, 0.35f);
  *middle = body;
  *bottom = mix(dark, glint, 0.15f);
}

}  // namespace caramel
