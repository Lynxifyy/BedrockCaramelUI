#pragma once

// Logging for the native mod, with the sink decided by the platform layer.
//
// Everything is plain C strings and a printf-style call: no iostreams, no
// std::string. The mod links no C++ runtime of its own, and a log line is not
// worth a dependency.

namespace caramel {

enum class Level { kInfo, kWarn, kError };

/** Where log lines go; `nullptr` turns logging off. */
using Sink = void (*)(Level level, const char* line);

void set_sink(Sink sink);

/** printf-style, one line, truncated at 511 bytes. */
void logf(Level level, const char* format, ...)
#if defined(__GNUC__)
    __attribute__((format(printf, 2, 3)))
#endif
    ;

const char* level_name(Level level);

}  // namespace caramel
