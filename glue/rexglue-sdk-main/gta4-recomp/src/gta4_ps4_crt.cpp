// [ps4 slim 18] Native versions of C runtime functions the game's main thread
// spends a large share of its time in (profiles of Slim test 17, logs 021-025):
//
//  - sub_82A01A20, the console CRT's qsort: ~13% of the main thread's game
//    code, plus its comparator. It sorts with the same algorithm, step for
//    step (the same comparisons in the same order, the same swaps), so every
//    array ends in exactly the order the generated code leaves it in, equal
//    elements included. The game's hot comparator (sub_821C6C60: descending
//    by the first signed word) runs inline; any other is called as before.
//  - sub_82A0DF50 / sub_82A0DEA8, the CRT's _atoflt / _atodbl (scanf's %f, the
//    string to number conversion behind it was ~6% of the main thread). Plain
//    decimal numbers are converted natively (correctly rounded); anything
//    else, and any result that overflows or is denormal, goes to the
//    generated code as before.
//
//  - sub_8286B508 with sub_8286AF60, the decryption of the game's RPF data
//    (AES-256, every 16-byte block decrypted 16 times over): ~7% of the main
//    thread. Done with the CPU's AES instructions (the Jaguar has them), from
//    the round keys the game expanded. The first 256 buffers are decrypted
//    both ways and compared; on any difference the native path turns itself
//    off for good (logged) and the game's result is kept.
//
// ps4_native_qsort / ps4_native_atof / ps4_native_aes turn each off; variant B of the A/B test
// (ps4_ab_test) turns all of them off.
#include <rex/cvar.h>
#include <rex/frame_stats.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include "gta4_init.h"

#include <atomic>
#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <vector>

#include <wmmintrin.h>
#include <emmintrin.h>

REXCVAR_DEFINE_BOOL(ps4_native_qsort, true, "PS4",
                    "Slim test 18: the game's qsort runs natively (same algorithm, same result)");
REXCVAR_DEFINE_BOOL(ps4_native_aes, true, "PS4",
                    "Slim test 18: the game's data decryption (AES) runs on the CPU's AES unit");
REXCVAR_DEFINE_BOOL(ps4_native_atof, true, "PS4",
                    "Slim test 18: scanf's string-to-number conversion runs natively");

namespace {

constexpr uint32_t kDescendingFirstWordComparator = 0x821C6C60;

inline uint32_t Load32(const uint8_t* base, uint32_t address) {
  uint32_t value;
  std::memcpy(&value, base + address, 4);
  return __builtin_bswap32(value);
}

struct QsortState {
  PPCContext& ctx;
  uint8_t* base;
  uint32_t width;
  uint32_t comparator;
  bool inline_comparator;

