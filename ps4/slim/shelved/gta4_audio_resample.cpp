// [ps4 port] sub_821B0310, the game's resampler (16-bit samples to float with
// linear interpolation and a gain ramp, 8 output samples per step), as the
// generated code with its inner gather loop replaced by native code.
//
// Everything outside that loop is the generated code, copied unchanged (from
// generated/gta4_recomp.4.cpp, the same macros). The loop collected each
// step's 8 sample pairs with two lvlx loads (an aligned load, a mask table
// load and a byte shuffle each) and two vsldoi per sample; here each sample
// is one halfword read. Same registers out, same memory read: identical
// results (comparison harness, including samples at odd addresses and block
// ends).
#include "gta4_init.h"
#include "gta4_ps4_crash_trace.h"
void GTA4_Ps4GuestStoreTrace(const char* site, uint32_t address, uint32_t base,
							 uint32_t index, uint32_t value, uint32_t lr);
#undef REX_STORE_U32
#define REX_STORE_U32(x, y) \
	(((u32)(x) >= 0x8285e000u && (u32)(x) < 0x82860000u) ? \
		(GTA4_Ps4GuestStoreTrace("gta4_recomp.4-write32", (u32)(x), ctx.r1.u32, \
			ctx.r3.u32, (u32)(y), static_cast<uint32_t>(ctx.lr)), \
		 GTA4_Ps4GuestMemoryWriteAllowedContext((u32)(x), "write32", ctx, (u32)(y)), (u32)0) : \
		(REX_TRACE_GUEST_ADDR_OP(x, "write32"), \
		 *(volatile u32*)(base + (u32)(x) + REX_PHYS_HOST_OFFSET(x)) = __builtin_bswap32(y)))
#if REX_PLATFORM_PS4 && defined(REX_PS4_GUEST_MEMORY_TRACE)  // bring-up tracing: every guest load and store
#undef REX_TRACE_GUEST_ADDR
#undef REX_TRACE_GUEST_ADDR_OP
#define REX_TRACE_GUEST_ADDR(addr) \
	((((u32)(addr) < 0x10000u || ((u32)(addr) >= 0x10a96000u && (u32)(addr) < 0x10a97000u)) || ((u32)(addr) >= 0x3a000u && (u32)(addr) < 0x3b000u) || ((u32)(addr) >= 0x8285e000u && (u32)(addr) < 0x82860000u)) ? GTA4_Ps4GuestMemoryTraceContextSite((u32)(addr), "raw", ctx, __FILE__, __LINE__, __func__) : (void)0)
#define REX_TRACE_GUEST_ADDR_OP(addr, op) \
	(((u32)(addr) < 0x10000u || ((u32)(addr) >= 0x10a96000u && (u32)(addr) < 0x10a97000u)) ? GTA4_Ps4GuestMemoryTraceContextSite((u32)(addr), op, ctx, __FILE__, __LINE__, __func__) : (void)0)
#endif
#include <cstdio>
#include <simde/x86/sse4.1.h>
using namespace rex::ppc;

