// [ps5 port] see rex/ps5_diag.h
#include <rex/ps5_diag.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <unistd.h>

#include <rex/platform.h>

#if REX_PLATFORM_PS4
// [ps4 port] The PS4 SDK has no <pthread_np.h>; libkernel supplies the id.
extern "C" int32_t scePthreadGetthreadid(void);
static inline int rex_diag_thread_id() { return scePthreadGetthreadid(); }
#else
#include <pthread_np.h>
static inline int rex_diag_thread_id() { return pthread_getthreadid_np(); }
#endif

#include <rex/chrono/clock.h>
#include <rex/cvar.h>
#include <rex/frame_stats.h>
#include <rex/logging.h>

// The PS4 log runs at "warn": the reports are warnings there.
#if REX_PLATFORM_PS4
#define PS5DIAG_LOG REXLOG_WARN
#else
#define PS5DIAG_LOG REXLOG_INFO
#endif

namespace rex::ps5diag {
std::atomic<uint64_t> counters[kCount];
WaitSlot wait_slots[kWaitSlots];
uintptr_t guest_arena_lo = 0, guest_arena_hi = 0;
void (*crash_hook)(const char* what) = nullptr;
void (*title_exit_hook)() = nullptr;

namespace {
std::atomic<int> next_slot{0};
}

WaitSlot* CurrentWaitSlot() {
  thread_local int index = -1;
  if (index < 0) index = next_slot.fetch_add(1);
  return index < kWaitSlots ? &wait_slots[index] : nullptr;
}

uint64_t NowMs() {
  // The TSC: every guest kernel wait stamps its start with this, and a
  // steady_clock read is a system call on the PS5.
  const uint64_t per_ms = rex::chrono::Clock::QueryHostTickFrequency() / 1000;
  return per_ms ? rex::chrono::Clock::QueryHostTickCount() / per_ms : 0;
}

const char* ObjectTypeName(uint32_t type) {
  static const char* const kNames[] = {"Undefined", "Enumerator", "Event",     "File",
                                       "IOCompletion", "Module",  "Mutant",    "NotifyListener",
                                       "Semaphore", "Session",    "Socket",    "SymbolicLink",
                                       "Thread",    "Timer"};
  return type < sizeof(kNames) / sizeof(kNames[0]) ? kNames[type] : "?";
}

namespace {
struct ThreadEntry {
  std::atomic<bool> used{false};
  pthread_t pthread{};
  int tid = 0;
  uintptr_t stack_top = 0;
  char what[24] = {};
  // [ps4 slim 22] Only in the freeze snapshots: not profiled, not moved between cores.
  bool snapshot_only = false;
  // filled by the signal handler
  std::atomic<int> done{0};
  uintptr_t rip = 0, rsp = 0;
  uintptr_t words[64] = {};
  int nwords = 0;
  // the profiler's samples (rip relative to the anchor, 0: outside the game)
  std::atomic<bool> want_stack{false};
  static constexpr int kProfileSamples = 8192;
  uint32_t profile[kProfileSamples] = {};
  // For a sample in a library: the next return address into the game past
  // the one it is charged to (who called the wrapper: std::mutex::lock's
  // caller, not std::mutex::lock).
  uint32_t profile_parent[kProfileSamples] = {};
  // When each sample was asked for (ProfileTick's NowMs, low 32 bits).
  uint32_t profile_ms[kProfileSamples] = {};
  std::atomic<uint32_t> profile_count{0};
  uint32_t profile_reported = 0;
  // The CPUs KeepOtherThreadsOn last gave it (0: none yet).
  uint64_t applied_mask = 0;
  // PS4: the priority ApplyPs4AudioCoreLayout last gave it (0: none).
  int applied_priority = 0;
  // PS4: one of the audio threads (MarkAudioThread), kept on the audio core.
  bool audio = false;
};
constexpr int kThreads = 160;  // (the game runs about 40)
ThreadEntry threads[kThreads];
std::atomic<int> next_thread{0};
thread_local ThreadEntry* my_entry = nullptr;

constexpr uintptr_t kNear = 256ull << 20;  // the eboot text is ~100 MB

// The allocator's entry points, which only pass a call on: a sample in
// malloc is charged past them, to whoever asked for the memory.
}  // namespace
}  // namespace rex::ps5diag
#if !REX_PLATFORM_PS4
extern "C" {
__attribute__((weak)) void* __wrap_malloc(size_t);
__attribute__((weak)) void __wrap_free(void*);
__attribute__((weak)) void* __wrap_calloc(size_t, size_t);
__attribute__((weak)) void* __wrap_realloc(void*, size_t);
__attribute__((weak)) int __wrap_posix_memalign(void**, size_t, size_t);
__attribute__((weak)) void* ps5_heap_malloc(size_t);
__attribute__((weak)) void* ps5_heap_calloc(size_t, size_t);
__attribute__((weak)) void* ps5_heap_memalign(size_t, size_t);
__attribute__((weak)) void* ps5_heap_realloc(void*, size_t);
__attribute__((weak)) void ps5_heap_free(void*);
}
#endif
namespace rex::ps5diag {
namespace {
struct PassThrough {
  uint32_t begin = 0, end = 0;  // anchor-relative words, like the samples
};
PassThrough pass_through[16];
int pass_through_count = 0;
void NotePassThrough(const void* function, uint32_t bytes) {
  if (!function || pass_through_count >= 16) return;
  const uint32_t word = uint32_t(reinterpret_cast<uintptr_t>(function) - Anchor() + 0x10000000);
  pass_through[pass_through_count++] = {word, word + bytes};
}
std::atomic<uint32_t> g_profile_tick_ms{0};
bool IsPassThrough(uint32_t word) {
  for (int i = 0; i < pass_through_count; ++i)
    if (word >= pass_through[i].begin && word < pass_through[i].end) return true;
  return false;
}
void FindPassThroughs() {
#if !REX_PLATFORM_PS4
  NotePassThrough(reinterpret_cast<const void*>(&__wrap_malloc), 256);
  NotePassThrough(reinterpret_cast<const void*>(&__wrap_free), 256);
  NotePassThrough(reinterpret_cast<const void*>(&__wrap_calloc), 256);
  NotePassThrough(reinterpret_cast<const void*>(&__wrap_realloc), 512);
  NotePassThrough(reinterpret_cast<const void*>(&__wrap_posix_memalign), 256);
  NotePassThrough(reinterpret_cast<const void*>(&ps5_heap_malloc), 1024);
  NotePassThrough(reinterpret_cast<const void*>(&ps5_heap_calloc), 1024);
  NotePassThrough(reinterpret_cast<const void*>(&ps5_heap_memalign), 1024);
  NotePassThrough(reinterpret_cast<const void*>(&ps5_heap_realloc), 1024);
  NotePassThrough(reinterpret_cast<const void*>(&ps5_heap_free), 1024);
#endif
  void* (*new_one)(size_t) = &::operator new;
  void* (*new_array)(size_t) = &::operator new[];
  void (*delete_one)(void*) noexcept = &::operator delete;
  void (*delete_array)(void*) noexcept = &::operator delete[];
  void (*delete_sized)(void*, size_t) noexcept = &::operator delete;
  NotePassThrough(reinterpret_cast<const void*>(new_one), 256);
  NotePassThrough(reinterpret_cast<const void*>(new_array), 256);
  NotePassThrough(reinterpret_cast<const void*>(delete_one), 128);
  NotePassThrough(reinterpret_cast<const void*>(delete_array), 128);
  NotePassThrough(reinterpret_cast<const void*>(delete_sized), 128);
}

void SampleHandler(int, siginfo_t*, void* uc) {
  ThreadEntry* e = my_entry;
  if (!e) return;
  auto* gregs = reinterpret_cast<uint64_t*>(reinterpret_cast<uint8_t*>(uc) + 64);
  if (!e->want_stack.load(std::memory_order_acquire)) {
    // a profiler sample: where the thread is, nothing else
    // (The eboot loads low on the PS5, below kNear: anchor - kNear would
    // wrap and drop every sample.)
    const uintptr_t rip = gregs[20], anchor = Anchor();
    const uintptr_t lo = anchor > kNear ? anchor - kNear : 0x10000;
    uint32_t rel = rip > lo && rip < anchor + kNear ? uint32_t(rip - anchor + 0x10000000) : 0;
    uint32_t parent = 0;
    if (rel) {
      // In the game: note the nearest return address into it in another
      // block, most often its caller (malloc's, a shared_ptr release's).
      const uintptr_t rsp = gregs[23] & ~uintptr_t(7);
      uintptr_t end = rsp + 24 * 8;
      if (e->stack_top && e->stack_top < end) end = e->stack_top;
      for (uintptr_t p = rsp; p + 8 <= end; p += 8) {
        const uintptr_t v = *reinterpret_cast<const uintptr_t*>(p);
        if (v > lo && v < anchor + kNear) {
          const uint32_t word = uint32_t(v - anchor + 0x10000000);
          if ((word & ~63u) != (rel & ~63u) && !IsPassThrough(word)) {
            parent = word;
            break;
          }
        }
      }
    } else {
      // In a library (libc's memcpy, a kernel wait...): charge the game code
      // that called it, the nearest return address into the eboot on the
      // stack, marked with the top bit; and note the next one in another
      // block, its likely caller.
      const uintptr_t rsp = gregs[23] & ~uintptr_t(7);
      uintptr_t end = rsp + 40 * 8;
      if (e->stack_top && e->stack_top < end) end = e->stack_top;
      for (uintptr_t p = rsp; p + 8 <= end; p += 8) {
        const uintptr_t v = *reinterpret_cast<const uintptr_t*>(p);
        if (v > lo && v < anchor + kNear) {
          const uint32_t word = uint32_t(v - anchor + 0x10000000);
          if (!rel) {
            if (p >= rsp + 24 * 8) break;
            rel = word | 0x80000000u;
          } else if ((word & ~63u) != (rel & 0x7FFFFFC0u) && !IsPassThrough(word)) {
            parent = word;
            break;
          }
        }
      }
    }
    const uint32_t n = e->profile_count.load(std::memory_order_relaxed);
    e->profile_ms[n % ThreadEntry::kProfileSamples] = g_profile_tick_ms.load(std::memory_order_relaxed);
    e->profile_parent[n % ThreadEntry::kProfileSamples] = parent;
    e->profile[n % ThreadEntry::kProfileSamples] = rel;
    e->profile_count.store(n + 1, std::memory_order_release);
    return;
  }
  e->want_stack.store(false, std::memory_order_release);
  e->rip = gregs[20];
  e->rsp = gregs[23];
  uintptr_t anchor = Anchor();
  uintptr_t end = e->rsp + 64 * 1024;
  if (e->stack_top && e->stack_top < end) end = e->stack_top;
  int n = 0;
  for (uintptr_t p = e->rsp & ~uintptr_t(7); p + 8 <= end && n < 64; p += 8) {
    uintptr_t v = *reinterpret_cast<uintptr_t*>(p);
    if (v > (anchor > kNear ? anchor - kNear : 0x10000) && v < anchor + kNear) e->words[n++] = v;
  }
  e->nwords = n;
  e->done.store(1, std::memory_order_release);
}
}  // namespace

namespace {
std::mutex cs_mutex;
std::unordered_map<uint32_t, uint32_t>& CsInits() {
  static auto* m = new std::unordered_map<uint32_t, uint32_t>();
  return *m;
}
}  // namespace
void NoteCriticalSectionInit(uint32_t guest, uint32_t lr) {
  std::lock_guard<std::mutex> lock(cs_mutex);
  CsInits()[guest] = lr ? lr : 1;
}
uint32_t CriticalSectionInitBy(uint32_t guest) {
  std::lock_guard<std::mutex> lock(cs_mutex);
  auto it = CsInits().find(guest);
  return it == CsInits().end() ? 0 : it->second;
}

namespace {
char log_path[512];
// Appends to a fixed buffer without the heap (the report below runs in a
// fault handler, possibly inside the allocator).
struct RawLine {
  char text[2048];
  size_t size = 0;
  void Add(const char* s) {
    while (*s && size + 1 < sizeof(text)) text[size++] = *s++;
  }
  void Hex(uint64_t v) {
    char digits[17];
    int n = 0;
    do {
      digits[n++] = "0123456789ABCDEF"[v & 15];
      v >>= 4;
    } while (v);
    while (n && size + 1 < sizeof(text)) text[size++] = digits[--n];
  }
  void Dec(uint64_t v) {
    char digits[21];
    int n = 0;
    do {
      digits[n++] = char('0' + v % 10);
      v /= 10;
    } while (v);
    while (n && size + 1 < sizeof(text)) text[size++] = digits[--n];
  }
};
}  // namespace

std::atomic<uint64_t> crashed_at_ms{0};

namespace {
void (*g_trace_sink)(const char*) = nullptr;
}
void SetTraceSink(void (*sink)(const char* line)) { g_trace_sink = sink; }

void SetLogPath(const char* path) {
  if (!path) return;
  std::strncpy(log_path, path, sizeof(log_path) - 1);
}

// [ps5 port] No heap and no logger here: the fault can be inside the
// allocator with its lock held (a heap corruption), where the old report's
// first string append waited on that lock forever and the game froze behind
// its loading screen. The line goes straight to the end of the log file.
void UnhandledHostFault(uintptr_t rip, uintptr_t address, uintptr_t rsp) {
  static std::atomic<uint64_t> count{0};
  const uint64_t n = ++count;
  if (n > 1) {
    // Again (it retries the instruction) or another thread: the first report
    // ends the game.
    if (n == 2 && crash_hook) crash_hook("a thread crashed");  // (doesn't return)
    return;
  }
  uint64_t expected = 0;
  crashed_at_ms.compare_exchange_strong(expected, NowMs() | 1);
  const uintptr_t anchor = Anchor();
  static RawLine line;
  line.Add("\n[ps5 crash] thread ");
  line.Dec(uint64_t(my_entry ? my_entry->tid : rex_diag_thread_id()));
  line.Add(" (");
  line.Add(my_entry ? my_entry->what : "unregistered");
  line.Add(") faulted at ");
  line.Hex(address);
  line.Add(" (rip ");
  line.Hex(rip);
  line.Add(", anchor-relative ");
  line.Hex(rip - anchor + 0x10000000);
  line.Add(") | stack:");
  if (ThreadEntry* e = my_entry) {
    uintptr_t end = rsp + 64 * 1024;
    if (e->stack_top && e->stack_top < end) end = e->stack_top;
    int k = 0;
    for (uintptr_t p = rsp & ~uintptr_t(7); p + 8 <= end && k < 48; p += 8) {
      uintptr_t v = *reinterpret_cast<uintptr_t*>(p);
      if (v > (anchor > kNear ? anchor - kNear : 0x10000) && v < anchor + kNear) {
        line.Add(" ");
        line.Hex(v - anchor + 0x10000000);
        ++k;
      }
    }
  }
  line.Add("\n");
  const char* path = log_path[0] ? log_path : "/app0/logs/crash.log";
  const int fd = open(path, O_WRONLY | O_APPEND | O_CREAT, 0666);
  if (fd >= 0) {
    (void)write(fd, line.text, line.size);
    close(fd);
  }
}

uintptr_t Anchor() { return reinterpret_cast<uintptr_t>(&NowMs); }

namespace {
void InstallSampleHandler() {
  static std::once_flag once;
  std::call_once(once, [] {
    FindPassThroughs();
    struct sigaction sa = {};
    sa.sa_sigaction = SampleHandler;
    sa.sa_flags = SA_SIGINFO | SA_RESTART;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGPROF, &sa, nullptr);
  });
}
}  // namespace

