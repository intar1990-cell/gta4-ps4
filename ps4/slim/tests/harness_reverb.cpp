// Comparison harness: generated sub_82935BD0 vs gta4::audio::ReverbCombAllpass.
// Two separate 4 GB guest address spaces, identical random state, run each,
// compare every byte of the regions involved (outside the dead stack frame),
// r1 and r3. Also times both.
#define GTA4_REVERB_HARNESS 1
#include "gta4_init.h"
#include "gta4_audio_reverb.h"

#include <sys/mman.h>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <random>
#include <vector>

extern "C" void sub_8218FB98(PPCContext& ctx, uint8_t* base) {
  // the guest function, by hand (copies 3 header words)
  uint32_t r11 = ctx.r3.u32 ? ctx.r3.u32 - 8 : 0;
  auto ld = [&](uint32_t a) { uint32_t v; memcpy(&v, base + a, 4); return __builtin_bswap32(v); };
  auto st = [&](uint32_t a, uint32_t v) { v = __builtin_bswap32(v); memcpy(base + a, &v, 4); };
  st(ctx.r4.u32 + 0, ld(r11 + 20));
  st(ctx.r4.u32 + 4, ld(r11 + 24));
  st(ctx.r4.u32 + 8, ld(r11 + 28));
  ctx.r3.u64 = 0;
}
[[noreturn]] void ppc_trap(PPCContext&, uint8_t*, int) {
  fprintf(stderr, "trap\n");
  abort();
}
void GTA4_Ps4GuestStoreTrace(const char*, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t) {}
bool GTA4_Ps4GuestMemoryWriteAllowedContext(uint32_t, const char*, const PPCContext&, uint32_t) {
  return true;
}
#undef REX_STORE_U32
#define REX_STORE_U32(x, y) \
  (*(volatile u32*)(base + (u32)(x) + REX_PHYS_HOST_OFFSET(x)) = __builtin_bswap32(y))
using namespace rex::ppc;
#include "orig.inc"

