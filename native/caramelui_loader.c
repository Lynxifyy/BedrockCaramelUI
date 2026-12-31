/*
 * libcaramelui.so — a one-line loader for the Frida gadget.
 *
 * Patching an APK to run a Frida script normally means editing smali to call
 * System.loadLibrary("gadget") and then hoping the gadget finds its config. This
 * shim reduces that to a single System.loadLibrary("caramelui"):
 *
 *   lib/arm64-v8a/libcaramelui.so       this file
 *   lib/arm64-v8a/libgadget.so          frida-gadget renamed (tools/fetch_gadget.sh)
 *   lib/arm64-v8a/libgadget.script.so   the payload
 *
 * or, as a launcher package, the same two payload files under names that are not .so
 * (`gadget.bin`, `payload.js`), because a preload-native package may contain exactly
 * one .so. Either way this shim finds them beside itself with dladdr(), stages them
 * into a private directory as `libgadget.so` + `libgadget.config` + the script, and
 * loads that copy — see the staging comment below for why the names matter.
 *
 * Three mod loaders have to be able to start it, so it exports three entry-point
 * families over the same ensure_gadget() call:
 *
 *   JNI_OnLoad(JavaVM *, void *)      System.loadLibrary("caramelui") — a repacked APK
 *   PLMod_Load(JavaVM *, void *)      LeviLauncher / CaramelClient `preload-native` mods
 *   universe_init(const void *)       CaramelClient `.universe` (SweetLoader, RustyLoader)
 *
 * The `preload-native` and `.universe` signatures are the loaders' own: LeviLauncher's
 * preloader resolves PLMod_Load/Enable/Disable/Unload, and the `.universe` engines
 * resolve universe_init/tick/shutdown on a dlopen'd native_lib. Every one of them is a
 * thin wrapper — the work (find the gadget, load it once) is shared, and loading twice
 * is a no-op rather than a second gadget in the process.
 *
 * Logging is resolved at run time with dlsym(RTLD_DEFAULT, "__android_log_print")
 * instead of being linked from liblog: native mod loaders dlopen this library from
 * a private directory, in a namespace that does not always expose liblog, and a
 * lazy __android_log_print import then fails the whole load with "cannot locate
 * symbol __android_log_print". A loader that cannot be loaded cannot report
 * anything, so the only hard dependencies here are libc and libdl.
 *
 * Override the gadget path with the CARAMELUI_GADGET environment variable and watch
 * logcat:
 *
 *   adb logcat -s CaramelUI:* frida:*
 */

#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define CARAMEL_TAG "CaramelUI"
/* Values from <android/log.h>; spelled out so no liblog symbol is referenced. */
#define CARAMEL_LOG_INFO 4
#define CARAMEL_LOG_ERROR 6

#ifndef JNI_VERSION_1_6
#define JNI_VERSION_1_6 0x00010006
#endif

typedef int (*log_print_fn)(int priority, const char *tag, const char *format, ...);
typedef int (*log_write_fn)(int priority, const char *tag, const char *text);

static void *g_gadget = NULL;

static void log_line(int priority, const char *format, ...) {
  char message[512];
  va_list args;
  va_start(args, format);
  vsnprintf(message, sizeof(message), format, args);
  va_end(args);

  const char *prefix = priority == CARAMEL_LOG_ERROR ? "E/" CARAMEL_TAG ": " : "I/" CARAMEL_TAG ": ";

#ifdef __ANDROID__
  static log_print_fn log_print = NULL;
  static log_write_fn log_write = NULL;
  static int resolved = 0;
  if (!resolved) {
    log_print = (log_print_fn)dlsym(RTLD_DEFAULT, "__android_log_print");
    if (log_print == NULL) {
      log_write = (log_write_fn)dlsym(RTLD_DEFAULT, "__android_log_write");
    }
    resolved = 1;
  }
  if (log_print != NULL) {
    log_print(priority, CARAMEL_TAG, "%s", message);
    return;
  }
  if (log_write != NULL) {
    log_write(priority, CARAMEL_TAG, message);
    return;
  }
#endif

  if (write(2, prefix, strlen(prefix)) < 0) {
    return;
  }
  if (write(2, message, strlen(message)) < 0) {
    return;
  }
  if (write(2, "\n", 1) < 0) {
    return;
  }
}