void ProfileTick() {
  InstallSampleHandler();
  g_profile_tick_ms.store(uint32_t(NowMs()), std::memory_order_relaxed);
  const int count = std::min(next_thread.load(), kThreads);
  for (int i = 0; i < count; ++i) {
    ThreadEntry& e = threads[i];
    if (!e.used.load(std::memory_order_acquire) || e.want_stack.load() || e.snapshot_only) continue;
    pthread_kill(e.pthread, SIGPROF);
  }
}

// [ps4 slim] Where every thread was during one slow frame: the samples taken
// between two presents, per thread, the most frequent places (game code by
// 64-byte block; a library sample as the game code that called it, marked
// with the top bit), each with its most frequent caller.
void ProfileSlowFrame(uint64_t from_ms, uint64_t to_ms, uint64_t frame) {
  const uint32_t from = uint32_t(from_ms), to = uint32_t(to_ms);
  PS5DIAG_LOG("ps4 slow frame {}: {} ms ({}..{}), samples per thread:", frame, to - from, from, to);
  const int count = std::min(next_thread.load(), kThreads);
  for (int i = 0; i < count; ++i) {
    ThreadEntry& e = threads[i];
    if (!e.used.load(std::memory_order_acquire)) continue;
    const uint32_t end = e.profile_count.load(std::memory_order_acquire);
    const uint32_t span = std::min<uint32_t>(end, 400);
    std::unordered_map<uint32_t, uint32_t> hits;
    std::unordered_map<uint64_t, uint32_t> pairs;
    uint32_t total = 0, inside = 0;
    for (uint32_t k = end - span; k != end; ++k) {
      const uint32_t at = e.profile_ms[k % ThreadEntry::kProfileSamples];
      if (int32_t(at - from) < 0 || int32_t(to - at) < 0) continue;
      const uint32_t pc = e.profile[k % ThreadEntry::kProfileSamples];
      ++total;
      if (!pc) continue;
      const uint32_t block = pc & 0x80000000u ? pc & 0xFFFFFFC0u : pc & ~63u;
      if (!(pc & 0x80000000u)) ++inside;
      ++hits[block];
      const uint32_t parent = e.profile_parent[k % ThreadEntry::kProfileSamples];
      if (parent) ++pairs[uint64_t(block) << 32 | (parent & ~63u)];
    }
    // threads that ran game code in the frame, or were sampled at least 3 times
    if (total < 3 || inside == 0) continue;
    std::vector<std::pair<uint32_t, uint32_t>> top(hits.begin(), hits.end());
    std::sort(top.begin(), top.end(), [](auto& a, auto& b) { return a.second > b.second; });
    std::string line;
    for (size_t t = 0; t < top.size() && t < 6; ++t) {
      uint32_t best_parent = 0, best = 0;
      for (const auto& [key, n] : pairs)
        if (uint32_t(key >> 32) == top[t].first && n > best) best = n, best_parent = uint32_t(key);
      line += fmt::format(" {:X}<{:X}:{}", top[t].first, best_parent, top[t].second);
    }
    PS5DIAG_LOG("ps4 slow frame {}: tid {} {}: {} samples, {} in game code:{}", frame, e.tid, e.what,
                total, inside, line);
  }
}