  int Compare(uint32_t a, uint32_t b) {
    if (inline_comparator) {
      // sub_821C6C60: lwz r11,0(r3); lwz r10,0(r4); cmpw r10,r11;
      // b > a: -1, b < a: 1, else 0.
      const int32_t va = int32_t(Load32(base, a));
      const int32_t vb = int32_t(Load32(base, b));
      return vb > va ? -1 : (vb < va ? 1 : 0);
    }
    ctx.r3.u64 = a;
    ctx.r4.u64 = b;
    REX_CALL_INDIRECT_FUNC(comparator);
    return int32_t(ctx.r3.u32);
  }
  void Swap(uint32_t a, uint32_t b) {
    if (a == b) return;
    uint8_t* pa = base + a;
    uint8_t* pb = base + b;
    uint32_t left = width;
    uint8_t temp[64];
    while (left) {
      const uint32_t n = left < sizeof(temp) ? left : uint32_t(sizeof(temp));
      std::memcpy(temp, pa, n);
      std::memmove(pa, pb, n);
      std::memcpy(pb, temp, n);
      pa += n;
      pb += n;
      left -= n;
    }
  }
  // The CRT's shortsort: selection of the largest, moved to the end.
  void ShortSort(uint32_t lo, uint32_t hi) {
    while (hi > lo) {
      uint32_t max = lo;
      for (uint32_t p = lo + width; p <= hi; p += width) {
        if (Compare(p, max) > 0) max = p;
      }
      Swap(max, hi);
      hi -= width;
    }
  }
  void Sort(uint32_t first, uint32_t count) {
    constexpr int kStack = 64;
    uint32_t lostk[kStack], histk[kStack];
    int stkptr = 0;
    uint32_t lo = first;
    uint32_t hi = first + width * (count - 1);
  recurse:
    {
      const uint32_t size = (hi - lo) / width + 1;
      if (size <= 8) {
        ShortSort(lo, hi);
      } else {
        uint32_t mid = lo + (size / 2) * width;
        if (Compare(lo, mid) > 0) Swap(lo, mid);
        if (Compare(lo, hi) > 0) Swap(lo, hi);
        if (Compare(mid, hi) > 0) Swap(mid, hi);
        uint32_t loguy = lo;
        uint32_t higuy = hi;
        for (;;) {
          if (mid > loguy) {
            do {
              loguy += width;
            } while (loguy < mid && Compare(loguy, mid) <= 0);
          }
          if (mid <= loguy) {
            do {
              loguy += width;
            } while (loguy <= hi && Compare(loguy, mid) <= 0);
          }
          do {
            higuy -= width;
          } while (higuy > mid && Compare(higuy, mid) > 0);
          if (higuy < loguy) break;
          Swap(loguy, higuy);
          if (mid == higuy) mid = loguy;
        }
        higuy += width;
        if (mid < higuy) {
          do {
            higuy -= width;
          } while (higuy > mid && Compare(higuy, mid) == 0);
        }
        if (mid >= higuy) {
          do {
            higuy -= width;
          } while (higuy > lo && Compare(higuy, mid) == 0);
        }
        // (The generated code compares these differences signed: cmpw.)
        if (int32_t(higuy - lo) >= int32_t(hi - loguy)) {
          if (lo < higuy) {
            lostk[stkptr] = lo;
            histk[stkptr] = higuy;
            ++stkptr;
          }
          if (loguy < hi) {
            lo = loguy;
            goto recurse;
          }
        } else {
          if (loguy < hi) {
            lostk[stkptr] = loguy;
            histk[stkptr] = hi;
            ++stkptr;
          }
          if (lo < higuy) {
            hi = higuy;
            goto recurse;
          }
        }
      }
    }
    --stkptr;
    if (stkptr >= 0) {
      lo = lostk[stkptr];
      hi = histk[stkptr];
      goto recurse;
    }
  }
};

// Plain decimal: [+-]digits[.digits][(e|E)[+-]digits], at least one mantissa
// digit, nothing after it. Copies it (NUL-terminated) to out.
bool PlainDecimal(const uint8_t* base, uint32_t address, char* out, size_t capacity) {
  size_t n = 0;
  const auto at = [&](size_t i) { return char(base[address + i]); };
  size_t i = 0;
  bool digits = false;
  if (at(i) == '+' || at(i) == '-') ++i;
  while (at(i) >= '0' && at(i) <= '9') ++i, digits = true;
  if (at(i) == '.') {
    ++i;
    while (at(i) >= '0' && at(i) <= '9') ++i, digits = true;
  }
  if (!digits) return false;
  if (at(i) == 'e' || at(i) == 'E') {
    ++i;
    if (at(i) == '+' || at(i) == '-') ++i;
    bool exponent_digits = false;
    while (at(i) >= '0' && at(i) <= '9') ++i, exponent_digits = true;
    if (!exponent_digits) return false;
  }
  if (at(i) != '\0' || i + 1 > capacity) return false;
  for (n = 0; n < i; ++n) out[n] = at(n);
  out[i] = '\0';
  return true;
}

std::atomic<uint64_t> g_native_qsorts{0}, g_native_atofs{0};
std::atomic<int> g_qsort_state{0};  // 0: verifying, 1: native, -1: off for good
std::atomic<uint32_t> g_qsort_verified{0};

}  // namespace

