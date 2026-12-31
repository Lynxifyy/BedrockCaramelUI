#pragma once

namespace caramel {

/**
 * Sends log lines to logcat (tag `CaramelUI`) and appends them to
 * `<dir>/caramel.log`.
 *
 * Both sinks exist for the same reason the shim had two: LeviLauncher shows its
 * own log in the app, so a user reporting "the mod did nothing" has nowhere to
 * copy logcat from. The file is the one they can attach.
 */
void install_log_sink(const char* directory);

}  // namespace caramel
