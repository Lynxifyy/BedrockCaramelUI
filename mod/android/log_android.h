#pragma once

namespace caramel {

/**
 * Sends log lines to logcat (tag `CaramelUI`) and appends them to `caramel.log`.
 *
 * Both sinks exist for the same reason the shim had two: LeviLauncher shows its
 * own log in the app, so a user reporting "the mod did nothing" has nowhere to
 * copy logcat from. The file is the one they can attach.
 *
 * The directory is a hint, not a requirement. `install_log_sink` keeps trying
 * until one of these takes a write: the directory the loader named (the package
 * folder on shared storage), this library's own directory (the launcher's cache
 * copy), the package folder found under `Android/media`, and this app's own data
 * directory. Every attempt that fails is reported on logcat with its errno, and
 * a line naming the file that was opened — or saying there is none — is written
 * as soon as there is anywhere to write it.
 */
void install_log_sink(const char* directory);

/** The file the sink opened, or "" when no file could be opened. */
const char* log_file_path();

/** The directory this library was loaded from, or "" when dladdr fails. */
const char* library_directory();

/**
 * Finds the package folder the launcher imported — the copy the user edits,
 * under `Android/media/<launcher>/minecraft/<game>/mods/<mod>` — by looking for a
 * folder that holds `libcaramelui.so`. False when there is none.
 */
bool find_package_directory(char* out, int size);

/** The process this library is running in, from /proc/self/cmdline. */
const char* process_name();

}  // namespace caramel
