#include "argshape.h"

#include <string.h>

namespace caramel {
namespace {

constexpr uint32_t kRet = 0xD65F03C0u;

bool is_ret(uint32_t word) { return word == kRet; }

bool is_tail_branch(uint32_t word) { return (word & 0xFC000000u) == 0x14000000u; }

// STP <Xt1>, <Xt2>, [<Xn>{, #imm}] — 64-bit pair store.
bool is_stp_gp(uint32_t word) { return (word & 0xFFC00000u) == 0xA9000000u; }

// STR <Xt>, [<Xn>{, #imm}] — 64-bit single store.
bool is_str_gp(uint32_t word) { return (word & 0xFFC00000u) == 0xF9000000u; }

// STP <St1>, <St2>, [<Xn>{, #imm}] — float pair store. The 64-bit form (D
// registers) is the same arguments, so both count.
bool is_stp_fp(uint32_t word) {
  const uint32_t opcode = word & 0xFFC00000u;
  return opcode == 0x2D000000u || opcode == 0x6D000000u;
}

// MOV <Xd>, <Xm> — the usual way an argument is kept across a call.
bool is_mov_gp(uint32_t word) { return (word & 0xFFE0FFE0u) == 0xAA0003E0u; }

// FMOV <Sd>, <Sm>.
bool is_fmov_fp(uint32_t word) { return (word & 0xFFFFFC00u) == 0x1E204000u; }

bool is_call(uint32_t word) {
  return (word & 0xFC000000u) == 0x94000000u || (word & 0xFFFFFC1Fu) == 0xD63F0000u;
}

// STR <St>, [<Xn>{, #imm}] — float store, 32- or 64-bit.
bool is_str_fp(uint32_t word) {
  const uint32_t opcode = word & 0xFFC00000u;
  return opcode == 0xBD000000u || opcode == 0xFD000000u;
}

/**
 * Marks the argument registers a store names. `lowest` is 1 for the integer
 * file (x0 is `this`, never an argument) and 0 for the float file (s0 is one).
 */
void mark(uint32_t mask, int first, int lowest, bool* out) {
  const int reg = static_cast<int>((mask >> first) & 0x1F);
  if (reg >= lowest && reg < 8) {
    out[reg] = true;
  }
}

}  // namespace

ArgShape arg_shape_from_code(const uint8_t* code, int count) {
  ArgShape shape{};
  bool gp_used[8] = {false, false, false, false, false, false, false, false};
  bool fp_used[8] = {false, false, false, false, false, false, false, false};
  bool x8_written = false;
  if (code == nullptr || count <= 0) {
    return shape;
  }
  for (int index = 0; index < count; index += 1) {
    uint32_t word = 0;
    memcpy(&word, code + index * 4, sizeof(word));
    shape.instructions = index + 1;
    if (is_ret(word)) {
      break;
    }
    if (is_tail_branch(word)) {
      shape.tail_call = true;
      break;
    }
    if (is_mov_gp(word)) {
      const int source = static_cast<int>((word >> 16) & 0x1F);
      const int target = static_cast<int>(word & 0x1F);
      // Preserved in a callee-saved register: still an argument.
      if (source >= 1 && source < 8 && target >= 19 && target <= 28) {
        gp_used[source] = true;
      }
    } else if (is_fmov_fp(word)) {
      const int source = static_cast<int>((word >> 5) & 0x1F);
      if (source < 8) {
        fp_used[source] = true;
      }
    } else if (is_stp_gp(word)) {
      // Rt at bit 0, Rt2 at bit 10, both five bits.
      mark(word, 0, 1, gp_used);
      mark(word, 10, 1, gp_used);
      if (((word >> 0) & 0x1F) == 8 || ((word >> 10) & 0x1F) == 8) {
        x8_written = true;
      }
    } else if (is_str_gp(word)) {
      mark(word, 0, 1, gp_used);
      if ((word & 0x1F) == 8) {
        x8_written = true;
      }
    } else if (is_stp_fp(word)) {
      mark(word, 0, 0, fp_used);
      mark(word, 10, 0, fp_used);
    } else if (is_str_fp(word)) {
      mark(word, 0, 0, fp_used);
    }
    if (is_call(word)) {
      // Past the first call the argument registers are whatever the call left
      // there, so the window in which they can be recognised is the prologue.
      break;
    }
  }
  for (int register_index = 0; register_index < 8; register_index += 1) {
    shape.gp += gp_used[register_index] ? 1 : 0;
    shape.fp += fp_used[register_index] ? 1 : 0;
  }
  shape.returns_struct = x8_written;
  return shape;
}

ArgShape arg_shape_at(const void* address, int count) {
  return arg_shape_from_code(static_cast<const uint8_t*>(address), count);
}

}  // namespace caramel
