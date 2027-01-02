#include "theme.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace caramel {
namespace {

void copy_text(char* out, int capacity, const char* value) {
  if (capacity <= 0) {
    return;
  }
  int index = 0;
  for (; value[index] != '\0' && index < capacity - 1; index += 1) {
    out[index] = value[index];
  }
  out[index] = '\0';
}

/** Splits `PLAY,SETTINGS` into labels; commas only, because labels are short. */
void copy_labels(char labels[kMaxButtons][kMaxLabelChars], int* count, const char* value) {
  int index = 0;
  const char* cursor = value;
  *count = 0;
  while (*cursor != '\0' && *count < kMaxButtons) {
    while (*cursor == ' ') {
      cursor += 1;
    }
    int written = 0;
    while (*cursor != '\0' && *cursor != ',' && written < kMaxLabelChars - 1) {
      labels[*count][written] = *cursor;
      written += 1;
      cursor += 1;
    }
    while (written > 0 && labels[*count][written - 1] == ' ') {
      written -= 1;  // "ONE, TWO ,THREE" must not keep the space before the comma
    }
    labels[*count][written] = '\0';
    if (written > 0) {
      *count += 1;
    }
    while (*cursor != '\0' && *cursor != ',') {
      cursor += 1;
    }
    if (*cursor == ',') {
      cursor += 1;
    }
    index += 1;
    if (index > kMaxButtons * 4) {
      break;
    }
  }
  if (*count == 0) {
    copy_text(labels[0], kMaxLabelChars, "");
  }
}

float number(const char* value, float fallback) {
  if (value == nullptr) {
    return fallback;
  }
  char* end = nullptr;
  const float parsed = strtof(value, &end);
  if (end == value) {
    return fallback;
  }
  return parsed;
}

int integer(const char* value, int fallback) {
  if (value == nullptr) {
    return fallback;
  }
  char* end = nullptr;
  const long parsed = strtol(value, &end, 10);
  if (end == value) {
    return fallback;
  }
  return static_cast<int>(parsed);
}

/**
 * "8, 9, 10" -> {8, 9, 10}. Anything that is not a number ends the list, so a
 * typo degrades to "fewer confirmed slots", which the gate refuses.
 */
int number_list(const char* value, float* out, int capacity, const float* fallback) {
  if (value == nullptr || out == nullptr || capacity <= 0) {
    return 0;
  }
  float parsed[8];
  int count = 0;
  const char* cursor = value;
  while (count < capacity && count < 8) {
    while (*cursor == ' ' || *cursor == '\t' || *cursor == ',') {
      cursor += 1;
    }
    if (*cursor == '\0') {
      break;
    }
    char* end = nullptr;
    const double number_value = strtod(cursor, &end);
    if (end == cursor) {
      break;
    }
    parsed[count] = static_cast<float>(number_value);
    count += 1;
    cursor = end;
  }
  if (count == 0 && fallback != nullptr) {
    for (int index = 0; index < capacity; index += 1) {
      out[index] = fallback[index];
    }
    return capacity;
  }
  for (int index = 0; index < count; index += 1) {
    out[index] = parsed[index];
  }
  return count;
}

int integer_list(const char* value, int* out, int capacity, int fallback) {
  if (value == nullptr || out == nullptr || capacity <= 0) {
    return fallback;
  }
  int count = 0;
  const char* cursor = value;
  while (count < capacity) {
    while (*cursor == ' ' || *cursor == '\t' || *cursor == ',') {
      cursor += 1;
    }
    if (*cursor == '\0') {
      break;
    }
    char* end = nullptr;
    const long parsed = strtol(cursor, &end, 10);
    if (end == cursor) {
      break;
    }
    out[count] = static_cast<int>(parsed);
    count += 1;
    cursor = end;
  }
  return count;
}

bool boolean(const char* value, bool fallback) {
  if (value == nullptr) {
    return fallback;
  }
  if (strcmp(value, "1") == 0 || strcmp(value, "on") == 0 || strcmp(value, "true") == 0 ||
      strcmp(value, "yes") == 0) {
    return true;
  }
  if (strcmp(value, "0") == 0 || strcmp(value, "off") == 0 || strcmp(value, "false") == 0 ||
      strcmp(value, "no") == 0) {
    return false;
  }
  return fallback;
}

char* trim(char* text) {
  while (*text == ' ' || *text == '\t') {
    text += 1;
  }
  int length = static_cast<int>(strlen(text));
  while (length > 0 && (text[length - 1] == ' ' || text[length - 1] == '\t' ||
                        text[length - 1] == '\n' || text[length - 1] == '\r')) {
    text[length - 1] = '\0';
    length -= 1;
  }
  return text;
}

}  // namespace

