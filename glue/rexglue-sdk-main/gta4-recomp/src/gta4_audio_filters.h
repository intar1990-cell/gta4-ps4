#pragma once

#include <cstdint>

struct PPCContext;

namespace gta4::audio {

// [ps4 port] Native versions of the game's audio filters (see each .cpp).
// Each returns false, having changed nothing, when the call must be left to
// the generated function.
bool BiquadChannels(PPCContext& ctx, uint8_t* base);  // sub_82936CE0
bool ShelvingEq(PPCContext& ctx, uint8_t* base);      // sub_829321A0

}  // namespace gta4::audio