#define LOGI(...) log_line(CARAMEL_LOG_INFO, __VA_ARGS__)
#define LOGE(...) log_line(CARAMEL_LOG_ERROR, __VA_ARGS__)

/* Directory of this library, with a trailing slash. */
static int own_directory(char *out, size_t size) {
  Dl_info info;
  if (dladdr((void *)own_directory, &info) == 0 || info.dli_fname == NULL) {
    return -1;
  }
  const char *slash = strrchr(info.dli_fname, '/');
  if (slash == NULL) {
    return -1;
  }
  size_t length = (size_t)(slash - info.dli_fname) + 1;
  if (length >= size) {
    return -1;
  }
  memcpy(out, info.dli_fname, length);
  out[length] = '\0';
  return 0;
}

/*
 * The gadget reads its configuration from a file named after its own path with the
 * extension replaced by ".config" — `libgadget.so` beside `libgadget.config` — and it
 * looks beside itself, not in the working directory. Frida 17 reads neither
 * `libgadget.config.so` nor `libgadget.so.config`; with no config it falls back to
 * listening on 127.0.0.1:27042, which looks like a working load and then never runs
 * the script.
 *
 * Two launcher rules decide where the files can live:
 *
 *   - A preload-native package may contain exactly one .so (LeviLauncher counts them),
 *     so a package for a launcher carries the gadget and the script as `gadget.bin`
 *     and `payload.js`.
 *   - A patched APK keeps everything in lib/<abi>/, where only `lib*.so` names
 *     survive packaging, and that directory is read-only to the app.
 *
 * So the packaged names are not what the gadget is given. This shim finds the pair by
 * any of their known names, stages them into a writable directory as
 * `libgadget.so` + `libgadget.config` + the script, and writes the config itself with
 * an absolute script path. A shipped config is not read at all: one with the right
 * name and a stale script path would be silently ignored, and a config file the
 * package cannot legally contain is worse than no config file.
 */

static const char *const GADGET_NAMES[] = {"libgadget.so", "gadget.bin"};
static const char *const SCRIPT_NAMES[] = {"libgadget.script.so", "payload.js"};
#define GADGET_NAME_COUNT ((int)(sizeof(GADGET_NAMES) / sizeof(GADGET_NAMES[0])))
#define SCRIPT_NAME_COUNT ((int)(sizeof(SCRIPT_NAMES) / sizeof(SCRIPT_NAMES[0])))

#define RUNTIME_DIR ".caramelui"
#define STAGED_GADGET "libgadget.so"
#define STAGED_CONFIG "libgadget.config"

/* `dir` may already end in a slash (own_directory() leaves one), so the separator is
 * only added when it is missing — a doubled slash is legal but makes the paths in the
 * log and in the config harder to match against. */
static int join_path(char *out, size_t size, const char *dir, const char *name) {
  size_t length = strlen(dir);
  const char *separator = length > 0 && dir[length - 1] == '/' ? "" : "/";
  int written = snprintf(out, size, "%s%s%s", dir, separator, name);
  return written > 0 && (size_t)written < size ? 0 : -1;
}

static int file_exists(const char *path) {
  struct stat info;
  return stat(path, &info) == 0 && S_ISREG(info.st_mode);
}

/* First of `names` that exists in `dir`, copied into `out`. */
static int find_beside(const char *dir, const char *const *names, int count, char *out,
                       size_t size) {
  for (int index = 0; index < count; index++) {
    if (join_path(out, size, dir, names[index]) == 0 && file_exists(out)) {
      return 0;
    }
  }
  return -1;
}

