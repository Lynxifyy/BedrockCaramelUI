#include "engine_inline.h"

#include <errno.h>
#include <stdint.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include "log.h"
#include "relocate.h"

// A trampoline written by hand, so that hooking does not depend on an engine that
// initialises a linker of its own. ShadowHook's init failed with errno 12 inside
// org.levimc.launcher's preloaded mod, and every hook then failed with it; the
// prologue patch below has no init step to fail.
//
// ARM64 only. On armeabi-v7a the engine refuses and says so: relocating Thumb-2
// prologues is a different problem, and a mod that hooks wrongly crashes the game
// rather than reporting itself.

namespace caramel {
namespace {

#if defined(__aarch64__)

constexpr size_t kPatchBytes = 16;       // ldr x16, #8; br x16; .quad replacement
constexpr size_t kTrampolineBytes = 64;  // relocated prologue + jump back
constexpr int kMaxHooks = 16;

/** `ldr x16, #8` — the literal follows the two instructions. */
constexpr uint32_t kLdrX16Literal8 = 0x58000050u;
/** `br x16`. */
constexpr uint32_t kBrX16 = 0xD61F0200u;

struct Handle {
  void* target;
  uint8_t saved[kPatchBytes];
  uint8_t* page;
  size_t page_size;
  uint8_t* trampoline;
  bool used;
};

Handle g_handles[kMaxHooks];

size_t page_size() {
  static size_t size = 0;
  if (size == 0) {
    const long queried = sysconf(_SC_PAGESIZE);
    size = queried > 0 ? static_cast<size_t>(queried) : 4096;
  }
  return size;
}

/**
 * A page of executable memory as close to `target` as the kernel will allow, and
 * failing that, anywhere: the 16-byte jump back to the target works at any 64-bit
 * address, and relocate_prologue() is the thing that decides whether the four
 * instructions it copied can reach this page. A page that is merely far away is
 * only fatal if those instructions are PC-relative, and that is the relocator's
 * call to make, not this one's.
 */
uint8_t* map_near(void* target, size_t size) {
  static const intptr_t steps[] = {0x10000,  -0x10000, 0x20000,  -0x20000, 0x40000,  -0x40000,
                                   0x80000,  -0x80000, 0x100000, -0x100000, 0x400000, -0x400000};
  const intptr_t base = reinterpret_cast<intptr_t>(target);
  for (intptr_t step : steps) {
    void* hint = reinterpret_cast<void*>(base + step);
    void* mapped = mmap(hint, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (mapped == MAP_FAILED) {
      continue;
    }
    const intptr_t distance = reinterpret_cast<intptr_t>(mapped) - base;
    // Within 1 MB keeps every relocation form in range, including literal loads.
    if (distance > -0x100000 && distance < 0x100000) {
      return static_cast<uint8_t*>(mapped);
    }
    munmap(mapped, size);
  }
  // No page near the target: take one anywhere. Refusing here would refuse a
  // prologue that relocates perfectly well, which is what 2.0.7 did.
  void* anywhere = mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  if (anywhere == MAP_FAILED) {
    logf(Level::kError, "inline hook: no executable page at all: %s", strerror(errno));
    return nullptr;
  }
  logf(Level::kInfo, "inline hook: no page within 1 MB of %p; trampoline at %p instead", target,
       anywhere);
  return static_cast<uint8_t*>(anywhere);
}

bool make_executable(void* address, size_t size) {
  return mprotect(address, size, PROT_READ | PROT_EXEC) == 0;
}

bool write_code(void* address, const void* bytes, size_t size) {
  const size_t page = page_size();
  const uintptr_t start = reinterpret_cast<uintptr_t>(address) & ~(page - 1);
  const uintptr_t end = (reinterpret_cast<uintptr_t>(address) + size + page - 1) & ~(page - 1);
  if (mprotect(reinterpret_cast<void*>(start), end - start, PROT_READ | PROT_WRITE | PROT_EXEC) != 0) {
    logf(Level::kError, "inline hook: mprotect(%p) for writing failed: %s",
         reinterpret_cast<void*>(start), strerror(errno));
    return false;
  }
  memcpy(address, bytes, size);
  __builtin___clear_cache(static_cast<char*>(address), static_cast<char*>(address) + size);
  if (mprotect(reinterpret_cast<void*>(start), end - start, PROT_READ | PROT_EXEC) != 0) {
    logf(Level::kWarn, "inline hook: mprotect back to read-execute failed: %s", strerror(errno));
  }
  return true;
}

void* install(void*, void* target, void* replacement, void** trampoline_out) {
  if (target == nullptr || replacement == nullptr) {
    return nullptr;
  }
  if ((reinterpret_cast<uintptr_t>(target) & 3u) != 0) {
    logf(Level::kError, "inline hook: %p is not instruction aligned", target);
    return nullptr;
  }
  Handle* handle = nullptr;
  for (Handle& candidate : g_handles) {
    if (!candidate.used) {
      handle = &candidate;
      break;
    }
  }
  if (handle == nullptr) {
    logf(Level::kError, "inline hook: no free slot for %p", target);
    return nullptr;
  }

  uint8_t* page = map_near(target, page_size());
  if (page == nullptr) {
    logf(Level::kError, "inline hook: no executable page within 1 MB of %p", target);
    return nullptr;
  }

  const char* problem = nullptr;
  uint32_t relocated[kPatchBytes / 4];
  const uint32_t* prologue = static_cast<const uint32_t*>(target);
  if (!relocate_prologue(prologue, relocated, 4, reinterpret_cast<uintptr_t>(target),
                         reinterpret_cast<uintptr_t>(page), &problem)) {
    logf(Level::kError,
         "inline hook: %p cannot be relocated (%s): refused; prologue %08x %08x %08x %08x", target,
         problem != nullptr ? problem : "unknown instruction", prologue[0], prologue[1],
         prologue[2], prologue[3]);
    munmap(page, page_size());
    return nullptr;
  }

  // Relocated prologue, then a jump back to the instruction after the patch.
  uint32_t* code = reinterpret_cast<uint32_t*>(page);
  memcpy(code, relocated, kPatchBytes);
  uint32_t* tail = code + 4;
  tail[0] = kLdrX16Literal8;
  tail[1] = kBrX16;
  const uintptr_t resume = reinterpret_cast<uintptr_t>(target) + kPatchBytes;
  memcpy(&tail[2], &resume, sizeof(resume));
  __builtin___clear_cache(reinterpret_cast<char*>(page), reinterpret_cast<char*>(page) + kTrampolineBytes);
  if (!make_executable(page, page_size())) {
    logf(Level::kError, "inline hook: cannot make the trampoline executable: %s", strerror(errno));
    munmap(page, page_size());
    return nullptr;
  }

  uint8_t patch[kPatchBytes];
  uint32_t* words = reinterpret_cast<uint32_t*>(patch);
  words[0] = kLdrX16Literal8;
  words[1] = kBrX16;
  const uintptr_t replacement_address = reinterpret_cast<uintptr_t>(replacement);
  memcpy(&words[2], &replacement_address, sizeof(replacement_address));

  memcpy(handle->saved, target, kPatchBytes);
  if (!write_code(target, patch, kPatchBytes)) {
    munmap(page, page_size());
    return nullptr;
  }

  handle->target = target;
  handle->page = page;
  handle->page_size = page_size();
  handle->trampoline = page;
  handle->used = true;
  if (trampoline_out != nullptr) {
    *trampoline_out = page;
  }
  return handle;
}

bool remove(void*, void* raw) {
  Handle* handle = static_cast<Handle*>(raw);
  if (handle == nullptr || !handle->used) {
    return false;
  }
  const bool restored = write_code(handle->target, handle->saved, kPatchBytes);
  munmap(handle->page, handle->page_size);
  handle->used = false;
  return restored;
}

#else  // not AArch64

void* install(void*, void*, void*, void**) {
  static bool said = false;
  if (!said) {
    said = true;
    logf(Level::kError,
         "inline hooks are built for arm64 only: this %s library reports and logs, but installs "
         "nothing. Use the arm64-v8a package for the overlay",
         "32-bit");
  }
  return nullptr;
}

bool remove(void*, void*) { return false; }

#endif

}  // namespace

HookEngine inline_engine() {
  HookEngine engine{};
  engine.ctx = nullptr;
  engine.install = install;
  engine.remove = remove;
  return engine;
}

void inline_engine_shutdown() {
  // Every handle is removed by the caller that installed it; the pages go with it.
}

}  // namespace caramel
