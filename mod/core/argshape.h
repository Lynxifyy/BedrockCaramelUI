#pragma once

#include <stdint.h>

// How a function takes its arguments, measured from its own prologue.
//
// A virtual with no symbol and no name still has an ABI: the prologue spills the
// argument registers it is going to use. Counting the spills is enough to tell
// `fillRectangle(Vec2 const& p1, Vec2 const& p2, Color const&, float)` (two
// pointers and one float) from the `IntRectangle` form (three pointers, one
// float), which is the difference between a rectangle appearing and the game
// calling a function with a pointer where it wanted a float.
//
// Only the prologue is read, only the stores are counted, and nothing is
// executed: this is a description of bytes, not a call.

namespace caramel {

struct ArgShape {
  int gp;        // integer/pointer argument registers used (x1..x7, x0 is `this`)
  int fp;        // float argument registers used (s0..s7)
  bool returns_struct;  // x8 is written before it is read (sret)
  bool tail_call;       // ends in `b`, so the prologue is all there is to see
  int instructions;     // how many words were inspected
};

/** Decodes `count` little-endian instruction words at `code`. */
ArgShape arg_shape_from_code(const uint8_t* code, int count);

/** Reads up to `count` words from a function address; returns what it measured. */
ArgShape arg_shape_at(const void* address, int count);

}  // namespace caramel
