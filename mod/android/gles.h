#pragma once

#include <atomic>
#include <stdint.h>

#include "scene.h"

// The overlay renderer, on GLES2, natively.
//
// Same shape as the Frida payload's renderer, minus the marshalling: the entry
// points are resolved from libGLESv2.so once, the batches are submitted with
// client-side vertex arrays, and every piece of GL state the frame touches is
// read first and put back afterwards. Drawing into the game's context without
// restoring it is what makes an overlay work alone and break the game it is
// drawn over.

namespace caramel {

struct GlState {
  int program;
  int array_buffer;
  int texture;
  int active_texture;
  int unpack_alignment;
  int viewport[4];
  // ES3 only: on ES2 there is no VAO to leave bound, so nothing is read or put
  // back. `have_vertex_array` says whether the driver had the query at all.
  int vertex_array;
  bool have_vertex_array;
  bool blend;
  bool depth_test;
  bool cull_face;
  bool scissor;
};

struct OverlayRenderer {
  bool loaded;
  bool ready;
  bool failed;
  void* library;
  unsigned program;
  unsigned atlas;
  int loc_viewport;
  int loc_font;
  int loc_textured;
  int loc_pos;
  int loc_color;
  int loc_uv;
  // Set by overlay_end from whatever thread disables the mod, consumed on the
  // GL thread: deleting a texture or program needs a current context.
  std::atomic<int> release_pending;
  uint8_t atlas_bytes[1024 * 8];
  Vertex solid[caramel::kMaxSolidVertices];
  Vertex glyphs[caramel::kMaxGlyphVertices];
  int frames;
};

/** Resolves the GL entry points; safe to call more than once. */
bool overlay_load(OverlayRenderer* renderer);

/**
 * Draws the two batches into the current context and restores the state it
 * found. Returns false when GL refused the program or the atlas.
 */
bool overlay_draw(OverlayRenderer* renderer, const Batch& solid, const Batch& glyphs, float width,
                  float height);

/** The current viewport, as the surface size to lay the skin out against. */
bool overlay_surface_size(float* width, float* height);

/**
 * Drops the program and the atlas. Safe from any thread: the objects are only
 * deleted on the next draw, which is the GL thread with the game's context
 * current. Never deletes id 0 and never hands GL a null pointer.
 */
void overlay_end(OverlayRenderer* renderer);

}  // namespace caramel