void theme_defaults(Theme* out) {
  if (out == nullptr) {
    return;
  }
  *out = Theme{};
  out->speed = 0.12f;
  out->saturation = 0.85f;
  out->alpha = 0.94f;

  out->title.center_x = 0.5f;
  out->title.center_y = 0.245f;
  out->title.width = 0.44f;
  out->title.height = 0.105f;
  out->title.pixel = 0.058f;
  copy_text(out->title.text, kMaxLabelChars, "CARAMEL UI");

  out->buttons.center_x = 0.5f;
  out->buttons.width = 0.232f;
  out->buttons.height = 0.086f;
  out->buttons.top = 0.664f;
  out->buttons.gap = 0.017f;
  out->buttons.pixel = 0.030f;
  copy_labels(out->buttons.labels, &out->buttons.count, "PLAY,SETTINGS,REALMS,MARKETPLACE");

  out->footer.center_x = 0.5f;
  out->footer.pixel = 0.006f;
  copy_text(out->footer.text, sizeof(out->footer.text), "RGB");

  out->stripe.height = 0.006f;
  out->badge_show = true;

  copy_text(out->detect.override_mode, sizeof(out->detect.override_mode), "auto");
  out->detect.route_ttl_ms = 1500;
  out->detect.frame_ttl_ms = 400;
  // On: the compositor frame *is* the gate. OreUI's route name only says which
  // screen it is, and it never arrives when OreUI is off or not driving the title
  // screen, which is exactly the setups UI mods are used in.
  out->detect.fallback_to_ui_frame = true;

  // On by default: the draw path only ever uses an index from the generated slot
  // map, and the gate refuses a build that is not in it, so there is no build on
  // which this can call a slot nobody looked at.
  out->ui_api.enabled = true;
  out->ui_api.fill_slot = -1;
  out->ui_api.text_slot = -1;
  out->ui_api.flush_slot = -1;
  out->ui_api.confirmed_count = 0;
  out->ui_api.require_probe = false;
  out->ui_api.draw_test = true;
  out->ui_api.rect[0] = 40.0f;
  out->ui_api.rect[1] = 120.0f;
  out->ui_api.rect[2] = 440.0f;
  out->ui_api.rect[3] = 260.0f;
  out->ui_api.color[0] = 0.55f;
  out->ui_api.color[1] = 0.29f;
  out->ui_api.color[2] = 0.55f;
  out->ui_api.color[3] = 1.0f;
  copy_text(out->ui_api.label, sizeof(out->ui_api.label), "CARAMEL UI");
  out->probe.count = 0;
  out->probe.max_hits = 8;
}

