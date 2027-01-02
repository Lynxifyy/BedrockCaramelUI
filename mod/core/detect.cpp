#include "detect.h"

#include <math.h>
#include <string.h>

namespace caramel {
namespace {

const char* const kDefaultPatterns[] = {"play", "main_menu", "mainmenu", "menu", "title", "start"};

char lower(char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; }

bool contains_ci(const char* haystack, const char* needle) {
  if (haystack == nullptr || needle == nullptr || needle[0] == '\0') {
    return false;
  }
  for (int start = 0; haystack[start] != '\0'; start += 1) {
    int index = 0;
    while (needle[index] != '\0' && lower(haystack[start + index]) == lower(needle[index])) {
      index += 1;
    }
    if (needle[index] == '\0') {
      return true;
    }
  }
  return false;
}

bool same(const char* left, const char* right) { return strcmp(left, right) == 0; }

void remember(Detector* detector, const char* value) {
  const int length = static_cast<int>(strlen(value));
  if (length < 3 || length >= kMaxRouteChars || detector->route_count >= kMaxRoutes) {
    return;
  }
  for (int index = 0; index < detector->route_count; index += 1) {
    if (same(detector->routes[index], value)) {
      return;
    }
  }
  memcpy(detector->routes[detector->route_count], value, static_cast<size_t>(length) + 1);
  detector->route_count += 1;
}

}  // namespace

void detector_init(Detector* detector, const Theme& theme) {
  if (detector == nullptr) {
    return;
  }
  *detector = Detector{};
  detector->pattern_count = static_cast<int>(sizeof(kDefaultPatterns) / sizeof(kDefaultPatterns[0]));
  for (int index = 0; index < detector->pattern_count; index += 1) {
    strncpy(detector->patterns[index], kDefaultPatterns[index], kMaxPatternChars - 1);
  }
  detector->route_ttl_ms = theme.detect.route_ttl_ms;
  detector->frame_ttl_ms = theme.detect.frame_ttl_ms;
  detector->fallback_to_ui_frame = theme.detect.fallback_to_ui_frame;
  if (same(theme.detect.override_mode, "on")) {
    detector->override_mode = Override::kOn;
  } else if (same(theme.detect.override_mode, "off")) {
    detector->override_mode = Override::kOff;
  } else {
    detector->override_mode = Override::kAuto;
  }
}

void detector_note_ui_frame(Detector* detector, double now_ms) {
  if (detector == nullptr) {
    return;
  }
  detector->last_frame_ms = now_ms;
  detector->has_frame = true;
}

bool detect_matches(const Detector& detector, const char* text) {
  for (int index = 0; index < detector.pattern_count; index += 1) {
    if (contains_ci(text, detector.patterns[index])) {
      return true;
    }
  }
  return false;
}

const char* detector_note_strings(Detector* detector, const char* const* strings, int count,
                                  double now_ms) {
  if (detector == nullptr || strings == nullptr) {
    return nullptr;
  }
  const char* match = nullptr;
  for (int index = 0; index < count; index += 1) {
    if (strings[index] == nullptr) {
      continue;
    }
    remember(detector, strings[index]);
    if (match == nullptr && detect_matches(*detector, strings[index])) {
      match = strings[index];
    }
  }
  if (match != nullptr) {
    strncpy(detector->last_route, match, kMaxRouteChars - 1);
    detector->last_route[kMaxRouteChars - 1] = '\0';
    detector->last_route_ms = now_ms;
    detector->last_match_ms = now_ms;
    detector->has_route = true;
  }
  return match;
}

MenuSource detector_menu_source(const Detector& detector, double now_ms) {
  if (detector.override_mode == Override::kOn) {
    return MenuSource::kOverrideOn;
  }
  if (detector.override_mode == Override::kOff) {
    return MenuSource::kOverrideOff;
  }
  if (detector.has_route && now_ms - detector.last_route_ms <= detector.route_ttl_ms) {
    return MenuSource::kRoute;
  }
  if (detector.fallback_to_ui_frame && detector.has_frame &&
      now_ms - detector.last_frame_ms <= detector.frame_ttl_ms) {
    return MenuSource::kFrame;
  }
  return MenuSource::kNone;
}

const char* menu_source_name(MenuSource source) {
  switch (source) {
    case MenuSource::kOverrideOn:
      return "override-on";
    case MenuSource::kOverrideOff:
      return "override-off";
    case MenuSource::kRoute:
      return "route";
    case MenuSource::kFrame:
      return "frame";
    default:
      return "none";
  }
}

bool detector_is_menu(const Detector& detector, double now_ms) {
  const MenuSource source = detector_menu_source(detector, now_ms);
  return source == MenuSource::kOverrideOn || source == MenuSource::kRoute ||
         source == MenuSource::kFrame;
}

bool detector_set_override(Detector* detector, const char* mode) {
  if (detector == nullptr || mode == nullptr) {
    return false;
  }
  if (same(mode, "on")) {
    detector->override_mode = Override::kOn;
  } else if (same(mode, "off")) {
    detector->override_mode = Override::kOff;
  } else if (same(mode, "auto")) {
    detector->override_mode = Override::kAuto;
  } else {
    return false;
  }
  return true;
}

}  // namespace caramel
