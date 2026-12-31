#include "log_android.h"

#include <android/log.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "log.h"

namespace caramel {
namespace {

constexpr const char* kTag = "CaramelUI";
constexpr int kPathSize = 512;

char g_log_path[kPathSize];
FILE* g_log_file = nullptr;

int priority_of(Level level) {
  switch (level) {
    case Level::kWarn:
      return ANDROID_LOG_WARN;
    case Level::kError:
      return ANDROID_LOG_ERROR;
    default:
      return ANDROID_LOG_INFO;
  }
}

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
