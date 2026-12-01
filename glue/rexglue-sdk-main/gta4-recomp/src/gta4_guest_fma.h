// [ps4 slim 18] fmadd/fmadds in the hand-derived guest functions (the
// *_guest.inc files: the car and mouse camera, the draw distance scan, the
// streaming and slider code). They called std::fma, which on the PS4's Jaguar
// (no FMA instructions) is libm's software routine: in the Slim test 17
// profiles fma and the scalbn it calls were ~6% of the game's job threads, and
// the draw distance scan (sub_821D6260) that calls it 14%. The generated code
// already does these as multiply then add on the PS4 (REX_FMA in gta4_init.h);
// this makes the derived copies do the same. Variant B of the A/B test
// (ps4_ab_test) keeps the old std::fma.
#pragma once

#include <cmath>

#include <rex/frame_stats.h>

#if defined(__ORBIS__) && !defined(__FMA__)
#define REX_GUEST_FMA(a, b, c) \
  (::rex::frame_stats::Ps4T18() ? ((a) * (b) + (c)) : std::fma((a), (b), (c)))
#else
#define REX_GUEST_FMA(a, b, c) std::fma((a), (b), (c))
#endif
