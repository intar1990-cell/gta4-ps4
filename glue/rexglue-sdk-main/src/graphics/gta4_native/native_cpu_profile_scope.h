#pragma once
#include <atomic>
#include <rex/chrono/clock.h>
#include <type_traits>
#include <utility>
#include "native_cpu_profile.h"

namespace rex::graphics::gta4_native::profile {
inline thread_local CpuRecorder* current_cpu_recorder = nullptr;
// How many threads have a recorder bound. Zero (no capture running) lets the
// scopes skip the thread-local read: on the PS5 every thread_local access is a
// call (emulated TLS), and the recorder enters thousands of scopes a frame.
inline std::atomic<uint32_t> bound_cpu_recorders{0};
inline CpuRecorder* CurrentCpuRecorder() {
  return bound_cpu_recorders.load(std::memory_order_relaxed) ? current_cpu_recorder : nullptr;
}
inline uint64_t CpuTick() {
  return rex::chrono::Clock::QueryHostTickCount();
}
#if REX_PLATFORM_PS4
// [ps4 slim test 14] Slow-frame watch: the coarse operations (not the
// per-draw ones) add up their time per thread, so a frame of the recorder
// that took far too long can say where the time went. Off unless
// ps4_slow_recorder_ms is set; then each watched scope costs two rdtsc.
namespace ps4_watch {
inline std::atomic<bool> g_on{false};
struct Totals {
  uint64_t ticks[kCpuOpCount];
  uint64_t max_ticks[kCpuOpCount];
  uint32_t calls[kCpuOpCount];
};
inline thread_local Totals g_totals{};
inline constexpr bool Watched(CpuOp op) {
  switch (op) {
    case CpuOp::kPublishFrame: case CpuOp::kRefreshOutput: case CpuOp::kCallback:
    case CpuOp::kCompleteSlot: case CpuOp::kFenceWait: case CpuOp::kTextureRelease:
    case CpuOp::kTextureEviction: case CpuOp::kTextureDestruction: case CpuOp::kRetiredTextures:
    case CpuOp::kSurfaceRelease: case CpuOp::kBufferReclamation: case CpuOp::kPersistentReclamation:
    case CpuOp::kProtectedResources: case CpuOp::kUploadCapacity: case CpuOp::kConstantCapacity:
    case CpuOp::kTexturePreparation: case CpuOp::kTextureAllocate: case CpuOp::kDescriptorPool:
    case CpuOp::kRecordFrame: case CpuOp::kPresentCopy: case CpuOp::kTargetRealization:
    case CpuOp::kPipelineBuild: case CpuOp::kPipelineWait: case CpuOp::kPostFx:
    case CpuOp::kPackedDepth: case CpuOp::kDriverAllocation: case CpuOp::kDriverDestruction:
    case CpuOp::kDriverPipeline: case CpuOp::kDriverBegin: case CpuOp::kDriverEnd:
    case CpuOp::kDriverSubmit: case CpuOp::kDriverMemory:
      return true;
    default:
      return false;
  }
}
inline uint64_t Tsc() { return __builtin_ia32_rdtsc(); }
}  // namespace ps4_watch
#endif
class CpuScope {
 public:
  explicit CpuScope(CpuOp op) : owner_(CurrentCpuRecorder()) {
    if (owner_ && owner_->active())
      token_ = owner_->Enter(op, CpuTick());
#if REX_PLATFORM_PS4
    if (ps4_watch::Watched(op) && ps4_watch::g_on.load(std::memory_order_relaxed)) {
      watch_op_ = op;
      watch_begin_ = ps4_watch::Tsc();
    }
#endif
  }
  ~CpuScope() { End(); }
  void End() {
    if (token_) {
      owner_->Leave(token_, CpuTick());
      token_ = {};
    }
#if REX_PLATFORM_PS4
    if (watch_begin_) {
      const uint64_t ticks = ps4_watch::Tsc() - watch_begin_;
      auto& totals = ps4_watch::g_totals;
      const size_t i = size_t(watch_op_);
      totals.ticks[i] += ticks;
      if (ticks > totals.max_ticks[i]) totals.max_ticks[i] = ticks;
      ++totals.calls[i];
      watch_begin_ = 0;
    }
#endif
  }
  CpuScope(const CpuScope&) = delete;
  CpuScope& operator=(const CpuScope&) = delete;

 private:
  CpuRecorder* owner_ = nullptr;
  CpuRecorder::Token token_{};
#if REX_PLATFORM_PS4
  CpuOp watch_op_ = CpuOp::kPublishFrame;
  uint64_t watch_begin_ = 0;
#endif
};
class CpuPhaseScope {
 public:
  explicit CpuPhaseScope(CpuPhase phase) : owner_(CurrentCpuRecorder()) {
    if (owner_)
      prior_ = owner_->SetPhase(phase);
  }
  ~CpuPhaseScope() {
    if (owner_)
      owner_->SetPhase(prior_);
  }
  void Set(CpuPhase phase) {
    if (owner_)
      owner_->SetPhase(phase);
  }

 private:
  CpuRecorder* owner_ = nullptr;
  CpuPhase prior_ = CpuPhase::kPublish;
};
class CpuContextScope {
 public:
  explicit CpuContextScope(CpuContext context) : owner_(CurrentCpuRecorder()) {
    if (owner_)
      prior_ = owner_->SetContext(context);
  }
  // Builds the context only while a capture is running: per-command contexts
  // otherwise chase pipeline and shader pointers for nothing.
  template <typename MakeContext,
            typename = std::enable_if_t<std::is_invocable_r_v<CpuContext, MakeContext&>>>
  explicit CpuContextScope(MakeContext&& make)
      : owner_(CurrentCpuRecorder() && current_cpu_recorder->active() ? current_cpu_recorder
                                                                       : nullptr) {
    if (owner_)
      prior_ = owner_->SetContext(make());
  }
  ~CpuContextScope() {
    if (owner_)
      owner_->SetContext(prior_);
  }

 private:
  CpuRecorder* owner_ = nullptr;
  CpuContext prior_{};
};
class CpuRecorderBinding {
 public:
  explicit CpuRecorderBinding(CpuRecorder* recorder)
      : prior_(current_cpu_recorder), bound_(recorder != nullptr) {
    if (bound_) bound_cpu_recorders.fetch_add(1, std::memory_order_relaxed);
    current_cpu_recorder = recorder;
  }
  ~CpuRecorderBinding() {
    current_cpu_recorder = prior_;
    if (bound_) bound_cpu_recorders.fetch_sub(1, std::memory_order_relaxed);
  }

 private:
  CpuRecorder* prior_;
  bool bound_;
};
template <typename Fn>
decltype(auto) CpuCall(CpuOp op, Fn&& fn) {
  CpuScope scope(op);
  return std::forward<Fn>(fn)();
}
inline uint64_t CalibrateCpuClock() {
  uint64_t best = UINT64_MAX;
  for (unsigned i = 0; i < 256; ++i) {
    auto a = CpuTick();
    auto b = CpuTick();
    if (b >= a)
      best = std::min(best, b - a);
  }
  return best == UINT64_MAX ? 0 : best;
}
}  // namespace rex::graphics::gta4_native::profile
