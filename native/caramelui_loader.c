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

/*
 * The preload-native host's PLModInfo, from preloader-android src/pl/legacy/LegacyMod.h
 * (the struct PLMod_Load is handed). Only `size` and `mod_root_path` are read: a newer
 * preloader may append fields, so nothing past what `size` covers is touched.
 *
 * `mod_root_path` is the point: LeviLauncher copies a package into its cache and loads
 * the entry from there, but keeps the gadget and the script in the package, so the
 * library's own directory is the wrong place to look for them.
 */
typedef struct {
  uint32_t size;
  const char *mod_id;
  const char *display_name;
  const char *author;
  const char *version;
  const char *entry_path;
  const char *entry_file_name;
  const char *library_path;
  const char *icon_path;
  const char *manifest_path;
  const char *mod_root_path;
} pl_mod_info;

static char g_mod_root[PATH_MAX];

typedef int (*log_print_fn)(int priority, const char *tag, const char *format, ...);
typedef int (*log_write_fn)(int priority, const char *tag, const char *text);

static void *g_gadget = NULL;

/*
 * The second half of the log: a file. LeviLauncher shows its own log inside the app
 * and not logcat, so a user reporting "Failed to finish native initialization" has
 * nothing to paste. Every line written to logcat is appended to `<dir>/loader.log` as
 * well, and the file is created as soon as a writable directory is known — before
 * anything can fail.
 */
static char g_log_path[PATH_MAX];

static void log_set_dir(const char *dir);
static void log_to_file(const char *line);

