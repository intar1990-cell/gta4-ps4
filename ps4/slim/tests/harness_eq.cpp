// Comparison harness: generated sub_829321A0 vs gta4::audio::ShelvingEq.
#define GTA4_AUDIO_HARNESS 1
#include "gta4_init.h"
#include "gta4_audio_filters.h"
#include <sys/mman.h>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <random>
#undef REX_FMA
#define REX_FMA(a, b, c) ((a) * (b) + (c))  // as on the PS4 (no FMA3)
extern "C" void sub_8218FB98(PPCContext& ctx, uint8_t* base) {
  uint32_t r11 = ctx.r3.u32 ? ctx.r3.u32 - 8 : 0;
  auto ld = [&](uint32_t a) { uint32_t v; memcpy(&v, base + a, 4); return __builtin_bswap32(v); };
  auto st = [&](uint32_t a, uint32_t v) { v = __builtin_bswap32(v); memcpy(base + a, &v, 4); };
  st(ctx.r4.u32 + 0, ld(r11 + 20)); st(ctx.r4.u32 + 4, ld(r11 + 24)); st(ctx.r4.u32 + 8, ld(r11 + 28));
  ctx.r3.u64 = 0;
}
extern "C" void sub_82A11940(PPCContext& ctx, uint8_t* base) {  // memcpy
  memmove(base + ctx.r3.u32, base + ctx.r4.u32, ctx.r5.u32);
}
[[noreturn]] void ppc_trap(PPCContext&, uint8_t*, int) { abort(); }
void GTA4_Ps4GuestStoreTrace(const char*, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t) {}
bool GTA4_Ps4GuestMemoryWriteAllowedContext(uint32_t, const char*, const PPCContext&, uint32_t) { return true; }
#undef REX_STORE_U32
#define REX_STORE_U32(x, y) (*(volatile u32*)(base + (u32)(x)) = __builtin_bswap32(y))
using namespace rex::ppc;
#include "orig_eq.inc"

