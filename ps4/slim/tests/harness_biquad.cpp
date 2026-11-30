// Comparison harness: generated sub_82936CE0 vs gta4::audio::BiquadChannels.
#define GTA4_AUDIO_HARNESS 1
#include "gta4_init.h"
#include "gta4_audio_filters.h"
#include <sys/mman.h>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <random>
#include <vector>
#undef REX_FMA
#define REX_FMA(a, b, c) ((a) * (b) + (c))  // as on the PS4 (no FMA3)
extern "C" void sub_8218FB98(PPCContext& ctx, uint8_t* base) {
  uint32_t r11 = ctx.r3.u32 ? ctx.r3.u32 - 8 : 0;
  auto ld = [&](uint32_t a) { uint32_t v; memcpy(&v, base + a, 4); return __builtin_bswap32(v); };
  auto st = [&](uint32_t a, uint32_t v) { v = __builtin_bswap32(v); memcpy(base + a, &v, 4); };
  st(ctx.r4.u32 + 0, ld(r11 + 20)); st(ctx.r4.u32 + 4, ld(r11 + 24)); st(ctx.r4.u32 + 8, ld(r11 + 28));
  ctx.r3.u64 = 0;
}
[[noreturn]] void ppc_trap(PPCContext&, uint8_t*, int) { abort(); }
void GTA4_Ps4GuestStoreTrace(const char*, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t) {}
bool GTA4_Ps4GuestMemoryWriteAllowedContext(uint32_t, const char*, const PPCContext&, uint32_t) { return true; }
#undef REX_STORE_U32
#define REX_STORE_U32(x, y) (*(volatile u32*)(base + (u32)(x)) = __builtin_bswap32(y))
#undef REX_STORE_U64
#define REX_STORE_U64(x, y) (*(volatile u64*)(base + (u32)(x)) = __builtin_bswap64(y))
using namespace rex::ppc;
#include "orig_bq.inc"

