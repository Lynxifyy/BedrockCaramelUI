// Entry points for every loader this mod can be loaded by, and the glue between
// them and the portable core.
//
//   PLGetModRegistration()              preloader-android's C++ path (asked for first)
//   PLMod_Load/Enable/Disable/Unload    preloader-android's C lifecycle path
//   LeviMod_Load(JavaVM *, PLModInfo*)  the older LeviLauncher entry
//   JNI_OnLoad(JavaVM *, void *)        System.load / System.loadLibrary
//   universe_init/tick/shutdown         CaramelClient `.universe` (SweetLoader, RustyLoader)
//
// The preloader tries them in the order above and stops at the first one it finds,
// so all of them exist and all of them end in start(): a launcher can take
// whichever entry it knows, and being called twice is harmless.
//
// Why a watcher instead of hooking in PLMod_Load: a preload-native mod is loaded
// before the game library is mapped, so there is nothing to hook yet. Load
// answers true (the mod is present and healthy) and a watcher waits for
// libminecraftpe.so, identifies the build by signature, and hooks once. Every
// entry point pokes the same watcher, so a loader that calls `universe_tick` per
// frame also gets there without a thread.

#include <dlfcn.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "detect.h"
#include "engine_inline.h"
#include "gles.h"
#include "probe.h"
#include "ui_draw.h"
#include "ui_gate.h"
#include "hook_plan.h"
#include "layout.h"
#include "log.h"
#include "log_android.h"
#include "module.h"
#include "profiles.h"
#include "scene.h"
#include "theme.h"
#include "version.h"
#include "view_strings.h"

