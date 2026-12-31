#include "scene.h"

#include <string.h>

#include "font.h"

namespace caramel {
namespace {

Rgba black(float alpha) { return {0, 0, 0, alpha}; }

Rgba rainbow_rgba(int index, int count, float time_seconds, float speed, float saturation,
                  float alpha) {
  return rgba_of(rainbow(index, count, time_seconds, speed, saturation), alpha);
}

}  // namespace

void batch_init(Batch* batch, Vertex* storage, int capacity) {
  if (batch == nullptr) {
    return;
  }
  batch->data = storage;
  batch->count = 0;
  batch->capacity = capacity;
  batch->overflow = false;
}

void batch_quad(Batch* batch, const float corners[4][2], const Rgba colours[4],
                const float uv[4][2]) {
  if (batch == nullptr || batch->data == nullptr) {
    return;
  }
  if (batch->count + 6 > batch->capacity) {
    batch->overflow = true;
    return;
  }
  static const int order[6] = {0, 1, 2, 0, 2, 3};
  for (int index = 0; index < 6; index += 1) {
    const int corner = order[index];
    Vertex& vertex = batch->data[batch->count];
    vertex.x = corners[corner][0];
    vertex.y = corners[corner][1];
    vertex.r = colours[corner].r;
    vertex.g = colours[corner].g;
    vertex.b = colours[corner].b;
    vertex.a = colours[corner].a;
    vertex.u = uv[corner][0];
    vertex.v = uv[corner][1];
    batch->count += 1;
  }
}

void batch_rect(Batch* batch, Rect rect, Rgba top, Rgba bottom) {
  const float left = rect.x;
  const float right = rect.x + rect.w;
  const float upper = rect.y;
  const float lower = rect.y + rect.h;
  const float corners[4][2] = {{left, upper}, {right, upper}, {right, lower}, {left, lower}};
  const Rgba colours[4] = {top, top, bottom, bottom};
  const float uv[4][2] = {{0, 0}, {0, 0}, {0, 0}, {0, 0}};
  batch_quad(batch, corners, colours, uv);
}

int batch_text(Batch* batch, const char* text, const TextOptions& options, float time_seconds) {
  if (text == nullptr) {
    return 0;
  }
  const float cell = static_cast<float>(kGlyphWidth) * options.pixel_size;
  const float glyph_height = static_cast<float>(kGlyphHeight) * options.pixel_size;
  int length = 0;
  for (const unsigned char* cursor = reinterpret_cast<const unsigned char*>(text); *cursor != 0;
       cursor += 1) {
    if ((*cursor & 0xc0) != 0x80) {
      length += 1;
    }
  }
  float x = options.align_left ? options.left : options.center_x - (static_cast<float>(length) * cell) / 2;
  const float top = options.center_y - glyph_height / 2 + options.offset_y;
  int added = 0;
  for (const unsigned char* cursor = reinterpret_cast<const unsigned char*>(text); *cursor != 0;
       cursor += 1) {
    if ((*cursor & 0xc0) == 0x80) {
      continue;  // continuation byte: the glyph was added with its lead byte
    }
    float u0, v0, u1, v1;
    font_glyph_uv(*cursor, &u0, &v0, &u1, &v1);
    const Rgba tint = options.tinted ? rainbow_rgba(added, length, time_seconds, options.tint_speed,
                                                    options.tint_saturation, options.colour.a)
                                     : options.colour;
    const float corners[4][2] = {{x, top}, {x + cell, top}, {x + cell, top + glyph_height},
                                 {x, top + glyph_height}};
    const Rgba colours[4] = {tint, tint, tint, tint};
    const float uv[4][2] = {{u0, v0}, {u1, v0}, {u1, v1}, {u0, v1}};
    batch_quad(batch, corners, colours, uv);
    x += cell;
    added += 1;
  }
  return added;
}

int batch_shadowed_text(Batch* batch, const char* text, const TextOptions& options,
                        float time_seconds) {
  TextOptions shadow = options;
  shadow.colour = black(0.55f);
  shadow.tinted = false;
  shadow.offset_y = options.offset_y + options.pixel_size * 0.14f * 8;
  batch_text(batch, text, shadow, time_seconds);
  return batch_text(batch, text, options, time_seconds);
}

void scene_menu(Batch* solid, Batch* glyphs, const MenuLayout& layout, const Theme& theme,
                float time_seconds) {
  const float alpha = theme.alpha;
  const float speed = theme.speed;
  const float saturation = theme.saturation;

  // Title banner: covers the vanilla logo, so the menu reads as ours.
  const float drop = layout.title.h * 0.06f > 3 ? layout.title.h * 0.06f : 3;
  batch_rect(solid, Rect{layout.title.x + drop, layout.title.y + drop, layout.title.w,
                         layout.title.h},
             black(0.45f), black(0.45f));

  // A rainbow banner rather than one flat fill: vertical slices, each with its
  // own hue and its own top-to-bottom ramp.
  const float slice_width = layout.title.w / static_cast<float>(kTitleSlices);
  for (int index = 0; index < kTitleSlices; index += 1) {
    const float hue = static_cast<float>(index) / static_cast<float>(kTitleSlices) + 0.62f +
                      time_seconds * speed;
    Rgb top, middle, bottom;
    panel_gradient(hue, time_seconds, 0.2f, &top, &middle, &bottom);
    batch_rect(solid,
               Rect{layout.title.x + static_cast<float>(index) * slice_width, layout.title.y,
                    slice_width + 1, layout.title.h},
               rgba_of(top, alpha), rgba_of(bottom, alpha));
  }
  const float border = layout.title.h * 0.08f > 1 ? layout.title.h * 0.08f : 1;
  const Rgba top_border = rainbow_rgba(0, 2, time_seconds, speed, saturation, 1);
  const Rgba bottom_border = rainbow_rgba(1, 2, time_seconds, speed, saturation, 1);
  batch_rect(solid, Rect{layout.title.x, layout.title.y, layout.title.w, border}, top_border,
             top_border);
  batch_rect(solid,
             Rect{layout.title.x, layout.title.y + layout.title.h - border, layout.title.w, border},
             bottom_border, bottom_border);

  TextOptions title_text{};
  title_text.center_x = layout.title.x + layout.title.w / 2;
  title_text.center_y = layout.title.y + layout.title.h / 2;
  title_text.pixel_size =
      font_fit_pixel_size(layout.title_text, layout.title.w * 0.86f, layout.title_pixel);
  title_text.colour = {1, 1, 1, 1};
  title_text.tinted = true;
  title_text.tint_speed = speed;
  title_text.tint_saturation = 0.95f;
  batch_shadowed_text(glyphs, layout.title_text, title_text, time_seconds);

  // Rainbow stripe under the title.
  const float stripe_slice = layout.stripe.w / static_cast<float>(kStripeSlices);
  for (int index = 0; index < kStripeSlices; index += 1) {
    const Rgb colour = rainbow(index, kStripeSlices, time_seconds, speed, saturation);
    batch_rect(solid,
               Rect{layout.stripe.x + static_cast<float>(index) * stripe_slice, layout.stripe.y,
                    stripe_slice + 1, layout.stripe.h},
               rgba_of(colour, 1), rgba_of(shade(colour, 0.7f), 1));
  }

  // Buttons: one panel each, two accent bars and a per-button hue.
  for (int index = 0; index < layout.button_count; index += 1) {
    const ButtonLayout& button = layout.buttons[index];
    const Rect rect = button.rect;
    const float count = static_cast<float>(layout.button_count > 0 ? layout.button_count : 1);
    const float hue = 0.05f + static_cast<float>(index) / count * 0.85f + time_seconds * speed;
    Rgb top, middle, bottom;
    panel_gradient(hue, time_seconds, 0.35f, &top, &middle, &bottom);
    batch_rect(solid, rect, rgba_of(top, alpha), rgba_of(bottom, alpha));

    const Rgba accent = rainbow_rgba(index, layout.button_count, time_seconds, speed, saturation, 1);
    const float accent_width = rect.w * 0.012f > 2 ? rect.w * 0.012f : 2;
    const Rgb accent_rgb = {accent.r, accent.g, accent.b};
    batch_rect(solid, Rect{rect.x, rect.y, accent_width, rect.h}, accent,
               rgba_of(shade(accent_rgb, 0.6f), 1));
    batch_rect(solid, Rect{rect.x + rect.w - accent_width, rect.y, accent_width, rect.h}, accent,
               rgba_of(shade(accent_rgb, 0.6f), 1));

    // Bevel: a bright top edge and a dark bottom edge make the panel read as a button.
    const float bevel = rect.h * 0.05f > 1 ? rect.h * 0.05f : 1;
    const Rgba glow = rgba_of(shade(top, 1.35f), 0.9f);
    batch_rect(solid, Rect{rect.x, rect.y, rect.w, bevel}, glow,
               rgba_of(shade(top, 1.35f), 0.5f));
    batch_rect(solid, Rect{rect.x, rect.y + rect.h - bevel, rect.w, bevel}, black(0.35f),
               black(0.35f));

    TextOptions label{};
    label.center_x = rect.x + rect.w / 2;
    label.center_y = rect.y + rect.h / 2;
    label.pixel_size = font_fit_pixel_size(button.label, rect.w * 0.7f, button.pixel);
    label.colour = {1, 1, 1, 0.98f};
    batch_shadowed_text(glyphs, button.label, label, time_seconds);
  }

  // Footer: the RGB badge text.
  TextOptions footer{};
  footer.center_x = layout.footer_x;
  footer.center_y = layout.footer_y;
  footer.pixel_size = font_fit_pixel_size(layout.footer_text, layout.width * 0.4f, layout.footer_pixel);
  footer.colour = {1, 1, 1, 0.9f};
  footer.tinted = true;
  footer.tint_speed = speed;
  footer.tint_saturation = 1;
  batch_shadowed_text(glyphs, layout.footer_text, footer, time_seconds);
}

void scene_badge(Batch* solid, Batch* glyphs, const BadgeLayout& badge, const Theme& theme,
                 float time_seconds) {
  Rgb top, middle, bottom;
  panel_gradient(0.08f + time_seconds * theme.speed, time_seconds, 0.3f, &top, &middle, &bottom);
  batch_rect(solid, badge.rect, rgba_of(top, 0.85f), rgba_of(bottom, 0.85f));

  const float inner_width = badge.rect.w * 0.02f > 2 ? badge.rect.w * 0.02f : 2;
  const Rgba accent = rainbow_rgba(0, 3, time_seconds, theme.speed, 1, 1);
  const Rgb accent_rgb = {accent.r, accent.g, accent.b};
  batch_rect(solid, Rect{badge.rect.x, badge.rect.y, inner_width, badge.rect.h}, accent,
             rgba_of(shade(accent_rgb, 0.5f), 1));

  TextOptions title{};
  title.align_left = true;
  title.left = badge.rect.x + inner_width + badge.pixel * 2;
  title.center_y = badge.rect.y + badge.rect.h * 0.34f;
  title.pixel_size = badge.pixel;
  title.colour = {1, 1, 1, 1};
  title.tinted = true;
  title.tint_speed = theme.speed;
  title.tint_saturation = 1;
  batch_text(glyphs, badge.title, title, time_seconds);

  TextOptions subtitle{};
  subtitle.align_left = true;
  subtitle.left = badge.rect.x + inner_width + badge.pixel * 2;
  subtitle.center_y = badge.rect.y + badge.rect.h * 0.72f;
  subtitle.pixel_size = badge.pixel * 0.62f;
  subtitle.colour = {1, 1, 1, 0.75f};
  batch_text(glyphs, badge.subtitle, subtitle, time_seconds);
}

}  // namespace caramel
