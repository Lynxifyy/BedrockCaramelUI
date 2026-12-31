#include "font.h"

#include <string.h>

#include "glyph_data.h"

namespace caramel {

void font_build_atlas(uint8_t* out, int capacity) {
  if (out == nullptr || capacity < kAtlasWidth * kAtlasHeight) {
    return;
  }
  memset(out, 0, static_cast<size_t>(kAtlasWidth * kAtlasHeight));
  for (int glyph = 0; glyph < kGlyphs; glyph += 1) {
    const int glyph_x = glyph * kGlyphWidth;
    for (int row = 0; row < kGlyphHeight; row += 1) {
      const uint8_t bits = kGlyphData[glyph * kGlyphHeight + row];
      const int target_row = row * kAtlasWidth;
      for (int column = 0; column < kGlyphWidth; column += 1) {
        out[target_row + glyph_x + column] = ((bits >> column) & 1) != 0 ? 255 : 0;
      }
    }
  }
}

int font_glyph_index(unsigned code_point) {
  if (code_point >= ' ' && code_point <= '~') {
    return static_cast<int>(code_point);
  }
  return 0;
}

void font_glyph_uv(unsigned code_point, float* u0, float* v0, float* u1, float* v1) {
  const int index = font_glyph_index(code_point);
  *u0 = static_cast<float>(index * kGlyphWidth) / kAtlasWidth;
  *u1 = static_cast<float>((index + 1) * kGlyphWidth) / kAtlasWidth;
  *v0 = 0;
  *v1 = 1;
}

float font_text_width(const char* text, float pixel_size) {
  if (text == nullptr) {
    return 0;
  }
  int length = 0;
  // Count UTF-8 lead bytes only, so a multi-byte character costs one cell, the
  // way the JS counted code points rather than code units.
  for (const unsigned char* cursor = reinterpret_cast<const unsigned char*>(text); *cursor != 0;
       cursor += 1) {
    if ((*cursor & 0xc0) != 0x80) {
      length += 1;
    }
  }
  return static_cast<float>(length) * kGlyphWidth * pixel_size;
}

float font_fit_pixel_size(const char* text, float max_width, float preferred) {
  int length = 1;
  if (text != nullptr) {
    length = 0;
    for (const unsigned char* cursor = reinterpret_cast<const unsigned char*>(text); *cursor != 0;
         cursor += 1) {
      if ((*cursor & 0xc0) != 0x80) {
        length += 1;
      }
    }
    if (length == 0) {
      length = 1;
    }
  }
  const float widest = static_cast<float>(kGlyphWidth * length);
  const float limit = max_width > 0 ? max_width / widest : preferred;
  const float size = preferred < limit * 0.85f ? preferred : limit * 0.85f;
  return size < 1 ? 1 : size;
}

}  // namespace caramel