REX_HOOK_RAW(sub_82A01A20) {
  const uint32_t first = ctx.r3.u32;
  const uint32_t count = ctx.r4.u32;
  const uint32_t width = ctx.r5.u32;
  const uint32_t comparator = ctx.r6.u32;
  if (!REXCVAR_GET(ps4_native_qsort) || !rex::frame_stats::Ps4T18() || !first || !width ||
      !comparator) {
    // (Invalid arguments: the CRT's own error path, errno and all.)
    __imp__sub_82A01A20(ctx, base);
    return;
  }
  if (g_qsort_state.load(std::memory_order_relaxed) < 0) {
    __imp__sub_82A01A20(ctx, base);
    return;
  }
  if (count >= 2) {
    const uint64_t bytes = uint64_t(count) * width;
    const bool verify = g_qsort_state.load(std::memory_order_relaxed) == 0 && bytes <= (1u << 20);
    std::vector<uint8_t> original;
    if (verify) original.assign(base + first, base + first + bytes);
    const PPCContext saved = ctx;
    QsortState state{ctx, base, width, comparator, comparator == kDescendingFirstWordComparator};
    state.Sort(first, count);
    ctx = saved;
    if (verify) {
      // The first sorts run both ways: the game's must leave the same order.
      std::vector<uint8_t> native(base + first, base + first + bytes);
      std::memcpy(base + first, original.data(), bytes);
      __imp__sub_82A01A20(ctx, base);
      if (std::memcmp(native.data(), base + first, bytes) != 0) {
        g_qsort_state.store(-1, std::memory_order_relaxed);
        REXLOG_WARN("ps4 native qsort: order differs from the game's ({} x {} bytes, comparator "
                    "{:08X}): off for good",
                    count, width, comparator);
      } else if (g_qsort_verified.fetch_add(1, std::memory_order_relaxed) + 1 >= 200) {
        int expected = 0;
        if (g_qsort_state.compare_exchange_strong(expected, 1))
          REXLOG_WARN("ps4 native qsort: 200 sorts identical to the game's; native from now on");
      }
      return;
    }
  }
  const uint64_t n = g_native_qsorts.fetch_add(1, std::memory_order_relaxed) + 1;
  if (n == 1 || n % 1000000 == 0) REXLOG_WARN("ps4 native qsort: {} calls", n);
}

namespace {
std::atomic<int> g_atof_state{0};  // 0: verifying, 1: native, -1: off for good
std::atomic<uint32_t> g_atof_verified{0};
void RunGameAtof(PPCContext& ctx, uint8_t* base, size_t size) {
  if (size == 4) __imp__sub_82A0DF50(ctx, base);
  else __imp__sub_82A0DEA8(ctx, base);
}
// Runs the game's conversion (its result stays); true: it was done here.
bool VerifyAtof(PPCContext& ctx, uint8_t* base, uint32_t out, const uint8_t* native,
                size_t size, const char* text) {
  RunGameAtof(ctx, base, size);
  if (ctx.r3.u32 != 0 || std::memcmp(base + out, native, size) != 0) {
    g_atof_state.store(-1, std::memory_order_relaxed);
    REXLOG_WARN("ps4 native atof: \"{}\" converts differently from the game's: off for good",
                text);
  } else if (g_atof_verified.fetch_add(1, std::memory_order_relaxed) + 1 >= 2000) {
    int expected = 0;
    if (g_atof_state.compare_exchange_strong(expected, 1))
      REXLOG_WARN("ps4 native atof: 2000 conversions identical to the game's; native from now on");
  }
  return true;
}
template <typename Float>
bool NativeAtof(PPCContext& ctx, uint8_t* base) {
  if (!REXCVAR_GET(ps4_native_atof) || !rex::frame_stats::Ps4T18() ||
      g_atof_state.load(std::memory_order_relaxed) < 0)
    return false;
  const uint32_t out = ctx.r3.u32;
  const uint32_t text = ctx.r4.u32;
  if (!out || !text) return false;
  char buffer[96];
  if (!PlainDecimal(base, text, buffer, sizeof(buffer))) return false;
  errno = 0;
  char* end = nullptr;
  const Float value = sizeof(Float) == 4 ? Float(std::strtof(buffer, &end))
                                         : Float(std::strtod(buffer, &end));
  if (!end || *end || errno) return false;
  // Overflow, underflow and denormals: the CRT's own status and result.
  if (!std::isfinite(value) || (value != 0 && !std::isnormal(value))) return false;
  if (value == 0) {
    // A zero from nonzero digits underflowed.
    for (const char* p = buffer; *p && *p != 'e' && *p != 'E'; ++p)
      if (*p >= '1' && *p <= '9') return false;
  }
  uint8_t bytes[sizeof(Float)];
  if constexpr (sizeof(Float) == 4) {
    uint32_t bits;
    std::memcpy(&bits, &value, 4);
    bits = __builtin_bswap32(bits);
    std::memcpy(bytes, &bits, 4);
  } else {
    uint64_t bits;
    std::memcpy(&bits, &value, 8);
    bits = __builtin_bswap64(bits);
    std::memcpy(bytes, &bits, 8);
  }
  if (g_atof_state.load(std::memory_order_relaxed) == 0) {
    // The first conversions run both ways: the game's result must be the same.
    return VerifyAtof(ctx, base, out, bytes, sizeof(Float), buffer);
  }
  std::memcpy(base + out, bytes, sizeof(Float));
  ctx.r3.u64 = 0;
  const uint64_t n = g_native_atofs.fetch_add(1, std::memory_order_relaxed) + 1;
  if (n == 1 || n % 1000000 == 0) REXLOG_WARN("ps4 native atof: {} calls", n);
  return true;
}
}  // namespace

