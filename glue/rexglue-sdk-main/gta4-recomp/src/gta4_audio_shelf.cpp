// [ps4 port] Native version of sub_829321A0, one of the game's audio filters:
// up to two filters (each two identical biquads in a row) on one 256-sample
// block, written back in place. Filter A runs while its frequency (+80) is
// below 23900, filter B while its frequency (+76) is non-zero. When a
// frequency changed the game's sub_82932090 recomputes that filter's
// coefficients (called here as the generated code calls it).
//
// The generated code keeps both filters' coefficients and states in the guest
// stack and loads and stores them for every sample (each a byte swap and a
// float/double conversion). This keeps them in registers and computes the
// same values (see Biquad2), so the output is bit-identical (comparison
// harness), apart from which NaN a NaN comes out as.
#include "gta4_audio_filters.h"

#include <rex/hook.h>
#include "gta4_init.h"

#include <cstring>

extern "C" void sub_82932090(PPCContext& ctx, uint8_t* base);

namespace gta4::audio {
namespace {

constexpr uint32_t kZeroConstant = 0x82000A34;  // lfs f31,2612(0x82000000)
constexpr uint32_t kFrameSize = 240;            // stwu r1,-240(r1)

inline uint32_t Load32(const uint8_t* base, uint32_t address) {
  uint32_t value;
  std::memcpy(&value, base + address, 4);
  return __builtin_bswap32(value);
}
inline void Store32(uint8_t* base, uint32_t address, uint32_t value) {
  value = __builtin_bswap32(value);
  std::memcpy(base + address, &value, 4);
}
inline double FromBits(uint32_t bits) {
  float f;
  std::memcpy(&f, &bits, 4);
  return double(f);
}
inline uint32_t ToBits(double value) {
  const float f = float(value);
  uint32_t bits;
  std::memcpy(&bits, &f, 4);
  return bits;
}

inline float FloatFromBits(uint32_t bits) {
  float f;
  std::memcpy(&f, &bits, 4);
  return f;
}

// The generated code does every operation in double and rounds the result to
// single precision. For a product of two floats (exact in double) and for a
// sum of two floats that is exactly the single-precision mulss/addss result
// (double rounding is innocuous for + and * once the wide format has at least
// 2p+2 bits: 53 >= 2*24+2), so those run in single precision here: fewer
// conversions on the filter's sample-to-sample chain. The fused forms
// (a*b + c, a*b - c) round a 48-bit product plus a float, where that does not
// hold, so they stay in double exactly as generated.
struct Biquad2 {
  float b0, b1, b2, a1, a2;
  float s1, s2, z1, z2;  // first and second biquad's states
  // coefficients then states, as the 36 bytes the filter keeps in the stack
  void Load(const uint8_t* base, uint32_t at) {
    b0 = FloatFromBits(Load32(base, at + 0));
    b1 = FloatFromBits(Load32(base, at + 4));
    b2 = FloatFromBits(Load32(base, at + 8));
    a1 = FloatFromBits(Load32(base, at + 12));
    a2 = FloatFromBits(Load32(base, at + 16));
    s1 = FloatFromBits(Load32(base, at + 20));
    s2 = FloatFromBits(Load32(base, at + 24));
    z1 = FloatFromBits(Load32(base, at + 28));
    z2 = FloatFromBits(Load32(base, at + 32));
  }
  // REX_FMA(a, b, c) on the PS4 is a * b + c in double; fmsubs is a * b - c.
  static inline float Fused(float a, float b, float c) { return float(double(a) * double(b) + double(c)); }
  static inline float FusedSub(float a, float b, float c) { return float(double(a) * double(b) - double(c)); }
  inline float Run(float x) {
    const float y1 = Fused(x, b0, s1);
    const float t1 = y1 * a1;
    const float y2 = Fused(y1, b0, z1);
    const float t2 = y1 * a2;
    s1 = FusedSub(x, b1, t1) + s2;
    s2 = FusedSub(x, b2, t2);
    const float u1 = y2 * a1;
    const float u2 = y2 * a2;
    z1 = FusedSub(y1, b1, u1) + z2;
    z2 = FusedSub(y1, b2, u2);
    return y2;
  }
};

// sub_82932090(self, which, frequency, out): the coefficients into `out`,
// then copied into the effect (lfs/stfs pairs), as the generated code does.
void Recompute(PPCContext& ctx, uint8_t* base, uint32_t self, uint32_t sp, uint32_t which,
               uint32_t out, uint32_t copy_first, uint32_t copy_rest) {
  ctx.r1.u64 = sp;
  ctx.r3.u64 = self;
  ctx.r4.u64 = which;
  ctx.r5.u64 = Load32(base, self + (which ? 80 : 76));
  ctx.r6.u64 = out;
  sub_82932090(ctx, base);
  ctx.fpscr.disableFlushMode();
  Store32(base, copy_first, ToBits(FromBits(Load32(base, out))));
  for (uint32_t i = 1; i < 5; ++i) {
    Store32(base, copy_rest + 4 * (i - 1), ToBits(FromBits(Load32(base, out + 4 * i))));
  }
}

}  // namespace

bool ShelvingEq(PPCContext& ctx, uint8_t* base) {
  const uint32_t self = ctx.r3.u32;
  const uint32_t caller_sp = ctx.r1.u32;
  const bool filter_a = Load32(base, self + 80) < 23900;
  const bool filter_b = Load32(base, self + 76) != 0;
  if (!filter_a && !filter_b) {
    ctx.r3.u64 = 0;
    return true;
  }
  if (ctx.r4.u32 == 0 || caller_sp < kFrameSize + 4096) return false;
  const uint32_t sp = caller_sp - kFrameSize;
  const uint32_t header = ctx.r4.u32 - 8;  // sub_8218FB98
  const uint32_t samples = Load32(base, header + 28);
  // The block is written while the filters' coefficients and states sit in
  // the generated code's frame; the effect is read before and written after.
  const uint64_t s_begin = samples, s_end = uint64_t(samples) + 1024;
  const auto overlaps = [&](uint64_t b, uint64_t e) { return s_begin < e && b < s_end; };
  if (s_end > 0x100000000ull || overlaps(sp - 4096ull, caller_sp) ||
      overlaps(self, self + 104ull) || overlaps(kZeroConstant, kZeroConstant + 4ull) ||
      (self < caller_sp && sp - 4096ull < self + 104ull)) {
    return false;
  }

  // The generated code's setup, in its order.
  const uint32_t a_frame = sp + 144, b_frame = sp + 96;
  std::memmove(base + a_frame, base + self + 4, 36);
  std::memmove(base + b_frame, base + self + 40, 36);
  ctx.fpscr.disableFlushMode();
  const uint32_t zero_bits = ToBits(FromBits(Load32(base, kZeroConstant)));
  if (filter_a && base[self + 100]) {
    for (uint32_t at : {176u, 168u, 172u, 164u}) Store32(base, sp + at, zero_bits);
  }
  if (filter_b && base[self + 101]) {
    for (uint32_t at : {128u, 120u, 124u, 116u}) Store32(base, sp + at, zero_bits);
  }
  if (Load32(base, self + 88) != Load32(base, self + 80)) {
    Recompute(ctx, base, self, sp, 1, a_frame, self + 4, self + 8);
  }
  if (Load32(base, self + 84) != Load32(base, self + 76)) {
    Recompute(ctx, base, self, sp, 0, b_frame, self + 40, self + 44);
  }
  ctx.r1.u64 = caller_sp;
  Store32(base, self + 88, Load32(base, self + 80));
  Store32(base, self + 84, Load32(base, self + 76));
  base[self + 101] = filter_b ? 0 : 1;
  base[self + 100] = filter_a ? 0 : 1;

  ctx.fpscr.disableFlushMode();
  Biquad2 a, b;
  a.Load(base, a_frame);
  b.Load(base, b_frame);
  for (uint32_t i = 0; i < 256; ++i) {
    float x = FloatFromBits(Load32(base, samples + 4 * i));
    if (filter_a) x = a.Run(x);
    if (filter_b) x = b.Run(x);
    uint32_t out;
    std::memcpy(&out, &x, 4);
    Store32(base, samples + 4 * i, out);
  }
  // The states back, a zero or denormal one as the constant.
  const auto put = [&](uint32_t at, float value) {
    uint32_t bits;
    std::memcpy(&bits, &value, 4);
    Store32(base, self + at, (bits & 0x7F800000) ? bits : zero_bits);
  };
  put(24, a.s1);
  put(32, a.z1);
  put(28, a.s2);
  put(36, a.z2);
  put(60, b.s1);
  put(68, b.z1);
  put(64, b.s2);
  put(72, b.z2);
  ctx.r3.u64 = 0;
  return true;
}

}  // namespace gta4::audio

#if !defined(GTA4_AUDIO_HARNESS)
#include <atomic>
REX_HOOK_RAW(sub_829321A0) {
  static std::atomic<uint64_t> native_calls{0}, generated_calls{0};
  if (gta4::audio::ShelvingEq(ctx, base)) {
    const uint64_t n = native_calls.fetch_add(1, std::memory_order_relaxed) + 1;
    if (n == 1 || n % 100000 == 0) {
      REXLOG_WARN("gta4 native eq: {} calls native, {} by the generated code", n,
                  generated_calls.load(std::memory_order_relaxed));
    }
    return;
  }
  const uint64_t g = generated_calls.fetch_add(1, std::memory_order_relaxed) + 1;
  if (g <= 3) REXLOG_WARN("gta4 native eq: call {} left to the generated code", g);
  __imp__sub_829321A0(ctx, base);
}
#endif
