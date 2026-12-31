#pragma once

// Drawing a test overlay through Minecraft's own UI context.
//
// Everything here happens *inside* the game's own flush calls, from the
// interceptor: the context is live, the batch it is about to submit is the one
// our rectangle goes into, and the game flushes it a few instructions later.
// Drawing from a swap hook instead would queue geometry into a batch that has
// already been submitted — nothing appears, or worse.
//
// The call signatures are the part that cannot be proven from the outside, so
// each one is measured first (argshape.cpp reads the prologue) and logged before
// it is used, and every pointer is checked against /proc/self/maps before it is
// dereferenced. A wrong guess should leave a readable line in caramel.log rather
// than a silent dead process.

#include "memory.h"
#include "theme.h"

namespace caramel {

struct UiDraw {
  bool prepared;
  bool failed;
  bool have_font;
  bool drew_fill;
  bool drew_text;
  int fill_slot;
  int text_slot;
  int flush_slot;
  void* fill_fn;
  void* text_fn;
  void* font;
  void* context;
  bool text_blocked;
  int fill_hits;
  int text_hits;
  int draw_calls;
  int text_draws;
  float rect[4];   // x1, y1, x2, y2 in UI units
  float color[4];  // r, g, b, a
  char label[kMaxLabelChars];
  // A marker file written just before the label's call and removed just after.
  // Its existence on the next launch is the only evidence available that the
  // label's call signature is wrong: the process dies inside the game, where no
  // log line can be written afterwards. With it, a wrong guess costs one crash
  // instead of one per launch.
  char guard_path[256];
};

/**
 * Resolves the three slot functions from a context the game has handed us and
 * measures their argument shapes. False when the gate did not resolve, the
 * pointers are not readable, or the shape contradicts the call we would make.
 */
bool ui_draw_prepare(UiDraw* draw, const Theme& theme, const Reader& reader, void* context);

/** Called from the interceptor of each watched slot, on the game's UI thread. */
void ui_draw_on_hit(UiDraw* draw, int slot, const Reader& reader, void* x0, void* x1);

/** One line describing what the draw path is doing, for the log file. */
const char* ui_draw_status(const UiDraw* draw);

}  // namespace caramel
