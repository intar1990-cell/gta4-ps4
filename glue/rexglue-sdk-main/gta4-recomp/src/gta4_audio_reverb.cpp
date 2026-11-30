#include "gta4_audio_reverb.h"

#include <rex/hook.h>
#include "gta4_init.h"

#include <algorithm>
#include <array>
#include <cstring>

#include <simde/x86/sse4.1.h>

namespace gta4::audio {
namespace {

// Guest addresses the generated code reads (sub_82935BD0).
constexpr uint32_t kWetGainConstant = 0x82000D74;     // lfs f0,3444(0x82000000)
constexpr uint32_t kInputGainConstant = 0x820A143C;   // lfs f0,-76(r29)
constexpr uint32_t kCombLengths = 0x820A1468;         // r29-32: 8 words
constexpr uint32_t kAllpassLengths = 0x820A1488;      // r29: 4 words
constexpr uint32_t kFrameSize = 1488;                 // stwu r1,-1488(r1)

inline uint32_t Load32(const uint8_t* base, uint32_t address) {
  uint32_t value;
  std::memcpy(&value, base + address, 4);
  return __builtin_bswap32(value);
}
inline uint8_t Load8(const uint8_t* base, uint32_t address) { return base[address]; }
inline void Store32(uint8_t* base, uint32_t address, uint32_t value) {
  value = __builtin_bswap32(value);
  std::memcpy(base + address, &value, 4);
}

// The generated code's lvx/stvx/lvlx/vspltw, on the same host lane layout.
inline simde__m128i ReverseMask() {
  return simde_mm_loadu_si128(reinterpret_cast<const simde__m128i*>(rex::ppc::VectorMaskL));
}
inline simde__m128 Lvx(const uint8_t* base, uint32_t address, simde__m128i reverse) {
  return simde_mm_castsi128_ps(simde_mm_shuffle_epi8(
      simde_mm_load_si128(reinterpret_cast<const simde__m128i*>(base + (address & ~0xFu))),
      reverse));
}
inline void Stvx(uint8_t* base, uint32_t address, simde__m128 value, simde__m128i reverse) {
  simde_mm_store_si128(reinterpret_cast<simde__m128i*>(base + (address & ~0xFu)),
                       simde_mm_shuffle_epi8(simde_mm_castps_si128(value), reverse));
}
inline simde__m128 Lvlx(const uint8_t* base, uint32_t address) {
  return simde_mm_castsi128_ps(simde_mm_shuffle_epi8(
      simde_mm_load_si128(reinterpret_cast<const simde__m128i*>(base + (address & ~0xFu))),
      simde_mm_loadu_si128(
          reinterpret_cast<const simde__m128i*>(&rex::ppc::VectorMaskL[(address & 0xF) * 16]))));
}
inline simde__m128 SplatWord0(simde__m128 value) {
  return simde_mm_castsi128_ps(simde_mm_shuffle_epi32(simde_mm_castps_si128(value), 0xFF));
}
// lfs then stfs: a float through a double (the generated code's ctx.fN).
inline uint32_t ThroughDouble(uint32_t bits) {
  float value;
  std::memcpy(&value, &bits, 4);
  volatile double widened = double(value);
  const float narrowed = float(widened);
  uint32_t out;
  std::memcpy(&out, &narrowed, 4);
  return out;
}
// (idx + 4) % length, as divwu/mullw/subf compute it, without the division.
inline uint32_t Advance(uint32_t index, uint32_t length) {
  const uint32_t next = index + 4;
  if (next < length) return next;
  const uint32_t wrapped = next - length;
  return wrapped < length ? wrapped : next % length;
}

struct Range {
  uint64_t begin, end;
  bool write;
};

struct Channel {
  uint32_t samples;  // this channel's 256 samples (read, then written in place)
  uint32_t state;    // 8 comb damping states
  uint32_t comb_index_words, allpass_index_words;
  std::array<uint32_t, 8> comb_buffer, comb_index;
  std::array<uint32_t, 4> allpass_buffer, allpass_index;
};

constexpr int kMaxChannels = 32;

}  // namespace

bool ReverbCombAllpass(PPCContext& ctx, uint8_t* base) {
  const uint32_t self = ctx.r3.u32;
  const uint32_t caller_sp = ctx.r1.u32;
  if (ctx.r4.u32 == 0 || caller_sp < kFrameSize) return false;
  const uint32_t sp = caller_sp - kFrameSize;

  // sub_8218FB98(r4, sp+88): copies the block header; the generated code then
  // reads the channel count (byte 89) and the sample buffer (word 96).
  const uint32_t header = ctx.r4.u32 - 8;
  const uint32_t channel_count = (Load32(base, header + 20) >> 16) & 0xFF;
  const uint32_t sample_buffer = Load32(base, header + 28);
  if (channel_count == 0) {
    ctx.r3.u64 = 0;
    return true;
  }

  std::array<uint32_t, 8> comb_length;
  std::array<uint32_t, 4> allpass_length;
  for (int k = 0; k < 8; ++k) {
    comb_length[k] = Load32(base, kCombLengths + 4 * k);
    if (comb_length[k] == 0 || comb_length[k] >= (1u << 28)) return false;  // (twllei)
  }
  for (int k = 0; k < 4; ++k) {
    allpass_length[k] = Load32(base, kAllpassLengths + 4 * k);
    if (allpass_length[k] == 0 || allpass_length[k] >= (1u << 28)) return false;
  }

  // The layout of every enabled channel, and the guest ranges the generated
  // code would touch for it.
  const uint8_t enabled_mask = Load8(base, self + 78);
  std::array<Channel, kMaxChannels> channels;
  int used = 0;
  std::array<Range, 48 + kMaxChannels * 20> ranges;
  int range_count = 0;
  bool ok = true;
  const auto add = [&](uint64_t begin, uint64_t end, bool write) {
    if (end > 0x100000000ull || begin >= end) ok = false;
    else ranges[range_count++] = {begin, end, write};
  };
  // A filter's delay line: lvx/stvx at (index*4 + buffer) & ~15, the index
  // starting at `index` and then always below `length`.
  const auto add_delay_line = [&](uint32_t buffer, uint32_t index, uint32_t length) {
    if (index >= (1u << 28)) { ok = false; return; }
    const uint64_t last = uint64_t(buffer) + 4ull * std::max(index, length - 1);
    add(buffer & ~0xFull, (last & ~0xFull) + 16, true);
  };
  add(self + 8ull, self + 80ull, false);  // the effect's fields
  add(kCombLengths, kCombLengths + 32ull, false);
  add(kAllpassLengths, kAllpassLengths + 16ull, false);
  add(sp, caller_sp, false);  // the generated code's frame (header copy, scratch)

  const uint32_t state_table = Load32(base, self + 12);
  const uint32_t comb_index_table = Load32(base, self + 16);
  const uint32_t comb_buffer_table = Load32(base, self + 8);
  const uint32_t allpass_index_table = Load32(base, self + 48);
  const uint32_t allpass_buffer_table = Load32(base, self + 44);
  uint32_t slot = 0;  // r11: advances for enabled channels only
  for (uint32_t c = 0; c < channel_count && ok; ++c) {
    // slw r8,1,c (0 from bit 5 of the shift), and the byte at +78
    const bool enabled = !(c & 0x20) && ((enabled_mask >> (c & 0x1F)) & 1);
    if (!enabled) continue;
    if (used == kMaxChannels) return false;
    Channel& ch = channels[used];
    ++used;
    for (uint32_t table : {state_table, comb_index_table, comb_buffer_table,
                           allpass_index_table, allpass_buffer_table}) {
      add(uint64_t(uint32_t(table + slot)), uint64_t(uint32_t(table + slot)) + 4, false);
    }
    ch.samples = sample_buffer + c * 1024;
    ch.state = Load32(base, state_table + slot);
    ch.comb_index_words = Load32(base, comb_index_table + slot);
    const uint32_t comb_buffers = Load32(base, comb_buffer_table + slot);
    ch.allpass_index_words = Load32(base, allpass_index_table + slot);
    const uint32_t allpass_buffers = Load32(base, allpass_buffer_table + slot);
    add(comb_buffers, comb_buffers + 32ull, false);
    add(allpass_buffers, allpass_buffers + 16ull, false);
    // written with stfs; read with lvlx, of which only each word itself is
    // used (vspltw 0), so only these 32 bytes matter
    add(ch.state, ch.state + 32ull, true);
    add(ch.comb_index_words, ch.comb_index_words + 32ull, true);
    add(ch.allpass_index_words, ch.allpass_index_words + 16ull, true);
    add(ch.samples & ~0xFull, ((uint64_t(ch.samples) + 1008) & ~0xFull) + 16, true);
    for (int k = 0; k < 8 && ok; ++k) {
      ch.comb_buffer[k] = Load32(base, comb_buffers + 4 * k);
      ch.comb_index[k] = Load32(base, ch.comb_index_words + 4 * k);
      add_delay_line(ch.comb_buffer[k], ch.comb_index[k], comb_length[k]);
    }
    for (int k = 0; k < 4 && ok; ++k) {
      ch.allpass_buffer[k] = Load32(base, allpass_buffers + 4 * k);
      ch.allpass_index[k] = Load32(base, ch.allpass_index_words + 4 * k);
      add_delay_line(ch.allpass_buffer[k], ch.allpass_index[k], allpass_length[k]);
    }
    slot += 4;
  }
  if (!ok) return false;
  // Every written range disjoint from every other range: then no write of the
  // generated code changes anything it reads again, and reading it all here
  // once is the same.
  std::sort(ranges.begin(), ranges.begin() + range_count,
            [](const Range& a, const Range& b) { return a.begin < b.begin; });
  uint64_t any_end = 0, write_end = 0;
  for (int i = 0; i < range_count; ++i) {
    const Range& r = ranges[i];
    if (r.begin < write_end || (r.write && r.begin < any_end)) return false;
    any_end = std::max(any_end, r.end);
    if (r.write) write_end = std::max(write_end, r.end);
  }

  // ---- From here on, the generated code's arithmetic, in its order. ----
  const simde__m128i reverse = ReverseMask();

  // The two gain constants, stored four times on the stack through f0 (scalar,
  // flush off) and loaded as vectors.
  ctx.fpscr.disableFlushMode();
  uint32_t bits = ThroughDouble(Load32(base, kWetGainConstant));
  const simde__m128 v31 = simde_mm_castsi128_ps(simde_mm_set1_epi32(int(bits)));
  bits = ThroughDouble(Load32(base, kInputGainConstant));
  const simde__m128 v4 = simde_mm_castsi128_ps(simde_mm_set1_epi32(int(bits)));

  const simde__m128 v30 = SplatWord0(Lvlx(base, self + 60));
  const simde__m128 v29 = SplatWord0(Lvlx(base, self + 56));
  const simde__m128 v10 = SplatWord0(Lvlx(base, self + 20));
  const simde__m128 v9 = Lvx(base, Load32(base, self + 28), reverse);
  const uint32_t damping = Load32(base, self + 36);
  const simde__m128 v8 = Lvlx(base, damping);
  const simde__m128 v7 = Lvlx(base, damping + 4);
  const simde__m128 v6 = Lvlx(base, damping + 8);
  const simde__m128 v5 = Lvlx(base, damping + 12);

  ctx.fpscr.enableFlushMode();
  alignas(16) simde__m128 comb_sum[64];
  for (int n = 0; n < used; ++n) {
    Channel& ch = channels[n];
    simde__m128 state[8];
    for (int k = 0; k < 8; ++k) state[k] = SplatWord0(Lvlx(base, ch.state + 4 * k));

    // Comb filters, 4 samples at a time.
    for (int j = 0; j < 64; ++j) {
      const simde__m128 v11 = Lvx(base, ch.samples + 16 * j, reverse);
      simde__m128 v12 = simde_mm_setzero_ps();
      for (int k = 0; k < 8; ++k) {
        const simde__m128 v28 = simde_mm_mul_ps(v9, state[k]);
        const uint32_t address = (ch.comb_index[k] << 2) + ch.comb_buffer[k];
        const simde__m128 x = Lvx(base, address, reverse);
        const simde__m128 v13 = simde_mm_dp_ps(v8, x, 0xFF);
        v12 = simde_mm_add_ps(v12, x);
        // vmsum4fp128 x3, vperm x2, vmrghw: guest elements (dot v5, dot v6,
        // dot v7, dot v8) = host lanes 3..0. dpps sums the same products in the
        // same order whichever lanes it writes.
        const simde__m128 v27 = simde_mm_dp_ps(v6, x, 0xF4);
        const simde__m128 v26 = simde_mm_dp_ps(v7, x, 0xF2);
        const simde__m128 v25 = simde_mm_dp_ps(v5, x, 0xF8);
        state[k] = v13;
        simde__m128 v0 = simde_mm_blend_ps(
            v13, simde_mm_or_ps(simde_mm_or_ps(v27, v26), v25), 0x0E);
        v0 = REX_VMADDFP(v0, v10, v28);
        v0 = REX_VMADDFP(v11, v4, v0);
        Stvx(base, address, v0, reverse);
        ch.comb_index[k] = Advance(ch.comb_index[k], comb_length[k]);
      }
      comb_sum[j] = v12;
    }
    // The damping states back (lfs/stfs of each vector's element 0).
    ctx.fpscr.disableFlushMode();
    for (int k = 0; k < 8; ++k) {
      uint32_t word;
      std::memcpy(&word, reinterpret_cast<const uint8_t*>(&state[k]) + 12, 4);
      Store32(base, ch.state + 4 * k, ThroughDouble(word));
    }
    ctx.fpscr.enableFlushMode();

    // Allpass filters, then the dry/wet mix written over the input.
    for (int j = 0; j < 64; ++j) {
      simde__m128 v0 = comb_sum[j];
      const uint32_t sample_address = ch.samples + 16 * j;
      const simde__m128 v12 = Lvx(base, sample_address, reverse);
      for (int k = 0; k < 4; ++k) {
        const uint32_t address = (ch.allpass_index[k] << 2) + ch.allpass_buffer[k];
        const simde__m128 v13 = Lvx(base, address, reverse);
        const simde__m128 v11 = REX_VMADDFP(v13, v31, v0);
        v0 = simde_mm_sub_ps(v13, v0);
        Stvx(base, address, v11, reverse);
        ch.allpass_index[k] = Advance(ch.allpass_index[k], allpass_length[k]);
      }
      const simde__m128 v13 = simde_mm_mul_ps(v12, v30);
      v0 = REX_VMADDFP(v0, v29, v13);
      Stvx(base, sample_address, v0, reverse);
    }
    for (int k = 0; k < 8; ++k) Store32(base, ch.comb_index_words + 4 * k, ch.comb_index[k]);
    for (int k = 0; k < 4; ++k) Store32(base, ch.allpass_index_words + 4 * k, ch.allpass_index[k]);
  }
  ctx.r3.u64 = 0;
  return true;
}

}  // namespace gta4::audio

#if !defined(GTA4_AUDIO_HARNESS)
#include <atomic>
REX_HOOK_RAW(sub_82935BD0) {
  static std::atomic<uint64_t> native_calls{0}, generated_calls{0};
  if (gta4::audio::ReverbCombAllpass(ctx, base)) {
    const uint64_t n = native_calls.fetch_add(1, std::memory_order_relaxed) + 1;
    if (n == 1 || n % 100000 == 0) {
      REXLOG_WARN("gta4 native reverb: {} calls native, {} by the generated code", n,
                  generated_calls.load(std::memory_order_relaxed));
    }
    return;
  }
  const uint64_t g = generated_calls.fetch_add(1, std::memory_order_relaxed) + 1;
  if (g <= 3) REXLOG_WARN("gta4 native reverb: call {} left to the generated code", g);
  __imp__sub_82935BD0(ctx, base);
}
#endif