// _atoflt(_CRT_FLOAT* out, const char* text)
REX_HOOK_RAW(sub_82A0DF50) {
  if (NativeAtof<float>(ctx, base)) return;
  __imp__sub_82A0DF50(ctx, base);
}
// _atodbl(_CRT_DOUBLE* out, const char* text)
REX_HOOK_RAW(sub_82A0DEA8) {
  if (NativeAtof<double>(ctx, base)) return;
  __imp__sub_82A0DEA8(ctx, base);
}

// ---------------------------------------------------------------------------
// AES (RPF decryption)
namespace {
constexpr uint32_t kAesDecryptBlock = 0x8286AF60;
// Layout of the game's AES context (rijndael-alg-fst): 60 encryption round
// key words, 60 decryption round key words (inverse cipher form: the same
// layout AES-NI's aesdec takes), then the round count.
constexpr uint32_t kDecryptKeysOffset = 240;
constexpr uint32_t kRoundsOffset = 480;

std::atomic<int> g_aes_state{0};  // 0: verifying, 1: native, -1: off for good
std::atomic<uint32_t> g_aes_verified{0};
std::atomic<uint64_t> g_aes_native_bytes{0};

__attribute__((target("aes,sse2"))) void AesDecrypt16Times(uint8_t* data, size_t length,
                                                            const uint8_t* keys, uint32_t rounds) {
  __m128i k[15];
  for (uint32_t i = 0; i <= rounds; ++i)
    k[i] = _mm_loadu_si128(reinterpret_cast<const __m128i*>(keys + 16 * i));
  for (size_t offset = 0; offset < length; offset += 16) {
    __m128i b = _mm_loadu_si128(reinterpret_cast<const __m128i*>(data + offset));
    for (int pass = 0; pass < 16; ++pass) {
      b = _mm_xor_si128(b, k[0]);
      for (uint32_t r = 1; r < rounds; ++r) b = _mm_aesdec_si128(b, k[r]);
      b = _mm_aesdeclast_si128(b, k[rounds]);
    }
    _mm_storeu_si128(reinterpret_cast<__m128i*>(data + offset), b);
  }
}
}  // namespace