namespace {

constexpr const char* kGameLibrary = "libminecraftpe.so";
constexpr int kMaxHooks = 4;
constexpr int kWatchIntervalMs = 200;
// Once the library is found but its prologues are refused, retrying five times a
// second only fills the log; the retry is for a library that appears late.
constexpr int kWatchSlowIntervalMs = 2000;
constexpr int kMaxInstallAttempts = 6;
constexpr int kWatchTimeoutMs = 180000;  // three minutes: longer than any load

struct HookSlot {
  const char* name;
  void* handle;
};

// Defined below; the hook installer calls them once the profile is known, and
// start() seeds the config before the first hook.
void start_probes();
bool seed_config(const char* root);
void report_ui_api_gate();
void start_draw_probes();
void on_probe_hit(int slot, void* x0, void* x1);
void on_flush(void* self, long arg1, long arg2, long arg3, float f0, float f1, float f2, float f3);

// The draw-through-the-game's-own-UI path. Filled in by start_probes() once the
// gate has resolved, driven by the probe callbacks, and reported in the log.
caramel::UiDraw g_ui_draw;

struct State {
  bool started;
  bool hooks_installed;
  bool giving_up;
  volatile bool stop_watch;
  bool debug_build;
  bool watch_running;
  char mod_root[512];
  char package_root[512];
  caramel::Theme theme;
  caramel::Detector detector;
  caramel::ModuleInfo module;
  caramel::OverlayRenderer overlay;
  const caramel::Profile* profile;
  caramel::HookEngine engine;
  HookSlot hooks[kMaxHooks];
  int hook_count;
  int swap_calls;
  int draw_failures;
  int overlay_draws;
  int render_hits;
  int bindings_hits;
  int install_attempts;
  bool frame_menu_logged;
  bool render_installed;
  bool swap_installed;
  double status_started_ms;
  int status_marks;
};

State g_state;

// --- hook replacements -----------------------------------------------------

/**
 * The game's own entry points are called through these, typed with eight integer
 * arguments and a return value.
 *
 * AAPCS64 passes integer arguments in x0..x7 and a callee ignores arguments it
 * does not take, so forwarding eight register-width values works whatever the
 * real arity is (the compositor hook's shape is `this, int, int, int, int, int`
 * per the offset profile). Returning the call's value passes a real return
 * through; a `void` function ignores whatever is left in x0.
 */
using ForwardFn = uintptr_t (*)(uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t,
                                uintptr_t, uintptr_t);

ForwardFn g_render_original = nullptr;
ForwardFn g_bindings_original = nullptr;

using SwapFn = int (*)(void* display, void* surface);
SwapFn g_swap_original = nullptr;

double now_ms() {
  struct timespec now;
  clock_gettime(CLOCK_MONOTONIC, &now);
  return static_cast<double>(now.tv_sec) * 1000.0 + static_cast<double>(now.tv_nsec) / 1e6;
}

void draw_frame();

uintptr_t render_hook(uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3, uintptr_t a4,
                      uintptr_t a5, uintptr_t a6, uintptr_t a7) {
  g_state.render_hits += 1;
  if (g_state.render_hits == 1) {
    caramel::logf(caramel::Level::kInfo, "hook render: first call (this=%p)",
                  reinterpret_cast<const void*>(a0));
  }
  caramel::detector_note_ui_frame(&g_state.detector, now_ms());
  if (g_render_original != nullptr) {
    return g_render_original(a0, a1, a2, a3, a4, a5, a6, a7);
  }
  return 0;
}

uintptr_t bindings_hook(uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3, uintptr_t a4,
                        uintptr_t a5, uintptr_t a6, uintptr_t a7) {
  g_state.bindings_hits += 1;
  if (g_state.bindings_hits == 1) {
    caramel::logf(caramel::Level::kInfo, "hook bindings: first call (this=%p) after %d ui frame(s)",
                  reinterpret_cast<const void*>(a0), g_state.render_hits);
  }
  // `this` is the OreUI view; its route name is a libc++ string inside it, which
  // is why the scanner reads inline strings as well as pointers.
  if (a0 != 0) {
    const caramel::Reader reader = caramel::mapped_reader();
    char strings[caramel::kMaxViewStrings][caramel::kMaxViewStringChars];
    const int found = caramel::view_strings(reader, caramel::address_of(a0), 48, strings,
                                            caramel::kMaxViewStrings);
    if (found > 0) {
      const char* pointers[caramel::kMaxViewStrings];
      for (int index = 0; index < found; index += 1) {
        pointers[index] = strings[index];
      }
      const char* match =
          caramel::detector_note_strings(&g_state.detector, pointers, found, now_ms());
      if (match != nullptr) {
        caramel::logf(caramel::Level::kInfo, "menu route: %s", match);
      }
    }
  }
  if (g_bindings_original != nullptr) {
    return g_bindings_original(a0, a1, a2, a3, a4, a5, a6, a7);
  }
  return 0;
}

/** How long after the hooks went in the status line is repeated. */
constexpr int kStatusMarksMs[] = {2000, 6000, 15000, 30000};

/**
 * One line per mark, then silence. It answers the question a "the mod did
 * nothing" report cannot: whether the frame hooks fire at all, whether a route
 * was ever matched, and whether the overlay drew.
 */
void report_status() {
  const double now = now_ms();
  if (g_state.status_started_ms == 0) {
    g_state.status_started_ms = now;
  }
  const int marks = static_cast<int>(sizeof(kStatusMarksMs) / sizeof(kStatusMarksMs[0]));
  if (g_state.status_marks >= marks) {
    return;
  }
  if (now - g_state.status_started_ms < kStatusMarksMs[g_state.status_marks]) {
    return;
  }
  g_state.status_marks += 1;
  const caramel::Detector& detector = g_state.detector;
  caramel::logf(caramel::Level::kInfo,
                "status: %d ui frame(s), %d binding(s), %d swap(s), %d overlay draw(s), %d "
                "failure(s), menu from %s, route %s",
                g_state.render_hits, g_state.bindings_hits, g_state.swap_calls,
                g_state.overlay_draws, g_state.draw_failures,
                caramel::menu_source_name(caramel::detector_menu_source(detector, now)),
                detector.has_route ? detector.last_route : "not matched");
  // OreUI's route is optional now, so its silence is not a failure: the frame gate
  // covers it. What is a failure is no frame and no route, which draws nothing.
  if (caramel::detector_menu_source(detector, now) == caramel::MenuSource::kNone &&
      g_state.status_marks == marks - 1) {
    caramel::logf(caramel::Level::kWarn,
                  "no UI frame and no route in %d s: nothing is drawn. Set detect.override=on in "
                  "caramel.ini to draw the menu skin anyway",
                  kStatusMarksMs[marks - 1] / 1000);
  }
}

int swap_hook(void* display, void* surface) {
  g_state.swap_calls += 1;
  if (g_state.swap_calls == 1) {
    caramel::logf(caramel::Level::kInfo, "hook swap: first call (display=%p surface=%p)",
                  display, surface);
  }
  report_status();
  draw_frame();
  if (g_swap_original != nullptr) {
    return g_swap_original(display, surface);
  }
  return 0;
}

// --- drawing ---------------------------------------------------------------

void draw_menu_or_badge() {
  float width = 0;
  float height = 0;
  if (!caramel::overlay_surface_size(&width, &height)) {
    return;
  }
  caramel::Batch solid;
  caramel::Batch glyphs;
  caramel::batch_init(&solid, g_state.overlay.solid, caramel::kMaxSolidVertices);
  caramel::batch_init(&glyphs, g_state.overlay.glyphs, caramel::kMaxGlyphVertices);
  const double now = now_ms();
  const float seconds = static_cast<float>(now / 1000.0);

  const caramel::MenuSource source = caramel::detector_menu_source(g_state.detector, now);
  if (source == caramel::MenuSource::kFrame && !g_state.frame_menu_logged) {
    g_state.frame_menu_logged = true;
    caramel::logf(caramel::Level::kInfo,
                  "menu skin: drawn from the UI compositor frame; no OreUI route needed");
  }
  if (source == caramel::MenuSource::kOverrideOn || source == caramel::MenuSource::kRoute ||
      source == caramel::MenuSource::kFrame) {
    caramel::MenuLayout layout;
    if (!caramel::menu_layout(&layout, width, height, g_state.theme)) {
      return;
    }
    caramel::scene_menu(&solid, &glyphs, layout, g_state.theme, seconds);
  } else if (g_state.theme.badge_show) {
    caramel::BadgeLayout badge;
    const char* route = g_state.detector.has_route ? g_state.detector.last_route : nullptr;
    if (!caramel::badge_layout(&badge, width, height, route)) {
      return;
    }
    caramel::scene_badge(&solid, &glyphs, badge, g_state.theme, seconds);
  } else {
    return;
  }

  if (caramel::overlay_draw(&g_state.overlay, solid, glyphs, width, height)) {
    g_state.overlay_draws += 1;
  } else {
    g_state.draw_failures += 1;
    if (g_state.draw_failures == 1) {
      caramel::logf(caramel::Level::kError, "the overlay refused to draw; the skin is off");
    }
  }
}

void draw_frame() {
  if (!g_state.hooks_installed || g_state.overlay.failed) {
    return;
  }
  draw_menu_or_badge();
}

// --- hooking ---------------------------------------------------------------

const char* describe_hook(const char* name) {
  if (strcmp(name, "render") == 0) {
    return "DefaultUIRendererCompositorStage::render, the UI frame";
  }
  if (strcmp(name, "bindings") == 0) {
    return "OreUI::View::OnReadyForBindings, the route name; optional";
  }
  return "export";
}

bool add_hook(const caramel::Reader& reader, const caramel::Target& target, void* replacement) {
  if (g_state.hook_count >= kMaxHooks) {
    return false;
  }
  void* trampoline = nullptr;
  void* handle = nullptr;
  const caramel::HookOutcome outcome =
      caramel::install_verified(g_state.engine, reader, target, replacement, &trampoline, &handle);
  if (outcome == caramel::HookOutcome::kInstalled || g_state.install_attempts == 0) {
    caramel::logf(outcome == caramel::HookOutcome::kInstalled ? caramel::Level::kInfo
                                                             : caramel::Level::kError,
                  "hook %s (%s): target %p, %s", target.name, describe_hook(target.name),
                  target.address, caramel::outcome_name(outcome));
  }
  if (outcome != caramel::HookOutcome::kInstalled) {
    return false;
  }
  if (strcmp(target.name, "render") == 0) {
    g_render_original = reinterpret_cast<ForwardFn>(trampoline);
  } else if (strcmp(target.name, "bindings") == 0) {
    g_bindings_original = reinterpret_cast<ForwardFn>(trampoline);
  }
  g_state.hooks[g_state.hook_count].name = target.name;
  g_state.hooks[g_state.hook_count].handle = handle;
  g_state.hook_count += 1;
  return true;
}

/**
 * An EGL export, from libEGL rather than the global scope.
 *
 * `dlsym(RTLD_DEFAULT, ...)` found nothing inside the launcher's namespace, and
 * even where it works, libEGL is loaded lazily: a lookup at hook time can
 * legitimately be too early. RTLD_NOLOAD first keeps a second copy from being
 * mapped when the game already has one.
 */
void* resolve_egl_export(const char* name) {
  static void* egl = nullptr;
  static bool tried = false;
  if (!tried) {
    tried = true;
    egl = dlopen("libEGL.so", RTLD_NOW | RTLD_NOLOAD);
    if (egl == nullptr) {
      egl = dlopen("libEGL.so", RTLD_NOW);
    }
    if (egl == nullptr) {
      const char* error = dlerror();
      caramel::logf(caramel::Level::kWarn, "dlopen(libEGL.so) failed: %s",
                    error != nullptr ? error : "no reason given");
    }
  }
  void* symbol = dlsym(RTLD_DEFAULT, name);
  if (symbol == nullptr && egl != nullptr) {
    symbol = dlsym(egl, name);
  }
  if (symbol == nullptr && egl != nullptr) {
    using GetProcAddress = void* (*)(const char*);
    const auto get_proc = reinterpret_cast<GetProcAddress>(dlsym(egl, "eglGetProcAddress"));
    if (get_proc != nullptr) {
      symbol = get_proc(name);
    }
  }
  return symbol;
}

void install_hooks(const caramel::Reader& reader) {
  const void* base = caramel::address_of(g_state.module.base);
  // Each game hook stands on its own: a verified compositor with a refused
  // bindings still leaves the frame signal, and a refused compositor still lets
  // the swap hook draw the badge.
  g_state.render_installed =
      add_hook(reader, caramel::target_of(g_state.profile->render, "render", base),
               reinterpret_cast<void*>(&render_hook));
  add_hook(reader, caramel::target_of(g_state.profile->bindings, "bindings", base),
           reinterpret_cast<void*>(&bindings_hook));

  // eglSwapBuffers is an export, not an RVA, so it needs no profile. Exactly one
  // of the two swap names is hooked: the damage-aware one is a superset, and
  // hooking both drew every frame twice.
  void* swap = resolve_egl_export("eglSwapBuffers");
  const char* swap_name = "swap(eglSwapBuffers)";
  if (swap == nullptr) {
    swap = resolve_egl_export("eglSwapBuffersWithDamageKHR");
    swap_name = "swap(eglSwapBuffersWithDamageKHR)";
  }
  if (swap == nullptr) {
    if (g_state.install_attempts == 0) {
      caramel::logf(caramel::Level::kError,
                    "no EGL swap export, even from libEGL itself; the overlay cannot draw");
    }
    return;
  }
  caramel::Target target{swap_name, swap, nullptr};
  void* trampoline = nullptr;
  void* handle = nullptr;
  // No recorded signature: dlsym resolved the export, which is the verification
  // available for a libc/EGL symbol. See install_export in core/hook_plan.h.
  if (caramel::install_export(g_state.engine, target, reinterpret_cast<void*>(&swap_hook),
                              &trampoline, &handle) == caramel::HookOutcome::kInstalled) {
    g_state.swap_installed = true;
    g_swap_original = reinterpret_cast<SwapFn>(trampoline);
    g_state.hooks[g_state.hook_count].name = swap_name;
    g_state.hooks[g_state.hook_count].handle = handle;
    g_state.hook_count += 1;
  }
}

void unhook_all() {
  for (int index = 0; index < g_state.hook_count; index += 1) {
    if (g_state.hooks[index].handle != nullptr &&
        !g_state.engine.remove(g_state.engine.ctx, g_state.hooks[index].handle)) {
      caramel::logf(caramel::Level::kWarn, "%s: could not be unhooked", g_state.hooks[index].name);
    }
    g_state.hooks[index].handle = nullptr;
  }
  g_state.hook_count = 0;
  g_state.hooks_installed = false;
  g_render_original = nullptr;
  g_bindings_original = nullptr;
  g_swap_original = nullptr;
}

// --- startup ---------------------------------------------------------------

/**
 * The mod root, in order of preference:
 *
 *   1. the package path the loader named (PLModInfo.mod_root_path) — the folder
 *      the user can see and edit;
 *   2. the same folder found by scanning Android/media, for the C++ registration
 *      path, where the launcher passes no path at all;
 *   3. this library's own directory — the launcher's cache copy, which is where
 *      caramel.log and caramel.ini end up if nothing else can be written.
 */
const char* mod_root() {
  if (g_state.mod_root[0] != '\0') {
    return g_state.mod_root;
  }
  if (g_state.package_root[0] != '\0') {
    return g_state.package_root;
  }
  if (caramel::find_package_directory(g_state.package_root,
                                      static_cast<int>(sizeof(g_state.package_root)))) {
    return g_state.package_root;
  }
  return caramel::library_directory();
}

/**
 * Looks for the game library and, once it is mapped, identifies the build and
 * hooks it. Called by the watcher thread and by every entry point.
 */
bool try_start(const char* reason) {
  if (g_state.hooks_installed) {
    return true;
  }
  if (!caramel::find_module(kGameLibrary, &g_state.module)) {
    return false;  // not loaded yet
  }
  caramel::logf(caramel::Level::kInfo, "%s: %s at %p (span %lu), from %s", reason, kGameLibrary,
                reinterpret_cast<void*>(g_state.module.base),
                static_cast<unsigned long>(g_state.module.span), g_state.module.path);

  const caramel::Reader reader = caramel::mapped_reader();
  g_state.profile = caramel::select_profile(reader, caramel::address_of(g_state.module.base));
  if (g_state.profile == nullptr) {
    char supported[128];
    caramel::describe_profiles(supported, static_cast<int>(sizeof(supported)));
    caramel::logf(caramel::Level::kError,
                  "this library matches none of the supported builds (%s): no hooks and nothing "
                  "drawn. Add a profile from this build's library.",
                  supported);
    g_state.giving_up = true;
    return false;
  }
  caramel::logf(caramel::Level::kInfo, "using the %s profile (%s), hook engine: built-in",
                g_state.profile->label, g_state.profile->versionName);

  if (!caramel::overlay_load(&g_state.overlay)) {
    caramel::logf(caramel::Level::kWarn, "GLES2 is not available: hooks only, nothing drawn");
  }
  install_hooks(reader);
  g_state.hooks_installed = g_state.hook_count > 0;
  if (!g_state.hooks_installed) {
    g_state.install_attempts += 1;
    if (g_state.install_attempts >= kMaxInstallAttempts) {
      g_state.giving_up = true;
      caramel::logf(caramel::Level::kError,
                    "no hook installed after %d attempts: every prologue was refused, so nothing "
                    "is hooked and nothing is drawn. The mod stays loaded and keeps logging",
                    g_state.install_attempts);
    } else if (g_state.install_attempts == 1) {
      caramel::logf(caramel::Level::kWarn,
                    "no hook installed yet: retrying quietly up to %d times, then giving up",
                    kMaxInstallAttempts);
    }
  }
  caramel::logf(g_state.hooks_installed ? caramel::Level::kInfo : caramel::Level::kError,
                "%d hook(s) installed", g_state.hook_count);
  const char* overlay_state = g_state.overlay.failed
                                  ? "FAILED to initialise"
                                  : (g_state.overlay.ready ? "ready" : "not loaded");
  caramel::logf(caramel::Level::kInfo,
                "draw path: render hook %s, swap hook %s, overlay %s, overlay_draw errors %d",
                g_state.render_installed ? "installed" : "NOT installed",
                g_state.swap_installed ? "installed" : "NOT installed", overlay_state,
                g_state.draw_failures);
  if (!g_state.swap_installed) {
    caramel::logf(caramel::Level::kError,
                  "no swap hook, so overlay_draw() cannot run at all: the skin will not appear "
                  "however the detector decides");
  }
  start_probes();
  report_ui_api_gate();
  return g_state.hooks_installed;
}

/**
 * Watches the two slots the draw path reads from, and hooks the one it draws
 * from.
 *
 * `drawText` and `fillRectangle` are *interceptors*: read-only, so the game's own
 * call still happens exactly as it would have and the only thing that comes out
 * of them is the font pointer and the argument-shape evidence in the log.
 *
 * `flushImages` is a *replacement*: the draw happens inside it, and drawing is
 * calling into the game, which is not something a read-only interceptor may do.
 * The replacement owns the call, draws, then hands the original its own
 * arguments.
 */
void start_draw_probes() {
  const char* version = g_state.profile->versionName;
  const caramel::UiResolved resolved = caramel::ui_gate_resolve(g_state.theme.ui_api, version);
  if (!resolved.allowed) {
    caramel::logf(caramel::Level::kWarn,
                  "ui.draw_test: not drawing because draw.ui_api was refused: %s",
                  caramel::gate_reason_text(resolved.reason));
    return;
  }
  g_ui_draw.fill_slot = resolved.fill_slot;
  g_ui_draw.text_slot = resolved.text_slot;
  g_ui_draw.flush_slot = resolved.flush_slot;
  for (int index = 0; index < 4; index += 1) {
    g_ui_draw.rect[index] = g_state.theme.ui_api.rect[index];
    g_ui_draw.color[index] = g_state.theme.ui_api.color[index];
  }
  snprintf(g_ui_draw.label, sizeof(g_ui_draw.label), "%s", g_state.theme.ui_api.label);
  const char* root = mod_root();
  if (root != nullptr) {
    snprintf(g_ui_draw.guard_path, sizeof(g_ui_draw.guard_path), "%s/ui_draw.guard", root);
  }
  if (!caramel::ui_draw_prepare(&g_ui_draw, g_state.theme)) {
    caramel::logf(caramel::Level::kError, "ui_draw: %s", caramel::ui_draw_status(&g_ui_draw));
    return;
  }

  const uintptr_t base = reinterpret_cast<uintptr_t>(caramel::address_of(g_state.module.base));
  caramel::ProbeTarget targets[2];
  int count = 0;
  const struct {
    const char* name;
    int slot;
  } watched[2] = {{"drawText", resolved.text_slot}, {"fillRectangle", resolved.fill_slot}};
  for (int index = 0; index < 2; index += 1) {
    const caramel::UiSlot* entry = caramel::ui_slot_find(version, watched[index].name);
    if (entry == nullptr) {
      caramel::logf(caramel::Level::kError, "ui.draw_test: no %s entry for %s", watched[index].name,
                    version);
      return;
    }
    targets[count].slot = watched[index].slot;
    targets[count].address = reinterpret_cast<void*>(base + entry->rva);
    count += 1;
  }
  caramel::probe_set_hit_callback(on_probe_hit);
  // Three hits each: enough to see the argument registers twice over and to tell
  // a stable call from a one-off, without turning a per-frame virtual into a
  // per-frame log line.
  const int installed = caramel::probe_install(targets, count, 3);

  const caramel::UiSlot* flush = caramel::ui_slot_find(version, "flushImages");
  void* flush_stub = nullptr;
  if (flush != nullptr) {
    flush_stub = caramel::flush_hook_install(reinterpret_cast<void*>(base + flush->rva), on_flush);
  }
  caramel::logf(flush_stub != nullptr ? caramel::Level::kInfo : caramel::Level::kError,
                "ui.draw_test: %d interceptor(s), flush hook %s (fill %d, text %d, flush %d, "
                "label \"%s\")",
                installed, flush_stub != nullptr ? "installed" : "not installed",
                resolved.fill_slot, resolved.text_slot, resolved.flush_slot, g_ui_draw.label);
}

/**
 * Runs inside the flush replacement, before the original submits its batch, on
 * the game's UI thread. `self` is the live context; the other three integers and
 * four floats are logged for the first few hits so the measured argument shape
 * can be checked against what the game really passes.
 */
void on_flush(void* self, long arg1, long arg2, long arg3, float f0, float f1, float f2, float f3) {
  static caramel::Reader reader;
  if (reader.read == nullptr) {
    reader = caramel::mapped_reader();
  }
  static unsigned long long hits = 0;
  hits += 1;
  if (hits <= 3) {
    caramel::logf(caramel::Level::kInfo,
                  "probe slot %d hit %llu: this=%p x1=%p x2=%p x3=%p s0=%.3f s1=%.3f s2=%.3f "
                  "s3=%.3f",
                  g_ui_draw.flush_slot, hits, self, reinterpret_cast<const void*>(arg1),
                  reinterpret_cast<const void*>(arg2), reinterpret_cast<const void*>(arg3),
                  static_cast<double>(f0), static_cast<double>(f1), static_cast<double>(f2),
                  static_cast<double>(f3));
  }
  caramel::ui_draw_on_flush(&g_ui_draw, reader, self);
  if (g_ui_draw.drew_fill && g_ui_draw.draw_calls == 1) {
    caramel::logf(caramel::Level::kInfo, "ui_draw: %s", caramel::ui_draw_status(&g_ui_draw));
  }
}

/**
 * Runs inside an interceptor, before the slot's own instructions. Observation
 * only: the font pointer is the one thing the draw path takes from here, and only
 * from a `drawText` hit — a `fillRectangle` hit's x1 is a rectangle, not a font.
 */
void on_probe_hit(int slot, void* x0, void* x1) {
  if (slot != g_ui_draw.text_slot) {
    return;
  }
  static caramel::Reader reader;
  if (reader.read == nullptr) {
    reader = caramel::mapped_reader();
  }
  caramel::ui_draw_note_text(&g_ui_draw, reader, x0, x1);
}

void start_probes() {
  if (g_state.profile == nullptr) {
    return;
  }
  // The draw path needs the two slots the game calls while its UI batch is open:
  // the text flush, where a font is visible and text can be queued, and the image
  // flush, where a rectangle can be. `draw.ui_api` decides whether they are used.
  if (g_state.theme.ui_api.draw_test) {
    start_draw_probes();
  }
  if (g_state.theme.probe.count <= 0) {
    return;
  }
  caramel::ProbeTarget targets[16];
  int count = 0;
  const uintptr_t base = reinterpret_cast<uintptr_t>(caramel::address_of(g_state.module.base));
  for (int index = 0; index < g_state.theme.probe.count; index += 1) {
    const int slot = g_state.theme.probe.slots[index];
    const caramel::UiSlot* entry = nullptr;
    for (int candidate = 0; candidate < caramel::kUiSlotCount; candidate += 1) {
      if (caramel::kUiSlots[candidate].slot == slot &&
          strcmp(caramel::kUiSlots[candidate].version, g_state.profile->versionName) == 0) {
        entry = &caramel::kUiSlots[candidate];
        break;
      }
    }
    if (entry == nullptr) {
      caramel::logf(caramel::Level::kWarn,
                    "probe slot %d is not in the slot map for %s: not watching it", slot,
                    g_state.profile->versionName);
      continue;
    }
    // The flush slot is already a replacement hook when the draw path is on, and
    // a second hook on the same address is a conflict, not a second opinion.
    if (g_ui_draw.prepared && slot == g_ui_draw.flush_slot) {
      caramel::logf(caramel::Level::kInfo,
                    "probe slot %d is the draw path's flush hook: watching it as an interceptor "
                    "as well would hook one address twice, so it is skipped",
                    slot);
      continue;
    }
    targets[count].slot = slot;
    targets[count].address = reinterpret_cast<void*>(base + entry->rva);
    count += 1;
  }
  if (count == 0) {
    return;
  }
  const int installed = caramel::probe_install(targets, count, g_state.theme.probe.max_hits);
  caramel::logf(caramel::Level::kInfo, "%d of %d probe(s) installed (read-only, pass-through)",
                installed, count);
}

/**
 * `draw.ui_api` is gated, so this reports what the gate decided and why, and
 * installs the two interceptors the draw path draws from.
 */
void report_ui_api_gate() {
  if (!g_state.theme.ui_api.enabled) {
    return;
  }
  const char* version = g_state.profile == nullptr ? nullptr : g_state.profile->versionName;
  const caramel::GateDecision decision = caramel::ui_gate_evaluate(g_state.theme.ui_api, version);
  if (decision.allowed) {
    caramel::logf(caramel::Level::kInfo, "draw.ui_api: gate passed (%s)", decision.detail);
    return;
  }
  caramel::logf(caramel::Level::kWarn, "draw.ui_api refused: %s (%s)",
                caramel::gate_reason_text(decision.reason), decision.detail);
}

void* watch_thread(void*) {
  const double started = now_ms();
  while (!g_state.stop_watch) {
    if (try_start("watcher")) {
      caramel::logf(caramel::Level::kInfo, "ready (took %.0f ms)", now_ms() - started);
      return nullptr;
    }
    if (g_state.giving_up) {
      return nullptr;
    }
    if (now_ms() - started > kWatchTimeoutMs) {
      const bool game = strstr(caramel::process_name(), "minecraft") != nullptr;
      caramel::logf(game ? caramel::Level::kError : caramel::Level::kInfo,
                    "%s did not appear in process %s within %d s%s",
                    kGameLibrary, caramel::process_name(), kWatchTimeoutMs / 1000,
                    game ? "; it should have been there" : "");
      return nullptr;
    }
    usleep((g_state.install_attempts == 0 ? kWatchIntervalMs : kWatchSlowIntervalMs) * 1000);
  }
  return nullptr;
}

bool start(const char* mod_root_path, const char* reason) {
  if (!g_state.started) {
    if (mod_root_path != nullptr && mod_root_path[0] != '\0') {
      snprintf(g_state.mod_root, sizeof(g_state.mod_root), "%s", mod_root_path);
    }
    caramel::install_log_sink(mod_root());
    const char* root = mod_root();
    caramel::logf(caramel::Level::kInfo, "mod root: %s (%s)", root,
                  g_state.mod_root[0] != '\0' ? "named by the loader"
                                              : "found on device, the loader named none");
    char config[600];
    snprintf(config, sizeof(config), "%s/caramel.ini", root);
    const bool configured = caramel::theme_load(&g_state.theme, config);
    if (configured) {
      caramel::logf(caramel::Level::kInfo, "config: %s", config);
    } else {
      // Defaults, not "off": draw.ui_api and ui.draw_test are on in theme_defaults,
      // so a missing caramel.ini still draws. The example the package ships is
      // copied into place so the next launch has a file to edit.
      const bool seeded = seed_config(root);
      caramel::logf(caramel::Level::kInfo,
                    "no caramel.ini at %s: defaults in use (draw.ui_api on, ui.draw_test on); %s",
                    config, seeded ? "caramel.ini.example was copied to caramel.ini for editing"
                                   : "no example to copy, so nothing was written");
    }
    caramel::detector_init(&g_state.detector, g_state.theme);
    g_state.engine = caramel::inline_engine();
    g_state.started = true;
  }
  if (try_start(reason)) {
    return true;
  }
  if (!g_state.watch_running && !g_state.giving_up) {
    g_state.watch_running = true;
    pthread_t thread;
    if (pthread_create(&thread, nullptr, watch_thread, nullptr) == 0) {
      pthread_detach(thread);
    } else {
      g_state.watch_running = false;
      caramel::logf(caramel::Level::kWarn, "no watcher thread; a per-frame loader has to tick");
    }
  }
  // True means "the mod is loaded and healthy", not "the game is hooked": the
  // game library usually is not mapped yet, and a false return makes the launcher
  // report the mod as broken.
  return true;
}

/**
 * Copies caramel.ini.example to caramel.ini next to it, so that a first launch
 * leaves a file to edit instead of only the example. Returns whether it wrote.
 */
bool seed_config(const char* root) {
  char from[600];
  char to[600];
  snprintf(from, sizeof(from), "%s/caramel.ini.example", root);
  snprintf(to, sizeof(to), "%s/caramel.ini", root);
  FILE* source = fopen(from, "r");
  if (source == nullptr) {
    return false;
  }
  FILE* target = fopen(to, "w");
  if (target == nullptr) {
    fclose(source);
    return false;
  }
  bool written = true;
  char buffer[512];
  size_t read = 0;
  while ((read = fread(buffer, 1, sizeof(buffer), source)) > 0) {
    if (fwrite(buffer, 1, read, target) != read) {
      written = false;
      break;
    }
  }
  fclose(source);
  if (fclose(target) != 0) {
    written = false;
  }
  return written;
}

bool disable_all() {
  caramel::probe_uninstall();
  caramel::flush_hook_uninstall();
  if (g_state.started) {
    caramel::overlay_end(&g_state.overlay);
    unhook_all();
    caramel::logf(caramel::Level::kInfo, "disabled: every hook is out");
  }
  return true;
}

void shutdown_all() {
  g_state.stop_watch = true;
  caramel::probe_uninstall();
  caramel::flush_hook_uninstall();
  caramel::overlay_end(&g_state.overlay);
  if (g_state.started) {
    unhook_all();
    caramel::inline_engine_shutdown();
  }
}

/**
 * The unconditional first line of every entry point: it opens the log sink and
 * then says who called and where it is running. No decision is taken and nothing
 * can return early before this, so a launch that reaches this library at all
 * leaves either caramel.log or a logcat line explaining the file.
 */
void log_entry(const char* entry) {
  caramel::install_log_sink(mod_root());
  const char* path = caramel::log_file_path();
  caramel::logf(caramel::Level::kInfo, "CaramelUI %s: %s in %s (pid %d), log %s", caramel::kVersion,
                entry, caramel::process_name(), getpid(), path[0] != '\0' ? path : "logcat only");
}

}  // namespace

