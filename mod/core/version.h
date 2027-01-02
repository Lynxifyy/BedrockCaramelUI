#pragma once

namespace caramel {

/**
 * The release this library is. It is logged at startup and it is what a user
 * quotes when something goes wrong, so it has to be the same string the launcher
 * shows — `mod/manifest.json` and `manifest.json` carry it too, and the packaging
 * tests refuse a release where they disagree.
 */
inline constexpr char kVersion[] = "2.0.2";

}  // namespace caramel