static int copy_file(const char *from, const char *to) {
  int in = open(from, O_RDONLY);
  if (in < 0) {
    return -1;
  }
  int out = open(to, O_WRONLY | O_CREAT | O_TRUNC, 0600);
  if (out < 0) {
    close(in);
    return -1;
  }
  char buffer[64 * 1024];
  int ok = 0;
  for (;;) {
    ssize_t got = read(in, buffer, sizeof(buffer));
    if (got < 0) {
      if (errno == EINTR) {
        continue;
      }
      ok = -1;
      break;
    }
    if (got == 0) {
      break;
    }
    for (ssize_t written = 0; written < got;) {
      ssize_t put = write(out, buffer + written, (size_t)(got - written));
      if (put <= 0) {
        ok = -1;
        break;
      }
      written += put;
    }
    if (ok != 0) {
      break;
    }
  }
  close(in);
  if (close(out) != 0) {
    ok = -1;
  }
  return ok;
}

/*
 * Stage `from` at `to` without copying when the filesystem allows it: a hard link
 * first (the gadget is 40 MB), then a symlink, then a copy. An already staged file of
 * the same size is left alone, so a second launch costs one stat().
 */
static int stage_file(const char *from, const char *to) {
  struct stat source;
  struct stat staged;
  if (stat(from, &source) != 0) {
    return -1;
  }
  if (stat(to, &staged) == 0 && staged.st_size == source.st_size &&
      staged.st_mtime == source.st_mtime) {
    return 0;
  }
  unlink(to);
  if (link(from, to) == 0 || symlink(from, to) == 0) {
    return 0;
  }
  return copy_file(from, to);
}

/* The gadget's config, in the form Frida 17 reads: JSON, path relative to itself or
 * absolute. `on_change: reload` matches what tools/fetch_gadget.sh used to ship. */
static int write_config(const char *path, const char *script) {
  FILE *file = fopen(path, "w");
  if (file == NULL) {
    return -1;
  }
  fputs("{\n  \"interaction\": {\n    \"type\": \"script\",\n    \"path\": \"", file);
  for (const char *cursor = script; *cursor != '\0'; cursor++) {
    if (*cursor == '\\' || *cursor == '"') {
      fputc('\\', file);
    }
    fputc(*cursor, file);
  }
  fputs("\",\n    \"on_change\": \"reload\"\n  }\n}\n", file);
  return fclose(file) == 0 ? 0 : -1;
}

/* Create (or reuse) `<base>/.caramelui`, and prove it is writable before staging a
 * 40 MB file into it. */
static int prepare_runtime_dir(char *out, size_t size, const char *base) {
  if (base == NULL || base[0] == '\0' || join_path(out, size, base, RUNTIME_DIR) != 0) {
    return -1;
  }
  if (mkdir(out, 0700) != 0 && errno != EEXIST) {
    return -1;
  }
  char probe[PATH_MAX];
  if (join_path(probe, sizeof(probe), out, ".probe") != 0) {
    return -1;
  }
  FILE *file = fopen(probe, "w");
  if (file == NULL) {
    return -1;
  }
  fclose(file);
  unlink(probe);
  return 0;
}

/*
 * The package name of this process, from /proc/self/cmdline, so the app's own cache
 * directory can be used when the mod directory is read-only — which is the patched
 * APK case, where the mod directory is lib/<abi>/ inside the app. A subprocess
 * (`pkg:sandboxed_process`) is trimmed back to the package.
 */
static int own_package(char *out, size_t size) {
  int fd = open("/proc/self/cmdline", O_RDONLY);
  if (fd < 0) {
    return -1;
  }
  char buffer[256];
  ssize_t got = read(fd, buffer, sizeof(buffer) - 1);
  close(fd);
  if (got <= 0) {
    return -1;
  }
  buffer[got] = '\0';
  for (char *cursor = buffer; *cursor != '\0'; cursor++) {
    if (*cursor == ':' || *cursor == '/') {
      *cursor = '\0';
      break;
    }
  }
  if (buffer[0] == '\0' || (size_t)snprintf(out, size, "%s", buffer) >= size) {
    return -1;
  }
  return 0;
}

