#include "ui_draw.h"

#include <stdio.h>
#include <string.h>

#include "argshape.h"
#include "log.h"

namespace caramel {
namespace {

// fillRectangle(Vec2 const& min, Vec2 const& max, Color const&, float alpha):
// x1 points at four floats (the rectangle's corners, read by the function
// itself), x2 at the colour, s0 the alpha. The prologue of the 26.60.4 candidate
// is `ldp s8, s0, [x21]` / `ldp s9, s1, [x21, #8]`, i.e. exactly this.
using FillFn = void (*)(void*, const float*, const void*, float);

// drawText(Font&, std::string const&, Vec3 const&, Color const&, float alpha,
// float scale, bool shadow).
using TextFn = void (*)(void*, void*, void*, const float*, const void*, float, float, bool);

bool readable(const Reader& reader, const void* address, int length) {
  uint8_t byte = 0;
  if (address == nullptr || length <= 0) {
    return false;
  }
  return reader_read(reader, address, &byte, 1) &&
         reader_read(reader, static_cast<const uint8_t*>(address) + length - 1, &byte, 1);
}

void* vtable_entry(const Reader& reader, void* context, int slot) {
  void* vtable = nullptr;
  if (!reader_read(reader, context, &vtable, static_cast<int>(sizeof(vtable))) ||
      vtable == nullptr) {
    logf(Level::kError, "ui_draw: the context %p has no vtable", context);
    return nullptr;
  }
  if (!readable(reader, vtable, static_cast<int>(sizeof(void*)) * (slot + 1))) {
    logf(Level::kError, "ui_draw: vtable %p does not cover slot %d", vtable, slot);
    return nullptr;
  }
  void* function = nullptr;
  if (!reader_read(reader, static_cast<void**>(vtable) + slot, &function,
                   static_cast<int>(sizeof(function))) ||
      function == nullptr) {
    logf(Level::kError, "ui_draw: slot %d of vtable %p is empty", slot, vtable);
    return nullptr;
  }
  return function;
}

// libc++'s short string: a size byte, then 23 bytes of text. Building one by
// hand keeps the mod free of a libc++ dependency it does not otherwise need.
struct ShortString {
  unsigned char size_and_flag;
  char text[23];
};

void make_string(ShortString* out, const char* text) {
  memset(out, 0, sizeof(*out));
  size_t length = strlen(text);
  if (length > sizeof(out->text)) {
    length = sizeof(out->text);
  }
  out->size_and_flag = static_cast<unsigned char>(length << 1);  // LSB 0 = short
  memcpy(out->text, text, length);
}

bool guard_exists(const char* path) {
  if (path == nullptr || path[0] == '\0') {
    return false;
  }
  FILE* file = fopen(path, "rb");
  if (file == nullptr) {
    return false;
  }
  fclose(file);
  return true;
}

void guard_write(const char* path) {
  if (path == nullptr || path[0] == '\0') {
    return;
  }
  FILE* file = fopen(path, "wb");
  if (file != nullptr) {
    fputs("the label's call was in flight\n", file);
    fclose(file);
  }
}

void guard_clear(const char* path) {
  if (path == nullptr || path[0] == '\0') {
    return;
  }
  remove(path);
}

}  // namespace

bool ui_draw_prepare(UiDraw* draw, const Theme& theme, const Reader& reader, void* context) {
  if (draw == nullptr || draw->prepared || draw->failed) {
    return draw != nullptr && draw->prepared;
  }
  if (context == nullptr) {
    return false;
  }
  if (!readable(reader, context, static_cast<int>(sizeof(void*)))) {
    logf(Level::kError, "ui_draw: context %p is not in a mapped region; not drawing", context);
    draw->failed = true;
    return false;
  }
  draw->context = context;
  draw->fill_fn = vtable_entry(reader, context, draw->fill_slot);
  draw->text_fn = vtable_entry(reader, context, draw->text_slot);
  if (draw->fill_fn == nullptr) {
    draw->failed = true;
    return false;
  }
  const ArgShape fill = arg_shape_at(draw->fill_fn, 32);
  const ArgShape text = draw->text_fn == nullptr ? ArgShape{} : arg_shape_at(draw->text_fn, 32);
  logf(Level::kInfo,
       "ui_draw: ctx %p, fill slot %d -> %p (%d gp, %d fp), text slot %d -> %p (%d gp, %d fp)",
       context, draw->fill_slot, draw->fill_fn, fill.gp, fill.fp, draw->text_slot, draw->text_fn,
       text.gp, text.fp);
  // The call passes the rectangle as one pointer to four floats and the colour as
  // another pointer. A prologue that spills float registers instead would mean
  // the rectangle arrives by value, and the call would draw somewhere wrong
  // rather than crash - the pointers it is handed are all mapped. Say so, since
  // the difference is invisible in a screenshot of a working build.
  if (fill.gp < 2) {
    logf(Level::kWarn,
         "ui_draw: the fill slot spills %d argument register(s); the rectangle call assumes two "
         "pointers and may do nothing",
         fill.gp);
  }
  if (fill.fp > 0) {
    logf(Level::kWarn,
         "ui_draw: the fill slot spills %d float register(s), so it takes its geometry by value; "
         "this call passes pointers and the rectangle may land somewhere unexpected",
         fill.fp);
  }
  if (guard_exists(draw->guard_path)) {
    draw->text_blocked = true;
    logf(Level::kWarn,
         "ui_draw: %s is still here, so the label's call did not survive the last run: drawing "
         "the rectangle only. Delete that file to try the label again.",
         draw->guard_path);
  }
  draw->prepared = true;
  (void)theme;
  return true;
}

void ui_draw_on_hit(UiDraw* draw, int slot, const Reader& reader, void* x0, void* x1) {
  if (draw == nullptr || !draw->prepared || draw->failed) {
    return;
  }
  if (slot == draw->text_slot) {
    draw->text_hits += 1;
    if (!draw->have_font && x1 != nullptr && readable(reader, x1, 8)) {
      draw->font = x1;
      draw->have_font = true;
      logf(Level::kInfo, "ui_draw: font captured at %p", x1);
    }
    return;
  }
  if (slot != draw->flush_slot) {
    return;
  }
  draw->fill_hits += 1;
  // The context the game is flushing with is the only one worth drawing into.
  if (x0 != draw->context) {
    return;
  }
  const float alpha = draw->color[3] > 0 ? draw->color[3] : 1.0f;
  draw->draw_calls += 1;
  // This runs once per frame; two lines are evidence, six hundred a minute are
  // a log nobody reads.
  if (draw->draw_calls <= 2) {
    logf(Level::kInfo, "ui_draw: fill %p rect %.1f,%.1f,%.1f,%.1f rgba %.2f %.2f %.2f %.2f",
         draw->fill_fn, draw->rect[0], draw->rect[1], draw->rect[2], draw->rect[3], draw->color[0],
         draw->color[1], draw->color[2], alpha);
  }
  reinterpret_cast<FillFn>(draw->fill_fn)(draw->context, draw->rect, draw->color, alpha);
  draw->drew_fill = true;
  // Three frames are enough to see the label and to prove the call: if its
  // signature is wrong it dies on the first, and repeating it every frame would
  // only make the log unreadable.
  if (draw->have_font && draw->text_fn != nullptr && draw->label[0] != '\0' &&
      draw->text_draws < 3 && !draw->text_blocked) {
    ShortString text;
    make_string(&text, draw->label);
    const float position[3] = {draw->rect[0] + 8.0f, draw->rect[1] + 8.0f, 0.0f};
    logf(Level::kInfo, "ui_draw: text %p \"%s\" (font %p)", draw->text_fn, draw->label,
         draw->font);
    draw->text_draws += 1;
    guard_write(draw->guard_path);
    reinterpret_cast<TextFn>(draw->text_fn)(draw->context, draw->font, &text, position,
                                           draw->color, 1.0f, 1.0f, false);
    guard_clear(draw->guard_path);
    draw->drew_text = true;
  }
}

const char* ui_draw_status(const UiDraw* draw) {
  if (draw == nullptr) {
    return "not set up";
  }
  if (draw->failed) {
    return "refused (see the line above)";
  }
  if (!draw->prepared) {
    return "waiting for the first render call";
  }
  if (draw->drew_fill) {
    return draw->drew_text ? "drew a rectangle and a label" : "drew a rectangle";
  }
  return "prepared, nothing drawn yet";
}

}  // namespace caramel