bool theme_apply(Theme* theme, const char* key, const char* value) {
  if (theme == nullptr || key == nullptr) {
    return false;
  }
  if (strcmp(key, "theme.speed") == 0) {
    theme->speed = number(value, theme->speed);
  } else if (strcmp(key, "theme.saturation") == 0) {
    theme->saturation = number(value, theme->saturation);
  } else if (strcmp(key, "theme.alpha") == 0) {
    theme->alpha = number(value, theme->alpha);
  } else if (strcmp(key, "menu.title.center") == 0) {
    theme->title.center_x = number(value, theme->title.center_x);
  } else if (strcmp(key, "menu.title.center_y") == 0) {
    theme->title.center_y = number(value, theme->title.center_y);
  } else if (strcmp(key, "menu.title.width") == 0) {
    theme->title.width = number(value, theme->title.width);
  } else if (strcmp(key, "menu.title.height") == 0) {
    theme->title.height = number(value, theme->title.height);
  } else if (strcmp(key, "menu.title.text") == 0) {
    copy_text(theme->title.text, kMaxLabelChars, value);
  } else if (strcmp(key, "menu.title.pixel") == 0) {
    theme->title.pixel = number(value, theme->title.pixel);
  } else if (strcmp(key, "menu.buttons.center") == 0) {
    theme->buttons.center_x = number(value, theme->buttons.center_x);
  } else if (strcmp(key, "menu.buttons.width") == 0) {
    theme->buttons.width = number(value, theme->buttons.width);
  } else if (strcmp(key, "menu.buttons.height") == 0) {
    theme->buttons.height = number(value, theme->buttons.height);
  } else if (strcmp(key, "menu.buttons.top") == 0) {
    theme->buttons.top = number(value, theme->buttons.top);
  } else if (strcmp(key, "menu.buttons.gap") == 0) {
    theme->buttons.gap = number(value, theme->buttons.gap);
  } else if (strcmp(key, "menu.buttons.pixel") == 0) {
    theme->buttons.pixel = number(value, theme->buttons.pixel);
  } else if (strcmp(key, "menu.buttons.labels") == 0) {
    copy_labels(theme->buttons.labels, &theme->buttons.count, value);
  } else if (strcmp(key, "menu.footer.center") == 0) {
    theme->footer.center_x = number(value, theme->footer.center_x);
  } else if (strcmp(key, "menu.footer.text") == 0) {
    copy_text(theme->footer.text, sizeof(theme->footer.text), value);
  } else if (strcmp(key, "menu.footer.pixel") == 0) {
    theme->footer.pixel = number(value, theme->footer.pixel);
  } else if (strcmp(key, "menu.stripe.height") == 0) {
    theme->stripe.height = number(value, theme->stripe.height);
  } else if (strcmp(key, "badge.show") == 0) {
    theme->badge_show = boolean(value, theme->badge_show);
  } else if (strcmp(key, "detect.override") == 0) {
    copy_text(theme->detect.override_mode, sizeof(theme->detect.override_mode), value);
  } else if (strcmp(key, "detect.route_ttl_ms") == 0) {
    theme->detect.route_ttl_ms = number(value, theme->detect.route_ttl_ms);
  } else if (strcmp(key, "detect.frame_ttl_ms") == 0) {
    theme->detect.frame_ttl_ms = number(value, theme->detect.frame_ttl_ms);
  } else if (strcmp(key, "detect.fallback_to_ui_frame") == 0) {
    theme->detect.fallback_to_ui_frame = boolean(value, theme->detect.fallback_to_ui_frame);
  } else if (strcmp(key, "draw.ui_api") == 0) {
    theme->ui_api.enabled = boolean(value, theme->ui_api.enabled);
  } else if (strcmp(key, "ui.fill_slot") == 0) {
    theme->ui_api.fill_slot = integer(value, theme->ui_api.fill_slot);
  } else if (strcmp(key, "ui.text_slot") == 0) {
    theme->ui_api.text_slot = integer(value, theme->ui_api.text_slot);
  } else if (strcmp(key, "ui.flush_slot") == 0) {
    theme->ui_api.flush_slot = integer(value, theme->ui_api.flush_slot);
  } else if (strcmp(key, "ui.confirmed_slots") == 0) {
    theme->ui_api.confirmed_count =
        integer_list(value, theme->ui_api.confirmed, 16, theme->ui_api.confirmed_count);
  } else if (strcmp(key, "ui.require_probe") == 0) {
    theme->ui_api.require_probe = boolean(value, theme->ui_api.require_probe);
  } else if (strcmp(key, "ui.draw_test") == 0) {
    theme->ui_api.draw_test = boolean(value, theme->ui_api.draw_test);
  } else if (strcmp(key, "ui.test_rect") == 0) {
    number_list(value, theme->ui_api.rect, 4, theme->ui_api.rect);
  } else if (strcmp(key, "ui.test_color") == 0) {
    number_list(value, theme->ui_api.color, 4, theme->ui_api.color);
  } else if (strcmp(key, "ui.test_label") == 0) {
    copy_text(theme->ui_api.label, sizeof(theme->ui_api.label), value);
  } else if (strcmp(key, "probe.slots") == 0) {
    theme->probe.count = integer_list(value, theme->probe.slots, 16, theme->probe.count);
  } else if (strcmp(key, "probe.hits") == 0) {
    theme->probe.max_hits = integer(value, theme->probe.max_hits);
  } else {
    return false;
  }
  return true;
}

bool theme_load(Theme* out, const char* path) {
  if (out == nullptr) {
    return false;
  }
  theme_defaults(out);
  if (path == nullptr) {
    return false;
  }
  FILE* file = fopen(path, "r");
  if (file == nullptr) {
    return false;
  }
  char line[256];
  while (fgets(line, sizeof(line), file) != nullptr) {
    char* cursor = trim(line);
    if (*cursor == '\0' || *cursor == '#' || *cursor == ';' || *cursor == '[') {
      continue;
    }
    char* equals = strchr(cursor, '=');
    if (equals == nullptr) {
      continue;
    }
    *equals = '\0';
    char* key = trim(cursor);
    char* value = trim(equals + 1);
    theme_apply(out, key, value);
  }
  fclose(file);
  return true;
}

}  // namespace caramel