// sub_8286B508(buffer, length, context, block function): every 16-byte block,
// the block function 16 times in place; 1 when every call returned nonzero.
REX_HOOK_RAW(sub_8286B508) {
  const uint32_t buffer = ctx.r3.u32;
  const uint32_t length = ctx.r4.u32;
  const uint32_t context = ctx.r5.u32;
  const uint32_t function = ctx.r6.u32;
  const int state = g_aes_state.load(std::memory_order_relaxed);
  if (state < 0 || function != kAesDecryptBlock || !REXCVAR_GET(ps4_native_aes) ||
      !rex::frame_stats::Ps4T18() || !buffer || !context || (length & 15) ||
      Load32(base, context + kRoundsOffset) != 14) {
    __imp__sub_8286B508(ctx, base);
    return;
  }
  const uint8_t* keys = base + context + kDecryptKeysOffset;
  if (state == 0) {
    // Verify: decrypt a copy natively, let the game decrypt the buffer, compare.
    std::vector<uint8_t> native(base + buffer, base + buffer + length);
    AesDecrypt16Times(native.data(), length, keys, 14);
    __imp__sub_8286B508(ctx, base);
    if (ctx.r3.u32 & 0xFF) {
      if (std::memcmp(native.data(), base + buffer, length) != 0) {
        g_aes_state.store(-1, std::memory_order_relaxed);
        REXLOG_WARN("ps4 native aes: result differs from the game's ({} bytes): off for good",
                    length);
      } else if (g_aes_verified.fetch_add(1, std::memory_order_relaxed) + 1 >= 256) {
        int expected = 0;
        if (g_aes_state.compare_exchange_strong(expected, 1))
          REXLOG_WARN("ps4 native aes: 256 buffers identical to the game's; native from now on");
      }
    }
    return;
  }
  AesDecrypt16Times(base + buffer, length, keys, 14);
  ctx.r3.u64 = 1;
  const uint64_t total = g_aes_native_bytes.fetch_add(length, std::memory_order_relaxed) + length;
  if ((total >> 26) != ((total - length) >> 26))
    REXLOG_WARN("ps4 native aes: {} MB decrypted natively", total >> 20);
}

// ---------------------------------------------------------------------------
// sub_82146690: the index of the pool slot holding a given object (pool at
// *0x82C6C3D8: items, flags, count, stride; a slot is free when its flag byte
// has bit 7 set), -1 if none. A linear search the game runs very often from
// one caller (sub_8235FF60): ~4% of the main thread. The same steps natively.
REXCVAR_DEFINE_BOOL(ps4_native_pool_find, true, "PS4",
                    "Slim test 18: the game's pool slot search (sub_82146690) runs natively");
namespace {
std::atomic<uint32_t> g_pool_find_verified{0};
std::atomic<bool> g_pool_find_off{false};
int32_t PoolFind(const uint8_t* base, uint32_t object) {
  const uint32_t pool = Load32(base, 0x82C6C3D8);
  const int32_t count = int32_t(Load32(base, pool + 8));
  if (count <= 0) return -1;
  const uint32_t flags = Load32(base, pool + 4);
  const uint32_t items = Load32(base, pool + 0);
  const uint32_t stride = Load32(base, pool + 12);
  for (int32_t i = 0; i < count; ++i) {
    if (base[flags + uint32_t(i)] & 0x80) continue;
    const uint32_t item = items + stride * uint32_t(i);
    if (item && Load32(base, item + 8) == object) return i;
  }
  return -1;
}
}  // namespace
REX_HOOK_RAW(sub_82146690) {
  if (!REXCVAR_GET(ps4_native_pool_find) || !rex::frame_stats::Ps4T18() ||
      g_pool_find_off.load(std::memory_order_relaxed)) {
    __imp__sub_82146690(ctx, base);
    return;
  }
  const uint32_t object = ctx.r3.u32;
  const int32_t native = PoolFind(base, object);
  if (g_pool_find_verified.load(std::memory_order_relaxed) < 5000) {
    __imp__sub_82146690(ctx, base);
    if (int32_t(ctx.r3.u32) != native) {
      g_pool_find_off.store(true, std::memory_order_relaxed);
      REXLOG_WARN("ps4 native pool find: {} where the game found {}: off for good", native,
                  int32_t(ctx.r3.u32));
    } else if (g_pool_find_verified.fetch_add(1, std::memory_order_relaxed) + 1 == 5000) {
      REXLOG_WARN("ps4 native pool find: 5000 searches identical to the game's; native from now on");
    }
    return;
  }
  ctx.r3.s64 = native;
}

// [ps4 slim 22] The audio position ring's producer: marks the calling thread
// while it runs, so its Sleep(0) calls can wake the game's audio thread
// (XThread::Delay). The function itself is untouched.
REX_HOOK_RAW(sub_8290FD90) {
  const bool before = rex::frame_stats::t_ps4_audio_ring_wait;
  rex::frame_stats::t_ps4_audio_ring_wait = true;
  __imp__sub_8290FD90(ctx, base);
  rex::frame_stats::t_ps4_audio_ring_wait = before;
}
