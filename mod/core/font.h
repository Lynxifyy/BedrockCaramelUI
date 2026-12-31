#pragma once

#include <stdint.h>

#include "glyph_data.h"

// The 8x8 bitmap font, as an alpha atlas. Port of src/font.js: the overlay never
// asks Minecraft for a font, so nothing here touches the game's text pipeline.

namespace caramel {

constexpr int kAtlasWidth = 1024;  // kGlyphs * kGlyphWidth
constexpr int kAtlasHeight = 8;

/** Expands the glyph rows into one byte per pixel, lit = 255. */
void font_build_atlas(uint8_t* out, int capacity);

/** Glyph index for a code point: 0 for anything outside printable ASCII. */
int font_glyph_index(unsigned code_point);

/** Texture coordinates of one glyph cell. */
void font_glyph_uv(unsigned code_point, float* u0, float* v0, float* u1, float* v1);

float font_text_width(const char* text, float pixel_size);

/**
 * Shrinks a pixel size so `text` fits `max_width`, never below 1.
 *
 * Labels are user-configurable, so a long one has to shrink instead of running
 * off the button it is drawn on.
 */
float font_fit_pixel_size(const char* text, float max_width, float preferred);

}  // namespace caramel
