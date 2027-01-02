#include "log_android.h"

#include <android/log.h>
#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <sys/stat.h>
#include <unistd.h>

#include "log.h"

namespace {

constexpr const char* kTag = "CaramelUI";
constexpr const char* kLogName = "caramel.log";
constexpr const char* kLibraryName = "libcaramelui.so";
constexpr const char* kModFolder = "CaramelUI";
constexpr int kPathSize = 512;

char g_log_path[kPathSize];
FILE* g_log_file = nullptr;
bool g_attempts_reported = false;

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

bool is_dot(const char* name) { return name[0] == '.' && (name[1] == '\0' || (name[1] == '.' && name[2] == '\0')); }

/**
 * Opens `<directory>/caramel.log` for append. A failure is not fatal: the caller
 * has other directories to try, and logcat is already carrying every line.
 */
bool try_open(const char* directory, const char* why) {
  if (directory == nullptr || directory[0] == '\0') {
    return false;
  }
  char path[kPathSize];
  const int written = snprintf(path, sizeof(path), "%s/%s", directory, kLogName);
  if (written <= 0 || written >= static_cast<int>(sizeof(path))) {
    caramel::logf(caramel::Level::kWarn, "log: %s is too long to append a file name to", directory);
    return false;
  }
  FILE* file = fopen(path, "a");
  if (file == nullptr) {
    caramel::logf(caramel::Level::kWarn, "log: cannot write %s (%s): %s", path, why,
                  strerror(errno));
    return false;
  }
  g_log_file = file;
  snprintf(g_log_path, sizeof(g_log_path), "%s", path);
  return true;
}

/**
 * Scans one `Android/media/<launcher>/minecraft/<game>/mods` tree for a folder
 * that holds this library. The mod folder is where a user puts `caramel.ini`, so
 * finding it is also how the config is found when the loader passes no path.
 */
bool scan_mods(const char* mods_dir, char* out, int size) {
  DIR* mods = opendir(mods_dir);
  if (mods == nullptr) {
    return false;
  }
  bool found = false;
  while (struct dirent* entry = readdir(mods)) {
    if (is_dot(entry->d_name)) {
      continue;
    }
    char candidate[kPathSize];
    const int written = snprintf(candidate, sizeof(candidate), "%s/%s", mods_dir, entry->d_name);
    if (written <= 0 || written >= static_cast<int>(sizeof(candidate))) {
      continue;
    }
    char library[kPathSize];
    const int library_written =
        snprintf(library, sizeof(library), "%s/%s", candidate, kLibraryName);
    if (library_written <= 0 || library_written >= static_cast<int>(sizeof(library))) {
      continue;
    }
    if (access(library, F_OK) == 0) {
      snprintf(out, static_cast<size_t>(size), "%s", candidate);
      found = true;
      break;
    }
  }
  closedir(mods);
  return found;
}

bool scan_minecraft(const char* game_dir, char* out, int size) {
  char mods[kPathSize];
  const int written = snprintf(mods, sizeof(mods), "%s/mods", game_dir);
  if (written <= 0 || written >= static_cast<int>(sizeof(mods))) {
    return false;
  }
  return scan_mods(mods, out, size);
}

bool scan_launcher(const char* launcher_dir, char* out, int size) {
  char minecraft[kPathSize];
  const int written = snprintf(minecraft, sizeof(minecraft), "%s/minecraft", launcher_dir);
  if (written <= 0 || written >= static_cast<int>(sizeof(minecraft))) {
    return false;
  }
  DIR* games = opendir(minecraft);
  if (games == nullptr) {
    return false;
  }
  bool found = false;
  while (struct dirent* entry = readdir(games)) {
    if (is_dot(entry->d_name)) {
      continue;
    }
    char game[kPathSize];
    const int game_written = snprintf(game, sizeof(game), "%s/%s", minecraft, entry->d_name);
    if (game_written <= 0 || game_written >= static_cast<int>(sizeof(game))) {
      continue;
    }
    if (scan_minecraft(game, out, size)) {
      found = true;
      break;
    }
  }
  closedir(games);
  return found;
}

void make_directories(const char* path) {
  char buffer[kPathSize];
  snprintf(buffer, sizeof(buffer), "%s", path);
  for (char* cursor = buffer + 1; *cursor != '\0'; cursor += 1) {
    if (*cursor != '/') {
      continue;
    }
    *cursor = '\0';
    mkdir(buffer, 0770);
    *cursor = '/';
  }
  mkdir(buffer, 0770);
}

/**
 * `<storage>/Android/data/<package>/mods/CaramelUI`: the app's own external
 * directory. A mod that runs inside the game cannot write to another app's
 * Android/media folder — that is the scoped-storage wall — but it can always
 * write here, and a file manager shows it.
 */
bool external_app_directory(char* out, int size) {
  static const char* roots[] = {"/storage/emulated/0", "/sdcard", "/storage/self/primary"};
  const char* process = caramel::process_name();
  char package[128];
  snprintf(package, sizeof(package), "%s", process);
  char* colon = strchr(package, ':');
  if (colon != nullptr) {
    *colon = '\0';
  }
  if (package[0] == '\0') {
    return false;
  }
  for (const char* root : roots) {
    const int written =
        snprintf(out, static_cast<size_t>(size), "%s/Android/data/%s/mods/%s", root, package,
                 kModFolder);
    if (written <= 0 || written >= size) {
      continue;
    }
    make_directories(out);
    if (access(out, W_OK) == 0) {
      return true;
    }
  }
  out[0] = '\0';
  return false;
}

/** This app's own data directory, derived from the process name in cmdline. */
bool app_data_directories(char* first, int first_size, char* second, int second_size) {
  const char* process = caramel::process_name();
  char package[128];
  snprintf(package, sizeof(package), "%s", process);
  char* colon = strchr(package, ':');
  if (colon != nullptr) {
    *colon = '\0';
  }
  if (package[0] == '\0') {
    return false;
  }
  snprintf(first, static_cast<size_t>(first_size), "/data/data/%s", package);
  snprintf(second, static_cast<size_t>(second_size), "/data/user/0/%s", package);
  return true;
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

const char* log_file_path() { return g_log_path; }

const char* library_directory() {
  static char own[kPathSize];
  if (own[0] != '\0') {
    return own;
  }
  Dl_info info;
  if (dladdr(reinterpret_cast<void*>(&library_directory), &info) == 0 ||
      info.dli_fname == nullptr) {
    return own;
  }
  snprintf(own, sizeof(own), "%s", info.dli_fname);
  char* slash = strrchr(own, '/');
  if (slash != nullptr) {
    *slash = '\0';
  }
  return own;
}

const char* process_name() {
  static char name[128];
  if (name[0] != '\0') {
    return name;
  }
  FILE* file = fopen("/proc/self/cmdline", "r");
  if (file != nullptr) {
    const size_t read = fread(name, 1, sizeof(name) - 1, file);
    fclose(file);
    name[read] = '\0';
    for (size_t index = 0; index < read; index += 1) {
      if (name[index] == '\0') {
        name[index] = ' ';
      }
    }
  }
  if (name[0] == '\0') {
    snprintf(name, sizeof(name), "pid %d", getpid());
  }
  return name;
}

bool find_package_directory(char* out, int size) {
  if (out == nullptr || size <= 0) {
    return false;
  }
  out[0] = '\0';
  static const char* roots[] = {
      "/storage/emulated/0/Android/media",
      "/sdcard/Android/media",
      "/storage/self/primary/Android/media",
  };
  for (const char* root : roots) {
    DIR* launchers = opendir(root);
    if (launchers == nullptr) {
      continue;
    }
    bool found = false;
    while (struct dirent* entry = readdir(launchers)) {
      if (is_dot(entry->d_name)) {
        continue;
      }
      char launcher[kPathSize];
      const int written = snprintf(launcher, sizeof(launcher), "%s/%s", root, entry->d_name);
      if (written <= 0 || written >= static_cast<int>(sizeof(launcher))) {
        continue;
      }
      if (scan_launcher(launcher, out, size)) {
        found = true;
        break;
      }
    }
    closedir(launchers);
    if (found) {
      return true;
    }
  }
  out[0] = '\0';
  return false;
}

void install_log_sink(const char* directory) {
  set_sink(sink);
  if (g_log_file != nullptr) {
    return;
  }
  if (try_open(directory, "the directory the loader named")) {
    logf(Level::kInfo, "log file: %s", g_log_path);
    return;
  }
  if (try_open(library_directory(), "the directory this library was loaded from")) {
    logf(Level::kInfo, "log file: %s", g_log_path);
    return;
  }
  char package[kPathSize];
  if (find_package_directory(package, sizeof(package)) && try_open(package, "the package folder")) {
    logf(Level::kInfo, "log file: %s", g_log_path);
    return;
  }
  char external[kPathSize];
  if (external_app_directory(external, sizeof(external)) &&
      try_open(external, "the app's own external directory")) {
    logf(Level::kInfo, "log file: %s", g_log_path);
    return;
  }
  char data[kPathSize];
  char user[kPathSize];
  if (app_data_directories(data, sizeof(data), user, sizeof(user))) {
    if (try_open(data, "this app's data directory")) {
      logf(Level::kInfo, "log file: %s", g_log_path);
      return;
    }
    if (try_open(user, "this app's data directory")) {
      logf(Level::kInfo, "log file: %s", g_log_path);
      return;
    }
  }
  if (!g_attempts_reported) {
    g_attempts_reported = true;
    logf(Level::kError,
         "no caramel.log: every directory above refused a write (last errno %d, %s). Logcat only, "
         "tag %s",
         errno, strerror(errno), kTag);
  }
}

}  // namespace caramel
