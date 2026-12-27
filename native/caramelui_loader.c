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
 * Override the gadget path with the CARAMELUI_GADGET environment variable (useful
 * when the gadget lives outside the app's lib directory) and watch logcat:
 *
 *   adb logcat -s CaramelUI:* frida:*
 */

#define _GNU_SOURCE
#include <dlfcn.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef __ANDROID__
#include <android/log.h>
#define LOG_TAG "CaramelUI"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)
#else
#define LOGI(...) do { fputs("I/CaramelUI: ", stderr); fprintf(stderr, __VA_ARGS__); fputc('\n', stderr); } while (0)
#define LOGE(...) do { fputs("E/CaramelUI: ", stderr); fprintf(stderr, __VA_ARGS__); fputc('\n', stderr); } while (0)
#endif

#ifndef JNI_VERSION_1_6
#define JNI_VERSION_1_6 0x00010006
#endif

static void *g_gadget = NULL;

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

static int gadget_path(char *out, size_t size) {
  const char *override = getenv("CARAMELUI_GADGET");
  if (override != NULL && override[0] != '\0') {
    if (snprintf(out, size, "%s", override) >= (int)size) {
      return -1;
    }
    return 0;
  }
  char directory[PATH_MAX];
  if (own_directory(directory, sizeof(directory)) != 0) {
    return -1;
  }
  if (snprintf(out, size, "%slibgadget.so", directory) >= (int)size) {
    return -1;
  }
  return 0;
}

static void *ensure_gadget(void) {
  if (g_gadget != NULL) {
    return g_gadget;
  }
  char path[PATH_MAX];
  if (gadget_path(path, sizeof(path)) != 0) {
    LOGE("cannot locate my own directory; set CARAMELUI_GADGET to the gadget path");
    return NULL;
  }
  g_gadget = dlopen(path, RTLD_NOW | RTLD_GLOBAL);
  if (g_gadget == NULL) {
    LOGE("dlopen(%s) failed: %s", path, dlerror());
    LOGE("the gadget must sit next to this library, as libgadget.so");
    return NULL;
  }
  LOGI("loaded %s", path);
  return g_gadget;
}

__attribute__((constructor)) static void caramelui_constructor(void) {
  ensure_gadget();
}

/*
 * System.loadLibrary() calls this through JNI. The signature (jint JNI_OnLoad(
 * JavaVM *, void *)) is spelled out by hand instead of including <jni.h>, so the
 * shim builds with a bare NDK clang and stays a two-function file.
 */
__attribute__((visibility("default")))
long JNI_OnLoad(void *vm, void *reserved) {
  (void)vm;
  (void)reserved;
  ensure_gadget();
  return JNI_VERSION_1_6;
}