static void log_line(int priority, const char *format, ...) {
  char message[512];
  va_list args;
  va_start(args, format);
  vsnprintf(message, sizeof(message), format, args);
  va_end(args);
  log_to_file(message);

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

#define LOG_FILE "loader.log"

static void log_set_dir(const char *dir) {
  if (dir == NULL || dir[0] == '\0') {
    return;
  }
  char path[PATH_MAX];
  if (join_path(path, sizeof(path), dir, LOG_FILE) != 0) {
    return;
  }
  FILE *probe = fopen(path, "a");
  if (probe == NULL) {
    return; /* a read-only directory (the APK's lib/<abi>/) is not a log target */
  }
  fclose(probe);
  snprintf(g_log_path, sizeof(g_log_path), "%s", path);
}

static void log_to_file(const char *line) {
  if (g_log_path[0] == '\0') {
    return;
  }
  FILE *file = fopen(g_log_path, "a");
  if (file == NULL) {
    return;
  }
  fprintf(file, "%s\n", line);
  fclose(file);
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
 * first (the gadget is 40 MB), then a copy. An already staged file of the same size
 * and mtime is left alone, so a second launch costs two stat() calls. No symlink: a
 * link that resolves to a directory the process cannot dlopen from (external storage)
 * stages successfully and then fails at load time, which is a worse failure than the
 * copy this fallback exists to avoid.
 *
 * The staged file ends up 0444. Android 14+ refuses dlopen() of a writable file in
 * app data (the dynamic code loading rules), and the launcher's own copy of a package
 * is writable, so a staged mode inherited from it would fail the load with a permission
 * error that says nothing about the real problem.
 *
 * That is also why a hard link is only taken from an already read-only source: a link
 * shares the inode's mode, so chmod() on it would rewrite the mode of the package's own
 * gadget.bin. A writable source is copied instead, and the copy is what gets chmod'd.
 */
static int stage_file(const char *from, const char *to) {
  struct stat source;
  struct stat staged;
  if (stat(from, &source) != 0) {
    return -1;
  }
  if (stat(to, &staged) == 0 && staged.st_size == source.st_size &&
      staged.st_mtime == source.st_mtime) {
    /* Staged by an older build, which left it writable. */
    if ((staged.st_mode & 0222) != 0 && chmod(to, 0444) != 0) {
      return -1;
    }
    return 0;
  }
  unlink(to);
  if ((source.st_mode & 0222) == 0 && link(from, to) == 0) {
    return 0; /* the link shares the source's read-only mode */
  }
  if (copy_file(from, to) != 0) {
    return -1;
  }
  return chmod(to, 0444);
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

/* Create (or reuse) the runtime directory under `base`, and prove it is writable
 * before staging a 40 MB file into it.
 *
 * A preload-native host fingerprints and copies a mod package before loading it, and
 * skips the package's top-level `data` and `config` folders while doing it —
 * LeviLauncher does (isRuntimeDirectory in ModNativeLoader) because those are where
 * the preloader puts per-mod data. Staging into `<mod root>/data/caramelui` therefore
 * keeps a 40 MB staged gadget out of that copy, and keeps the path identical whether
 * the host loads the library from the package or from its cache copy of it.
 */
static int prepare_runtime_dir(char *out, size_t size, const char *base, int mod_root) {
  if (base == NULL || base[0] == '\0') {
    return -1;
  }
  if (mod_root) {
    char data[PATH_MAX];
    if (join_path(data, sizeof(data), base, "data") != 0 ||
        (mkdir(data, 0700) != 0 && errno != EEXIST) ||
        join_path(out, size, data, "caramelui") != 0) {
      return -1;
    }
  } else if (join_path(out, size, base, RUNTIME_DIR) != 0) {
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
 * dlopen with every flag combination worth trying, and log the reason for each
 * failure. Frida 17's gadget is linked BIND_NOW, so RTLD_LAZY cannot rescue it, but
 * other gadget builds exist and the four combinations cost nothing. The dlerror() text
 * is the point: "the gadget did not load" with no reason is the message this log file
 * exists to stop producing.
 */
static void *dlopen_any_flags(const char *path) {
  static const int flags[] = {
      RTLD_NOW | RTLD_GLOBAL, RTLD_NOW, RTLD_LAZY | RTLD_GLOBAL, RTLD_LAZY,
  };
  for (size_t index = 0; index < sizeof(flags) / sizeof(flags[0]); index++) {
    void *handle = dlopen(path, flags[index]);
    if (handle != NULL) {
      return handle;
    }
    LOGE("dlopen(%s) flags=0x%x failed: %s", path, (unsigned)flags[index], dlerror());
  }
  return NULL;
}

typedef struct {
  const char *dir;
  int mod_root;
} stage_base;

/*
 * Stage the gadget and its script into a writable directory and load the staged copy.
 * Returns the handle, or NULL when the pair was not found or nowhere is writable.
 */
static void *load_staged_gadget(const char *mod_root, const char *own, const char *gadget,
                                const char *script) {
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

  stage_base bases[4];
  int base_count = 0;
  const char *override = getenv("CARAMELUI_RUNTIME");
  if (override != NULL && override[0] != '\0') {
    bases[base_count++] = (stage_base){override, 0};
  }
  if (mod_root != NULL && mod_root[0] != '\0') {
    bases[base_count++] = (stage_base){mod_root, 1};
  }
  if (own != NULL && own[0] != '\0') {
    bases[base_count++] = (stage_base){own, 0};
  }
  if (have_cache) {
    bases[base_count++] = (stage_base){cache, 0};
  }

  const char *script_name = strrchr(script, '/');
  script_name = script_name != NULL ? script_name + 1 : script;

  for (int index = 0; index < base_count; index++) {
    char runtime[PATH_MAX];
    if (prepare_runtime_dir(runtime, sizeof(runtime), bases[index].dir,
                            bases[index].mod_root) != 0) {
      LOGE("no writable staging directory under %s", bases[index].dir);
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
    /* An earlier copy of this library in the same process — a preload-native host
     * dlopens the entry a second time from the package after System.load() loaded it
     * from its cache — already staged the pair here. The gadget's state is per
     * process and dlopen() of the same path returns the same instance, so reuse it
     * instead of staging another 40 MB and starting a second gadget. */
    if (file_exists(staged_gadget) && file_exists(staged_config)) {
      void *existing = dlopen(staged_gadget, RTLD_NOLOAD | RTLD_NOW);
      if (existing != NULL) {
        LOGI("the gadget was already loaded from %s", staged_gadget);
        log_set_dir(runtime);
        return existing;
      }
    }
    if (stage_file(gadget, staged_gadget) != 0 || stage_file(script, staged_script) != 0 ||
        write_config(staged_config, staged_script) != 0) {
      LOGE("could not stage the gadget in %s", runtime);
      continue;
    }
    void *handle = dlopen_any_flags(staged_gadget);
    if (handle != NULL) {
      LOGI("loaded %s (staged in %s)", staged_gadget, runtime);
      log_set_dir(runtime);
      return handle;
    }
  }
  return NULL;
}

/*
 * Is a Frida gadget already mapped into this process?
 *
 * The gadget exports nothing at all (every entry in its .dynsym is UND), so dlsym()
 * cannot see it, and a host that loads this library twice — LeviLauncher calls
 * System.load() on its cache copy and then has the preloader dlopen the package copy —
 * would otherwise stage and start a second gadget. Two gadgets in one process fight
 * over the same channel and the second dlopen is where "Failed to finish native
 * initialization" comes from. /proc/self/maps is readable for the app's own process and
 * names every mapped file, staged name included.
 */
static int gadget_already_mapped(char *out, size_t size) {
  FILE *maps = fopen("/proc/self/maps", "r");
  if (maps == NULL) {
    return 0;
  }
  int found = 0;
  char line[PATH_MAX + 160];
  while (!found && fgets(line, sizeof(line), maps) != NULL) {
    char *path = strchr(line, '/');
    if (path == NULL) {
      continue;
    }
    char *newline = strchr(path, '\n');
    if (newline != NULL) {
      *newline = '\0';
    }
    const char *base = strrchr(path, '/');
    base = base != NULL ? base + 1 : path;
    if (strcmp(base, STAGED_GADGET) != 0) {
      continue;
    }
    if (snprintf(out, size, "%s", path) < (int)size) {
      found = 1;
    }
  }
  fclose(maps);
  return found;
}

/*
 * Tried in order: $CARAMELUI_GADGET, the mod's own folder when the host names it (a
 * preload-native host loads the entry from a copy of the package and leaves the data
 * behind), the folder beside this library (a patched APK, and every host that stages
 * the whole package), then the bare names so the dynamic linker can find them in the
 * app's own lib directory.
 */
static void *ensure_gadget(const char *mod_root) {
  if (g_gadget != NULL) {
    return g_gadget;
  }
  if (mod_root != NULL && mod_root[0] != '\0') {
    snprintf(g_mod_root, sizeof(g_mod_root), "%s", mod_root);
    log_set_dir(mod_root);
  } else if (g_mod_root[0] != '\0') {
    mod_root = g_mod_root;
  }

  char mapped[PATH_MAX];
  if (gadget_already_mapped(mapped, sizeof(mapped))) {
    g_gadget = dlopen(mapped, RTLD_NOLOAD | RTLD_NOW);
    if (g_gadget != NULL) {
      LOGI("the gadget is already loaded in this process from %s", mapped);
      return g_gadget;
    }
    LOGE("%s is mapped but cannot be reopened; staging another copy", mapped);
  }

  char own[PATH_MAX];
  int have_own = own_directory(own, sizeof(own)) == 0;
  if (!have_own) {
    LOGE("cannot locate this library's own directory");
  }

  const char *search[2];
  int search_count = 0;
  if (mod_root != NULL && mod_root[0] != '\0') {
    search[search_count++] = mod_root;
  }
  if (have_own) {
    search[search_count++] = own;
  }

  char gadget[PATH_MAX];
  char script[PATH_MAX];
  int have_gadget = 0;
  int have_script = 0;

  const char *override = getenv("CARAMELUI_GADGET");
  if (override != NULL && override[0] != '\0' &&
      snprintf(gadget, sizeof(gadget), "%s", override) < (int)sizeof(gadget)) {
    /* A gadget given by path brings its script from its own directory. */
    have_gadget = file_exists(gadget);
    char directory[PATH_MAX];
    if (snprintf(directory, sizeof(directory), "%s", override) < (int)sizeof(directory)) {
      char *slash = strrchr(directory, '/');
      if (slash != NULL) {
        slash[1] = '\0';
        have_script = find_beside(directory, SCRIPT_NAMES, SCRIPT_NAME_COUNT, script,
                                  sizeof(script)) == 0;
      }
    }
    if (!have_gadget) {
      LOGE("$CARAMELUI_GADGET names %s, which is not a file", override);
    }
  }

  for (int index = 0; index < search_count && !(have_gadget && have_script); index++) {
    char found_gadget[PATH_MAX];
    char found_script[PATH_MAX];
    if (find_beside(search[index], GADGET_NAMES, GADGET_NAME_COUNT, found_gadget,
                    sizeof(found_gadget)) == 0 &&
        find_beside(search[index], SCRIPT_NAMES, SCRIPT_NAME_COUNT, found_script,
                    sizeof(found_script)) == 0) {
      snprintf(gadget, sizeof(gadget), "%s", found_gadget);
      snprintf(script, sizeof(script), "%s", found_script);
      have_gadget = 1;
      have_script = 1;
    } else {
      LOGI("no %s + %s pair in %s", GADGET_NAMES[0], SCRIPT_NAMES[0], search[index]);
    }
  }

  if (have_gadget && have_script) {
    LOGI("gadget %s, script %s", gadget, script);
    g_gadget = load_staged_gadget(mod_root, have_own ? own : NULL, gadget, script);
    if (g_gadget != NULL) {
      return g_gadget;
    }
    LOGE("staging failed; loading the gadget in place (it will not find a config)");
    g_gadget = dlopen_any_flags(gadget);
    if (g_gadget != NULL) {
      LOGI("loaded %s", gadget);
      return g_gadget;
    }
  }

  for (int index = 0; index < GADGET_NAME_COUNT; index++) {
    g_gadget = dlopen_any_flags(GADGET_NAMES[index]);
    if (g_gadget != NULL) {
      LOGI("loaded %s from the library path", GADGET_NAMES[index]);
      return g_gadget;
    }
  }

  LOGE("no gadget found: put %s or %s next to this library, or set CARAMELUI_GADGET",
       GADGET_NAMES[0], GADGET_NAMES[1]);
  return NULL;
}

/*
 * Is this library inside a preload-native package — a directory with a manifest.json
 * that names the type? Then the host owns the load: it dlopens the entry, calls
 * PLMod_Load, and hands over the package path, which is where the gadget and the
 * script actually live. Loading from the constructor as well would start a second
 * gadget in the same process, because a host that copies the package (LeviLauncher
 * copies it into a cache, loads the copy, then has its preloader dlopen the original)
 * puts two copies of this library in one process.
 */
static int in_package(void) {
  char own[PATH_MAX];
  if (own_directory(own, sizeof(own)) != 0) {
    return 0;
  }
  char manifest[PATH_MAX];
  if (join_path(manifest, sizeof(manifest), own, "manifest.json") != 0) {
    return 0;
  }
  FILE *file = fopen(manifest, "r");
  if (file == NULL) {
    return 0;
  }
  char buffer[1024];
  size_t got = fread(buffer, 1, sizeof(buffer) - 1, file);
  fclose(file);
  buffer[got] = '\0';
  return strstr(buffer, "preload-native") != NULL;
}

/*
 * The load path for the two entry points a package does not call: a constructor and
 * JNI_OnLoad, both of which run when a host merely dlopens or System.load()s the
 * library. Inside a package they stand aside.
 */
static void *ensure_gadget_auto(void) {
  static int deferred = 0;
  if (in_package()) {
    if (!deferred) {
      LOGI("a preload-native package: waiting for PLMod_Load to name the mod folder");
      deferred = 1;
    }
    return NULL;
  }
  return ensure_gadget(NULL);
}

__attribute__((constructor)) static void caramelui_constructor(void) {
  char own[PATH_MAX];
  if (own_directory(own, sizeof(own)) == 0) {
    log_set_dir(own);
    LOGI("loaded from %s", own);
  }
  ensure_gadget_auto();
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
  ensure_gadget_auto();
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
  const pl_mod_info *info = (const pl_mod_info *)mod_info;
  const char *mod_root = NULL;
  if (info != NULL && info->size >= sizeof(pl_mod_info) && info->mod_root_path != NULL) {
    mod_root = info->mod_root_path;
    LOGI("PLMod_Load: %s of %s, package at %s",
         info->entry_file_name != NULL ? info->entry_file_name : "entry",
         info->display_name != NULL ? info->display_name : "a mod", mod_root);
  } else {
    LOGI("PLMod_Load: no usable mod info; looking beside this library");
  }
  if (ensure_gadget(mod_root) == NULL) {
    LOGE("PLMod_Load: the gadget did not load; the mod cannot run");
    return false;
  }
  LOGI("PLMod_Load: gadget is up");
  return true;
}

__attribute__((visibility("default")))
bool PLMod_Enable(void) {
  return ensure_gadget(NULL) != NULL;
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

  if (ensure_gadget(NULL) == NULL) {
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
