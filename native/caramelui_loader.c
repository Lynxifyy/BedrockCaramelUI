/*
 * libcaramelui.so — a one-line loader for the Frida gadget.
 *
 * Patching an APK to run a Frida script normally means editing smali to call
 * System.loadLibrary("gadget") and then hoping the gadget finds its config. This
 * shim reduces that to a single System.loadLibrary("caramelui"):
 *
 *   lib/arm64-v8a/libcaramelui.so   this file
 *   lib/arm64-v8a/libgadget.so      frida-gadget renamed (tools/fetch_gadget.sh)
 *   lib/arm64-v8a/libgadget.config.so
 *   lib/arm64-v8a/libgadget.script.so
 *
 * It resolves its own directory with dladdr(), then dlopens libgadget.so from
 * there, so no absolute paths are baked in and the same .so works for any install.
 * The gadget reads libgadget.config.so next to itself, which points at
 * libgadget.script.so — also next to it.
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
#include <limits.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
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

#define GADGET_NAME "libgadget.so"

/*
 * Tried in order: $CARAMELUI_GADGET, the gadget next to this library (the usual
 * case — launchers copy the mod folder), then the bare name so the dynamic linker
 * can find it in the app's own lib directory (the patched-APK case).
 */
static void *ensure_gadget(void) {
  if (g_gadget != NULL) {
    return g_gadget;
  }

  char beside[PATH_MAX];
  int have_beside = 0;
  char directory[PATH_MAX];
  if (own_directory(directory, sizeof(directory)) == 0 &&
      snprintf(beside, sizeof(beside), "%s" GADGET_NAME, directory) < (int)sizeof(beside)) {
    have_beside = 1;
  }

  const char *candidates[3];
  int candidate_count = 0;
  const char *override = getenv("CARAMELUI_GADGET");
  if (override != NULL && override[0] != '\0') {
    candidates[candidate_count++] = override;
  }
  if (have_beside) {
    candidates[candidate_count++] = beside;
  }
  candidates[candidate_count++] = GADGET_NAME;

  for (int index = 0; index < candidate_count; index++) {
    const char *candidate = candidates[index];
    g_gadget = dlopen(candidate, RTLD_NOW | RTLD_GLOBAL);
    if (g_gadget != NULL) {
      LOGI("loaded %s", candidate);
      return g_gadget;
    }
    LOGE("dlopen(%s) failed: %s", candidate, dlerror());
  }

  LOGE("no gadget found: put " GADGET_NAME " next to this library, or set CARAMELUI_GADGET");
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