static uint8_t* Space() {
  void* p = mmap(nullptr, 0x100000000ull, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
  if (p == MAP_FAILED) { perror("mmap"); exit(1); }
  return static_cast<uint8_t*>(p);
}

int main(int argc, char** argv) {
  const int cases = argc > 1 ? atoi(argv[1]) : 2000;
  uint8_t* A = Space(); uint8_t* B = Space();
  std::mt19937 rng(4242);
  auto u = [&](uint32_t n) { return uint32_t(rng() % n); };
  auto st32 = [&](uint8_t* m, uint32_t a, uint32_t v) { v = __builtin_bswap32(v); memcpy(m + a, &v, 4); };
  auto rnd_float = [&](bool small) -> uint32_t {
    const uint32_t kind = u(100);
    float f;
    if (kind < 75) f = std::ldexp(float(int(rng() % 2000001) - 1000000) / 1e6f, int(u(small ? 3 : 8)) - (small ? 2 : 4));
    else if (kind < 85) { uint32_t b = u(0x00800000) | (u(2) << 31); memcpy(&f, &b, 4); }
    else if (kind < 92) f = u(2) ? 0.0f : -0.0f;
    else if (kind < 94) f = u(2) ? INFINITY : -INFINITY;
    else if (kind < 95) f = NAN;
    else f = std::ldexp(float(int(rng() % 2001) - 1000) / 1000.f, int(u(60)) - 30);
    uint32_t b; memcpy(&b, &f, 4); return b;
  };
  double t_orig = 0, t_native = 0;
  int mismatches = 0, native_ran = 0, early = 0; long nan_only = 0;
  const uint32_t sp = 0x47000000;
  for (int t = 0; t < cases; ++t) {
    memset(A + 0x40000000, 0, 0x00100000);
    memset(A + sp - 0x2000, 0, 0x3000);
    st32(A, 0x82000A34, (t % 9 == 4) ? rnd_float(false) : 0);
    // the constants sub_82932090 reads: copy the real image? use random-ish small
    uint32_t heap = 0x40000000;
    auto alloc = [&](uint32_t size, uint32_t align) { heap = (heap + align - 1) & ~(align - 1); uint32_t a = heap; heap += size; return a; };
    const uint32_t self = alloc(128, 16) + 4 * u(3);
    const uint32_t hdr = alloc(64, 16);
    const uint32_t samples = alloc(1024, 16);
    for (uint32_t i = 0; i < 256; ++i) st32(A, samples + 4 * i, rnd_float(false));
    st32(A, hdr + 20, rng()); st32(A, hdr + 28, samples);
    for (int f = 0; f < 32; ++f) st32(A, self + 4 * f, rng());
    for (int f = 1; f < 19; ++f) st32(A, self + 4 * f, rnd_float(true));
    const uint32_t mode = u(4);
    const uint32_t fa = (mode & 1) ? 20 + u(23000) : 23900 + u(3);
    const uint32_t fb = (mode & 2) ? 20 + u(23000) : 0;
    st32(A, self + 80, fa); st32(A, self + 76, fb);
    st32(A, self + 88, u(3) == 0 ? fa + 1 : fa);
    st32(A, self + 84, u(3) == 0 ? fb + 1 : fb);
    A[self + 100] = u(2); A[self + 101] = u(2);
    const bool alias = (t % 11 == 10);
    if (alias) st32(A, hdr + 28, sp - 240 + 64);  // block inside the frame
    memcpy(B + 0x40000000, A + 0x40000000, 0x00100000);
    memcpy(B + sp - 0x2000, A + sp - 0x2000, 0x3000);
    memcpy(B + 0x82000A00, A + 0x82000A00, 0x100);
    PPCContext ca{}, cb{};
    for (PPCContext* c : {&ca, &cb}) { c->r1.u64 = sp; c->r3.u64 = self; c->r4.u64 = hdr + 8; c->fpscr.InitHost(); }
    auto t0 = std::chrono::steady_clock::now();
    orig_829321A0(ca, A);
    auto t1 = std::chrono::steady_clock::now();
    const bool ran = gta4::audio::ShelvingEq(cb, B);
    if (!ran) orig_829321A0(cb, B);
    auto t2 = std::chrono::steady_clock::now();
    if (mode == 0) ++early;
    else if (ran) { ++native_ran; t_orig += std::chrono::duration<double, std::micro>(t1 - t0).count(); t_native += std::chrono::duration<double, std::micro>(t2 - t1).count(); }
    bool same = ca.r1.u64 == cb.r1.u64 && ca.r3.u64 == cb.r3.u64;
    auto cmp = [&](uint32_t from, uint32_t to) {
      for (uint32_t a = from; a < to; a += 4) {
        uint32_t wa, wb; memcpy(&wa, A + a, 4); memcpy(&wb, B + a, 4);
        if (wa == wb) continue;
        wa = __builtin_bswap32(wa); wb = __builtin_bswap32(wb);
        auto nan = [](uint32_t w) { return (w & 0x7F800000) == 0x7F800000 && (w & 0x007FFFFF); };
        if (nan(wa) && nan(wb)) { ++nan_only; continue; }
        if (same) fprintf(stderr, "case %d mode %u: word %08x differs (%08x vs %08x)\n", t, mode, a, wa, wb);
        same = false;
      }
    };
    cmp(0x40000000, 0x40100000);
    cmp(sp, sp + 0x1000);  // the caller's side of the stack
    if (alias && !ran) { /* refused, ok */ }
    if (alias && ran && mode) fprintf(stderr, "case %d: aliasing case ran natively!\n", t);
    if (!same) ++mismatches;
  }
  printf("%d cases, %d ran natively (%d early returns), %d mismatches (%ld words NaN in both)\n", cases, native_ran, early, mismatches, nan_only);
  if (native_ran) printf("time per call: generated %.2f us, native %.2f us (%.2fx)\n", t_orig / native_ran, t_native / native_ran, t_orig / t_native);
  return mismatches ? 1 : 0;
}
