#include "module.h"

#include <stdio.h>
#include <string.h>

#include <link.h>

namespace caramel {
namespace {

constexpr int kMaxRanges = 512;

struct Range {
  uintptr_t start;
  uintptr_t end;
};

Range g_ranges[kMaxRanges];
int g_range_count = -1;  // -1 means "not read yet"

char lower(char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; }

bool ends_with(const char* text, const char* suffix) {
  const size_t text_length = strlen(text);
  const size_t suffix_length = strlen(suffix);
  if (suffix_length > text_length) {
    return false;
  }
  const char* tail = text + text_length - suffix_length;
  for (size_t index = 0; index < suffix_length; index += 1) {
    if (lower(tail[index]) != lower(suffix[index])) {
      return false;
    }
  }
  return true;
}

/// Fills `g_ranges` from /proc/self/maps, keeping readable regions only.
void load_mappings() {
  g_range_count = 0;
  FILE* maps = fopen("/proc/self/maps", "r");
  if (maps == nullptr) {
    return;
  }
  char line[512];
  while (fgets(line, sizeof(line), maps) != nullptr && g_range_count < kMaxRanges) {
    unsigned long long start = 0;
    unsigned long long end = 0;
    char perms[8] = {0};
    if (sscanf(line, "%llx-%llx %7s", &start, &end, perms) != 3) {
      continue;
    }
    if (perms[0] != 'r') {
      continue;
    }
    g_ranges[g_range_count].start = static_cast<uintptr_t>(start);
    g_ranges[g_range_count].end = static_cast<uintptr_t>(end);
    g_range_count += 1;
  }
  fclose(maps);
}

bool is_mapped(uintptr_t address, size_t length) {
  for (int index = 0; index < g_range_count; index += 1) {
    if (address >= g_ranges[index].start && address + length <= g_ranges[index].end) {
      return true;
    }
  }
  return false;
}

bool mapped_read(void*, const void* address, void* out, int length) {
  if (address == nullptr || length <= 0) {
    return false;
  }
  const uintptr_t wanted = reinterpret_cast<uintptr_t>(address);
  if (g_range_count < 0) {
    load_mappings();
  }
  if (!is_mapped(wanted, static_cast<size_t>(length))) {
    // The table is a snapshot; a freshly loaded library or a growing heap is not
    // in it. Re-read once before giving up, because the alternative is a false
    // "cannot read" that turns into a refused hook.
    load_mappings();
    if (!is_mapped(wanted, static_cast<size_t>(length))) {
      return false;
    }
  }
  memcpy(out, address, static_cast<size_t>(length));
  return true;
}

struct FindState {
  const char* name;
  ModuleInfo* out;
  bool found;
};

int find_callback(struct dl_phdr_info* info, size_t, void* data) {
  FindState* state = static_cast<FindState*>(data);
  if (info->dlpi_name == nullptr || info->dlpi_name[0] == '\0') {
    return 0;  // the executable itself
  }
  const char* slash = strrchr(info->dlpi_name, '/');
  const char* file = slash != nullptr ? slash + 1 : info->dlpi_name;
  if (strcmp(file, state->name) != 0 && !ends_with(file, state->name)) {
    return 0;
  }
  uintptr_t start = 0;
  uintptr_t end = 0;
  for (int index = 0; index < info->dlpi_phnum; index += 1) {
    const ElfW(Phdr)& header = info->dlpi_phdr[index];
    if (header.p_type != PT_LOAD) {
      continue;
    }
    const uintptr_t begin = static_cast<uintptr_t>(info->dlpi_addr + header.p_vaddr);
    if (start == 0 || begin < start) {
      start = begin;
    }
    if (begin + header.p_memsz > end) {
      end = begin + header.p_memsz;
    }
  }
  if (start == 0) {
    return 0;
  }
  state->out->base = start;
  state->out->span = end - start;
  snprintf(state->out->path, sizeof(state->out->path), "%s", info->dlpi_name);
  state->found = true;
  return 1;  // stop iterating
}

}  // namespace

bool find_module(const char* name, ModuleInfo* out) {
  if (name == nullptr || out == nullptr) {
    return false;
  }
  memset(out, 0, sizeof(*out));
  FindState state{name, out, false};
  dl_iterate_phdr(find_callback, &state);
  return state.found;
}

Reader mapped_reader() {
  Reader reader;
  reader.ctx = nullptr;
  reader.read = mapped_read;
  return reader;
}

void forget_mappings() { g_range_count = -1; }

}  // namespace caramel
