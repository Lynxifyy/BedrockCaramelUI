#include "view_strings.h"

#include <string.h>

namespace caramel {
namespace {

constexpr int kMaxSlots = 64;

bool read_bytes(const Reader& reader, const void* address, void* out, int length) {
  return reader_read(reader, address, out, length);
}

/**
 * Reads up to `limit` bytes at `address`, giving up on the tail when the read
 * crosses the end of a mapping.
 *
 * A blanket read of 96 bytes fails for a perfectly good 10-byte string that sits
 * 12 bytes before the end of its page, so the length is halved until something
 * is readable. Returns the byte count actually read.
 */
int read_prefix(const Reader& reader, const void* address, int limit, char* out, int capacity) {
  int wanted = limit < capacity - 1 ? limit : capacity - 1;
  if (wanted < 4) {
    wanted = 4;
  }
  while (wanted >= 4) {
    if (read_bytes(reader, address, out, wanted)) {
      return wanted;
    }
    wanted /= 2;
  }
  return 0;
}

/** A NUL-terminated printable ASCII string of 3..limit bytes, or false. */
bool read_c_string(const Reader& reader, const void* address, int limit, char* out) {
  if (address == nullptr) {
    return false;
  }
  char buffer[kMaxViewStringChars + 1];
  const int read = read_prefix(reader, address, limit, buffer, static_cast<int>(sizeof(buffer)));
  if (read == 0) {
    return false;
  }
  buffer[read] = '\0';
  const int length = static_cast<int>(strnlen(buffer, static_cast<size_t>(read)));
  if (length < 3 || !printable_ascii(buffer, length)) {
    return false;
  }
  memcpy(out, buffer, static_cast<size_t>(length) + 1);
  return true;
}

/**
 * A libc++ `std::string` at `object + offset`.
 *
 * Short: first byte is `size << 1` with bit 0 clear, characters inline from +1.
 * Long:  first byte has bit 0 set, the data pointer sits at +8 and the size at
 *        +16 (32 bits is enough: strings this code cares about are short).
 */
bool read_std_string(const Reader& reader, const void* object, int offset, int limit, char* out) {
  uint8_t first = 0;
  if (!read_bytes(reader, static_cast<const uint8_t*>(object) + offset, &first, 1)) {
    return false;
  }
  if ((first & 1) != 0) {
    uintptr_t data = 0;
    uint32_t size = 0;
    if (!read_bytes(reader, static_cast<const uint8_t*>(object) + offset + 8, &data, sizeof(data))) {
      return false;
    }
    if (!read_bytes(reader, static_cast<const uint8_t*>(object) + offset + 16, &size, sizeof(size))) {
      return false;
    }
    if (size < 3 || size > static_cast<uint32_t>(limit)) {
      return false;
    }
    char buffer[kMaxViewStringChars + 1];
    const int wanted = size < static_cast<uint32_t>(kMaxViewStringChars - 1)
                           ? static_cast<int>(size)
                           : kMaxViewStringChars - 1;
    const int read = read_prefix(reader, address_of(data), wanted, buffer, static_cast<int>(sizeof(buffer)));
    if (read < 3) {
      return false;
    }
    buffer[read] = '\0';
    const int length = static_cast<int>(strnlen(buffer, static_cast<size_t>(read)));
    if (length < 3 || !printable_ascii(buffer, length)) {
      return false;
    }
    memcpy(out, buffer, static_cast<size_t>(length) + 1);
    return true;
  }
  const int size = first >> 1;
  if (size < 3 || size > limit) {
    return false;
  }
  char buffer[kMaxViewStringChars + 1];
  if (!read_bytes(reader, static_cast<const uint8_t*>(object) + offset + 1, buffer, size)) {
    return false;
  }
  buffer[size] = '\0';
  if (!printable_ascii(buffer, size)) {
    return false;
  }
  memcpy(out, buffer, static_cast<size_t>(size) + 1);
  return true;
}

// `seen` is an array of fixed-size rows, not an array of pointers: casting it to
// `const char* const*` and indexing would read the second row's first bytes as a
// pointer. (It did, and ASan found it.)
bool already(char seen[][kMaxViewStringChars], int count, const char* value) {
  for (int index = 0; index < count; index += 1) {
    if (strcmp(seen[index], value) == 0) {
      return true;
    }
  }
  return false;
}

}  // namespace

bool printable_ascii(const char* text, int length) {
  for (int index = 0; index < length; index += 1) {
    const unsigned char byte = static_cast<unsigned char>(text[index]);
    if (byte < 0x20 || byte > 0x7e) {
      return false;
    }
  }
  return true;
}

int view_strings(const Reader& reader, const void* object, int max_slots,
                 char out[kMaxViewStrings][kMaxViewStringChars], int capacity) {
  if (object == nullptr || out == nullptr || capacity <= 0) {
    return 0;
  }
  const int slots = max_slots > 0 ? (max_slots < kMaxSlots ? max_slots : kMaxSlots) : 48;
  const int limit = kMaxViewStringChars - 1;
  int found = 0;
  for (int slot = 0; slot < slots && found < capacity; slot += 1) {
    const int offset = slot * 8;
    char text[kMaxViewStringChars + 1];
    text[0] = '\0';
    bool got = false;
    uintptr_t pointer = 0;
    if (read_bytes(reader, static_cast<const uint8_t*>(object) + offset, &pointer, sizeof(pointer))) {
      got = pointer != 0 && read_c_string(reader, address_of(pointer), limit, text);
    }
    if (!got) {
      got = read_std_string(reader, object, offset, limit, text);
    }
    if (!got || already(out, found, text)) {
      continue;
    }
    memcpy(out[found], text, strlen(text) + 1);
    found += 1;
  }
  return found;
}

}  // namespace caramel
