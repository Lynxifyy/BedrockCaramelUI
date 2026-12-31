#include "log_android.h"

#include <android/log.h>
#include <dlfcn.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "log.h"

namespace {

constexpr const char* kTag = "CaramelUI";
constexpr int kPathSize = 512;

char g_log_path[kPathSize];
FILE* g_log_file = nullptr;

// liblog is resolved at run time, not linked. A mod loaded into a restricted
// namespace does not always have liblog on its search path, and an undefined
// import there is a load-time failure that says nothing about the mod.
using LogVPrint = int (*)(int priority, const char* tag, const char* format, va_list args);

int log_vprint(int priority, const char* tag, const char* format, va_list args) {
  static const LogVPrint resolved =
      reinterpret_cast<LogVPrint>(dlsym(RTLD_DEFAULT, "__android_log_vprint"));
  if (resolved == nullptr) {
    return 0;
  }
  return resolved(priority, tag, format, args);
}

int priority_of(caramel::Level level) {
  switch (level) {
    case caramel::Level::kWarn:
      return ANDROID_LOG_WARN;
    case caramel::Level::kError:
      return ANDROID_LOG_ERROR;
    default:
      return ANDROID_LOG_INFO;
  }
}

}  // namespace

/**
 * ShadowHook logs through `__android_log_print` directly, so that symbol is
 * referenced from its objects. Defining it here — hidden, so it is not exported
 * and cannot interpose on the app's own logging — lets those calls resolve
 * inside this library, which is what removes the liblog import a restricted
 * namespace would refuse to satisfy. It forwards to whatever liblog the process
 * already has, and does nothing when there is none.
 */
extern "C" int __android_log_print(int priority, const char* tag, const char* format, ...) {
  va_list args;
  va_start(args, format);
  const int written = log_vprint(priority, tag, format, args);
  va_end(args);
  return written;
}

namespace caramel {
namespace {

void sink(Level level, const char* line) {
  __android_log_print(priority_of(level), kTag, "%s", line);
  if (g_log_file == nullptr) {
    return;
  }
  struct timespec now;
  clock_gettime(CLOCK_MONOTONIC, &now);
  const unsigned long long millis =
      static_cast<unsigned long long>(now.tv_sec) * 1000ull +
      static_cast<unsigned long long>(now.tv_nsec) / 1000000ull;
  fprintf(g_log_file, "%llu %s %s\n", millis, level_name(level), line);
  fflush(g_log_file);  // the file has to survive the process dying mid-frame
}

}  // namespace

void install_log_sink(const char* directory) {
  if (directory != nullptr && directory[0] != '\0' && g_log_file == nullptr) {
    snprintf(g_log_path, sizeof(g_log_path), "%s/caramel.log", directory);
    g_log_file = fopen(g_log_path, "a");
  }
  set_sink(sink);
}

}  // namespace caramel
