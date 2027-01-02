// Host tests for the portable half of the native mod.
//
// Everything the device code cannot prove here — signature matching, profile
// selection, the verify-then-hook policy, config parsing, layout maths, glyph
// calls, the route detector and the libc++ std::string reader — is exercised
// against fake memory and a fake hook engine. What stays unverified is what
// needs a phone: ShadowHook's trampolines and GLES itself.

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "color.h"
#include "detect.h"
#include "font.h"
#include "hook_plan.h"
#include "layout.h"
#include "log.h"
#include "profiles.h"
#include "relocate.h"
#include "scene.h"
#include "sig.h"
#include "theme.h"
#include "profile_table.h"
#include "argshape.h"
#include "ui_draw.h"
#include "ui_gate.h"
#include "view_strings.h"

namespace {

int g_failures = 0;
int g_checks = 0;
const char* g_current = "";

void check(bool condition, const char* expression, int line) {
  g_checks += 1;
  if (condition) {
    return;
  }
  g_failures += 1;
  printf("FAIL %s:%d: %s\n", g_current, line, expression);
}

#define CHECK(expression) check((expression), #expression, __LINE__)
#define CHECK_NEAR(actual, expected, tolerance) \
  check(fabs(static_cast<double>(actual) - static_cast<double>(expected)) <= (tolerance), \
        #actual " ~= " #expected, __LINE__)

void begin(const char* name) {
  g_current = name;
  printf("- %s\n", name);
}

// --- fake memory -----------------------------------------------------------

/// One readable blob at an arbitrary address. Refusing a read instead of
/// segfaulting is the whole point of the Reader interface.
struct Blob {
  uintptr_t address;
  uint8_t bytes[512];
  int length;
};

struct FakeMemory {
  Blob blobs[8];
  int count;
};

bool fake_read(void* ctx, const void* address, void* out, int length) {
  FakeMemory* memory = static_cast<FakeMemory*>(ctx);
  if (memory == nullptr) {
    return false;
  }
  const uintptr_t wanted = reinterpret_cast<uintptr_t>(address);
  for (int index = 0; index < memory->count; index += 1) {
    const Blob& blob = memory->blobs[index];
    const uintptr_t end = blob.address + static_cast<uintptr_t>(blob.length);
    if (wanted >= blob.address && wanted + static_cast<uintptr_t>(length) <= end) {
      memcpy(out, blob.bytes + (wanted - blob.address), static_cast<size_t>(length));
      return true;
    }
  }
  return false;
}

Blob* blob_at(FakeMemory* memory, uintptr_t address) {
  for (int index = 0; index < memory->count; index += 1) {
    if (memory->blobs[index].address == address) {
      return &memory->blobs[index];
    }
  }
  Blob& blob = memory->blobs[memory->count];
  memory->count += 1;
  memset(&blob, 0, sizeof(blob));
  blob.address = address;
  return &blob;
}

/// Materialises a signature as bytes, wildcards become 0 — enough to match
/// itself, which is all the selection tests need.
void plant_pattern(FakeMemory* memory, uintptr_t address, const char* signature) {
  caramel::Pattern pattern;
  CHECK(caramel::parse_pattern(signature, &pattern));
  Blob* blob = blob_at(memory, address);
  blob->length = pattern.length;
  memset(blob->bytes, 0, sizeof(blob->bytes));
  for (int index = 0; index < pattern.length; index += 1) {
    blob->bytes[index] = pattern.mask[index] != 0 ? pattern.bytes[index] : 0;
  }
}

caramel::Reader reader_for(FakeMemory* memory) {
  caramel::Reader reader;
  reader.ctx = memory;
  reader.read = fake_read;
  return reader;
}

void quiet_log(caramel::Level, const char*) {}

}  // namespace

namespace {

// --- signature -------------------------------------------------------------

void test_signature() {
  begin("signature parsing and matching");
  caramel::Pattern pattern{};
  CHECK(!caramel::parse_pattern(nullptr, &pattern));
  CHECK(!caramel::parse_pattern("", &pattern));
  CHECK(!caramel::parse_pattern("F", &pattern));
  CHECK(!caramel::parse_pattern("ZZ", &pattern));
  CHECK(caramel::parse_pattern("FD ?? A9", &pattern));
  CHECK(pattern.length == 3);
  CHECK(pattern.fixed == 2);
  CHECK(pattern.mask[0] == 1 && pattern.mask[1] == 0 && pattern.mask[2] == 1);
  // A byte with the high bit set is a comparison, not a wildcard: 0xFF is the
  // first byte of most prologues and reading it as "any byte" matched anything.
  caramel::Pattern high{};
  CHECK(caramel::parse_pattern("FF D1 ?? A9", &high));
  CHECK(high.fixed == 3);
  const uint8_t other[4] = {0x00, 0xd1, 0x00, 0xa9};
  CHECK(!caramel::pattern_matches(other, 4, high, 3));

  const uint8_t bytes[4] = {0xfd, 0x11, 0xa9, 0x00};
  CHECK(caramel::pattern_matches(bytes, 4, pattern, 2));
  CHECK(!caramel::pattern_matches(bytes, 4, pattern, 3));
  CHECK(!caramel::pattern_matches(bytes, 2, pattern, 2));

  const uint8_t wrong[4] = {0xfd, 0x11, 0xaa, 0x00};
  CHECK(!caramel::pattern_matches(wrong, 4, pattern, 2));

  // A pattern of nothing but wildcards pins nothing, so it is not evidence.
  caramel::Pattern wild{};
  CHECK(caramel::parse_pattern("?? ?? ?? ??", &wild));
  CHECK(wild.fixed == 0);
  CHECK(!caramel::pattern_matches(bytes, 4, wild, 1));
}

// --- profile selection -----------------------------------------------------

void test_profiles() {
  begin("profile selection by signature, not by size");
  CHECK(caramel::kProfileCount >= 2);
  const caramel::Profile& first = caramel::kProfiles[0];
  const caramel::Profile& second = caramel::kProfiles[1];
  const uintptr_t base = 0x70000000;

  FakeMemory empty{};
  caramel::Reader empty_reader = reader_for(&empty);
  CHECK(caramel::select_profile(empty_reader, nullptr) == nullptr);
  CHECK(caramel::select_profile(empty_reader, caramel::address_of(base)) == nullptr);

  FakeMemory second_only{};
  plant_pattern(&second_only, base + second.render.rva, second.render.signature);
  plant_pattern(&second_only, base + second.bindings.rva, second.bindings.signature);
  caramel::Reader second_reader = reader_for(&second_only);
  CHECK(caramel::select_profile(second_reader, caramel::address_of(base)) == &second);

  FakeMemory both{};
  plant_pattern(&both, base + first.render.rva, first.render.signature);
  plant_pattern(&both, base + first.bindings.rva, first.bindings.signature);
  plant_pattern(&both, base + second.render.rva, second.render.signature);
  plant_pattern(&both, base + second.bindings.rva, second.bindings.signature);
  const caramel::Reader both_reader = reader_for(&both);
  CHECK(caramel::select_profile(both_reader, caramel::address_of(base)) == &first);

  // The two builds' compositor prologues are byte-identical, which is why both
  // slots are checked: that signature identifies the code, not the build.
  CHECK(strcmp(first.render.signature, second.render.signature) == 0);
  CHECK(strcmp(first.bindings.signature, second.bindings.signature) != 0);

  // Only `render` matching is not enough to claim a build.
  FakeMemory render_only{};
  plant_pattern(&render_only, base + first.render.rva, first.render.signature);
  const caramel::Reader render_only_reader = reader_for(&render_only);
  CHECK(caramel::select_profile(render_only_reader, caramel::address_of(base)) == nullptr);

  // The wrong build's bytes at the expected address are not a match either: that
  // is a stale RVA, which selecting by size could never notice.
  FakeMemory crossed{};
  plant_pattern(&crossed, base + first.render.rva, second.render.signature);
  plant_pattern(&crossed, base + first.bindings.rva, second.bindings.signature);
  const caramel::Reader crossed_reader = reader_for(&crossed);
  CHECK(caramel::select_profile(crossed_reader, caramel::address_of(base)) == nullptr);

  char described[64];
  CHECK(caramel::describe_profiles(described, static_cast<int>(sizeof(described))) > 0);
  CHECK(strstr(described, first.label) != nullptr);
  CHECK(strstr(described, second.label) != nullptr);
  CHECK(caramel::describe_profiles(described, 2) == -1);

  // Every shipped profile carries both hooks, with signatures that pin bytes.
  for (int index = 0; index < caramel::kProfileCount; index += 1) {
    const caramel::Profile& profile = caramel::kProfiles[index];
    CHECK(profile.render.rva != 0 && profile.bindings.rva != 0);
    caramel::Pattern render{};
    caramel::Pattern bindings{};
    CHECK(caramel::parse_pattern(profile.render.signature, &render));
    CHECK(caramel::parse_pattern(profile.bindings.signature, &bindings));
    CHECK(render.fixed >= 8 && bindings.fixed >= 8);
  }
}

// --- verify-then-hook policy ----------------------------------------------

struct FakeEngine {
  int installs;
  bool fail;
  void* last_target;
  void* last_replacement;
};

void* fake_install(void* ctx, void* target, void* replacement, void** trampoline_out) {
  FakeEngine* engine = static_cast<FakeEngine*>(ctx);
  engine->installs += 1;
  engine->last_target = target;
  engine->last_replacement = replacement;
  if (engine->fail) {
    return nullptr;
  }
  if (trampoline_out != nullptr) {
    *trampoline_out = reinterpret_cast<void*>(0xdead0000);
  }
  return reinterpret_cast<void*>(0xbeef0000);  // the handle
}

bool fake_remove(void*, void* handle) { return handle != nullptr; }

void test_hook_plan() {
  begin("a target is verified before anything is hooked");
  // Enough fixed bytes to clear the 8-byte floor in profiles.cpp.
  const char* signature = "FD ?? ?? A9 F7 ?? ?? F9 F6 ?? ?? A9 F4 ?? ?? A9 FD ?? ?? 91 59 D0 3B D5";
  FakeMemory memory{};
  plant_pattern(&memory, 0x4000, signature);
  const caramel::Reader reader = reader_for(&memory);

  FakeEngine engine{};
  caramel::HookEngine hook_engine{};
  hook_engine.ctx = &engine;
  hook_engine.install = fake_install;
  hook_engine.remove = fake_remove;

  const caramel::Target good{"render", caramel::address_of(0x4000), signature};
  void* trampoline = nullptr;
  void* handle = nullptr;
  CHECK(caramel::install_verified(hook_engine, reader, good, reinterpret_cast<void*>(0x1234),
                                  &trampoline, &handle) == caramel::HookOutcome::kInstalled);
  CHECK(handle == reinterpret_cast<void*>(0xbeef0000));  // what remove() takes
  CHECK(engine.installs == 1);
  CHECK(engine.last_target == caramel::address_of(0x4000));
  CHECK(engine.last_replacement == reinterpret_cast<void*>(0x1234));
  CHECK(trampoline == reinterpret_cast<void*>(0xdead0000));

  // A mismatch means the engine is never called: nothing on the device is
  // patched on a guess.
  const caramel::Target bad{"render", caramel::address_of(0x5000), signature};
  void* untouched = reinterpret_cast<void*>(0x9999);
  CHECK(caramel::install_verified(hook_engine, reader, bad, reinterpret_cast<void*>(0x1234),
                                  &untouched, nullptr) == caramel::HookOutcome::kRefused);
  CHECK(engine.installs == 1);
  CHECK(untouched == reinterpret_cast<void*>(0x9999));

  // Verified but the engine refuses: reported, and no trampoline is handed out.
  FakeMemory failing_memory{};
  plant_pattern(&failing_memory, 0x6000, signature);
  const caramel::Reader failing_reader = reader_for(&failing_memory);
  FakeEngine failing{};
  failing.fail = true;
  caramel::HookEngine failing_engine{};
  failing_engine.ctx = &failing;
  failing_engine.install = fake_install;
  failing_engine.remove = fake_remove;
  const caramel::Target verified{"bindings", caramel::address_of(0x6000), signature};
  void* none = nullptr;
  CHECK(caramel::install_verified(failing_engine, failing_reader, verified,
                                  reinterpret_cast<void*>(0x1), &none, nullptr) ==
        caramel::HookOutcome::kEngineFailed);
  CHECK(none == nullptr);
  CHECK(strcmp(caramel::outcome_name(caramel::HookOutcome::kRefused), "refused") == 0);

  // An export resolved by name needs no signature, and is hooked on that basis.
  FakeEngine export_engine{};
  caramel::HookEngine export_hooks{};
  export_hooks.ctx = &export_engine;
  export_hooks.install = fake_install;
  export_hooks.remove = fake_remove;
  const caramel::Target swap{"swap", caramel::address_of(0x7000), nullptr};
  void* export_trampoline = nullptr;
  CHECK(caramel::install_export(export_hooks, swap, reinterpret_cast<void*>(0x2),
                                &export_trampoline, nullptr) == caramel::HookOutcome::kInstalled);
  CHECK(export_engine.installs == 1);

  // An engine with no install function cannot install anything.
  const caramel::HookEngine broken{};
  CHECK(caramel::install_verified(broken, reader, good, reinterpret_cast<void*>(0x1), nullptr,
                                  nullptr) == caramel::HookOutcome::kEngineFailed);
}

}  // namespace

namespace {

// --- the draw.ui_api gate --------------------------------------------------

void test_ui_gate() {
  begin("draw.ui_api refuses anything the slot map and a probe have not confirmed");
  const char* version = nullptr;
  for (int index = 0; index < caramel::kUiSlotCount; index += 1) {
    if (strcmp(caramel::kUiSlots[index].name, "fillRectangle") == 0) {
      version = caramel::kUiSlots[index].version;
      break;
    }
  }
  CHECK(version != nullptr);

  const caramel::UiSlot* fill = caramel::ui_slot_find(version, "fillRectangle");
  CHECK(fill != nullptr);
  CHECK(strcmp(fill->name, "fillRectangle") == 0);
  CHECK(caramel::ui_slot_find(version, "noSuchVirtual") == nullptr);
  CHECK(caramel::ui_slot_find(nullptr, "fillRectangle") == nullptr);

  caramel::Theme::UiApi ui{};
  ui.enabled = false;
  ui.fill_slot = -1;
  ui.text_slot = -1;
  ui.flush_slot = -1;
  ui.confirmed_count = 0;
  CHECK(!caramel::ui_gate_evaluate(ui, version).allowed);

  ui.enabled = true;
  // -1 is "the map decides", in evaluate as well as resolve: nothing has to be
  // typed in, and the map is still the only thing choosing an index.
  CHECK(caramel::ui_gate_evaluate(ui, version).allowed);
  CHECK(caramel::ui_gate_evaluate(ui, nullptr).reason == caramel::GateReason::kBuildNotInMap);

  // With the strict mode on, "the map decides" still needs a probe run.
  ui.require_probe = true;
  CHECK(caramel::ui_gate_evaluate(ui, version).reason == caramel::GateReason::kSlotNotConfirmed);
  ui.require_probe = false;

  // An index that is not the one the map names is a guess, and it is refused.
  ui.fill_slot = 999;
  ui.text_slot = 998;
  ui.flush_slot = 997;
  CHECK(caramel::ui_gate_evaluate(ui, version).reason == caramel::GateReason::kSlotMismatch);

  // Even the map's own index is not enough without a probe run, when the strict
  // mode is on (the default is off: a map-matched index is enough).
  ui.require_probe = true;
  ui.fill_slot = fill->slot;
  const caramel::UiSlot* text = caramel::ui_slot_find(version, "drawText");
  const caramel::UiSlot* flush = caramel::ui_slot_find(version, "flushImages");
  CHECK(text != nullptr && flush != nullptr);
  ui.text_slot = text->slot;
  ui.flush_slot = flush->slot;
  CHECK(caramel::ui_gate_evaluate(ui, version).reason == caramel::GateReason::kSlotNotConfirmed);
  CHECK(!caramel::ui_gate_evaluate(ui, "1.26.33.1").allowed);

  // Confirming two of the three is still not enough.
  ui.confirmed[0] = ui.fill_slot;
  ui.confirmed[1] = ui.text_slot;
  ui.confirmed_count = 2;
  CHECK(caramel::ui_gate_evaluate(ui, version).reason == caramel::GateReason::kSlotNotConfirmed);

  ui.confirmed[2] = ui.flush_slot;
  ui.confirmed_count = 3;
  const caramel::GateDecision allowed = caramel::ui_gate_evaluate(ui, version);
  CHECK(allowed.allowed);
  CHECK(allowed.reason == caramel::GateReason::kAllowed);

  CHECK(strcmp(caramel::gate_reason_text(caramel::GateReason::kSlotNotConfirmed),
               "no probe run has confirmed this slot") == 0);

  // The resolver: -1 means "whatever the map says", and the map is the only
  // thing that may choose an index. A hand-typed index that disagrees is still
  // refused, so enabling the draw path cannot introduce an unchecked slot.
  {
    caramel::Theme::UiApi ui{};
    ui.enabled = true;
    ui.fill_slot = -1;
    ui.text_slot = -1;
    ui.flush_slot = -1;
    ui.require_probe = false;
    caramel::UiResolved resolved = caramel::ui_gate_resolve(ui, "1.26.33.1");
    CHECK(resolved.allowed);
    CHECK(resolved.fill_slot == 21);
    CHECK(resolved.text_slot == 16);
    CHECK(resolved.flush_slot == 20);
    // Typing the other build's indices is a mismatch, not a silent off-by-one.
    ui.fill_slot = 22;
    resolved = caramel::ui_gate_resolve(ui, "1.26.33.1");
    CHECK(!resolved.allowed);
    CHECK(resolved.reason == caramel::GateReason::kSlotMismatch);
    // With the probe requirement on, the same call is refused again.
    ui.fill_slot = -1;
    ui.require_probe = true;
    resolved = caramel::ui_gate_resolve(ui, "1.26.33.1");
    CHECK(!resolved.allowed);
    CHECK(resolved.reason == caramel::GateReason::kSlotNotConfirmed);
    ui.confirmed[0] = 16;
    ui.confirmed[1] = 20;
    ui.confirmed[2] = 21;
    ui.confirmed_count = 3;
    resolved = caramel::ui_gate_resolve(ui, "1.26.33.1");
    CHECK(resolved.allowed);
    // A build with no map is refused whatever is configured.
    ui.require_probe = false;
    resolved = caramel::ui_gate_resolve(ui, "1.99.0");
    CHECK(!resolved.allowed);
    CHECK(resolved.reason == caramel::GateReason::kSlotNotInMap);
  }

  // Argument shapes, from the real prologue of the 26.60.4 fillRectangle
  // candidate: `mov x21, x1` and no float argument registers.
  {
    const uint32_t prologue[] = {0xd10203ff, 0x6d022beb, 0x6d0323e9, 0xa9047bfd, 0xa9055ff8,
                                 0xa90657f6, 0xa9074ff4, 0x910103fd, 0xd53bd056, 0xaa0103f5,
                                 0xaa0003f4, 0xf94016c8, 0xf9000fe8, 0xf9400818, 0xa9494f17,
                                 0xa9004ff7, 0xb4000093, 0x91002261, 0x52800020, 0x9745be50};
    const caramel::ArgShape shape =
        caramel::arg_shape_from_code(reinterpret_cast<const uint8_t*>(prologue), 20);
    CHECK(shape.gp == 1);   // x1, kept in x21
    CHECK(shape.fp == 0);   // the floats it uses come from memory, not the caller
    // A function that takes three floats spills them; `str s2,[sp,#8]` and
    // `stp s0, s1, [sp]` are what that looks like.
    const uint32_t floats[] = {0x2d0007e0, 0xbd000be2, 0xd65f03c0};
    const caramel::ArgShape spilled =
        caramel::arg_shape_from_code(reinterpret_cast<const uint8_t*>(floats), 3);
    CHECK(spilled.fp == 3);
    CHECK(spilled.gp == 0);
    // A tail call ends the window rather than being scanned past.
    const uint32_t tail[] = {0xaa0103f3, 0x14000010};
    CHECK(caramel::arg_shape_from_code(reinterpret_cast<const uint8_t*>(tail), 2).tail_call);
  }

  // The draw path itself: a context with a vtable, a fake fillRectangle in slot
  // 21, and a check that the rectangle and the colour arrive where they should.
  {
    static float seen_rect[4];
    static float seen_color[4];
    static float seen_alpha;
    static int calls;
    static int other_calls;
    struct Fake {
      static void fill(void*, const float* rect, const void* color, float alpha) {
        calls += 1;
        memcpy(seen_rect, rect, sizeof(seen_rect));
        memcpy(seen_color, color, sizeof(seen_color));
        seen_alpha = alpha;
      }
      static void fill_other(void*, const float*, const void*, float) { other_calls += 1; }
    };
    calls = 0;
    other_calls = 0;

    // A context is a word that points at its vtable; here the two vtables are
    // distinct, so a draw that kept the first context would call the first one.
    static void* vtable[22];
    static void* other_vtable[22];
    static void* context = &vtable[0];
    static void* other_context = &other_vtable[0];
    vtable[21] = reinterpret_cast<void*>(&Fake::fill);
    vtable[16] = reinterpret_cast<void*>(&Fake::fill);
    other_vtable[21] = reinterpret_cast<void*>(&Fake::fill_other);
    other_vtable[16] = reinterpret_cast<void*>(&Fake::fill);

    FakeMemory memory{};
    const struct {
      uintptr_t address;
      const void* bytes;
      int length;
    } blobs[] = {
        {reinterpret_cast<uintptr_t>(&context), &context, static_cast<int>(sizeof(context))},
        {reinterpret_cast<uintptr_t>(&other_context), &other_context,
         static_cast<int>(sizeof(other_context))},
        {reinterpret_cast<uintptr_t>(&vtable[0]), vtable, static_cast<int>(sizeof(vtable))},
        {reinterpret_cast<uintptr_t>(&other_vtable[0]), other_vtable,
         static_cast<int>(sizeof(other_vtable))},
    };
    for (const auto& blob : blobs) {
      Blob* slot = blob_at(&memory, blob.address);
      memcpy(slot->bytes, blob.bytes, static_cast<size_t>(blob.length));
      slot->length = blob.length;
    }
    const caramel::Reader reader{&memory, fake_read};

    caramel::UiDraw draw{};
    draw.fill_slot = 21;
    draw.text_slot = 16;
    draw.flush_slot = 20;
    for (int index = 0; index < 4; index += 1) {
      draw.rect[index] = static_cast<float>(10 + index);
      draw.color[index] = 0.5f;
    }
    draw.color[3] = 0.25f;
    strcpy(draw.label, "");
    caramel::Theme theme{};
    CHECK(caramel::ui_draw_prepare(&draw, theme));
    CHECK(draw.prepared);

    // The flush draws through the live context and resolves the vtable on first
    // use: one call, the rectangle and the colour where they belong.
    caramel::ui_draw_on_flush(&draw, reader, &context);
    CHECK(calls == 1);
    CHECK(draw.fill_fn == reinterpret_cast<void*>(&Fake::fill));
    CHECK(seen_rect[0] == 10.0f && seen_rect[3] == 13.0f);
    CHECK(seen_color[1] == 0.5f);
    CHECK(seen_alpha == 0.25f);
    CHECK(draw.drew_fill);

    // A different context on the next flush is re-resolved, not reused: this is
    // the bug that made the first pointer permanent.
    caramel::ui_draw_on_flush(&draw, reader, &other_context);
    CHECK(other_calls == 1);
    CHECK(calls == 1);
    CHECK(draw.fill_fn == reinterpret_cast<void*>(&Fake::fill_other));
    CHECK(draw.context == &other_context);

    // An unreadable context is refused rather than dereferenced, and it does not
    // poison the path: the next readable flush draws again.
    caramel::ui_draw_on_flush(&draw, reader, reinterpret_cast<void*>(0x1000));
    CHECK(other_calls == 1);
    CHECK(draw.context_refusals == 1);
    caramel::ui_draw_on_flush(&draw, reader, &context);
    CHECK(calls == 2);

    // The font is taken from a drawText hit, and only when it is readable.
    static int font_word[2] = {0, 0};  // 8 bytes: the font probe reads that much
    Blob* font_blob = blob_at(&memory, reinterpret_cast<uintptr_t>(&font_word[0]));
    font_blob->length = static_cast<int>(sizeof(font_word));
    caramel::ui_draw_note_text(&draw, reader, &context, nullptr);
    CHECK(!draw.have_font);
    caramel::ui_draw_note_text(&draw, reader, &context, &font_word);
    CHECK(draw.have_font);
    CHECK(draw.font == &font_word[0]);
    CHECK(draw.text_hits == 2);

    // A slot that never resolved is refused at prepare time, permanently.
    caramel::UiDraw unresolved{};
    unresolved.fill_slot = -1;
    unresolved.text_slot = 16;
    unresolved.flush_slot = 20;
    CHECK(!caramel::ui_draw_prepare(&unresolved, theme));
    CHECK(unresolved.failed);
    CHECK(strcmp(caramel::ui_draw_status(&unresolved), "refused (see the line above)") == 0);

    // The label's marker file: present at prepare time means the label's call
    // killed the last run, so this run draws the rectangle only.
    const char* guard = "/tmp/caramel-ui-draw-guard-test";
    remove(guard);
    caramel::UiDraw guarded{};
    guarded.fill_slot = 21;
    guarded.text_slot = 16;
    guarded.flush_slot = 20;
    snprintf(guarded.guard_path, sizeof(guarded.guard_path), "%s", guard);
    CHECK(caramel::ui_draw_prepare(&guarded, theme));
    CHECK(!guarded.text_blocked);
    FILE* marker = fopen(guard, "wb");
    CHECK(marker != nullptr);
    fclose(marker);
    caramel::UiDraw after_crash{};
    after_crash.fill_slot = 21;
    after_crash.text_slot = 16;
    after_crash.flush_slot = 20;
    snprintf(after_crash.guard_path, sizeof(after_crash.guard_path), "%s", guard);
    CHECK(caramel::ui_draw_prepare(&after_crash, theme));
    CHECK(after_crash.text_blocked);
    remove(guard);
  }

  // Both shipped builds are in the map, and each has the three draw functions as
  // candidates — that is what makes probing them possible on either build.
  for (int profile = 0; profile < caramel::kProfileCount; profile += 1) {
    const char* name = caramel::kProfiles[profile].versionName;
    CHECK(caramel::ui_slot_find(name, "fillRectangle") != nullptr);
    CHECK(caramel::ui_slot_find(name, "drawText") != nullptr);
    CHECK(caramel::ui_slot_find(name, "flushImages") != nullptr);
    // Nothing generated is ever confirmed: only a probe run can say that.
    for (int index = 0; index < caramel::kUiSlotCount; index += 1) {
      if (strcmp(caramel::kUiSlots[index].version, name) == 0) {
        CHECK(caramel::kUiSlots[index].confidence != caramel::SlotConfidence::kConfirmed);
        CHECK(caramel::kUiSlots[index].rva != 0);
      }
    }
  }
}

// --- theme and config ------------------------------------------------------

void test_theme() {
  begin("theme defaults match the payload config, and caramel.ini overrides them");
  caramel::Theme theme{};
  caramel::theme_defaults(&theme);
  CHECK_NEAR(theme.speed, 0.12f, 1e-6);
  CHECK_NEAR(theme.saturation, 0.85f, 1e-6);
  CHECK_NEAR(theme.alpha, 0.94f, 1e-6);
  CHECK(strcmp(theme.title.text, "CARAMEL UI") == 0);
  CHECK(theme.buttons.count == 4);
  CHECK(strcmp(theme.buttons.labels[0], "PLAY") == 0);
  CHECK(strcmp(theme.buttons.labels[3], "MARKETPLACE") == 0);
  CHECK(strcmp(theme.detect.override_mode, "auto") == 0);
  // On: the UI compositor frame is the gate; OreUI's route is optional.
  CHECK(theme.detect.fallback_to_ui_frame == true);
  // On, and with no index typed: the map decides. Off is one line in the ini.
  CHECK(theme.ui_api.enabled == true);
  CHECK(theme.ui_api.draw_test == true);
  CHECK(theme.ui_api.require_probe == false);
  CHECK(theme.ui_api.fill_slot == -1 && theme.ui_api.text_slot == -1 &&
        theme.ui_api.flush_slot == -1);
  CHECK(theme.ui_api.confirmed_count == 0);
  CHECK(theme.ui_api.label[0] != '\0');
  CHECK(theme.ui_api.rect[2] > theme.ui_api.rect[0]);
  CHECK(theme.ui_api.color[3] > 0.0f);
  CHECK(theme.probe.count == 0);
  CHECK(theme.probe.max_hits == 8);

  CHECK(caramel::theme_apply(&theme, "theme.speed", "0.5"));
  CHECK_NEAR(theme.speed, 0.5f, 1e-6);
  CHECK(caramel::theme_apply(&theme, "menu.buttons.labels", "ONE, TWO ,THREE"));
  CHECK(theme.buttons.count == 3);
  CHECK(strcmp(theme.buttons.labels[1], "TWO") == 0);
  CHECK(caramel::theme_apply(&theme, "badge.show", "off"));
  CHECK(theme.badge_show == false);
  CHECK(caramel::theme_apply(&theme, "ui.fill_slot", "22"));
  CHECK(theme.ui_api.fill_slot == 22);
  CHECK(caramel::theme_apply(&theme, "ui.confirmed_slots", "21, 22,23"));
  CHECK(theme.ui_api.confirmed_count == 3);
  CHECK(theme.ui_api.confirmed[2] == 23);
  CHECK(caramel::theme_apply(&theme, "probe.slots", "21,22,23"));
  CHECK(theme.probe.count == 3);
  CHECK(caramel::theme_apply(&theme, "probe.hits", "2"));
  CHECK(theme.probe.max_hits == 2);
  // A list that goes bad stops where the numbers stop; fewer confirmed slots.
  CHECK(caramel::theme_apply(&theme, "ui.confirmed_slots", "21, x, 23"));
  CHECK(theme.ui_api.confirmed_count == 1);
  CHECK(!caramel::theme_apply(&theme, "not.a.key", "1"));

  const char* path = "/tmp/caramel-host-test.ini";
  FILE* file = fopen(path, "w");
  CHECK(file != nullptr);
  if (file != nullptr) {
    fprintf(file, "# a comment\n");
    fprintf(file, "[theme]\n");
    fprintf(file, "theme.alpha = 0.5\n");
    fprintf(file, "menu.title.text = HELLO\n");
    fprintf(file, "not.a.key = 2\n");
    fprintf(file, "detect.override = on\n");
    fclose(file);
  }
  caramel::Theme loaded{};
  CHECK(caramel::theme_load(&loaded, path));
  CHECK_NEAR(loaded.alpha, 0.5f, 1e-6);
  CHECK(strcmp(loaded.title.text, "HELLO") == 0);
  CHECK(strcmp(loaded.detect.override_mode, "on") == 0);
  remove(path);

  caramel::Theme missing{};
  CHECK(!caramel::theme_load(&missing, path));
  CHECK_NEAR(missing.alpha, 0.94f, 1e-6);
}

// --- layout ----------------------------------------------------------------

void test_layout() {
  begin("menu geometry follows the shipped layout, in fractions");
  caramel::Theme theme{};
  caramel::theme_defaults(&theme);
  caramel::MenuLayout layout{};
  CHECK(caramel::menu_layout(&layout, 1280, 720, theme));
  // Values from src/layout.js at the same viewport, so the port is checked
  // against the code it ports rather than against a second set of opinions.
  // The stack lifts because 4 buttons at 0.664 do not fit above 0.985*720.
  CHECK_NEAR(layout.buttons[0].rect.x, 491.52f, 0.5);
  CHECK_NEAR(layout.buttons[0].rect.y, 424.80f, 0.5);
  CHECK_NEAR(layout.buttons[0].rect.w, 296.96f, 0.5);
  CHECK_NEAR(layout.buttons[0].rect.h, 61.92f, 0.5);
  CHECK_NEAR(layout.buttons[1].rect.y - layout.buttons[0].rect.y, 74.16f, 0.5);
  CHECK_NEAR(layout.title.x, 358.40f, 0.5);
  CHECK_NEAR(layout.title.y, 138.60f, 0.5);
  CHECK_NEAR(layout.stripe.y, 224.28f, 0.5);
  CHECK_NEAR(layout.footer_y, 250.20f, 0.5);
  CHECK_NEAR(layout.buttons[0].rect.x + layout.buttons[0].rect.w / 2, 640, 1);
  CHECK(layout.button_count == 4);
  CHECK(layout.stripe.y > layout.title.y + layout.title.h);
  CHECK(layout.footer_y > layout.stripe.y + layout.stripe.h);

  // Unusable viewports produce no geometry rather than NaN geometry.
  caramel::MenuLayout tiny{};
  CHECK(!caramel::menu_layout(&tiny, 0, 0, theme));
  CHECK(!caramel::menu_layout(&tiny, 31, 720, theme));
  CHECK(!caramel::menu_layout(nullptr, 1280, 720, theme));

  // A short viewport lifts the stack instead of running off the bottom.
  caramel::MenuLayout wide{};
  CHECK(caramel::menu_layout(&wide, 1600, 400, theme));
  const caramel::Rect last = wide.buttons[wide.button_count - 1].rect;
  CHECK(last.y + last.h <= 400 * 0.985f + 0.5f);

  caramel::BadgeLayout badge{};
  CHECK(caramel::badge_layout(&badge, 1280, 720, "oreui:play"));
  CHECK(badge.rect.w > 0 && badge.rect.h > 0);
  CHECK(strcmp(badge.subtitle, "route: oreui:play") == 0);
  CHECK(caramel::badge_layout(&badge, 1280, 720, nullptr));
  CHECK(strcmp(badge.subtitle, "route: ?") == 0);
}

// --- font ------------------------------------------------------------------

void test_font() {
  begin("the glyph atlas and text metrics");
  uint8_t atlas[caramel::kAtlasWidth * caramel::kAtlasHeight];
  memset(atlas, 7, sizeof(atlas));
  caramel::font_build_atlas(atlas, static_cast<int>(sizeof(atlas)));
  // 'A' is glyph 0x41; row 1 of font8x8_basic is 0x1e, so 4 pixels are lit.
  const int row = 1 * caramel::kAtlasWidth + 0x41 * caramel::kGlyphWidth;
  int lit = 0;
  for (int column = 0; column < 8; column += 1) {
    if (atlas[row + column] == 255) {
      lit += 1;
    }
  }
  CHECK(lit == 4);
  CHECK(atlas[0] == 0);
  caramel::font_build_atlas(atlas, 10);  // too small: left alone, no crash

  float u0, v0, u1, v1;
  caramel::font_glyph_uv('A', &u0, &v0, &u1, &v1);
  CHECK(u0 > 0 && u1 > u0 && v0 == 0 && v1 == 1);
  CHECK_NEAR(u1 - u0, 8.0f / 1024, 1e-6);
  caramel::font_glyph_uv(0x2603, &u0, &v0, &u1, &v1);  // unknown: glyph 0
  CHECK_NEAR(u0, 0, 1e-6);

  CHECK_NEAR(caramel::font_text_width("PLAY", 2), 4 * 8 * 2, 1e-6);
  CHECK_NEAR(caramel::font_fit_pixel_size("PLAY", 0, 5), 4.25f, 1e-6);  // as fitPixelSize
  CHECK(caramel::font_fit_pixel_size("MMMMMMMM", 100, 40) < 40);
  CHECK(caramel::font_fit_pixel_size("MM", 1, 40) == 1);
}

}  // namespace

namespace {

// --- scene -----------------------------------------------------------------

void test_scene() {
  begin("the frame builder is pure and stays inside its buffers");
  caramel::Theme theme{};
  caramel::theme_defaults(&theme);
  caramel::MenuLayout layout{};
  CHECK(caramel::menu_layout(&layout, 1280, 720, theme));

  caramel::Vertex solid[caramel::kMaxSolidVertices];
  caramel::Vertex glyphs[caramel::kMaxGlyphVertices];
  caramel::Vertex repeat_solid[caramel::kMaxSolidVertices];
  caramel::Vertex repeat_glyphs[caramel::kMaxGlyphVertices];
  caramel::Batch solid_batch;
  caramel::Batch glyph_batch;
  caramel::batch_init(&solid_batch, solid, caramel::kMaxSolidVertices);
  caramel::batch_init(&glyph_batch, glyphs, caramel::kMaxGlyphVertices);
  caramel::scene_menu(&solid_batch, &glyph_batch, layout, theme, 1.5f);
  CHECK(!solid_batch.overflow && !glyph_batch.overflow);
  CHECK(solid_batch.count > 0 && glyph_batch.count > 0);
  CHECK(solid_batch.count % 6 == 0 && glyph_batch.count % 6 == 0);
  CHECK(glyph_batch.count <= caramel::kMaxGlyphVertices);

  // Same frame, same bytes: the device and the tests see identical geometry.
  caramel::Batch repeat_solid_batch;
  caramel::Batch repeat_glyph_batch;
  caramel::batch_init(&repeat_solid_batch, repeat_solid, caramel::kMaxSolidVertices);
  caramel::batch_init(&repeat_glyph_batch, repeat_glyphs, caramel::kMaxGlyphVertices);
  caramel::scene_menu(&repeat_solid_batch, &repeat_glyph_batch, layout, theme, 1.5f);
  CHECK(repeat_solid_batch.count == solid_batch.count);
  CHECK(memcmp(repeat_solid, solid,
               static_cast<size_t>(solid_batch.count) * sizeof(caramel::Vertex)) == 0);
  CHECK(memcmp(repeat_glyphs, glyphs,
               static_cast<size_t>(glyph_batch.count) * sizeof(caramel::Vertex)) == 0);

  // A later frame differs: the animation is not a still image.
  caramel::Vertex later[caramel::kMaxSolidVertices];
  caramel::Vertex later_glyphs[caramel::kMaxGlyphVertices];
  caramel::Batch later_batch;
  caramel::Batch later_glyph_batch;
  caramel::batch_init(&later_batch, later, caramel::kMaxSolidVertices);
  caramel::batch_init(&later_glyph_batch, later_glyphs, caramel::kMaxGlyphVertices);
  caramel::scene_menu(&later_batch, &later_glyph_batch, layout, theme, 2.5f);
  CHECK(memcmp(later, solid,
               static_cast<size_t>(solid_batch.count) * sizeof(caramel::Vertex)) != 0);

  // Overflow is reported instead of writing past the buffer.
  caramel::Vertex tiny[6];
  caramel::Batch small;
  caramel::batch_init(&small, tiny, 6);
  caramel::Vertex small_glyphs[6];
  caramel::Batch small_glyph_batch;
  caramel::batch_init(&small_glyph_batch, small_glyphs, 6);
  caramel::scene_menu(&small, &small_glyph_batch, layout, theme, 1);
  CHECK(small.overflow);
  CHECK(small.count == 6);
  CHECK(small_glyph_batch.overflow);

  caramel::BadgeLayout badge{};
  CHECK(caramel::badge_layout(&badge, 1280, 720, "oreui:play"));
  caramel::Vertex badge_solid_storage[64];
  caramel::Vertex badge_glyph_storage[256];
  caramel::Batch badge_solid;
  caramel::Batch badge_glyphs;
  caramel::batch_init(&badge_solid, badge_solid_storage, 64);
  caramel::batch_init(&badge_glyphs, badge_glyph_storage, 256);
  caramel::scene_badge(&badge_solid, &badge_glyphs, badge, theme, 1);
  CHECK(!badge_solid.overflow && !badge_glyphs.overflow);
  CHECK(badge_solid.count > 0 && badge_glyphs.count > 0);

  // Colours stay inside 0..1 whatever they are handed, NaN included.
  const caramel::Rgba colour = caramel::rgba_of(caramel::hsv_to_rgb(-3.5f, 5, -1), 2);
  CHECK(colour.r >= 0 && colour.r <= 1 && colour.g >= 0 && colour.g <= 1 && colour.b >= 0 &&
        colour.b <= 1 && colour.a <= 1);
  const float not_a_number = 0.0f / 0.0f;
  CHECK(caramel::clamp01(not_a_number) == 0);
}

// --- detector --------------------------------------------------------------

void test_detector() {
  begin("route detection with TTLs and an override");
  caramel::Theme theme{};
  caramel::theme_defaults(&theme);
  caramel::Detector detector{};
  caramel::detector_init(&detector, theme);

  CHECK(!caramel::detector_is_menu(detector, 0));
  CHECK(caramel::detector_menu_source(detector, 0) == caramel::MenuSource::kNone);
  caramel::detector_note_ui_frame(&detector, 0);
  // fallbackToUiFrame is on by default: the UI compositor renders every frame any
  // interface is visible, classic or OreUI, and OreUI's route name is the part that
  // never arrives with OreUI off. A frame alone is enough to draw.
  CHECK(caramel::detector_is_menu(detector, 10));
  CHECK(caramel::detector_menu_source(detector, 10) == caramel::MenuSource::kFrame);
  CHECK(strcmp(caramel::menu_source_name(caramel::MenuSource::kFrame), "frame") == 0);

  const char* strings[] = {"oreui:play", "vanilla"};
  const char* match = caramel::detector_note_strings(&detector, strings, 2, 100);
  CHECK(match != nullptr && strcmp(match, "oreui:play") == 0);
  CHECK(caramel::detector_is_menu(detector, 200));
  CHECK(caramel::detector_menu_source(detector, 200) == caramel::MenuSource::kRoute);
  // The route expires and the only frame was at t=0, so both signals are stale.
  CHECK(!caramel::detector_is_menu(detector, 100 + 1501));
  CHECK(caramel::detector_menu_source(detector, 100 + 1501) == caramel::MenuSource::kNone);
  // A fresh compositor frame is enough on its own once the route is gone.
  caramel::detector_note_ui_frame(&detector, 1600);
  CHECK(caramel::detector_is_menu(detector, 1601));
  CHECK(caramel::detector_menu_source(detector, 1601) == caramel::MenuSource::kFrame);
  CHECK(detector.route_count == 2);

  CHECK(caramel::detect_matches(detector, "MAIN_MENU"));
  CHECK(!caramel::detect_matches(detector, "inventory"));

  CHECK(caramel::detector_set_override(&detector, "on"));
  CHECK(caramel::detector_is_menu(detector, 100000));
  CHECK(caramel::detector_menu_source(detector, 100000) == caramel::MenuSource::kOverrideOn);
  CHECK(caramel::detector_set_override(&detector, "off"));
  CHECK(!caramel::detector_is_menu(detector, 200));
  CHECK(!caramel::detector_set_override(&detector, "sometimes"));
  CHECK(caramel::detector_set_override(&detector, "auto"));

  // Turning it off restores "only a matched route draws", which is the setting that
  // kept the skin invisible on a build where OnReadyForBindings never fires.
  theme.detect.fallback_to_ui_frame = false;
  theme.detect.frame_ttl_ms = 400;
  caramel::Detector route_only{};
  caramel::detector_init(&route_only, theme);
  caramel::detector_note_ui_frame(&route_only, 0);
  CHECK(!caramel::detector_is_menu(route_only, 10));
  CHECK(caramel::detector_menu_source(route_only, 10) == caramel::MenuSource::kNone);
  theme.detect.fallback_to_ui_frame = true;
  caramel::Detector fallback{};
  caramel::detector_init(&fallback, theme);
  caramel::detector_note_ui_frame(&fallback, 0);
  CHECK(caramel::detector_is_menu(fallback, 100));
  CHECK(!caramel::detector_is_menu(fallback, 401));
}

// --- view strings ----------------------------------------------------------

void test_view_strings() {
  begin("view strings: char pointers, inline std::string and heap std::string");
  FakeMemory memory{};
  blob_at(&memory, 0x1000)->length = 128;
  blob_at(&memory, 0x2000)->length = 32;
  blob_at(&memory, 0x3000)->length = 64;

  // A char * in the object, pointing at a string elsewhere.
  const char* direct = "oreui:play";
  memcpy(blob_at(&memory, 0x2000)->bytes, direct, strlen(direct) + 1);
  const uintptr_t pointer = 0x2000;
  memcpy(blob_at(&memory, 0x1000)->bytes + 0, &pointer, sizeof(pointer));

  // An inline libc++ std::string at +24: size << 1, characters from byte 1.
  const char* inline_text = "oreui:main_menu";
  uint8_t* inline_field = blob_at(&memory, 0x1000)->bytes + 24;
  inline_field[0] = static_cast<uint8_t>(strlen(inline_text) << 1);
  memcpy(inline_field + 1, inline_text, strlen(inline_text));

  // A heap std::string at +48: long, so bit 0 is set and a pointer follows.
  const char* heap_text = "oreui:some_really_long_route_name";
  uint8_t* heap_field = blob_at(&memory, 0x1000)->bytes + 48;
  memcpy(blob_at(&memory, 0x3000)->bytes, heap_text, strlen(heap_text) + 1);
  heap_field[0] = static_cast<uint8_t>((strlen(heap_text) << 1) | 1);
  const uintptr_t data = 0x3000;
  memcpy(heap_field + 8, &data, sizeof(data));
  const uint32_t size = static_cast<uint32_t>(strlen(heap_text));
  memcpy(heap_field + 16, &size, sizeof(size));

  const caramel::Reader reader = reader_for(&memory);
  char strings[caramel::kMaxViewStrings][caramel::kMaxViewStringChars];
  const int found = caramel::view_strings(reader, caramel::address_of(0x1000), 16, strings,
                                          caramel::kMaxViewStrings);
  CHECK(found == 3);
  int saw_direct = 0;
  int saw_inline = 0;
  int saw_heap = 0;
  for (int index = 0; index < found; index += 1) {
    if (strcmp(strings[index], direct) == 0) {
      saw_direct = 1;
    }
    if (strcmp(strings[index], inline_text) == 0) {
      saw_inline = 1;
    }
    if (strcmp(strings[index], heap_text) == 0) {
      saw_heap = 1;
    }
  }
  CHECK(saw_direct && saw_inline && saw_heap);

  // Unreadable memory reads as nothing, not as a crash.
  char none[caramel::kMaxViewStrings][caramel::kMaxViewStringChars];
  CHECK(caramel::view_strings(reader, caramel::address_of(0x9000), 16, none,
                              caramel::kMaxViewStrings) == 0);
  CHECK(caramel::view_strings(reader, nullptr, 16, none, caramel::kMaxViewStrings) == 0);
  CHECK(!caramel::printable_ascii("bad\nstring", 10));
}


// --- prologue relocation ---------------------------------------------------

int64_t sign_extend_test(uint64_t value, int bits) {
  const uint64_t sign = 1ull << (bits - 1);
  return static_cast<int64_t>((value ^ sign) - sign);
}

/** Where a PC-relative instruction points, decoded independently of the relocator. */
uint64_t target_of(uint32_t insn, uint64_t at) {
  if ((insn & 0xFC000000u) == 0x14000000u || (insn & 0xFC000000u) == 0x94000000u) {
    return at + static_cast<uint64_t>(sign_extend_test(insn & 0x03FFFFFFu, 26) * 4);
  }
  if ((insn & 0xFF000010u) == 0x54000000u || (insn & 0x7E000000u) == 0x34000000u) {
    return at + static_cast<uint64_t>(sign_extend_test((insn >> 5) & 0x7FFFFu, 19) * 4);
  }
  if ((insn & 0x7E000000u) == 0x36000000u) {
    return at + static_cast<uint64_t>(sign_extend_test((insn >> 5) & 0x3FFFu, 14) * 4);
  }
  if ((insn & 0x9F000000u) == 0x10000000u) {
    const int64_t immediate = sign_extend_test(((insn >> 5) & 0x7FFFFu) << 2 | ((insn >> 29) & 0x3u), 21);
    return at + static_cast<uint64_t>(immediate);
  }
  if ((insn & 0x9F000000u) == 0x90000000u) {
    const int64_t immediate = sign_extend_test(((insn >> 5) & 0x7FFFFu) << 2 | ((insn >> 29) & 0x3u), 21);
    return (at & ~0xFFFull) + static_cast<uint64_t>(immediate << 12);
  }
  if ((insn & 0x3B000000u) == 0x18000000u) {
    return at + static_cast<uint64_t>(sign_extend_test((insn >> 5) & 0x7FFFFu, 19) * 4);
  }
  return at;  // not PC-relative
}

void test_relocate() {
  begin("prologue relocation: every PC-relative form keeps its target");
  const char* problem = nullptr;

  // A plain stack-frame prologue is copied as it is.
  {
    const uint32_t source[] = {0xA9BF7BFDu};  // stp x29, x30, [sp, #-16]!
    uint32_t destination[1] = {0};
    CHECK(caramel::relocate_prologue(source, destination, 1, 0x1000, 0x2000, &problem));
    CHECK(destination[0] == source[0]);
  }

  // B, BL, B.cond, CBZ, TBZ: the target survives the move, backwards or forwards.
  {
    const uint32_t instructions[] = {
        0x14000000u | 0x40u,           // b   +0x100
        0x94000000u | 0x10u,           // bl  +0x40
        0x54000000u | (0x20u << 5),    // b.eq +0x80
        0xB4000000u | (0x08u << 5),    // cbz x0, +0x20
        0x36000000u | (0x04u << 5),    // tbz x0, #0, +0x10
        0x14000000u | 0x3FFFFFFu,      // b   -4
    };
    // 128 bytes away, not 64 KB: TBZ/TBNZ only reach 32 KB, and a test that asks
    // the relocator to do the impossible would only prove the range check.
    for (uint32_t instruction : instructions) {
      uint32_t destination[1] = {0};
      CHECK(caramel::relocate_prologue(&instruction, destination, 1, 0x10000, 0x10080, &problem));
      CHECK(target_of(destination[0], 0x10080) == target_of(instruction, 0x10000));
    }

    // And the range check itself: TBZ cannot reach 64 KB away, so it is refused.
    {
      const uint32_t tbz = 0x36000000u | (0x04u << 5);
      uint32_t destination[1] = {0};
      problem = nullptr;
      CHECK(!caramel::relocate_prologue(&tbz, destination, 1, 0x10000, 0x20000, &problem));
      CHECK(problem != nullptr && strstr(problem, "test-bit") != nullptr);
    }
  }

  // ADR and ADRP.
  {
    const uint32_t adr = 0x10000000u | ((0x40u >> 2) << 5) | ((0x40u & 3) << 29);
    uint32_t destination[1] = {0};
    CHECK(caramel::relocate_prologue(&adr, destination, 1, 0x1000, 0x2000, &problem));
    CHECK(target_of(destination[0], 0x2000) == target_of(adr, 0x1000));

    const uint32_t adrp = 0x90000000u | ((0x10u >> 2) << 5) | ((0x10u & 3) << 29);
    CHECK(caramel::relocate_prologue(&adrp, destination, 1, 0x1000, 0x2000, &problem));
    CHECK(target_of(destination[0], 0x2000) == target_of(adrp, 0x1000));
  }

  // Literal loads of every width share the encoding, PRFM (literal) does not
  // relocate and must be refused rather than copied.
  {
    const uint32_t loads[] = {0x18000000u | (0x08u << 5),   // ldr  w0, +0x20
                              0x58000000u | (0x08u << 5),   // ldr  x0, +0x20
                              0x1C000000u | (0x08u << 5),   // ldr  s0, +0x20
                              0x5C000000u | (0x08u << 5),   // ldr  d0, +0x20
                              0x9C000000u | (0x08u << 5)};  // ldr  q0, +0x20
    for (uint32_t instruction : loads) {
      uint32_t destination[1] = {0};
      CHECK(caramel::relocate_prologue(&instruction, destination, 1, 0x1000, 0x2000, &problem));
      CHECK(target_of(destination[0], 0x2000) == target_of(instruction, 0x1000));
    }
    const uint32_t prfm = 0xD8000000u | (0x08u << 5);
    uint32_t destination[1] = {0};
    problem = nullptr;
    CHECK(!caramel::relocate_prologue(&prfm, destination, 1, 0x1000, 0x2000, &problem));
    CHECK(problem != nullptr && strstr(problem, "prfm") != nullptr);
  }

  // A function short enough to return inside the 16 bytes the patch overwrites is
  // refused, or the patch would run into the next function.
  {
    const uint32_t stubs[] = {
        0xD65F03C0u,                    // ret
        0xD61F0000u | (16u << 5),       // br  x16
        0xD63F0000u | (16u << 5),       // blr x16
    };
    for (uint32_t instruction : stubs) {
      uint32_t destination[1] = {0};
      problem = nullptr;
      CHECK(!caramel::relocate_prologue(&instruction, destination, 1, 0x1000, 0x2000, &problem));
      CHECK(problem != nullptr && strstr(problem, "short stub") != nullptr);
    }
    // The same instructions are fine when they are not in the way, and a frame
    // setup that ends in a return is still a stub: the check is on the bytes.
    const uint32_t frame_then_ret[] = {0xA9BF7BFDu, 0xD65F03C0u};
    uint32_t destination[2] = {0};
    problem = nullptr;
    CHECK(!caramel::relocate_prologue(frame_then_ret, destination, 2, 0x1000, 0x2000, &problem));
    CHECK(problem != nullptr && strstr(problem, "short stub") != nullptr);
  }

  // Out of range is refused, not silently truncated: an ADRP whose page offset no
  // longer fits 21 bits means the trampoline is too far away.
  {
    const uint32_t adrp = 0x90000000u | (0x7FFFFu << 5);
    uint32_t destination[1] = {0};
    problem = nullptr;
    CHECK(!caramel::relocate_prologue(&adrp, destination, 1, 0x1000, 0x4000000000ull, &problem));
    CHECK(problem != nullptr && strstr(problem, "adrp") != nullptr);
  }
}

}  // namespace

int main() {
  caramel::set_sink(quiet_log);
  test_signature();
  test_profiles();
  test_hook_plan();
  test_theme();
  test_ui_gate();
  test_layout();
  test_font();
  test_scene();
  test_detector();
  test_view_strings();
  test_relocate();
  printf("\n%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