void ProfileReport() {
  struct Busy {
    ThreadEntry* e;
    uint32_t total, inside, via;
    std::unordered_map<uint32_t, uint32_t> hits, callers;
    std::unordered_map<uint64_t, uint32_t> pairs;  // caller block << 32 | its caller's block
    std::unordered_map<uint64_t, uint32_t> code_pairs;  // block << 32 | its caller's block
  };
  std::vector<Busy> busy;
  const int count = std::min(next_thread.load(), kThreads);
  for (int i = 0; i < count; ++i) {
    ThreadEntry& e = threads[i];
    if (!e.used.load(std::memory_order_acquire)) continue;
    const uint32_t end = e.profile_count.load(std::memory_order_acquire);
    uint32_t begin = e.profile_reported;
    if (end - begin > uint32_t(ThreadEntry::kProfileSamples))
      begin = end - ThreadEntry::kProfileSamples;
    e.profile_reported = end;
    Busy b{&e, end - begin, 0, 0, {}, {}, {}, {}};
    for (uint32_t k = begin; k != end; ++k) {
      const uint32_t pc = e.profile[k % ThreadEntry::kProfileSamples];
      if (!pc) continue;
      // by 64-byte block, so one function's instructions mostly add up
      if (pc & 0x80000000u) {
        ++b.callers[pc & 0x7FFFFFC0u], ++b.via;
        const uint32_t parent = e.profile_parent[k % ThreadEntry::kProfileSamples];
        if (parent) ++b.pairs[uint64_t(pc & 0x7FFFFFC0u) << 32 | (parent & ~63u)];
      } else {
        ++b.hits[pc & ~63u], ++b.inside;
        const uint32_t parent = e.profile_parent[k % ThreadEntry::kProfileSamples];
        if (parent) ++b.code_pairs[uint64_t(pc & ~63u) << 32 | (parent & ~63u)];
      }
    }
    // Threads that ran game code; ones only ever blocked (idle job threads)
    // would otherwise crowd the busy ones out of the report.
    if (b.inside * 20 >= b.total) busy.push_back(std::move(b));
  }
  std::sort(busy.begin(), busy.end(), [](const Busy& a, const Busy& b) { return a.inside > b.inside; });

  PS5DIAG_LOG("ps5 prof: anchor {:X}, {} threads ran game code", Anchor(), busy.size());
  // Every block seen twice or more, 120 to a line: the whole picture, not
  // just the top (a frame's work is spread over many functions).
  auto emit = [](const Busy& b, const char* kind, const std::unordered_map<uint32_t, uint32_t>& map,
                 uint32_t n) {
    std::vector<std::pair<uint32_t, uint32_t>> all(map.begin(), map.end());
    std::sort(all.begin(), all.end(), [](const auto& x, const auto& y) { return x.second > y.second; });
    std::string line;
    int entries = 0, part = 0;
    for (const auto& [pc, hits] : all) {
      if (hits < 2) break;
      char buf[32];
      snprintf(buf, sizeof(buf), " %X:%u", pc, hits);
      line += buf;
      if (++entries == 120) {
        PS5DIAG_LOG("ps5 prof: tid {} {}: {} samples, {} {} part {}:{}", b.e->tid, b.e->what, b.total,
                    n, kind, ++part, line);
        line.clear();
        entries = 0;
      }
    }
    if (entries || !part)
      PS5DIAG_LOG("ps5 prof: tid {} {}: {} samples, {} {} part {}:{}", b.e->tid, b.e->what, b.total, n,
                  kind, ++part, line);
  };
  // Library time by caller and that caller's caller ("A/B"), the busiest 120.
  auto emit_pairs = [](const Busy& b, const std::unordered_map<uint64_t, uint32_t>& pairs,
                       const char* kind, uint32_t n) {
    std::vector<std::pair<uint64_t, uint32_t>> all(pairs.begin(), pairs.end());
    std::sort(all.begin(), all.end(), [](const auto& x, const auto& y) { return x.second > y.second; });
    std::string line;
    int entries = 0;
    for (const auto& [key, hits] : all) {
      if (hits < 3 || entries == 120) break;
      char buf[40];
      snprintf(buf, sizeof(buf), " %X/%X:%u", uint32_t(key >> 32), uint32_t(key), hits);
      line += buf;
      ++entries;
    }
    if (entries)
      PS5DIAG_LOG("ps5 prof: tid {} {}: {} samples, {} {} part 1:{}", b.e->tid, b.e->what, b.total, n,
                  kind, line);
  };
  for (size_t t = 0; t < busy.size() && t < 10; ++t) {
    emit(busy[t], "in game code", busy[t].hits, busy[t].inside);
    emit(busy[t], "in libraries, by caller", busy[t].callers, busy[t].via);
    emit_pairs(busy[t], busy[t].pairs, "in libraries, by caller/parent", busy[t].via);
    emit_pairs(busy[t], busy[t].code_pairs, "in game code, by block/parent", busy[t].inside);
  }
}