/*
 * Stage the gadget and its script into a writable directory and load the staged copy.
 * Returns the handle, or NULL when the pair was not found or nowhere is writable.
 */
static void *load_staged_gadget(const char *own, const char *gadget, const char *script) {
  char cache[PATH_MAX];
  int have_cache = 0;
  char package[128];
  if (own_package(package, sizeof(package)) == 0) {
    /* /data/data is the historical spelling and a symlink to /data/user/0; both
     * resolve for the app's own uid, so try them in turn. */
    if (snprintf(cache, sizeof(cache), "/data/user/0/%s/cache", package) < (int)sizeof(cache)) {
      have_cache = 1;
    }
  }

  const char *bases[3];
  int base_count = 0;
  const char *override = getenv("CARAMELUI_RUNTIME");
  if (override != NULL && override[0] != '\0') {
    bases[base_count++] = override;
  }
  bases[base_count++] = own;
  if (have_cache) {
    bases[base_count++] = cache;
  }

  const char *script_name = strrchr(script, '/');
  script_name = script_name != NULL ? script_name + 1 : script;

  for (int index = 0; index < base_count; index++) {
    char runtime[PATH_MAX];
    if (bases[index] == NULL || prepare_runtime_dir(runtime, sizeof(runtime), bases[index]) != 0) {
      continue;
    }
    char staged_gadget[PATH_MAX];
    char staged_script[PATH_MAX];
    char staged_config[PATH_MAX];
    if (join_path(staged_gadget, sizeof(staged_gadget), runtime, STAGED_GADGET) != 0 ||
        join_path(staged_script, sizeof(staged_script), runtime, script_name) != 0 ||
        join_path(staged_config, sizeof(staged_config), runtime, STAGED_CONFIG) != 0) {
      continue;
    }
    if (stage_file(gadget, staged_gadget) != 0 || stage_file(script, staged_script) != 0 ||
        write_config(staged_config, staged_script) != 0) {
      LOGE("could not stage the gadget in %s", runtime);
      continue;
    }
    void *handle = dlopen(staged_gadget, RTLD_NOW | RTLD_GLOBAL);
    if (handle != NULL) {
      LOGI("loaded %s (staged in %s)", staged_gadget, runtime);
      return handle;
    }
    LOGE("dlopen(%s) failed: %s", staged_gadget, dlerror());
  }
  return NULL;
}

/*
 * Tried in order: $CARAMELUI_GADGET, the gadget beside this library (the usual case —
 * launchers copy the mod folder, a patched APK keeps it in lib/<abi>/), then the bare
 * name so the dynamic linker can find it in the app's own lib directory.
 */
