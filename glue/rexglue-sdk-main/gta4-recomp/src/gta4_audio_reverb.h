#pragma once

#include <cstdint>

struct PPCContext;

namespace gta4::audio {

// [ps4 port] Native version of sub_82935BD0, the game's reverb effect (per
// enabled channel: 8 comb filters with damping, then 4 allpass filters, on a
// 256-sample planar block, written back in place). The single heaviest piece of
// the mixer in cutscenes (Slim profile, 30 Nov 2026).
//
// It performs the same floating-point operations, in the same order and with
// the same instructions, as the generated code, so its output is bit-identical
// (checked by the comparison harness against the generated function). What it
// drops is the generated code's overhead: guest registers kept in memory,
// pointers re-read from guest memory every sample, an integer division per
// filter per 4 samples, and the stack round trips.
//
// Before touching anything it checks that every guest range it writes is
// disjoint from every other range it reads or writes (so reading the filter
// layout once is exactly what the generated code's re-reads would see). If
// not, or for anything unusual (zero lengths, address wrap), it returns false
// having changed nothing, and the caller runs the generated function.
bool ReverbCombAllpass(PPCContext& ctx, uint8_t* base);

}  // namespace gta4::audio
