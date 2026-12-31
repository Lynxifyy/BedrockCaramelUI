#include "log.h"

#include <stdarg.h>
#include <stdio.h>

namespace caramel {
namespace {
Sink g_sink = nullptr;
}  // namespace

void set_sink(Sink sink) { g_sink = sink; }

const char* level_name(Level level) {
  switch (level) {
    case Level::kWarn:
      return "W";
    case Level::kError:
      return "E";
    default:
      return "I";
  }
}

void logf(Level level, const char* format, ...) {
  if (g_sink == nullptr) {
    return;
  }
  char line[512];
  va_list args;
  va_start(args, format);
  vsnprintf(line, sizeof(line), format, args);
  va_end(args);
  g_sink(level, line);
}

}  // namespace caramel
