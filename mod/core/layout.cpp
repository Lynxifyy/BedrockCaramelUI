#include "layout.h"

#include <stdio.h>
#include <string.h>

namespace caramel {
namespace {

Rect clamp_rect(Rect rect, float width, float height) {
  Rect out = rect;
  if (out.w > width) {
    out.w = width;
  }
  if (out.h > height) {
    out.h = height;
  }
  if (out.w < 1) {
    out.w = 1;
  }
  if (out.h < 1) {
    out.h = 1;
  }
  if (out.x < 0) {
    out.x = 0;
  }
  if (out.y < 0) {
    out.y = 0;
  }
  if (out.x > width - out.w) {
    out.x = width - out.w;
  }
  if (out.y > height - out.h) {
    out.y = height - out.h;
  }
  return out;
}

Rect centered(float center_x, float center_y, float width, float height, float viewport_width,
              float viewport_height) {
  Rect rect;
  rect.x = center_x * viewport_width - width / 2;
  rect.y = center_y * viewport_height - height / 2;
  rect.w = width;
  rect.h = height;
  return clamp_rect(rect, viewport_width, viewport_height);
}

float maxf(float left, float right) { return left > right ? left : right; }

}  // namespace

bool menu_layout(MenuLayout* out, float width, float height, const Theme& theme) {
  if (out == nullptr || !(width >= 32) || !(height >= 32)) {
    return false;
  }
  *out = MenuLayout{};
  out->width = width;
  out->height = height;

  out->title = centered(theme.title.center_x, theme.title.center_y, theme.title.width * width,
                        theme.title.height * height, width, height);
  out->title_text = theme.title.text;
  out->title_pixel = theme.title.pixel * height;

  const float button_width = theme.buttons.width * width;
  const float button_height = theme.buttons.height * height;
  const float gap = theme.buttons.gap * height;
  const int count = theme.buttons.count > kMaxButtons ? kMaxButtons : theme.buttons.count;
  const float stack_height =
      static_cast<float>(count) * button_height + maxf(0, static_cast<float>(count - 1)) * gap;

  // `top` is the preferred first row; when the stack would run off the bottom of
  // the screen (short or wide viewports) the whole stack moves up.
  float stack_top = theme.buttons.top * height;
  const float bottom_limit = height * 0.985f;
  if (stack_top + stack_height > bottom_limit) {
    stack_top = bottom_limit - stack_height;
  }
  if (stack_top < 0) {
    stack_top = 0;
  }

  out->button_count = count;
  for (int index = 0; index < count; index += 1) {
    const float top = stack_top + static_cast<float>(index) * (button_height + gap);
    Rect rect;
    rect.x = theme.buttons.center_x * width - button_width / 2;
    rect.y = top;
    rect.w = button_width;
    rect.h = button_height;
    out->buttons[index].rect = clamp_rect(rect, width, height);
    out->buttons[index].label = theme.buttons.labels[index];
    out->buttons[index].pixel = theme.buttons.pixel * height;
    out->buttons[index].index = index;
  }

  const float stripe_height = maxf(1, theme.stripe.height * height);
  const float stripe_y = out->title.y + out->title.h + maxf(2, height * 0.014f);
  const float footer_y = stripe_y + stripe_height + maxf(4, height * 0.030f);
  out->stripe.x = out->title.x;
  out->stripe.y = maxf(0, stripe_y);
  out->stripe.w = out->title.w;
  out->stripe.h = stripe_height;
  out->footer_x = theme.footer.center_x * width;
  out->footer_y = maxf(0, footer_y);
  out->footer_text = theme.footer.text;
  out->footer_pixel = theme.footer.pixel * height;
  return true;
}

bool badge_layout(BadgeLayout* out, float width, float height, const char* route) {
  if (out == nullptr || !(width >= 32) || !(height >= 32)) {
    return false;
  }
  *out = BadgeLayout{};
  const float scale = height / 720;
  const float w = width * 0.34f < 260 * scale ? width * 0.34f : 260 * scale;
  const float h = height * 0.062f < 46 * scale ? height * 0.062f : 46 * scale;
  out->rect.x = width * 0.012f;
  out->rect.y = height * 0.895f - h;
  out->rect.w = w;
  out->rect.h = h;
  out->title = "CARAMEL UI";
  snprintf(out->subtitle, sizeof(out->subtitle), "route: %s",
           route == nullptr ? "?" : route);
  const float pixel = h * 0.26f;
  out->pixel = pixel < 1 ? 1 : pixel;
  return true;
}

}  // namespace caramel