// --- preload-native: the C++ registration (preloader-android pl/Mod.hpp) ----

/*
 * The preloader looks for PLGetModRegistration first and, when it finds it,
 * never asks for PLMod_Load. ModContext is the preloader's own object: only its
 * address is ever handled here, so the type is declared incomplete and no field
 * of it is read. The layout below is pl::mod::ModRegistration as that header
 * declares it — a struct of five pointers, in this order.
 */
namespace plapi {

struct ModContext;

using LifecycleFunction = bool (*)(void* instance, ModContext& context);

struct ModRegistration {
  void* instance;
  LifecycleFunction load;
  LifecycleFunction enable;
  LifecycleFunction disable;
  LifecycleFunction unload;
};

bool on_load(void*, ModContext&) {
  log_entry("PLGetModRegistration.load");
  return start(nullptr, "PLGetModRegistration.load");
}

bool on_enable(void*, ModContext&) {
  log_entry("PLGetModRegistration.enable");
  return start(nullptr, "PLGetModRegistration.enable");
}

bool on_disable(void*, ModContext&) {
  log_entry("PLGetModRegistration.disable");
  return disable_all();
}

bool on_unload(void*, ModContext&) {
  log_entry("PLGetModRegistration.unload");
  shutdown_all();
  return true;
}

}  // namespace plapi