extern "C" void gta4_native_resample_821B0310(PPCContext& __restrict ctx, uint8_t* base) {
	REX_FUNC_PROLOGUE();
	PPCXERRegister xer{};
	PPCCRRegister cr6{};
	PPCRegister r28{};
	PPCRegister r29{};
	PPCRegister r30{};
	PPCRegister r31{};
	PPCVRegister v0 = ctx.v0;
	PPCVRegister v1 = ctx.v1;
	PPCVRegister v2 = ctx.v2;
	PPCVRegister v3 = ctx.v3;
	PPCVRegister v4 = ctx.v4;
	PPCVRegister v5 = ctx.v5;
	PPCVRegister v6 = ctx.v6;
	PPCVRegister v7 = ctx.v7;
	PPCVRegister v8 = ctx.v8;
	PPCVRegister v9 = ctx.v9;
	PPCVRegister v10 = ctx.v10;
	PPCVRegister v11 = ctx.v11;
	PPCVRegister v12 = ctx.v12;
	PPCVRegister v13 = ctx.v13;
	PPCVRegister v30{};
	PPCVRegister v31{};
	PPCRegister temp{};
	uint32_t ea{};
	// mflr r12
	ctx.r12.u64 = ctx.lr;
	// bl 0x829ff7c8
	ctx.lr = 0x821B0318;
	// stwu r1,-160(r1)
	ea = -160 + ctx.r1.u32;
	REX_STORE_U32(ea, ctx.r1.u32);
	ctx.r1.u32 = ea;
	// mr r31,r7
	r31.u64 = ctx.r7.u64;
	// lfs f13,36(r31)
	ctx.fpscr.disableFlushMode();
	temp.u32 = REX_LOAD_U32(r31.u32 + 36);
	ctx.f13.f64 = double(temp.f32);
	// stfs f13,80(r1)
	temp.f32 = float(ctx.f13.f64);
	REX_STORE_U32(ctx.r1.u32 + 80, temp.u32);
	// dcbt r0,r3
	// lis r11,-32244
	ctx.r11.s64 = -2113142784;
	// lfs f12,48(r31)
	temp.u32 = REX_LOAD_U32(r31.u32 + 48);
	ctx.f12.f64 = double(temp.f32);
	// extsw r4,r6
	ctx.r4.s64 = ctx.r6.s32;
	// lfs f11,44(r31)
	temp.u32 = REX_LOAD_U32(r31.u32 + 44);
	ctx.f11.f64 = double(temp.f32);
	// addi r9,r1,104
	ctx.r9.s64 = ctx.r1.s64 + 104;
	// vspltisw v12,0
	simde_mm_store_si128((simde__m128i*)v12.u32, simde_mm_set1_epi32(int(0x0)));
	// addi r8,r1,96
	ctx.r8.s64 = ctx.r1.s64 + 96;
	// addi r7,r1,96
	ctx.r7.s64 = ctx.r1.s64 + 96;
	// lfd f0,-4600(r11)
	ctx.f0.u64 = REX_LOAD_U64(ctx.r11.u32 + -4600);
	// lis r11,-32244
	ctx.r11.s64 = -2113142784;
	// fmul f12,f12,f0
	ctx.f12.f64 = ctx.f12.f64 * ctx.f0.f64;
	// std r4,88(r1)
	REX_STORE_U64(ctx.r1.u32 + 88, ctx.r4.u64);
	// fmul f11,f11,f0
	ctx.f11.f64 = ctx.f11.f64 * ctx.f0.f64;
	// lfs f0,40(r31)
	temp.u32 = REX_LOAD_U32(r31.u32 + 40);
	ctx.f0.f64 = double(temp.f32);
	// fsubs f13,f0,f13
	ctx.f13.f64 = double(float(ctx.f0.f64 - ctx.f13.f64));
	// stfs f0,36(r31)
	temp.f32 = float(ctx.f0.f64);
	REX_STORE_U32(r31.u32 + 36, temp.u32);
	// lfd f0,88(r1)
	ctx.f0.u64 = REX_LOAD_U64(ctx.r1.u32 + 88);
	// addi r11,r11,-4944
	ctx.r11.s64 = ctx.r11.s64 + -4944;
	// fcfid f0,f0
	ctx.f0.f64 = double(ctx.f0.s64);
	// li r10,4
	ctx.r10.s64 = 4;
	// addi r30,r1,80
	r30.s64 = ctx.r1.s64 + 80;
	// addi r28,r1,104
	r28.s64 = ctx.r1.s64 + 104;
	// addi r29,r1,88
	r29.s64 = ctx.r1.s64 + 88;
	// lvx128 v7,r0,r11
	ea = (ctx.r11.u32) & ~0xF;
	simde_mm_store_si128((simde__m128i*)v7.u8, simde_mm_shuffle_epi8(simde_mm_load_si128((simde__m128i*)REX_RAW_ADDR(ea)), simde_mm_load_si128((simde__m128i*)VectorMaskL)));
	// lis r11,-32244
	ctx.r11.s64 = -2113142784;
	// li r4,0
	ctx.r4.s64 = 0;
	// fctidz f12,f12
	ctx.f12.s64 = std::isnan(ctx.f12.f64) ? int64_t(0x8000000000000000ULL) : (ctx.f12.f64 > double(LLONG_MAX)) ? LLONG_MAX : simde_mm_cvttsd_si64(simde_mm_load_sd(&ctx.f12.f64));
	// stfd f12,0(r9)
	REX_STORE_U64(ctx.r9.u32 + 0, ctx.f12.u64);
	// fctidz f12,f11
	ctx.f12.s64 = std::isnan(ctx.f11.f64) ? int64_t(0x8000000000000000ULL) : (ctx.f11.f64 > double(LLONG_MAX)) ? LLONG_MAX : simde_mm_cvttsd_si64(simde_mm_load_sd(&ctx.f11.f64));
	// stfd f12,0(r8)
	REX_STORE_U64(ctx.r8.u32 + 0, ctx.f12.u64);
	// lvlx v0,r10,r7
	temp.u32 = ctx.r10.u32 + ctx.r7.u32;
	simde_mm_store_si128((simde__m128i*)v0.u8, simde_mm_shuffle_epi8(simde_mm_load_si128((simde__m128i*)REX_RAW_ADDR(temp.u32 & ~0xF)), simde_mm_load_si128((simde__m128i*)&VectorMaskL[(temp.u32 & 0xF) * 16])));
	// addi r11,r11,-5056
	ctx.r11.s64 = ctx.r11.s64 + -5056;
	// lvlx v13,0,r30
	temp.u32 = r30.u32;
	simde_mm_store_si128((simde__m128i*)v13.u8, simde_mm_shuffle_epi8(simde_mm_load_si128((simde__m128i*)REX_RAW_ADDR(temp.u32 & ~0xF)), simde_mm_load_si128((simde__m128i*)&VectorMaskL[(temp.u32 & 0xF) * 16])));
	// vspltw v0,v0,0
	simde_mm_store_si128((simde__m128i*)v0.u32, simde_mm_shuffle_epi32(simde_mm_load_si128((simde__m128i*)v0.u32), 0xFF));
	// frsp f0,f0
	ctx.f0.f64 = double(float(ctx.f0.f64));
	// vspltw v11,v13,0
	simde_mm_store_si128((simde__m128i*)v11.u32, simde_mm_shuffle_epi32(simde_mm_load_si128((simde__m128i*)v13.u32), 0xFF));
	// lvlx v13,r10,r28
	temp.u32 = ctx.r10.u32 + r28.u32;
	simde_mm_store_si128((simde__m128i*)v13.u8, simde_mm_shuffle_epi8(simde_mm_load_si128((simde__m128i*)REX_RAW_ADDR(temp.u32 & ~0xF)), simde_mm_load_si128((simde__m128i*)&VectorMaskL[(temp.u32 & 0xF) * 16])));
	// ld r8,96(r1)
	ctx.r8.u64 = REX_LOAD_U64(ctx.r1.u32 + 96);
	// vspltw v9,v13,0
	simde_mm_store_si128((simde__m128i*)v9.u32, simde_mm_shuffle_epi32(simde_mm_load_si128((simde__m128i*)v13.u32), 0xFF));
	// li r7,2
	ctx.r7.s64 = 2;
	// lvx128 v6,r0,r11
	ea = (ctx.r11.u32) & ~0xF;
	simde_mm_store_si128((simde__m128i*)v6.u8, simde_mm_shuffle_epi8(simde_mm_load_si128((simde__m128i*)REX_RAW_ADDR(ea)), simde_mm_load_si128((simde__m128i*)VectorMaskL)));
	// vadduwm v13,v0,v0
	simde_mm_store_si128((simde__m128i*)v13.u32, simde_mm_add_epi32(simde_mm_load_si128((simde__m128i*)v0.u32), simde_mm_load_si128((simde__m128i*)v0.u32)));
	// vsldoi v8,v12,v0,4
	simde_mm_store_si128((simde__m128i*)v8.u8, simde_mm_alignr_epi8(simde_mm_load_si128((simde__m128i*)v12.u8), simde_mm_load_si128((simde__m128i*)v0.u8), 12));
	// addi r11,r1,88
	ctx.r11.s64 = ctx.r1.s64 + 88;
	// li r30,16
	r30.s64 = 16;
	// vadduwm v4,v0,v13
	simde_mm_store_si128((simde__m128i*)v4.u32, simde_mm_add_epi32(simde_mm_load_si128((simde__m128i*)v0.u32), simde_mm_load_si128((simde__m128i*)v13.u32)));
	// vsldoi v8,v8,v13,4
	simde_mm_store_si128((simde__m128i*)v8.u8, simde_mm_alignr_epi8(simde_mm_load_si128((simde__m128i*)v8.u8), simde_mm_load_si128((simde__m128i*)v13.u8), 12));
	// vadduwm v0,v13,v13
	simde_mm_store_si128((simde__m128i*)v0.u32, simde_mm_add_epi32(simde_mm_load_si128((simde__m128i*)v13.u32), simde_mm_load_si128((simde__m128i*)v13.u32)));
	// fdivs f0,f13,f0
	ctx.f0.f64 = double(float(ctx.f13.f64 / ctx.f0.f64));
	// stfs f0,88(r1)
	temp.f32 = float(ctx.f0.f64);
	REX_STORE_U32(ctx.r1.u32 + 88, temp.u32);
	// lvlx v10,0,r11
	temp.u32 = ctx.r11.u32;
	simde_mm_store_si128((simde__m128i*)v10.u8, simde_mm_shuffle_epi8(simde_mm_load_si128((simde__m128i*)REX_RAW_ADDR(temp.u32 & ~0xF)), simde_mm_load_si128((simde__m128i*)&VectorMaskL[(temp.u32 & 0xF) * 16])));
	// lis r11,-32245
	ctx.r11.s64 = -2113208320;
	// vspltw v10,v10,0
	simde_mm_store_si128((simde__m128i*)v10.u32, simde_mm_shuffle_epi32(simde_mm_load_si128((simde__m128i*)v10.u32), 0xFF));
	// vsldoi v8,v8,v4,4
	simde_mm_store_si128((simde__m128i*)v8.u8, simde_mm_alignr_epi8(simde_mm_load_si128((simde__m128i*)v8.u8), simde_mm_load_si128((simde__m128i*)v4.u8), 12));
	// vadduwm v4,v0,v0
	simde_mm_store_si128((simde__m128i*)v4.u32, simde_mm_add_epi32(simde_mm_load_si128((simde__m128i*)v0.u32), simde_mm_load_si128((simde__m128i*)v0.u32)));
	// lfs f13,31404(r11)
	temp.u32 = REX_LOAD_U32(ctx.r11.u32 + 31404);
	ctx.f13.f64 = double(temp.f32);
	// vmaddfp v13,v10,v7,v11
	ctx.fpscr.enableFlushModeUnconditional();
	simde_mm_store_ps(v13.f32, REX_VMADDFP(simde_mm_load_ps(v10.f32), simde_mm_load_ps(v7.f32), simde_mm_load_ps(v11.f32)));
	// vadduwm v7,v8,v0
	simde_mm_store_si128((simde__m128i*)v7.u32, simde_mm_add_epi32(simde_mm_load_si128((simde__m128i*)v8.u32), simde_mm_load_si128((simde__m128i*)v0.u32)));
	// vmaddfp v11,v10,v6,v11
	simde_mm_store_ps(v11.f32, REX_VMADDFP(simde_mm_load_ps(v10.f32), simde_mm_load_ps(v6.f32), simde_mm_load_ps(v11.f32)));
	// ld r11,104(r1)
	ctx.r11.u64 = REX_LOAD_U64(ctx.r1.u32 + 104);
	// vspltisw v6,1
	simde_mm_store_si128((simde__m128i*)v6.u32, simde_mm_set1_epi32(int(0x1)));
	// vor v10,v12,v12
	simde_mm_store_si128((simde__m128i*)v10.u8, simde_mm_load_si128((simde__m128i*)v12.u8));
	// fmuls f0,f0,f13
	ctx.fpscr.disableFlushModeUnconditional();
	ctx.f0.f64 = double(float(ctx.f0.f64 * ctx.f13.f64));
	// stfs f0,88(r1)
	temp.f32 = float(ctx.f0.f64);
	REX_STORE_U32(ctx.r1.u32 + 88, temp.u32);
	// lvlx v5,0,r29
	temp.u32 = r29.u32;
	simde_mm_store_si128((simde__m128i*)v5.u8, simde_mm_shuffle_epi8(simde_mm_load_si128((simde__m128i*)REX_RAW_ADDR(temp.u32 & ~0xF)), simde_mm_load_si128((simde__m128i*)&VectorMaskL[(temp.u32 & 0xF) * 16])));
	// vadduwm v8,v8,v9
	simde_mm_store_si128((simde__m128i*)v8.u32, simde_mm_add_epi32(simde_mm_load_si128((simde__m128i*)v8.u32), simde_mm_load_si128((simde__m128i*)v9.u32)));
	// vspltw v5,v5,0
	simde_mm_store_si128((simde__m128i*)v5.u32, simde_mm_shuffle_epi32(simde_mm_load_si128((simde__m128i*)v5.u32), 0xFF));
	// vadduwm v0,v7,v9
	simde_mm_store_si128((simde__m128i*)v0.u32, simde_mm_add_epi32(simde_mm_load_si128((simde__m128i*)v7.u32), simde_mm_load_si128((simde__m128i*)v9.u32)));
loc_821B043C:
	// li r10,8
	ctx.r10.s64 = 8;
loc_821B0440:
	// [ps4 port] The gather loop (8 times: lvlx at the sample and the next
	// one, each shifted into v10/v12 by vsldoi 2), done natively: only the
	// first two bytes of each lvlx survive the vsldoi, so the 8 steps fill the
	// vectors with one big-endian halfword each, the last step lowest.
	{
		// host halfword 7-k holds step k's sample (the last step ends up lowest)
		alignas(16) uint16_t lo_words[8], hi_words[8];
		uint64_t position = ctx.r11.u64;
		uint64_t address = 0;
		const auto halfword = [&](uint32_t ea) -> uint16_t {
			// lvlx: the bytes from ea to the end of its 16-byte block, then zeros
			const uint8_t* p = REX_RAW_ADDR(ea);
			return uint16_t((uint32_t(p[0]) << 8) | ((ea & 0xF) == 0xF ? 0u : uint32_t(p[1])));
		};
		for (int k = 0; k < 8; ++k) {
			address = ((__builtin_rotateleft64(position, 32) & 0xFFFFFFFF) << 1 & 0xFFFFFFFE) + ctx.r3.u64;
			position = ctx.r8.u64 + position;
			hi_words[7 - k] = halfword(uint32_t(address) + ctx.r7.u32);
			lo_words[7 - k] = halfword(uint32_t(address));
		}
		simde_mm_store_si128((simde__m128i*)v10.u8, simde_mm_load_si128((const simde__m128i*)lo_words));
		simde_mm_store_si128((simde__m128i*)v12.u8, simde_mm_load_si128((const simde__m128i*)hi_words));
		ctx.r11.u64 = position;
		ctx.r9.u64 = address;
		ctx.r10.s64 = 0;
		cr6.compare<uint32_t>(ctx.r10.u32, 0, xer);
	}
	// vupkhsh v9,v10
	simde_mm_store_si128((simde__m128i*)v9.s32, simde_mm_cvtepi16_epi32(simde_mm_unpackhi_epi64(simde_mm_load_si128((simde__m128i*)v10.s16), simde_mm_load_si128((simde__m128i*)v10.s16))));
	// vsrw v3,v8,v6
	v3.u32[0] = v8.u32[0] >> (v6.u8[0] & 0x1F);
	v3.u32[1] = v8.u32[1] >> (v6.u8[4] & 0x1F);
	v3.u32[2] = v8.u32[2] >> (v6.u8[8] & 0x1F);
	v3.u32[3] = v8.u32[3] >> (v6.u8[12] & 0x1F);
	// vupkhsh v2,v12
	simde_mm_store_si128((simde__m128i*)v2.s32, simde_mm_cvtepi16_epi32(simde_mm_unpackhi_epi64(simde_mm_load_si128((simde__m128i*)v12.s16), simde_mm_load_si128((simde__m128i*)v12.s16))));
	// vsrw v1,v0,v6
	v1.u32[0] = v0.u32[0] >> (v6.u8[0] & 0x1F);
	v1.u32[1] = v0.u32[1] >> (v6.u8[4] & 0x1F);
	v1.u32[2] = v0.u32[2] >> (v6.u8[8] & 0x1F);
	v1.u32[3] = v0.u32[3] >> (v6.u8[12] & 0x1F);
	// vupklsh v7,v10
	simde_mm_store_si128((simde__m128i*)v7.s32, simde_mm_cvtepi16_epi32(simde_mm_load_si128((simde__m128i*)v10.s16)));
	// rldicl r10,r11,32,32
	ctx.r10.u64 = __builtin_rotateleft64(ctx.r11.u64, 32) & 0xFFFFFFFF;
	// vupklsh v31,v12
	simde_mm_store_si128((simde__m128i*)v31.s32, simde_mm_cvtepi16_epi32(simde_mm_load_si128((simde__m128i*)v12.s16)));
	// clrldi r11,r11,32
	ctx.r11.u64 = ctx.r11.u64 & 0xFFFFFFFF;
	// vcfsx v9,v9,15
	ctx.fpscr.enableFlushMode();
	simde_mm_store_ps(v9.f32, simde_mm_mul_ps(simde_mm_cvtepi32_ps(simde_mm_load_si128((simde__m128i*)v9.u32)), simde_mm_castsi128_ps(simde_mm_set1_epi32(int(0x38000000)))));
	// rlwinm r10,r10,1,0,30
	ctx.r10.u64 = __builtin_rotateleft64(ctx.r10.u32 | (ctx.r10.u64 << 32), 1) & 0xFFFFFFFE;
	// vcfsx v2,v2,15
	simde_mm_store_ps(v2.f32, simde_mm_mul_ps(simde_mm_cvtepi32_ps(simde_mm_load_si128((simde__m128i*)v2.u32)), simde_mm_castsi128_ps(simde_mm_set1_epi32(int(0x38000000)))));
	// vcfsx v7,v7,15
	simde_mm_store_ps(v7.f32, simde_mm_mul_ps(simde_mm_cvtepi32_ps(simde_mm_load_si128((simde__m128i*)v7.u32)), simde_mm_castsi128_ps(simde_mm_set1_epi32(int(0x38000000)))));
	// add r3,r10,r3
	ctx.r3.u64 = ctx.r10.u64 + ctx.r3.u64;
	// vcfux v3,v3,31
	simde_mm_store_ps(v3.f32, simde_mm_mul_ps(rex::ppc::simde_mm_cvtepu32_ps_(simde_mm_load_si128((simde__m128i*)v3.u32)), simde_mm_castsi128_ps(simde_mm_set1_epi32(int(0x30000000)))));
	// vcfux v1,v1,31
	simde_mm_store_ps(v1.f32, simde_mm_mul_ps(rex::ppc::simde_mm_cvtepu32_ps_(simde_mm_load_si128((simde__m128i*)v1.u32)), simde_mm_castsi128_ps(simde_mm_set1_epi32(int(0x30000000)))));
	// xor r10,r4,r3
	ctx.r10.u64 = ctx.r4.u64 ^ ctx.r3.u64;
	// vcfsx v31,v31,15
	simde_mm_store_ps(v31.f32, simde_mm_mul_ps(simde_mm_cvtepi32_ps(simde_mm_load_si128((simde__m128i*)v31.u32)), simde_mm_castsi128_ps(simde_mm_set1_epi32(int(0x38000000)))));
	// rlwinm r10,r10,0,0,24
	ctx.r10.u64 = __builtin_rotateleft64(ctx.r10.u32 | (ctx.r10.u64 << 32), 0) & 0xFFFFFF80;
	// cmplwi cr6,r10,0
	cr6.compare<uint32_t>(ctx.r10.u32, 0, xer);
	// vmulfp128 v30,v9,v11
	simde_mm_store_ps(v30.f32, simde_mm_mul_ps(simde_mm_load_ps(v9.f32), simde_mm_load_ps(v11.f32)));
	// vsubfp v9,v2,v9
	simde_mm_store_ps(v9.f32, simde_mm_sub_ps(simde_mm_load_ps(v2.f32), simde_mm_load_ps(v9.f32)));
	// vmulfp128 v2,v7,v13
	simde_mm_store_ps(v2.f32, simde_mm_mul_ps(simde_mm_load_ps(v7.f32), simde_mm_load_ps(v13.f32)));
	// vmulfp128 v3,v3,v11
	simde_mm_store_ps(v3.f32, simde_mm_mul_ps(simde_mm_load_ps(v3.f32), simde_mm_load_ps(v11.f32)));
	// vmulfp128 v1,v1,v13
	simde_mm_store_ps(v1.f32, simde_mm_mul_ps(simde_mm_load_ps(v1.f32), simde_mm_load_ps(v13.f32)));
	// vsubfp v7,v31,v7
	simde_mm_store_ps(v7.f32, simde_mm_sub_ps(simde_mm_load_ps(v31.f32), simde_mm_load_ps(v7.f32)));
	// vmaddfp v9,v9,v3,v30
	simde_mm_store_ps(v9.f32, REX_VMADDFP(simde_mm_load_ps(v9.f32), simde_mm_load_ps(v3.f32), simde_mm_load_ps(v30.f32)));
	// vmaddfp v7,v7,v1,v2
	simde_mm_store_ps(v7.f32, REX_VMADDFP(simde_mm_load_ps(v7.f32), simde_mm_load_ps(v1.f32), simde_mm_load_ps(v2.f32)));
	// stvx128 v9,r0,r5
	ea = (ctx.r5.u32) & ~0xF;
	simde_mm_store_si128((simde__m128i*)REX_RAW_ADDR(ea), simde_mm_shuffle_epi8(simde_mm_load_si128((simde__m128i*)v9.u8), simde_mm_load_si128((simde__m128i*)VectorMaskL)));
	// stvx128 v7,r5,r30
	ea = (ctx.r5.u32 + r30.u32) & ~0xF;
	simde_mm_store_si128((simde__m128i*)REX_RAW_ADDR(ea), simde_mm_shuffle_epi8(simde_mm_load_si128((simde__m128i*)v7.u8), simde_mm_load_si128((simde__m128i*)VectorMaskL)));
	// beq cr6,0x821b04ec
	if (cr6.eq) goto loc_821B04EC;
	// li r10,128
	ctx.r10.s64 = 128;
	// dcbt r10,r3
loc_821B04EC:
	// addi r6,r6,-8
	ctx.r6.s64 = ctx.r6.s64 + -8;
	// vaddfp v13,v13,v5
	ctx.fpscr.enableFlushMode();
	simde_mm_store_ps(v13.f32, simde_mm_add_ps(simde_mm_load_ps(v13.f32), simde_mm_load_ps(v5.f32)));
	// mr r4,r3
	ctx.r4.u64 = ctx.r3.u64;
	// vaddfp v11,v11,v5
	simde_mm_store_ps(v11.f32, simde_mm_add_ps(simde_mm_load_ps(v11.f32), simde_mm_load_ps(v5.f32)));
	// addi r5,r5,32
	ctx.r5.s64 = ctx.r5.s64 + 32;
	// vadduwm v0,v0,v4
	simde_mm_store_si128((simde__m128i*)v0.u32, simde_mm_add_epi32(simde_mm_load_si128((simde__m128i*)v0.u32), simde_mm_load_si128((simde__m128i*)v4.u32)));
	// vadduwm v8,v8,v4
	simde_mm_store_si128((simde__m128i*)v8.u32, simde_mm_add_epi32(simde_mm_load_si128((simde__m128i*)v8.u32), simde_mm_load_si128((simde__m128i*)v4.u32)));
	// cmpwi cr6,r6,0
	cr6.compare<int32_t>(ctx.r6.s32, 0, xer);
	// bgt cr6,0x821b043c
	if (cr6.gt) goto loc_821B043C;
	// lbz r10,13(r31)
	ctx.r10.u64 = REX_LOAD_U8(r31.u32 + 13);
	// lwz r9,0(r31)
	ctx.r9.u64 = REX_LOAD_U32(r31.u32 + 0);
	// rotlwi r8,r10,1
	ctx.r8.u64 = __builtin_rotateleft32(ctx.r10.u32, 1);
	// lwz r10,4(r31)
	ctx.r10.u64 = REX_LOAD_U32(r31.u32 + 4);
	// subf r9,r9,r3
	ctx.r9.u64 = ctx.r3.u64 - ctx.r9.u64;
	// twllei r8,0
	if (ctx.r8.s32 == 0 || ctx.r8.u32 < 0u) ppc_trap(ctx, base, 0);
	// divwu r9,r9,r8
	ctx.r9.u64 = uint32_t(ctx.r8.u32 ? ctx.r9.u32 / ctx.r8.u32 : 0);
	// cmplw cr6,r9,r10
	cr6.compare<uint32_t>(ctx.r9.u32, ctx.r10.u32, xer);
	// mr r8,r9
	ctx.r8.u64 = ctx.r9.u64;
	// blt cr6,0x821b053c
	if (cr6.lt) goto loc_821B053C;
	// mr r8,r10
	ctx.r8.u64 = ctx.r10.u64;
loc_821B053C:
	// lwz r9,20(r31)
	ctx.r9.u64 = REX_LOAD_U32(r31.u32 + 20);
	// lwz r10,24(r31)
	ctx.r10.u64 = REX_LOAD_U32(r31.u32 + 24);
	// subf r9,r9,r5
	ctx.r9.u64 = ctx.r5.u64 - ctx.r9.u64;
	// stw r8,8(r31)
	REX_STORE_U32(r31.u32 + 8, ctx.r8.u32);
	// rlwinm r9,r9,30,2,31
	ctx.r9.u64 = __builtin_rotateleft64(ctx.r9.u32 | (ctx.r9.u64 << 32), 30) & 0x3FFFFFFF;
	// cmplw cr6,r9,r10
	cr6.compare<uint32_t>(ctx.r9.u32, ctx.r10.u32, xer);
	// bge cr6,0x821b055c
	if (!cr6.lt) goto loc_821B055C;
	// mr r10,r9
	ctx.r10.u64 = ctx.r9.u64;
loc_821B055C:
	// mr r3,r11
	ctx.r3.u64 = ctx.r11.u64;
	// stw r10,28(r31)
	REX_STORE_U32(r31.u32 + 28, ctx.r10.u32);
	// bl 0x82a04550
	ctx.lr = 0x821B0568;
	{ ctx.v0 = v0; ctx.v1 = v1; ctx.v2 = v2; ctx.v3 = v3; ctx.v4 = v4; ctx.v5 = v5; ctx.v6 = v6; ctx.v7 = v7; ctx.v8 = v8; ctx.v9 = v9; ctx.v10 = v10; ctx.v11 = v11; ctx.v12 = v12; ctx.v13 = v13; sub_82A04550(ctx, base); v0 = ctx.v0; v1 = ctx.v1; v2 = ctx.v2; v3 = ctx.v3; v4 = ctx.v4; v5 = ctx.v5; v6 = ctx.v6; v7 = ctx.v7; v8 = ctx.v8; v9 = ctx.v9; v10 = ctx.v10; v11 = ctx.v11; v12 = ctx.v12; v13 = ctx.v13; }
	// lis r11,-32244
	ctx.r11.s64 = -2113142784;
	// lfd f0,-4608(r11)
	ctx.fpscr.disableFlushMode();
	ctx.f0.u64 = REX_LOAD_U64(ctx.r11.u32 + -4608);
	// fmul f0,f1,f0
	ctx.f0.f64 = ctx.f1.f64 * ctx.f0.f64;
	// frsp f0,f0
	ctx.f0.f64 = double(float(ctx.f0.f64));
	// stfs f0,48(r31)
	temp.f32 = float(ctx.f0.f64);
	REX_STORE_U32(r31.u32 + 48, temp.u32);
	// addi r1,r1,160
	ctx.r1.s64 = ctx.r1.s64 + 160;
	// b 0x829ff818
	{ ctx.v0 = v0; ctx.v1 = v1; ctx.v2 = v2; ctx.v3 = v3; ctx.v4 = v4; ctx.v5 = v5; ctx.v6 = v6; ctx.v7 = v7; ctx.v8 = v8; ctx.v9 = v9; ctx.v10 = v10; ctx.v11 = v11; ctx.v12 = v12; ctx.v13 = v13; return; }
}

#if !defined(GTA4_AUDIO_HARNESS)
#include <rex/hook.h>
#include <atomic>
REX_HOOK_RAW(sub_821B0310) {
  static std::atomic<uint64_t> calls{0};
  if (calls.fetch_add(1, std::memory_order_relaxed) == 0) {
    REXLOG_WARN("gta4 native resampler: in use");
  }
  gta4_native_resample_821B0310(ctx, base);
}
#endif