void RegisterThread(const char* what) {
  if (my_entry) return;
  int i = next_thread.fetch_add(1);
  if (i >= kThreads) return;
  ThreadEntry& e = threads[i];
  e.pthread = pthread_self();
  e.tid = rex_diag_thread_id();
  int marker = 0;
  e.stack_top = reinterpret_cast<uintptr_t>(&marker) + 256;  // (a little above: the caller's frame)
  std::strncpy(e.what, what ? what : "", sizeof(e.what) - 1);
  my_entry = &e;
  e.used.store(true, std::memory_order_release);
}

void RegisterThreadForSnapshots(const char* what) {
  RegisterThread(what);
  if (my_entry) my_entry->snapshot_only = true;
}

void UnregisterThread() {
  ThreadEntry* e = my_entry;
  if (!e) return;
  // No more samples or CPU moves for it: its pthread_t can be another
  // thread's soon, and a sample landing after its thread-specific data is
  // gone would take a lookup that allocates in a signal handler.
  sigset_t prof;
  sigemptyset(&prof);
  sigaddset(&prof, SIGPROF);
  pthread_sigmask(SIG_BLOCK, &prof, nullptr);
  e->used.store(false, std::memory_order_release);
  my_entry = nullptr;
}

#if !REX_PLATFORM_PS4
extern "C" int32_t scePthreadSetaffinity(pthread_t thread, uint64_t mask);
#endif
void KeepOtherThreadsOn(uint64_t mask, uintptr_t title_thread, uintptr_t main_thread,
                        uint64_t main_mask) {
  int count = next_thread.load();
  if (count > kThreads) count = kThreads;
  for (int i = 0; i < count; ++i) {
    ThreadEntry& e = threads[i];
    if (!e.used.load(std::memory_order_acquire)) continue;
    if (!std::strcmp(e.what, "worker") || !std::strcmp(e.what, "recorder")) continue;
    if (e.snapshot_only) continue;
    if (reinterpret_cast<uintptr_t>(e.pthread) == title_thread) continue;
    const bool main = main_thread && reinterpret_cast<uintptr_t>(e.pthread) == main_thread;
    const uint64_t want = main && main_mask ? main_mask : mask;
    // Only when it changes: moving waiting threads every 10 s is the one thing
    // 0.6b2's frozen sessions had in common.
    if (e.applied_mask == want) continue;
    e.applied_mask = want;
#if !REX_PLATFORM_PS4
    scePthreadSetaffinity(e.pthread, want);
#else
    (void)want;
#endif
  }
}

