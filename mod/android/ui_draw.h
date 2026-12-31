#pragma once

// Drawing a test overlay through Minecraft's own UI context.
//
// The flush slot is hooked as a *replacement* (probe.h, flush_hook_install), so
// this code runs at the top of the game's own flush call: the context is live,
// the batch it is about to submit is the one our rectangle goes into, and the
// game flushes it a few instructions later. Drawing from a swap hook instead
// queues geometry into a batch that has already been submitted.
//
// The context is not captured once and kept: every flush hands its own `this`,
// and a pointer that was live last frame is not evidence about this one. Each
// flush re-resolves the two vtable entries it needs, after checking that the
// pointer is readable, and logs when the context changes.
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
  bool text_blocked;
  int fill_slot;
  int text_slot;
  int flush_slot;
  void* fill_fn;
  void* text_fn;
  // The context the cached `fill_fn`/`text_fn` were read from, and the one the
  // last flush handed us. They differ whenever the game draws through more than
  // one render context, which is why the cache is keyed on the pointer.
  void* context;
  void* font;
  void* font_context;
  int fill_hits;
  int text_hits;
  int draw_calls;
  int text_draws;
  int context_refusals;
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
 * Validates the configuration (the three slots the gate resolved, the geometry,
 * the label) and reads the marker file. No memory is touched: the functions are
 * resolved per flush, from the context that flush is using.
 */
bool ui_draw_prepare(UiDraw* draw, const Theme& theme);

/**
 * Draws, from inside the replacement hook of the flush slot, with the live
 * context the game passed. A context that is not readable is refused and the
 * refusal is logged once; the next flush is tried again.
 */
void ui_draw_on_flush(UiDraw* draw, const Reader& reader, void* context);

/**
 * Notes the font pointer a `drawText` hit carried (its x1). The label cannot be
 * drawn without one, and there is no way to invent it.
 */
void ui_draw_note_text(UiDraw* draw, const Reader& reader, void* context, void* font);

/** One line describing what the draw path is doing, for the log file. */
const char* ui_draw_status(const UiDraw* draw);

}  // namespace caramel