static void *ensure_gadget(void) {
  if (g_gadget != NULL) {
    return g_gadget;
  }

  char own[PATH_MAX];
  int have_own = own_directory(own, sizeof(own)) == 0;
  char gadget[PATH_MAX];
  char script[PATH_MAX];
  int have_gadget = 0;
  int have_script = 0;

  const char *override = getenv("CARAMELUI_GADGET");
  if (override != NULL && override[0] != '\0' &&
      snprintf(gadget, sizeof(gadget), "%s", override) < (int)sizeof(gadget)) {
    have_gadget = 1;
    /* A gadget given by path brings its script from its own directory. */
    char directory[PATH_MAX];
    if (snprintf(directory, sizeof(directory), "%s", override) < (int)sizeof(directory)) {
      char *slash = strrchr(directory, '/');
      if (slash != NULL) {
        slash[1] = '\0';
        have_script = find_beside(directory, SCRIPT_NAMES, SCRIPT_NAME_COUNT, script,
                                  sizeof(script)) == 0;
      }
    }
  } else if (have_own) {
    have_gadget =
        find_beside(own, GADGET_NAMES, GADGET_NAME_COUNT, gadget, sizeof(gadget)) == 0;
  }
  if (!have_script && have_own) {
    have_script =
        find_beside(own, SCRIPT_NAMES, SCRIPT_NAME_COUNT, script, sizeof(script)) == 0;
  }

  if (have_gadget && have_script) {
    g_gadget = load_staged_gadget(have_own ? own : NULL, gadget, script);
    if (g_gadget != NULL) {
      return g_gadget;
    }
    LOGE("staging failed; loading the gadget in place (it will not find a config)");
    g_gadget = dlopen(gadget, RTLD_NOW | RTLD_GLOBAL);
    if (g_gadget != NULL) {
      LOGI("loaded %s", gadget);
      return g_gadget;
    }
    LOGE("dlopen(%s) failed: %s", gadget, dlerror());
  } else if (have_gadget) {
    LOGE("the gadget was found but no script was: tried %s, %s", SCRIPT_NAMES[0],
         SCRIPT_NAMES[1]);
  }

  for (int index = 0; index < GADGET_NAME_COUNT; index++) {
    g_gadget = dlopen(GADGET_NAMES[index], RTLD_NOW | RTLD_GLOBAL);
    if (g_gadget != NULL) {
      LOGI("loaded %s from the library path", GADGET_NAMES[index]);
      return g_gadget;
    }
  }

  LOGE("no gadget found: put %s or %s next to this library, or set CARAMELUI_GADGET",
       GADGET_NAMES[0], GADGET_NAMES[1]);
  return NULL;
}

__attribute__((constructor)) static void caramelui_constructor(void) {
  ensure_gadget();
}

/*
 * System.loadLibrary() calls this through JNI. The signature is JNI's
 * jint JNI_OnLoad(JavaVM *, void *); jint is int32_t, not long, so the return
 * type is spelled out as int32_t rather than taking the 64-bit default on
 * arm64-v8a and x86_64. Types come from <stdint.h> instead of <jni.h>, so the
 * shim still builds with a bare NDK clang.
 */
__attribute__((visibility("default")))
int32_t JNI_OnLoad(void *vm, void *reserved) {
  (void)vm;
  (void)reserved;
  ensure_gadget();
  return JNI_VERSION_1_6;
}

/* Build-time guard: fails if the return type ever drifts from JNI's 32-bit jint. */
_Static_assert(_Generic(&JNI_OnLoad, int32_t (*)(void *, void *): 1, default: 0),
               "JNI_OnLoad must return JNI's 32-bit jint (int32_t)");

/*
 * LeviLauncher and CaramelClient `preload-native` mods.
 *
 * The preloader dlopens the entry named by manifest.json with RTLD_NOW|RTLD_GLOBAL
 * and then resolves these symbols. PLMod_Load is the lifecycle form: it returns
 * bool, takes the JavaVM and an opaque PLModInfo*, and a false return makes the
 * preloader log the mod as failed instead of pretending it worked. The three
 * optional symbols are exported so the launcher's enable/disable/unload buttons
 * do something rather than warn that the mod lacks them.
 *
 * Both pointers are accepted and ignored: this shim needs neither, and the struct
 * behind PLModInfo* belongs to the loader, not to us.
 */
__attribute__((visibility("default")))
bool PLMod_Load(void *vm, const void *mod_info) {
  (void)vm;
  (void)mod_info;
  if (ensure_gadget() == NULL) {
    LOGE("PLMod_Load: the gadget did not load; the mod cannot run");
    return false;
  }
  LOGI("PLMod_Load: gadget is up");
  return true;
}

__attribute__((visibility("default")))
bool PLMod_Enable(void) {
  return ensure_gadget() != NULL;
}