#if REX_PLATFORM_PS4
// (OpenOrbis declares these with empty parameter lists; the same symbols, typed)
extern "C" int32_t ps4_pthread_setaffinity(pthread_t, uint64_t) asm("scePthreadSetaffinity");
extern "C" int32_t ps4_pthread_getaffinity(pthread_t, uint64_t*) asm("scePthreadGetaffinity");
extern "C" int32_t ps4_pthread_setprio(pthread_t, int) asm("scePthreadSetprio");
// [ps4 slim] Benchmark measurement (L3 + R3, see ps4_input_driver.cpp) and the
// audio output's running totals it reads.
std::atomic<uint32_t> g_benchmark_toggles{0};
// [ps4 slim 18b] Automatic benchmark: while active the pad driver turns the
// camera (right stick X at g_auto_bench_stick when the player leaves it alone).
std::atomic<bool> g_auto_bench_active{false};
std::atomic<int32_t> g_auto_bench_stick{0};
std::atomic<uint64_t> g_audio_gaps_total{0}, g_audio_silent_frames_total{0};
}  // namespace rex::ps5diag
// [ps4 slim] Log 013's freeze snapshots: in 16 of 24 freezes the game's render
// thread was busy converting draw commands while the main thread waited for
// it, on six cores shared evenly with ~20 job threads. (Test 7 raised the job
// threads instead: 3-4x the hitches.) The frame's critical path - the game's
// main and render threads, the renderer's worker and recorder - above them.
REXCVAR_DEFINE_INT32(ps4_renderer_priority, 0, "PS4",
                     "PS4 priority for the game's main and render threads and the renderer's "
                     "worker and recorder (256 highest, 700 normal; 0 = leave at the default)")
    .range(0, 767);
