// Comparison harness: generated sub_821B0310 vs the patched copy.
#define GTA4_AUDIO_HARNESS 1
#include "gta4_init.h"
#include <sys/mman.h>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <random>
namespace rex { spdlog::logger* GetLoggerRaw(LogCategoryId) { return nullptr; } LogCategoryId RegisterLogCategory(const char*) { return LogCategoryId(0); } namespace diagnostics { bool IsEnabled(Category) noexcept { return false; } } }
void GTA4_Ps4GuestStoreTrace(const char*, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t) {}
bool GTA4_Ps4GuestMemoryWriteAllowedContext(uint32_t, const char*, const PPCContext&, uint32_t) { return true; }
#undef REX_STORE_U32
#define REX_STORE_U32(x, y) (*(volatile u32*)(base + (u32)(x)) = __builtin_bswap32(y))
using namespace rex::ppc;
#include "orig_rs.inc"
extern "C" void gta4_native_resample_821B0310(PPCContext& __restrict ctx, uint8_t* base);

static uint8_t* Space() {
  void* p = mmap(nullptr, 0x100000000ull, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
  if (p == MAP_FAILED) { perror("mmap"); exit(1); }
  return static_cast<uint8_t*>(p);
}
int main(int argc, char** argv) {
  const int cases = argc > 1 ? atoi(argv[1]) : 3000;
  uint8_t* A = Space(); uint8_t* B = Space();
  std::mt19937 rng(99);
  auto u = [&](uint32_t n) { return uint32_t(rng() % n); };
  auto st32 = [&](uint8_t* m, uint32_t a, uint32_t v) { v = __builtin_bswap32(v); memcpy(m + a, &v, 4); };
  auto stf = [&](uint8_t* m, uint32_t a, float f) { uint32_t b; memcpy(&b, &f, 4); st32(m, a, b); };
  auto std64 = [&](uint8_t* m, uint32_t a, double d) { uint64_t b; memcpy(&b, &d, 8); b = __builtin_bswap64(b); memcpy(m + a, &b, 8); };
  // the image constants the function reads
  for (uint8_t* m : {A, B}) {
    std64(m, 0x820BEE08, 4294967296.0);
    std64(m, 0x820BEE00, 1.0 / 4294967296.0);
    for (int i = 0; i < 4; ++i) { stf(m, 0x820BECB0 + 4 * i, float(i)); stf(m, 0x820BEC40 + 4 * i, float(4 + i)); }
    stf(m, 0x820B7AAC, 0.125f);
  }
  double t_orig = 0, t_native = 0;
  int mismatches = 0;
  const uint32_t sp = 0x47000000;
  for (int t = 0; t < cases; ++t) {
    memset(A + 0x40000000, 0, 0x00040000);
    const uint32_t src_buf = 0x40000000;
    for (uint32_t i = 0; i < 0x10000; i += 4) st32(A, src_buf + i, rng());
    const uint32_t src = src_buf + 0x100 + u(64);  // any parity
    const uint32_t dst = 0x40020000;
    const uint32_t st = 0x40030000 + 16 * u(8);
    const uint32_t count = 8 * (1 + u(64));
    stf(A, st + 36, std::ldexp(float(u(1000)), -10));
    stf(A, st + 40, std::ldexp(float(u(1000)), -10));
    stf(A, st + 44, (u(4) == 0) ? 1.0f : std::ldexp(float(1 + u(4000)), -11));  // step
    stf(A, st + 48, std::ldexp(float(u(1 << 20)), -20));                        // position
    st32(A, st + 0, src_buf); st32(A, st + 4, 100000); A[st + 13] = 1 + u(8);
    st32(A, st + 20, dst); st32(A, st + 24, 100000);
    memcpy(B + 0x40000000, A + 0x40000000, 0x00040000);
    memset(A + sp - 0x1000, 0, 0x2000); memset(B + sp - 0x1000, 0, 0x2000);
    PPCContext ca{}, cb{};
    for (PPCContext* c : {&ca, &cb}) { c->r1.u64 = sp; c->r3.u64 = src; c->r4.u64 = rng(); c->r5.u64 = dst; c->r6.u64 = count; c->r7.u64 = st; c->fpscr.InitHost(); }
    cb.r4 = ca.r4;
    auto t0 = std::chrono::steady_clock::now();
    orig_821B0310(ca, A);
    auto t1 = std::chrono::steady_clock::now();
    gta4_native_resample_821B0310(cb, B);
    auto t2 = std::chrono::steady_clock::now();
    t_orig += std::chrono::duration<double, std::micro>(t1 - t0).count();
    t_native += std::chrono::duration<double, std::micro>(t2 - t1).count();
    bool same = memcmp(&ca, &cb, sizeof(PPCContext)) == 0;
    if (!same) fprintf(stderr, "case %d: contexts differ\n", t);
    if (memcmp(A + 0x40000000, B + 0x40000000, 0x40000) != 0) { same = false; fprintf(stderr, "case %d: memory differs\n", t); }
    if (memcmp(A + sp - 0x1000, B + sp - 0x1000, 0x2000) != 0) { same = false; fprintf(stderr, "case %d: stack differs\n", t); }
    if (!same) ++mismatches;
  }
  printf("%d cases, %d mismatches (contexts, memory and stack compared)\n", cases, mismatches);
  printf("time per call: generated %.2f us, patched %.2f us (%.2fx)\n", t_orig / cases, t_native / cases, t_orig / t_native);
  return mismatches ? 1 : 0;
}