static uint8_t* Space() {
  void* p = mmap(nullptr, 0x100000000ull, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
  if (p == MAP_FAILED) { perror("mmap"); exit(1); }
  return static_cast<uint8_t*>(p);
}

int main(int argc, char** argv) {
  const int cases = argc > 1 ? atoi(argv[1]) : 2000;
  const bool no_nan = argc > 2;
  uint8_t* A = Space(); uint8_t* B = Space();
  std::mt19937 rng(777);
  auto u = [&](uint32_t n) { return uint32_t(rng() % n); };
  auto st32 = [&](uint8_t* m, uint32_t a, uint32_t v) { v = __builtin_bswap32(v); memcpy(m + a, &v, 4); };
  auto rnd_float = [&](bool small) -> uint32_t {
    const uint32_t kind = u(100);
    float f;
    if (kind < 75) f = std::ldexp(float(int(rng() % 2000001) - 1000000) / 1e6f, int(u(small ? 3 : 8)) - (small ? 2 : 4));
    else if (kind < 85) { uint32_t b = u(0x00800000) | (u(2) << 31); memcpy(&f, &b, 4); }
    else if (kind < 92) f = u(2) ? 0.0f : -0.0f;
    else if (kind < 94 && !no_nan) f = u(2) ? INFINITY : -INFINITY;
    else if (kind < 95 && !no_nan) f = NAN;
    else f = std::ldexp(float(int(rng() % 2001) - 1000) / 1000.f, int(u(60)) - 30);
    uint32_t b; memcpy(&b, &f, 4); return b;
  };
  double t_orig = 0, t_native = 0;
  int mismatches = 0, native_ran = 0, bypass = 0; long nan_only = 0;
  for (int t = 0; t < cases; ++t) {
    memset(A + 0x40000000, 0, 0x00100000);
    st32(A, 0x82000A34, (t % 9 == 4) ? rnd_float(false) : 0);
    uint32_t heap = 0x40000000;
    auto alloc = [&](uint32_t size, uint32_t align) { heap = (heap + align - 1) & ~(align - 1); uint32_t a = heap; heap += size; return a; };
    const uint32_t self = alloc(96, 16) + 4 * u(3);
    const uint32_t hdr = alloc(64, 16);
    const uint32_t channels = 1 + u(7);
    const uint8_t mask = (t % 5 == 0) ? uint8_t(rng()) : uint8_t((1u << channels) - 1);
    const uint32_t samples = alloc(channels * 1024, 16);
    for (uint32_t i = 0; i < channels * 256; ++i) st32(A, samples + 4 * i, rnd_float(false));
    st32(A, hdr + 20, (u(256) << 24) | (channels << 16) | u(65536));
    st32(A, hdr + 28, samples);
    for (int f = 0; f < 24; ++f) st32(A, self + 4 * f, rng());
    for (int f = 0; f < 5; ++f) st32(A, self + 12 + 4 * f, rnd_float(true));
    st32(A, self + 60, rnd_float(true));
    A[self + 68] = (t % 13 == 0) ? 1 : 0;
    A[self + 74] = mask;
    A[self + 75] = u(2);
    for (int tb = 0; tb < 4; ++tb) {
      const uint32_t table = alloc(64, 4);
      st32(A, self + 32 + 4 * tb, table);
      for (int i = 0; i < 16; ++i) st32(A, table + 4 * i, rnd_float(true));
    }
    const bool alias = (t % 11 == 10);
    if (alias) st32(A, self + 36, samples + 4 * u(256));  // a state table inside the samples
    const uint32_t sp = 0x47000000;
    memcpy(B + 0x40000000, A + 0x40000000, 0x00100000);
    memcpy(B + 0x82000A00, A + 0x82000A00, 0x100);
    PPCContext ca{}, cb{};
    for (PPCContext* c : {&ca, &cb}) { c->r1.u64 = sp; c->r3.u64 = self; c->r4.u64 = hdr + 8; c->fpscr.InitHost(); }
    auto t0 = std::chrono::steady_clock::now();
    orig_82936CE0(ca, A);
    auto t1 = std::chrono::steady_clock::now();
    const bool ran = gta4::audio::BiquadChannels(cb, B);
    if (!ran) orig_82936CE0(cb, B);
    auto t2 = std::chrono::steady_clock::now();
    if (ran && !A[self + 68]) { ++native_ran; t_orig += std::chrono::duration<double, std::micro>(t1 - t0).count(); t_native += std::chrono::duration<double, std::micro>(t2 - t1).count(); }
    if (A[self + 68]) ++bypass;
    bool same = ca.r1.u64 == cb.r1.u64 && ca.r3.u64 == cb.r3.u64;
    for (uint32_t a = 0x40000000; a < 0x40100000; a += 4) {
      uint32_t wa, wb; memcpy(&wa, A + a, 4); memcpy(&wb, B + a, 4);
      if (wa == wb) continue;
      wa = __builtin_bswap32(wa); wb = __builtin_bswap32(wb);
      auto nan = [](uint32_t w) { return (w & 0x7F800000) == 0x7F800000 && (w & 0x007FFFFF); };
      if (nan(wa) && nan(wb)) { ++nan_only; continue; }
      if (same) fprintf(stderr, "case %d: word %08x differs (%08x vs %08x) two=%d\n", t, a, wa, wb, A[self+75]);
      same = false;
    }
    if (!same) ++mismatches;
    if (alias && ran && !A[self + 68]) fprintf(stderr, "case %d: aliasing case ran natively!\n", t);
  }
  printf("%d cases, %d ran natively (%d bypassed), %d mismatches (%ld words NaN in both, sign/payload differ)\n", cases, native_ran, bypass, mismatches, nan_only);
  if (native_ran) printf("time per call: generated %.1f us, native %.1f us (%.2fx)\n", t_orig / native_ran, t_native / native_ran, t_orig / t_native);
  return mismatches ? 1 : 0;
}