REXCVAR_DEFINE_INT32(ps4_audio_core, -1, "PS4",
                     "Core for the audio threads, every other thread kept off it (-1: core 5, "
                     "-2: no layout, every thread anywhere)")
    .range(-2, 6);
REXCVAR_DEFINE_INT32(ps4_renderer_cores, 0, "PS4",
                     "CPU mask for the game's render thread and the renderer's worker and recorder "
                     "(0: anywhere but the audio core). 0x0f keeps them on one module (cores 0-3), "
                     "whose shared L2 then holds the commands they hand on")
    .range(0, 0x7F);
REXCVAR_DEFINE_BOOL(ps4_renderer_one_module, true, "PS4",
                    "Slim test 18: with ps4_renderer_cores at 0, the render chain (game render "
                    "thread, worker, recorder) runs on cores 0-3, one module sharing one L2");
REXCVAR_DEFINE_INT32(ps4_audio_worker_cores, 0, "PS4",
                     "CPU mask for the audio worker (runs the game's sound callback and feeds the "
                     "output) apart from the game's mixing thread (0: both on the audio core). "
                     "Apart, each frame's hand-over between them needs no switch on one core")
    .range(0, 0x7F);
REXCVAR_DEFINE_INT32(ps4_other_cores, 0, "PS4",
                     "CPU mask for every other thread but the audio threads (0: anywhere but the "
                     "audio core)")
    .range(0, 0x7F);