static uint8_t* Space() {
  void* p = mmap(nullptr, 0x100000000ull, PROT_READ | PROT_WRITE,
                 MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
  if (p == MAP_FAILED) { perror("mmap"); exit(1); }
  return static_cast<uint8_t*>(p);
}

struct Region { uint32_t begin, size; };

int main(int argc, char** argv) {
  const int cases = argc > 1 ? atoi(argv[1]) : 2000;
  uint8_t* A = Space();
  uint8_t* B = Space();
  std::mt19937 rng(12345);
  auto u = [&](uint32_t n) { return uint32_t(rng() % n); };
  auto st32 = [&](uint8_t* m, uint32_t a, uint32_t v) { v = __builtin_bswap32(v); memcpy(m + a, &v, 4); };
  auto rnd_float = [&]() -> uint32_t {
    const uint32_t kind = u(100);
    float f;
    if (kind < 70) f = std::ldexp(float(int(rng() % 2000001) - 1000000) / 1e6f, int(u(8)) - 4);
    else if (kind < 80) { uint32_t b = u(0x00800000) | (u(2) << 31); memcpy(&f, &b, 4); }  // denormal
    else if (kind < 85) f = u(2) ? 0.0f : -0.0f;
    else if (kind < 87) f = u(2) ? INFINITY : -INFINITY;
    else if (kind < 88) f = NAN;
    else f = std::ldexp(float(int(rng() % 2001) - 1000) / 1000.f, int(u(60)) - 30);
    uint32_t b; memcpy(&b, &f, 4); return b;
  };

  const uint32_t comb_real[8] = {1116, 1188, 1276, 1356, 1424, 1492, 1556, 1616};
  const uint32_t allpass_real[4] = {556, 440, 340, 224};
  double t_orig = 0, t_native = 0;
  int mismatches = 0, native_ran = 0, alias_refused = 0;
  for (int t = 0; t < cases; ++t) {
    memset(A + 0x40000000, 0, 0x01000000);
    std::vector<Region> regions;
    regions.push_back({0x40000000, 0x01000000});
    // constants and length tables
    const bool odd_lengths = (t % 7) == 3;
    st32(A, 0x82000D74, rnd_float());
    st32(A, 0x820A143C, rnd_float());
    for (int k = 0; k < 8; ++k) st32(A, 0x820A1468 + 4 * k, odd_lengths ? 1 + u(40) : comb_real[k]);
    for (int k = 0; k < 4; ++k) st32(A, 0x820A1488 + 4 * k, odd_lengths ? 1 + u(40) : allpass_real[k]);
    regions.push_back({0x82000D00, 0x100});
    regions.push_back({0x820A1400, 0x100});

    uint32_t heap = 0x40000000;
    auto alloc = [&](uint32_t size, uint32_t align) {
      heap = (heap + align - 1) & ~(align - 1);
      uint32_t a = heap; heap += size; return a;
    };
    const uint32_t self = alloc(128, 16) + (t % 3 == 1 ? 4 : 0);
    const uint32_t hdr_obj = alloc(64, 16);
    const uint32_t channels = 1 + u(6);
    const uint8_t mask = (t % 5 == 0) ? uint8_t(rng()) : uint8_t((1u << channels) - 1);
    // header: byte 1 of word at +12 (obj+20-8) = channel count; +20 = buffer
    const uint32_t samples = alloc(channels * 1024, 16);
    for (uint32_t i = 0; i < channels * 256; ++i) st32(A, samples + 4 * i, rnd_float());
    st32(A, hdr_obj + 20, (u(256) << 24) | (channels << 16) | u(65536));
    st32(A, hdr_obj + 24, rng());
    st32(A, hdr_obj + 28, samples);
    // the effect
    for (int f = 0; f < 32; ++f) st32(A, self + 4 * f, rng());
    st32(A, self + 20, rnd_float());
    st32(A, self + 56, rnd_float());
    st32(A, self + 60, rnd_float());
    A[self + 78] = mask;
    const uint32_t v9 = alloc(16, 16);
    for (int i = 0; i < 4; ++i) st32(A, v9 + 4 * i, rnd_float());
    st32(A, self + 28, v9 + (t % 4 == 2 ? 8 : 0));
    const uint32_t damp = alloc(48, 16) + (t % 4 == 1 ? 4 * u(4) : 0);
    for (int i = 0; i < 8; ++i) st32(A, damp + 4 * i, rnd_float());
    st32(A, self + 36, damp);
    const uint32_t tables = alloc(5 * 4 * 8, 16);
    st32(A, self + 12, tables);
    st32(A, self + 16, tables + 32);
    st32(A, self + 8, tables + 64);
    st32(A, self + 48, tables + 96);
    st32(A, self + 44, tables + 128);
    int processed = 0;
    for (uint32_t c = 0; c < channels; ++c) {
      if (!((mask >> c) & 1)) continue;
      const uint32_t slot = 4 * processed++;
      const uint32_t state = alloc(48, 16) + (t % 6 == 5 ? 4 : 0);
      for (int k = 0; k < 8; ++k) st32(A, state + 4 * k, rnd_float());
      st32(A, tables + slot, state);
      const uint32_t ci = alloc(32, 4), cbuf = alloc(32, 4), ai = alloc(16, 4), abuf = alloc(16, 4);
      st32(A, tables + 32 + slot, ci);
      st32(A, tables + 64 + slot, cbuf);
      st32(A, tables + 96 + slot, ai);
      st32(A, tables + 128 + slot, abuf);
      for (int k = 0; k < 8; ++k) {
        uint32_t L = odd_lengths ? 1 + u(40) : comb_real[k];
        L = __builtin_bswap32(*(uint32_t*)(A + 0x820A1468 + 4 * k));
        const uint32_t line = alloc(4 * (L + 8), 16);
        for (uint32_t i = 0; i < L + 8; ++i) st32(A, line + 4 * i, rnd_float());
        st32(A, cbuf + 4 * k, line);
        // index: usually a multiple of 4 below L, sometimes anything below L,
        // sometimes beyond it (the first step wraps it)
        uint32_t idx = (u(10) < 8) ? (u(L) & ~3u) : u(L + 4);
        if (idx >= L + 4) idx = 0;
        st32(A, ci + 4 * k, idx);
      }
      for (int k = 0; k < 4; ++k) {
        const uint32_t L = __builtin_bswap32(*(uint32_t*)(A + 0x820A1488 + 4 * k));
        const uint32_t line = alloc(4 * (L + 8), 16);
        for (uint32_t i = 0; i < L + 8; ++i) st32(A, line + 4 * i, rnd_float());
        st32(A, abuf + 4 * k, line);
        uint32_t idx = (u(10) < 8) ? (u(L) & ~3u) : u(L + 4);
        st32(A, ai + 4 * k, idx);
      }
    }
    // an aliasing case now and then: two channels sharing a comb line
    const bool alias = (t % 11 == 10) && processed >= 2;
    if (alias) {
      uint32_t cb0 = __builtin_bswap32(*(uint32_t*)(A + tables + 64));
      uint32_t cb1 = __builtin_bswap32(*(uint32_t*)(A + tables + 64 + 4));
      memcpy(A + cb1, A + cb0, 4);
    }
    // stack
    const uint32_t sp = 0x47000000;
    regions.push_back({sp - 0x1000, 0x2000});
    memcpy(B + 0x40000000, A + 0x40000000, 0x01000000);
    memcpy(B + 0x82000D00, A + 0x82000D00, 0x100);
    memcpy(B + 0x820A1400, A + 0x820A1400, 0x100);

    PPCContext ca{}, cb{};
    for (PPCContext* c : {&ca, &cb}) {
      c->r1.u64 = sp;
      c->r3.u64 = self;
      c->r4.u64 = hdr_obj + 8;
      c->fpscr.InitHost();
    }
    auto t0 = std::chrono::steady_clock::now();
    orig_82935BD0(ca, A);
    auto t1 = std::chrono::steady_clock::now();
    const bool ran = gta4::audio::ReverbCombAllpass(cb, B);
    if (!ran) orig_82935BD0(cb, B);
    auto t2 = std::chrono::steady_clock::now();
    if (ran) {
      ++native_ran;
      t_orig += std::chrono::duration<double, std::micro>(t1 - t0).count();
      t_native += std::chrono::duration<double, std::micro>(t2 - t1).count();
    }
    bool same = ca.r1.u64 == cb.r1.u64 && ca.r3.u64 == cb.r3.u64;
    for (const Region& r : regions) {
      for (uint32_t i = 0; i < r.size; ++i) {
        const uint32_t a = r.begin + i;
        if (a >= sp - 1488 - 256 && a < sp) continue;  // dead frame below the caller's sp
        if (A[a] != B[a]) {
          if (same) fprintf(stderr, "case %d: byte %08x differs (%02x vs %02x)\n", t, a, A[a], B[a]);
          same = false;
        }
      }
    }
    if (!same) ++mismatches;
    if (alias && ran) fprintf(stderr, "case %d: aliasing case ran natively!\n", t);
    if (alias && !ran) ++alias_refused;
    if (!alias && !ran && getenv("WHY")) fprintf(stderr, "refused case %d odd=%d t%%3=%d t%%6=%d ch=%u mask=%02x\n", t, odd_lengths, t%3, t%6, channels, mask);
  }
  printf("%d cases, %d ran natively, %d mismatches, %d aliasing cases refused\n", cases, native_ran, mismatches, alias_refused);
  if (native_ran) printf("time per call: generated %.1f us, native %.1f us (%.2fx)\n",
                         t_orig / native_ran, t_native / native_ran, t_orig / t_native);
  return mismatches ? 1 : 0;
}