__attribute__((visibility("default")))
bool PLMod_Disable(void) {
  /*
   * The gadget is not unloaded: its script owns hooks inside the game's own code,
   * and pulling the library out from under a running hook is a crash. Disabling is
   * "the launcher will not load us next time", not "unhook the live process".
   */
  LOGI("PLMod_Disable: the gadget stays mapped until the game process ends");
  return true;
}

__attribute__((visibility("default")))
void PLMod_Unload(void) {
  LOGI("PLMod_Unload: nothing to free; the gadget is owned by the process now");
}

/*
 * CaramelClient `.universe` mods (the SweetLoader and RustyLoader engines).
 *
 * The engine extracts the package, dlopens each native_libs entry with
 * RTLD_NOW|RTLD_LOCAL and calls universe_init with its host table, then
 * universe_tick every frame and universe_shutdown before dlclose. The host table
 * is read only for its size and ABI version and for the log sink; this mod does its
 * own work inside the gadget, so it asks for no permission and calls no other slot.
 *
 * The table is not copied into a local struct on purpose: field offsets are the ABI,
 * and a table from a newer engine is refused by number rather than by calling
 * through a moved field. `log` is the eighth pointer after the two u32s, so it is
 * only read when the engine says the table is at least that large.
 */
#define CARAMEL_UNIVERSE_ABI_VERSION 1u
#define CARAMEL_UNIVERSE_LOG_SLOT 7u
#define CARAMEL_UNIVERSE_POINTERS 8u
/* Two u32s, then one pointer per slot. Spelled with sizeof(void *) so a 32-bit build
 * computes the 32-bit table size rather than the 64-bit one. */
#define CARAMEL_UNIVERSE_TABLE_SIZE \
  (2u * (unsigned)sizeof(uint32_t) + CARAMEL_UNIVERSE_POINTERS * (unsigned)sizeof(void *))

typedef struct {
  uint32_t size;
  uint32_t abi_version;
  void *fields[8];
} universe_host_prefix;

/* Field offsets are the ABI, so the layout is pinned rather than assumed. */
_Static_assert(sizeof(universe_host_prefix) == CARAMEL_UNIVERSE_TABLE_SIZE,
               "the universe host table prefix must stay two u32s plus eight pointers");

typedef void (*universe_log_fn)(int level, const char *message);

static universe_log_fn g_universe_log = NULL;

static void universe_log_line(const char *message) {
  if (g_universe_log != NULL) {
    g_universe_log(CARAMEL_LOG_INFO, message);
  }
}

__attribute__((visibility("default")))
int32_t universe_init(const void *host) {
  if (host != NULL) {
    const universe_host_prefix *table = (const universe_host_prefix *)host;
    if (table->size < CARAMEL_UNIVERSE_TABLE_SIZE) {
      LOGE("universe_init: host table is %u bytes, this mod needs %u", table->size,
           (unsigned)CARAMEL_UNIVERSE_TABLE_SIZE);
      return 1;
    }
    if (table->abi_version != CARAMEL_UNIVERSE_ABI_VERSION) {
      LOGE("universe_init: host table ABI %u, this mod speaks %u", table->abi_version,
           (unsigned)CARAMEL_UNIVERSE_ABI_VERSION);
      return 1;
    }
    g_universe_log = (universe_log_fn)table->fields[CARAMEL_UNIVERSE_LOG_SLOT];
  }

  if (ensure_gadget() == NULL) {
    LOGE("universe_init: the gadget did not load; the mod cannot run");
    return 1;
  }
  universe_log_line("CaramelUI: the gadget is up");
  LOGI("universe_init: gadget is up");
  return 0;
}

__attribute__((visibility("default")))
void universe_tick(uint64_t frame, float dt) {
  (void)frame;
  (void)dt;
}

__attribute__((visibility("default")))
void universe_shutdown(void) {
  /* Same reasoning as PLMod_Disable: the engine dlcloses us, the gadget stays. */
  universe_log_line("CaramelUI: shutdown requested; the gadget stays mapped");
  LOGI("universe_shutdown: the gadget stays mapped until the game process ends");
}