extern "C" __attribute__((visibility("default"))) plapi::ModRegistration* PLGetModRegistration(void) {
  static plapi::ModRegistration registration{nullptr, plapi::on_load, plapi::on_enable,
                                             plapi::on_disable, plapi::on_unload};
  log_entry("PLGetModRegistration");
  return &registration;
}

// --- preload-native: the C lifecycle (preloader-android LegacyMod.h) -------

/*
 * The loader's PLModInfo, from preloader-android src/pl/legacy/LegacyMod.h. Only
 * `size` and `mod_root_path` are read: a newer preloader may append fields, so
 * nothing past what `size` covers is touched. `mod_root_path` is the point — the
 * launcher copies a package into its cache and loads the entry from there, but
 * keeps the config in the package folder.
 */
typedef struct {
  uint32_t size;
  const char* mod_id;
  const char* display_name;
  const char* author;
  const char* version;
  const char* entry_path;
  const char* entry_file_name;
  const char* library_path;
  const char* icon_path;
  const char* manifest_path;
  const char* mod_root_path;
} pl_mod_info;

/*
 * The root the launcher keeps the package in, when it passes one. The preloader
 * copies the package to its cache and loads the entry from there, so mod_root()
 * falls back to the directory the library itself sits in — which is that copy,
 * next to manifest.json.
 */
