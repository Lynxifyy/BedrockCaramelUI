#pragma once

#include "color.h"
#include "layout.h"
#include "theme.h"

// Turning a frame description into the two vertex batches GL submits.
//
// Pure: no GL, no clock, no globals — the same input gives the same bytes, which
// is what lets the host tests reason about the exact geometry the device draws.

namespace caramel {

struct Vertex {
  float x, y;
  float r, g, b, a;
  float u, v;
};

struct Batch {
  Vertex* data;
  int count;
  int capacity;
  bool overflow;
};

void batch_init(Batch* batch, Vertex* storage, int capacity);

/** A quad with per-corner colours and texture coordinates, wound consistently. */
void batch_quad(Batch* batch, const float corners[4][2], const Rgba colours[4],
                const float uv[4][2]);

/** A rectangle filled with a vertical gradient. */
void batch_rect(Batch* batch, Rect rect, Rgba top, Rgba bottom);

struct TextOptions {
  float center_x;
  float center_y;
  float left;
  float offset_y;
  float pixel_size;
  bool align_left;
  Rgba colour;
  bool tinted;          // rainbow per glyph, for titles and the footer
  float tint_speed;
  float tint_saturation;
};

/** Adds the glyphs of `text`; returns how many were added. */
int batch_text(Batch* batch, const char* text, const TextOptions& options, float time_seconds);

/** `batch_text` with a hard drop shadow, the way the vanilla UI outlines text. */
int batch_shadowed_text(Batch* batch, const char* text, const TextOptions& options,
                        float time_seconds);

/** How many vertices a frame needs at most; the device allocates exactly this. */
constexpr int kMaxSolidVertices = 1200;
constexpr int kMaxGlyphVertices = 2000;

constexpr int kTitleSlices = 32;
constexpr int kStripeSlices = 24;

/** Draws the menu skin into `solid` and `glyphs`. */
void scene_menu(Batch* solid, Batch* glyphs, const MenuLayout& layout, const Theme& theme,
                float time_seconds);

/** Draws the corner badge. */
void scene_badge(Batch* solid, Batch* glyphs, const BadgeLayout& badge, const Theme& theme,
                 float time_seconds);

}  // namespace caramel