namespace rex::ps5diag {
void MarkAudioThread() {
  if (my_entry) my_entry->audio = true;
}
// [ps4 port] The game's audio mixer needs about a core in play (~5.3 ms of each
// 5.3 ms sound frame); raised above the render threads it took them ~25% of
// their frame rate, left level with them it fell behind (CV). Its own core:
// the audio threads on it, every other registered thread on the rest. Moves
// a thread only when its CPUs change.
void ApplyPs4AudioCoreLayout() {
  const int32_t setting = REXCVAR_GET(ps4_audio_core);
  if (setting == -2) return;
  static uint64_t process_mask = 0;
  if (!process_mask) {
    ps4_pthread_getaffinity(pthread_self(), &process_mask);
    process_mask &= 0x7F;
    if (!process_mask) process_mask = 0x3F;
  }
  const int core = setting >= 0 ? setting : (process_mask & (1u << 5)) ? 5 : 63 - __builtin_clzll(process_mask);
  const uint64_t audio_mask = uint64_t(1) << core;
  uint64_t other_mask = process_mask & ~audio_mask;
  if (!other_mask || !(process_mask & audio_mask)) return;
  // [ps4 port] The renderer's chain (game render thread -> worker -> recorder)
  // passes every command on: on one module, the next thread finds it in the
  // shared L2 instead of fetching it from the other module.
  // [ps4 slim 18] ps4_renderer_one_module: with ps4_renderer_cores left at 0,
  // the chain goes on module 0 (cores 0-3) in variant A of the A/B test. Test
  // 17's profiles: the recorder spends ~30 us per draw, most of it waiting for
  // memory, much of it command data the worker on the other module just wrote.
  int32_t renderer_cores = REXCVAR_GET(ps4_renderer_cores);
  if (!renderer_cores && REXCVAR_GET(ps4_renderer_one_module) && rex::frame_stats::Ps4T18())
    renderer_cores = 0x0F;
  uint64_t renderer_mask = other_mask & uint64_t(renderer_cores);
  if (!renderer_mask) renderer_mask = other_mask;
  if (const uint64_t others = other_mask & uint64_t(REXCVAR_GET(ps4_other_cores))) other_mask = others;
  const uintptr_t title_thread = rex::frame_stats::g_title_thread.load(std::memory_order_relaxed);
  int count = next_thread.load();
  if (count > kThreads) count = kThreads;
  int moved_audio = 0, moved_renderer = 0, moved_other = 0, failed = 0;
  for (int i = 0; i < count; ++i) {
    ThreadEntry& e = threads[i];
    if (!e.used.load(std::memory_order_acquire) || e.snapshot_only) continue;
    const bool renderer = !std::strcmp(e.what, "worker") || !std::strcmp(e.what, "recorder") ||
                          (title_thread && reinterpret_cast<uintptr_t>(e.pthread) == title_thread);
    // [ps4 slim] The worker hands each 5.3 ms sound frame to the mixing thread
    // and waits for it; on one core every hand-over is two thread switches and
    // the waiting side's spin holds the core the other needs (Slim profile:
    // the mixer waited ~0.75 ms a frame for its next request while behind).
    const uint64_t worker_mask = process_mask & uint64_t(REXCVAR_GET(ps4_audio_worker_cores));
    const bool worker = e.audio && worker_mask &&
                        reinterpret_cast<uintptr_t>(e.pthread) ==
                            rex::frame_stats::g_audio_worker_thread.load(std::memory_order_relaxed);
    const uint64_t want = worker ? worker_mask
                          : e.audio ? audio_mask
                          : renderer ? renderer_mask
                                     : other_mask;
    const bool critical = renderer || reinterpret_cast<uintptr_t>(e.pthread) ==
                                          rex::frame_stats::g_game_main_thread.load(std::memory_order_relaxed);
    const int priority = REXCVAR_GET(ps4_renderer_priority);
    if (critical && !e.audio && priority > 0 && e.applied_priority != priority) {
      e.applied_priority = priority;
      const int result = ps4_pthread_setprio(e.pthread, priority);
      PS5DIAG_LOG("PS4 priority: tid {} ({}) -> {} (result {:#x})", e.tid, e.what, priority,
                  uint32_t(result));
    }
    if (e.applied_mask == want) continue;
    e.applied_mask = want;
    if (ps4_pthread_setaffinity(e.pthread, want) != 0) ++failed;
    else if (e.audio) ++moved_audio;
    else if (renderer) ++moved_renderer;
    else ++moved_other;
  }
  if (moved_audio || moved_renderer || moved_other || failed) {
    PS5DIAG_LOG("PS4 cores: process {:#x}, audio core {}, renderer {:#x}, others {:#x}: moved {} audio, "
                "{} renderer and {} other threads ({} failed)",
                process_mask, core, renderer_mask, other_mask, moved_audio, moved_renderer, moved_other,
                failed);
  }
}
#endif

// [ps4 port] Full stacks of one thread, `count` times `interval_ms` apart:
// where it is when the profiler's short walk finds no game frame (CI: the
// game's audio mixing thread, ~70% of its samples that way).
void SampleThreadStacks(uintptr_t pthread_value, const char* label, int count, int interval_ms) {
  if (!pthread_value) return;
  InstallSampleHandler();
  int n = next_thread.load();
  if (n > kThreads) n = kThreads;
  ThreadEntry* target = nullptr;
  for (int i = 0; i < n; ++i) {
    if (threads[i].used.load(std::memory_order_acquire) &&
        reinterpret_cast<uintptr_t>(threads[i].pthread) == pthread_value) {
      target = &threads[i];
      break;
    }
  }
  if (!target) return;
  ThreadEntry& e = *target;
  for (int k = 0; k < count; ++k) {
    e.done.store(0);
    e.want_stack.store(true, std::memory_order_release);
    if (pthread_kill(e.pthread, SIGPROF) != 0) return;
    for (int ms = 0; ms < 50 && !e.done.load(std::memory_order_acquire); ++ms) usleep(1000);
    if (!e.done.load()) {
      e.want_stack.store(false, std::memory_order_release);
      continue;
    }
    std::string line;
    for (int w = 0; w < e.nwords; ++w) {
      char buf[24];
      snprintf(buf, sizeof(buf), " %lX", (unsigned long)(e.words[w] - Anchor() + 0x10000000));
      line += buf;
    }
    PS5DIAG_LOG("ps4 stack sample: {} tid {}: rip {:X} |{}", label, e.tid,
                e.rip - Anchor() + 0x10000000, line);
    usleep(interval_ms * 1000);
  }
}

void SampleAllThreads() {
  static std::mutex sampling;  // the stall watcher and the hang monitor
  std::lock_guard<std::mutex> one_at_a_time(sampling);
  InstallSampleHandler();
  PS5DIAG_LOG("ps5 stack: anchor {:X}", Anchor());
  if (g_trace_sink) {
    char b[64];
    snprintf(b, sizeof(b), "ps5 stack: anchor %lX", (unsigned long)Anchor());
    g_trace_sink(b);
  }
  int count = next_thread.load();
  if (count > kThreads) count = kThreads;
  for (int i = 0; i < count; ++i) {
    ThreadEntry& e = threads[i];
    if (!e.used.load(std::memory_order_acquire)) continue;
    e.done.store(0);
    e.want_stack.store(true, std::memory_order_release);
    if (pthread_kill(e.pthread, SIGPROF) != 0) continue;
    for (int ms = 0; ms < 200 && !e.done.load(std::memory_order_acquire); ++ms) usleep(1000);
    if (!e.done.load()) {
      PS5DIAG_LOG("ps5 stack: tid {} {}: no answer", e.tid, e.what);
      if (g_trace_sink) {
        char b[128];
        snprintf(b, sizeof(b), "ps5 stack: tid %d %s: no answer", e.tid, e.what);
        g_trace_sink(b);
      }
      continue;
    }
    std::string line;
    for (int k = 0; k < e.nwords; ++k) {
      char buf[24];
      snprintf(buf, sizeof(buf), " %lX", (unsigned long)(e.words[k] - Anchor() + 0x10000000));
      line += buf;
    }
    PS5DIAG_LOG("ps5 stack: tid {} {}: rip {:X} |{}", e.tid, e.what,
                e.rip - Anchor() + 0x10000000, line);
    if (g_trace_sink) {
      std::string full = "ps5 stack: tid " + std::to_string(e.tid) + " " + e.what + ": rip ";
      char rip[24];
      snprintf(rip, sizeof(rip), "%lX |", (unsigned long)(e.rip - Anchor() + 0x10000000));
      full += rip;
      full += line;
      g_trace_sink(full.c_str());
    }
  }
}
}  // namespace rex::ps5diag
