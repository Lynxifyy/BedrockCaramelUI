#include "sig.h"

namespace caramel {
namespace {

int hex_value(char c) {
  if (c >= '0' && c <= '9') {
    return c - '0';
  }
  if (c >= 'a' && c <= 'f') {
    return c - 'a' + 10;
  }
  if (c >= 'A' && c <= 'F') {
    return c - 'A' + 10;
  }
  return -1;
}

bool is_space(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }

}  // namespace

bool parse_pattern(const char* text, Pattern* out) {
  if (text == nullptr || out == nullptr) {
    return false;
  }
  int length = 0;
  int fixed = 0;
  const char* cursor = text;
  while (*cursor != '\0') {
    if (is_space(*cursor)) {
      cursor += 1;
      continue;
    }
    if (length >= kMaxPatternBytes) {
      return false;
    }
    const char high = cursor[0];
    const char low = cursor[1];
    if (low == '\0') {
      return false;
    }
    if (high == '?' && low == '?') {
      out->bytes[length] = 0;
      out->mask[length] = 0;
    } else {
      const int hi = hex_value(high);
      const int lo = hex_value(low);
      if (hi < 0 || lo < 0) {
        return false;
      }
      out->bytes[length] = static_cast<uint8_t>((hi << 4) | lo);
      out->mask[length] = 1;
      fixed += 1;
    }
    length += 1;
    cursor += 2;
  }
  if (length == 0) {
    return false;
  }
  out->length = length;
  out->fixed = fixed;
  return true;
}

bool pattern_matches(const uint8_t* bytes, int length, const Pattern& pattern, int min_fixed) {
  if (bytes == nullptr || length < pattern.length || pattern.fixed < min_fixed) {
    return false;
  }
  for (int index = 0; index < pattern.length; index += 1) {
    if (pattern.mask[index] != 0 && bytes[index] != pattern.bytes[index]) {
      return false;
    }
  }
  return true;
}

}  // namespace caramel
