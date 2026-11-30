// [ps4 port] Native version of sub_82936CE0, one of the game's audio filters:
// a biquad (transposed direct form II), optionally two in a row, run on every
// enabled channel of a 256-sample planar block, written back in place, with
// an output gain. Coefficients b0 b1 b2 a1 a2 at +12..+28, gain at +60, the
// per-channel states in four tables at +32..+44 (stage 1 z1 z2, stage 2 z1 z2).
//
// The generated code works one sample at a time in double precision, rounding
// every result to single precision (the console's fmadds/fmuls/fadds), and its
// filter is a chain where each sample waits for the last. This does the same
// operations, in double precision with the same roundings, on two channels at
// once (SSE2 pairs: the channels are independent), so twice the work per
// step of the chain. The output is bit-identical (comparison harness).
//
// As in gta4_audio_reverb.cpp: it first checks that nothing it writes
// overlaps anything it reads, else the generated function runs.
#include "gta4_audio_filters.h"

#include <rex/hook.h>
#include "gta4_init.h"

#include <algorithm>
#include <array>
#include <cstring>

#include <simde/x86/sse4.1.h>

namespace gta4::audio {
namespace {

constexpr uint32_t kDenormalReplacement = 0x82000A34;  // lfs f2,2612(0x82000000)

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

using V = simde__m128d;
// double(float(v)) on both lanes: the single-precision rounding of every op
inline V Round(V v) { return simde_mm_cvtps_pd(simde_mm_cvtpd_ps(v)); }
// REX_FMA(a, b, c) on the PS4: a * b + c, in double, no fusing
inline V Madd(V a, V b, V c) { return simde_mm_add_pd(simde_mm_mul_pd(a, b), c); }
// REX_FMA(a, b, -c), which the compiler turns into a * b - c
inline V Msub(V a, V b, V c) { return simde_mm_sub_pd(simde_mm_mul_pd(a, b), c); }
inline V Pair(uint32_t lane0, uint32_t lane1) {
  return simde_mm_cvtps_pd(simde_mm_castsi128_ps(simde_mm_set_epi32(0, 0, int(lane1), int(lane0))));
}
inline void Unpair(V v, uint32_t& lane0, uint32_t& lane1) {
  const simde__m128i bits = simde_mm_castps_si128(simde_mm_cvtpd_ps(v));
  lane0 = uint32_t(simde_mm_cvtsi128_si32(bits));
  lane1 = uint32_t(simde_mm_extract_epi32(bits, 1));
}

struct Range {
  uint64_t begin, end;
  bool write;
};

struct Channel {
  uint32_t samples;
  uint32_t state_word[4];  // stage 1 z1, z2, stage 2 z1, z2 (guest addresses)
  uint32_t state_bits[4];
};

constexpr int kMaxChannels = 32;

// P pairs of channels (lanes[2p], lanes[2p+1]); lanes past `count` repeat the
// last channel and are not written.
template <int P>
void RunGroup(uint8_t* base, Channel* const* lanes, int count, bool two_stages, V b0, V b1, V b2,
              V a1, V a2, V gain, uint32_t replacement) {
  V s1[P], s2[P], z1[P], z2[P];
  for (int p = 0; p < P; ++p) {
    const Channel& c0 = *lanes[2 * p];
    const Channel& c1 = *lanes[2 * p + 1];
    s1[p] = Pair(c0.state_bits[0], c1.state_bits[0]);
    s2[p] = Pair(c0.state_bits[1], c1.state_bits[1]);
    z1[p] = Pair(c0.state_bits[2], c1.state_bits[2]);
    z2[p] = Pair(c0.state_bits[3], c1.state_bits[3]);
  }
  for (int i = 0; i < 256; ++i) {
    for (int p = 0; p < P; ++p) {
      const uint32_t addr0 = lanes[2 * p]->samples + 4 * i;
      const uint32_t addr1 = lanes[2 * p + 1]->samples + 4 * i;
      const V x = Pair(Load32(base, addr0), Load32(base, addr1));
      // stage 1
      const V y = Round(Madd(x, b0, s1[p]));
      const V t1 = Round(simde_mm_mul_pd(y, a1));
      const V t2 = Round(simde_mm_mul_pd(y, a2));
      const V n1 = Round(Msub(x, b1, t1));
      const V n2 = Round(Msub(x, b2, t2));
      s1[p] = Round(simde_mm_add_pd(n1, s2[p]));
      s2[p] = n2;
      V out;
      if (two_stages) {
        const V y2 = Round(Madd(y, b0, z1[p]));
        const V u1 = Round(simde_mm_mul_pd(y2, a1));
        const V u2 = Round(simde_mm_mul_pd(y2, a2));
        const V m1 = Round(Msub(y, b1, u1));
        const V m2 = Round(Msub(y, b2, u2));
        z1[p] = Round(simde_mm_add_pd(m1, z2[p]));
        z2[p] = m2;
        out = Round(simde_mm_mul_pd(y2, gain));
      } else {
        out = Round(simde_mm_mul_pd(y, gain));
      }
      uint32_t o0, o1;
      Unpair(out, o0, o1);
      Store32(base, addr0, o0);
      if (2 * p + 1 < count) Store32(base, addr1, o1);
    }
  }
  for (int p = 0; p < P; ++p) {
    const V finals[4] = {s1[p], s2[p], z1[p], z2[p]};
    for (int k = 0; k < 4; ++k) {
      uint32_t f0, f1;
      Unpair(finals[k], f0, f1);
      // a state whose exponent is 0 (zero or denormal) becomes the constant
      Store32(base, lanes[2 * p]->state_word[k], (f0 & 0x7F800000) ? f0 : replacement);
      if (2 * p + 1 < count)
        Store32(base, lanes[2 * p + 1]->state_word[k], (f1 & 0x7F800000) ? f1 : replacement);
    }
  }
}

}  // namespace

bool BiquadChannels(PPCContext& ctx, uint8_t* base) {
  const uint32_t self = ctx.r3.u32;
  if (base[self + 68] != 0) {  // bypassed: returns at once
    ctx.r3.u64 = 0;
    return true;
  }
  if (ctx.r4.u32 == 0) return false;
  const uint32_t header = ctx.r4.u32 - 8;  // sub_8218FB98
  const uint32_t channel_count = (Load32(base, header + 20) >> 16) & 0xFF;
  const uint32_t sample_buffer = Load32(base, header + 28);

  std::array<Channel, kMaxChannels> channels;
  int used = 0;
  std::array<Range, 8 + kMaxChannels * 6> ranges;
  int range_count = 0;
  bool ok = true;
  const auto add = [&](uint64_t begin, uint64_t end, bool write) {
    if (end > 0x100000000ull || begin >= end) ok = false;
    else ranges[range_count++] = {begin, end, write};
  };
  add(self + 12ull, self + 76ull, false);  // coefficients, tables, gain, flags
  add(kDenormalReplacement, kDenormalReplacement + 4ull, false);
  const uint8_t enabled_mask = base[self + 74];
  const bool two_stages = base[self + 75] != 0;
  uint32_t slot = 0;
  for (uint32_t c = 0; c < channel_count; ++c) {
    const bool enabled = !(c & 0x20) && ((enabled_mask >> (c & 0x1F)) & 1);
    if (!enabled) continue;
    if (used == kMaxChannels) return false;
    Channel& ch = channels[used++];
    ch.samples = sample_buffer + c * 1024;
    add(ch.samples, uint64_t(ch.samples) + 1024, true);
    for (int i = 0; i < 4; ++i) {
      ch.state_word[i] = Load32(base, self + 32 + 4 * i) + slot;
      add(ch.state_word[i], uint64_t(ch.state_word[i]) + 4, true);
      ch.state_bits[i] = Load32(base, ch.state_word[i]);
    }
    slot += 4;
  }
  if (!ok) return false;
  std::sort(ranges.begin(), ranges.begin() + range_count,
            [](const Range& a, const Range& b) { return a.begin < b.begin; });
  uint64_t any_end = 0, write_end = 0;
  for (int i = 0; i < range_count; ++i) {
    const Range& r = ranges[i];
    if (r.begin < write_end || (r.write && r.begin < any_end)) return false;
    any_end = std::max(any_end, r.end);
    if (r.write) write_end = std::max(write_end, r.end);
  }

  ctx.fpscr.disableFlushMode();
  const V b0 = simde_mm_set1_pd(FromBits(Load32(base, self + 12)));
  const V b1 = simde_mm_set1_pd(FromBits(Load32(base, self + 16)));
  const V b2 = simde_mm_set1_pd(FromBits(Load32(base, self + 20)));
  const V a1 = simde_mm_set1_pd(FromBits(Load32(base, self + 24)));
  const V a2 = simde_mm_set1_pd(FromBits(Load32(base, self + 28)));
  const V gain = simde_mm_set1_pd(FromBits(Load32(base, self + 60)));
  const uint32_t replacement = ToBits(FromBits(Load32(base, kDenormalReplacement)));

  // Up to four channels at a time: two pairs whose chains interleave.
  for (int n = 0; n < used; n += 4) {
    const int group = std::min(4, used - n);
    const int pairs = (group + 1) / 2;
    Channel* lane[4];
    for (int i = 0; i < 4; ++i) lane[i] = &channels[n + std::min(i, group - 1)];
    if (pairs == 1) RunGroup<1>(base, lane, group, two_stages, b0, b1, b2, a1, a2, gain, replacement);
    else RunGroup<2>(base, lane, group, two_stages, b0, b1, b2, a1, a2, gain, replacement);
  }
  ctx.r3.u64 = 0;
  return true;
}

}  // namespace gta4::audio

#if !defined(GTA4_AUDIO_HARNESS)
#include <atomic>
REX_HOOK_RAW(sub_82936CE0) {
  static std::atomic<uint64_t> native_calls{0}, generated_calls{0};
  if (gta4::audio::BiquadChannels(ctx, base)) {
    const uint64_t n = native_calls.fetch_add(1, std::memory_order_relaxed) + 1;
    if (n == 1 || n % 100000 == 0) {
      REXLOG_WARN("gta4 native biquad: {} calls native, {} by the generated code", n,
                  generated_calls.load(std::memory_order_relaxed));
    }
    return;
  }
  const uint64_t g = generated_calls.fetch_add(1, std::memory_order_relaxed) + 1;
  if (g <= 3) REXLOG_WARN("gta4 native biquad: call {} left to the generated code", g);
  __imp__sub_82936CE0(ctx, base);
}
#endif