const char* root_of(const void* mod_info) {
  const pl_mod_info* info = static_cast<const pl_mod_info*>(mod_info);
  if (info != nullptr && info->size >= sizeof(pl_mod_info) && info->mod_root_path != nullptr) {
    return info->mod_root_path;
  }
  return nullptr;
}

extern "C" __attribute__((visibility("default"))) bool PLMod_Load(void* vm, const void* mod_info) {
  (void)vm;
  log_entry("PLMod_Load");
  return start(root_of(mod_info), "PLMod_Load");
}

extern "C" __attribute__((visibility("default"))) bool PLMod_Enable(void) {
  log_entry("PLMod_Enable");
  return start(nullptr, "PLMod_Enable");
}

extern "C" __attribute__((visibility("default"))) bool PLMod_Disable(void) {
  log_entry("PLMod_Disable");
  return disable_all();
}

/* bool: preloader-android's PLModLifecycleFunc returns whether the phase ran. */
extern "C" __attribute__((visibility("default"))) bool PLMod_Unload(void) {
  log_entry("PLMod_Unload");
  shutdown_all();
  return true;
}

/* void, two arguments: the older LeviLauncher entry, still asked for first. */
extern "C" __attribute__((visibility("default"))) void LeviMod_Load(void* vm, const void* mod_info) {
  (void)vm;
  log_entry("LeviMod_Load");
  start(root_of(mod_info), "LeviMod_Load");
}

// --- JNI -------------------------------------------------------------------

/* System.loadLibrary(); jint is 32-bit, so the return type is spelled out. */
extern "C" __attribute__((visibility("default"))) int32_t JNI_OnLoad(void* vm, void* reserved) {
  (void)vm;
  (void)reserved;
  log_entry("JNI_OnLoad");
  start(nullptr, "JNI_OnLoad");
  return 0x00010006;  // JNI_VERSION_1_6
}

// --- .universe (SweetLoader, RustyLoader) ----------------------------------

/* The engine's host table is read for its size and ABI only; see the shim. */
#define CARAMEL_UNIVERSE_ABI_VERSION 1u
#define CARAMEL_UNIVERSE_POINTERS 8u
#define CARAMEL_UNIVERSE_TABLE_SIZE \
  (2u * (unsigned)sizeof(uint32_t) + CARAMEL_UNIVERSE_POINTERS * (unsigned)sizeof(void*))

extern "C" __attribute__((visibility("default"))) void universe_init(const void* table) {
  if (table != nullptr) {
    const uint32_t* header = static_cast<const uint32_t*>(table);
    if (header[0] < CARAMEL_UNIVERSE_TABLE_SIZE || header[1] != CARAMEL_UNIVERSE_ABI_VERSION) {
      log_entry("universe_init");
      caramel::logf(caramel::Level::kError, "universe host table %u/%u is not one this mod knows",
                    header[0], header[1]);
      return;
    }
  }
  log_entry("universe_init");
  start(nullptr, "universe_init");
}

extern "C" __attribute__((visibility("default"))) void universe_tick(void) {
  // Engines that drive a mod per frame call this, and it is the cheapest place to
  // notice the game library appearing if no watcher thread was started. Only the
  // first call is logged: it is the one that says this loader is alive.
  static bool announced = false;
  if (!announced) {
    announced = true;
    log_entry("universe_tick");
  }
  if (g_state.started && !g_state.hooks_installed && !g_state.giving_up) {
    try_start("universe_tick");
  }
}

extern "C" __attribute__((visibility("default"))) void universe_shutdown(void) {
  log_entry("universe_shutdown");
  g_state.stop_watch = true;
  caramel::probe_uninstall();
  caramel::flush_hook_uninstall();
  caramel::overlay_end(&g_state.overlay);
  if (g_state.started) {
    unhook_all();
  }
}
