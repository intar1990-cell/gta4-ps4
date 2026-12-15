/**
 * @file        ui/windowed_app_main_sdl.cpp
 * @brief       Entry point for windowed applications (SDL3 windowing)
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <map>
#include <memory>
#include <string>
#include <vector>
#include <rex/cvar.h>
#include <rex/diagnostics/gpu_flight_recorder.h>
#include <rex/diagnostics/policy.h>
#include <rex/logging.h>
#include <rex/thread/mutex.h>
#include <rex/platform.h>
#if REX_PLATFORM_PS4
#include <cstdarg>
#include <exception>
#include <execinfo.h>
#include <orbis/libkernel.h>
#include <orbis_log.h>
#include <typeinfo>
#endif
#include <rex/ui/windowed_app.h>
#include <rex/ui/windowed_app_context_sdl.h>
#if REX_PLATFORM_PS4
#include <SDL3/SDL.h>
#endif
#if REX_PLATFORM_PS5
#include <SDL3/SDL_hints.h>
#endif

REXCVAR_DEFINE_BOOL(diagnostics, false, "Diagnostics",
                    "Enable diagnostic logging and instrumentation");
REXCVAR_DEFINE_STRING(diagnostics_categories, "", "Diagnostics",
                      "Comma-separated diagnostic categories (empty = all; logging controls "
                      "general application logs independently of diagnostic artifacts)");

#if REX_PLATFORM_ANDROID
#include <android/log.h>
#endif

#if REX_PLATFORM_WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <objbase.h>
#include <shellapi.h>
#endif

namespace {

#if REX_PLATFORM_PS5
void Ps5EarlyFailure(const char* what);  // (below)
#endif
#if REX_PLATFORM_PS4
void Ps4StartupLog(const char* fmt, ...);

#endif

int RunWindowedApp(int argc, char** argv) {
  auto remaining = rex::cvar::Init(argc, argv);
  rex::cvar::ApplyEnvironment();
  // The diagnostics policy is command-line-owned and must be installed before
  // any logger sinks or worker threads exist. The REXLOG macros and the
  // native-probe instrumentation are gated on it; without this call the
  // policy stays unconfigured and every log line is suppressed.
  {
    bool diagnostics = REXCVAR_GET(diagnostics);
    std::string categories = REXCVAR_GET(diagnostics_categories);
#if REX_PLATFORM_PS4
    // Keep PS4 startup failures diagnosable. The console logger is suppressed
    // in retail title launches, so persist ordinary application logs instead.
    // Only "logging", as on the PS5 (LXXXIV): "transition" made the producer
    // copy the 22 KB device state into a new zeroed buffer for every draw
    // that changed state (the title thread's top cost, and the 22400-byte
    // malloc refusals), and "vulkan" named and traced every GPU object.
    // diagnostics_categories in native.toml still turns them back on.
    if (!diagnostics) diagnostics = true, categories = "logging";
#endif
#if REX_PLATFORM_PS5
    // [ps5 port] No command line on the PS5: the log is on unless the hub's
    // Save Logs setting is off (read straight from its config file, as the
    // policy has to be set before the config is loaded).
    // (The renderer's own profiler is not offered: it turns off the
    // renderer's command coalescing while it runs and the PS5 drops to a few
    // frames a second. The sampling profiler in rex/ps5_diag.h replaces it.)
    if (!diagnostics) {
      bool save_logs = true;
      if (std::FILE* f = std::fopen("/app0/UserData/LibertyRecomp/native.toml", "rb")) {
        char line[512];
        while (std::fgets(line, sizeof(line), f)) {
          const char* start = line + std::strspn(line, " \t");
          const char* key = std::strstr(line, "ps5_save_logs");
          if (key && key == start && std::strstr(key, "false")) save_logs = false;
        }
        std::fclose(f);
      }
      if (save_logs) diagnostics = true, categories = "logging";
    }
#endif
    std::string diagnostics_error;
    if (!rex::diagnostics::Configure(diagnostics, categories, &diagnostics_error)) {
      std::fprintf(stderr, "diagnostics: %s\n", diagnostics_error.c_str());
#if REX_PLATFORM_PS4
      Ps4StartupLog("diagnostics setup failed: %s", diagnostics_error.c_str());
#endif
#if REX_PLATFORM_ANDROID
      // stderr is discarded on Android; without this the app just closes.
      __android_log_print(ANDROID_LOG_ERROR, "LibertyRecomp", "diagnostics: %s",
                          diagnostics_error.c_str());
#endif
      return EXIT_FAILURE;
    }
  }
  rex::InitLoggingEarly();

  int result;
  {
#if REX_PLATFORM_PS5 || REX_PLATFORM_PS4
    // SDL has no Sony console video driver: its dummy driver keeps windows and
    // events working; the picture goes to the TV through the console Vulkan
    // display path.
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "dummy");
#endif
    rex::ui::SDLWindowedAppContext app_context;
    if (!app_context.Initialize()) {
#if REX_PLATFORM_PS5
      Ps5EarlyFailure("SDL didn't start");
#endif
#if REX_PLATFORM_PS4
      Ps4StartupLog("SDL context initialization failed: %s", SDL_GetError());
#endif
      return EXIT_FAILURE;
    }

#if REX_PLATFORM_WIN32
    // Apartment-threaded COM for shell dialogs.
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) {
      return EXIT_FAILURE;
    }
#endif

    std::unique_ptr<rex::ui::WindowedApp> app = rex::ui::GetWindowedAppCreator()(app_context);

    // Match remaining positional args to the app's expected options.
    const auto& option_names = app->GetPositionalOptions();
    std::map<std::string, std::string> parsed;
    size_t count = std::min(remaining.size(), option_names.size());
    for (size_t i = 0; i < count; ++i) {
      parsed[option_names[i]] = remaining[i];
    }
    app->SetParsedArguments(std::move(parsed));

    const bool app_initialized = app->OnInitialize();
#if REX_PLATFORM_PS4
    if (!app_initialized) Ps4StartupLog("application OnInitialize returned false");
#endif
    result = app_initialized ? app_context.RunMainMessageLoop() : EXIT_FAILURE;
#if REX_PLATFORM_PS4
    if (result != EXIT_SUCCESS) Ps4StartupLog("application loop returned %d", result);
#endif
#if REX_PLATFORM_PS5
    // [ps5 port] Skip the teardown: guest threads can't be stopped reliably.
    rex::FlushLogging();
    std::_Exit(result);
#endif

    app->InvokeOnDestroy();
  }

#if REX_PLATFORM_WIN32
  CoUninitialize();
#endif

  return result;
}

#if REX_PLATFORM_PS4
void Ps4StartupLog(const char* fmt, ...) {
  char line[1024] = "[GTA4 PS4 startup] ";
  constexpr size_t prefix = sizeof("[GTA4 PS4 startup] ") - 1;
  va_list args;
  va_start(args, fmt);
  std::vsnprintf(line + prefix, sizeof(line) - prefix, fmt, args);
  va_end(args);
  size_t length = std::strlen(line);
  if (length + 1 < sizeof(line)) line[length++] = '\n', line[length] = '\0';
  sceKernelDebugOutText(0, line);
}

static void Ps4OrbisFatalLog(const char* fmt, va_list args) {
  char line[1024];
  int n = std::snprintf(line, sizeof(line), "[GTA4 PS4 fatal] ");
  if (n < 0 || static_cast<size_t>(n) >= sizeof(line)) return;
  std::vsnprintf(line + n, sizeof(line) - static_cast<size_t>(n) - 1, fmt, args);
  size_t length = std::strlen(line);
  if (length + 1 < sizeof(line)) line[length++] = '\n', line[length] = '\0';
  sceKernelDebugOutText(0, line);
}

// The compat layer's own reports (orbis_log): which pool its allocator ran out
// of, carve-outs taken or refused. Unregistered they went nowhere (LXXXIV).
// Formats into a stack buffer: it runs while malloc is failing.
static void Ps4OrbisLog(const char* fmt, va_list args) {
  char line[1024];
  int n = std::snprintf(line, sizeof(line), "[orbis] ");
  if (n < 0 || static_cast<size_t>(n) >= sizeof(line)) return;
  std::vsnprintf(line + n, sizeof(line) - static_cast<size_t>(n) - 1, fmt, args);
  size_t length = std::strlen(line);
  if (length + 1 < sizeof(line)) line[length++] = '\n', line[length] = '\0';
  sceKernelDebugOutText(0, line);
}

static void Ps4TerminateWithLog() {
  char text[768] = "Uncaught C++ exception";
  if (auto current = std::current_exception()) {
    try {
      std::rethrow_exception(current);
    } catch (const std::exception& e) {
      std::snprintf(text, sizeof(text), "Uncaught %s: %s", typeid(e).name(), e.what());
    } catch (...) {
      std::snprintf(text, sizeof(text), "Uncaught non-standard C++ exception");
    }
  }
  char line[800];
  std::snprintf(line, sizeof(line), "[GTA4 PS4] %s\n", text);
  sceKernelDebugOutText(0, line);
  void* frames[24]{};
  const int frame_count = backtrace(frames, 24);
  for (int i = 0; i < frame_count; ++i) {
    char frame[128];
    std::snprintf(frame, sizeof(frame), "[GTA4 PS4 terminate trace] #%02d %p\n", i,
                  frames[i]);
    sceKernelDebugOutText(0, frame);
  }
  if (FILE* f = std::fopen("/data/gta4-ps4-startup-error.log", "w")) {
    std::fprintf(f, "%s\n", text);
    std::fclose(f);
  }
  std::_Exit(EXIT_FAILURE);
}

// Install before normal C++ global constructors; the failure may happen before
// main is reached, which is too late for main() to replace the SDK handler.
__attribute__((constructor(101))) static void Ps4InstallEarlyTerminate() {
  sceKernelDebugOutText(0, "[GTA4 PS4] early startup\n");
  orbis_set_log(Ps4OrbisLog);
  orbis_set_log_fatal(Ps4OrbisFatalLog);
  std::set_terminate(Ps4TerminateWithLog);
}
#endif

#if REX_PLATFORM_WIN32
// Convert wide argv from CommandLineToArgvW to UTF-8 for cvar::Init.
std::vector<std::string> WideArgsToUtf8(int argc, wchar_t** wargv) {
  std::vector<std::string> args;
  args.reserve(static_cast<size_t>(argc));
  for (int i = 0; i < argc; ++i) {
    std::wstring wide(wargv[i]);
    if (wide.empty()) {
      args.emplace_back();
      continue;
    }
    int size = WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr,
                                   0, nullptr, nullptr);
    std::string utf8(static_cast<size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), utf8.data(), size,
                        nullptr, nullptr);
    args.push_back(std::move(utf8));
  }
  return args;
}
#endif

}  // namespace

#if REX_PLATFORM_WIN32

int WINAPI wWinMain(HINSTANCE hinstance, HINSTANCE hinstance_prev, LPWSTR command_line,
                    int show_cmd) {
  (void)hinstance;
  (void)hinstance_prev;
  (void)command_line;
  (void)show_cmd;

  int wargc = 0;
  wchar_t** wargv = CommandLineToArgvW(GetCommandLineW(), &wargc);
  auto utf8_args = WideArgsToUtf8(wargc, wargv);
  LocalFree(wargv);

  std::vector<char*> argv_ptrs;
  argv_ptrs.reserve(utf8_args.size());
  for (auto& s : utf8_args) {
    argv_ptrs.push_back(s.data());
  }
  return RunWindowedApp(static_cast<int>(argv_ptrs.size()), argv_ptrs.data());
}

#else

#if REX_PLATFORM_ANDROID
// Renames main to SDL_main, which SDLActivity resolves in libmain.so.
#include <SDL3/SDL_main.h>
#endif

#if REX_PLATFORM_PS5

// [ps5 port] Work in the app's folder (logs/, UserData/, Saves/ go there; the
// process starts elsewhere, often read-only), and show a notification so the
// player can tell the app started at all.
#include <cstring>
#include <sys/stat.h>
#include <unistd.h>
extern "C" int sceKernelSendNotificationRequest(int, void*, size_t, int);
extern "C" int sceSystemServiceLoadExec(const char* path, char* const argv[]);
static void Ps5Notify(const char* text) {
  struct {
    char unused[45];
    char message[3075];
  } request;
  std::memset(&request, 0, sizeof(request));
  std::strncpy(request.message, text, sizeof(request.message) - 1);
  sceKernelSendNotificationRequest(0, &request, sizeof(request), 0);
}

#include <SDL3/SDL_error.h>
namespace {
void Ps5EarlyFailure(const char* what) {
  char text[600];
  std::snprintf(text, sizeof(text), "%s: %s", what, SDL_GetError());
  Ps5Notify(text);
  // (the log file doesn't exist yet: the reason in logs/startup_error.log)
  mkdir("/app0/logs", 0777);
  if (FILE* f = std::fopen("/app0/logs/startup_error.log", "w")) {
    std::fprintf(f, "%s\n", text);
    std::fclose(f);
  }
}
}  // namespace

// An uncaught C++ exception ends in abort() with its message on stderr, which
// nobody sees on a PS5: put it in the log and on screen first.
#include <exception>
#include <typeinfo>
static void Ps5Terminate() {
  char text[600] = "Uncaught exception";
  if (auto current = std::current_exception()) {
    try {
      std::rethrow_exception(current);
    } catch (const std::exception& e) {
      std::snprintf(text, sizeof(text), "Uncaught %s: %s", typeid(e).name(), e.what());
    } catch (...) {
    }
  }
  REXLOG_ERROR("{}", text);
  Ps5Notify(text);
  sleep(2);  // (let the notification show)
  std::abort();
}

// Every 10 s: the progress counters (rex/ps5_diag.h), so a black screen's
// log shows which stage stopped moving.
#include <rex/chrono/clock.h>
#include <rex/frame_stats.h>
#include <sys/param.h>
#include <sys/cpuset.h>
#include <rex/ps5_diag.h>
#include <time.h>
#include <rex/system/kernel_state.h>
#include <rex/system/xmemory.h>
#include <spdlog/spdlog.h>
#include <chrono>
#include <thread>
REXCVAR_DEFINE_BOOL(ps5_cpu_sampler, true, "PS5",
                    "Sample where each thread spends its time (100 times a second) and log the "
                    "busiest code every 30 s");
// The sampling profiler's clock: from 30 s in, every 10 ms signal each thread
// once (rex/ps5_diag.h), and every 30 s log what they were doing.
static void Ps5Profiler() {
  std::this_thread::sleep_for(std::chrono::seconds(30));
  auto report_at = std::chrono::steady_clock::now() + std::chrono::seconds(30);
  while (REXCVAR_GET(ps5_cpu_sampler)) {
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    rex::ps5diag::ProfileTick();
    if (std::chrono::steady_clock::now() >= report_at) {
      rex::ps5diag::ProfileReport();
      report_at += std::chrono::seconds(30);
    }
  }
}
REXCVAR_DEFINE_BOOL(ps5_hang_reports, true, "PS5",
                    "When the game stops drawing for a few seconds, log where every thread is");
// A stall in play (no new frame for 300 ms after the game has been running):
// where every thread is while it lasts, at most once every 20 s.
static void Ps5HitchWatch() {
  using namespace rex::frame_stats;
  uint64_t sampled_at_frame = 0;
  int64_t last_sample_ns = 0;
  for (;;) {
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    // A thread crashed: the crash hook ends the game; if it hangs (flushing
    // the log behind a lock the crashed thread holds), this does. Nothing
    // else here then: logging could wait on that thread's heap lock.
    if (const uint64_t crashed = rex::ps5diag::crashed_at_ms.load(std::memory_order_acquire)) {
      if (rex::ps5diag::NowMs() - crashed > 5000) _exit(1);
      continue;
    }
    const uint64_t frames = g_presents.load(std::memory_order_acquire);
    const int64_t last = g_last_present_ns.load(std::memory_order_acquire), now = NowNs();
    if (frames < 900 || frames == sampled_at_frame || !last || now - last < 300000000 ||
        now - last_sample_ns < 20000000000ll || !REXCVAR_GET(ps5_hang_reports))
      continue;
    sampled_at_frame = frames;
    last_sample_ns = now;
    REXLOG_INFO("ps5 hitch: no new frame for {} ms after frame {}; where the threads are:",
                (now - last) / 1000000, frames);
    rex::ps5diag::SampleAllThreads();
  }
}
static void Ps5DiagMonitor() {
  using namespace rex::ps5diag;
  for (int tick = 1;; ++tick) {
    std::this_thread::sleep_for(std::chrono::seconds(10));
    if (tick == 1) {
      timespec res{};
      clock_getres(CLOCK_MONOTONIC, &res);
      REXLOG_INFO("ps5 diag: clock resolution {} ns, host tick frequency {} Hz", res.tv_nsec,
                  rex::chrono::Clock::QueryHostTickFrequency());
      // The CPUs this process may run on (the game's threads share them).
      cpuset_t mask;
      CPU_ZERO(&mask);
      const int rc = cpuset_getaffinity(CPU_LEVEL_WHICH, CPU_WHICH_PID, -1, sizeof(mask), &mask);
      std::string cpus;
      for (int c = 0; c < 64; ++c)
        if (CPU_ISSET(c, &mask)) cpus += (cpus.empty() ? "" : ",") + std::to_string(c);
      REXLOG_INFO("ps5 diag: {} CPUs online, this process runs on [{}] ({}), page size {}",
                  sysconf(_SC_NPROCESSORS_ONLN), cpus, rc, getpagesize());
    }
    // Game time against real time: the guest clock's seconds over these 10,
    // the game's own step for its last frame, and the frames shown.
    {
      static uint64_t last_guest = 0, last_presents = 0;
      static int64_t last_ns = 0;
      const uint64_t guest = rex::chrono::Clock::QueryGuestTickCount();
      const uint64_t presents = rex::frame_stats::g_presents.load();
      static uint64_t last_shown = 0;
      const uint64_t shown = rex::frame_stats::g_display_presents.load();
      const int64_t now_ns = rex::frame_stats::NowNs();
      float step = 0;
      if (auto* kernel = rex::system::kernel_state()) {
        constexpr uint32_t kGameplayTimeStep = 0x82C6C2AC;
        const uint32_t bits =
            rex::memory::load_and_swap<uint32_t>(kernel->memory()->TranslateVirtual(kGameplayTimeStep));
        std::memcpy(&step, &bits, sizeof(step));
      }
      using namespace rex::frame_stats;
      const uint64_t rec_us = g_recorder_us.exchange(0), rec_n = g_recorder_frames.exchange(0);
      const uint64_t rec_max = g_recorder_max_us.exchange(0), wait_us = g_handoff_wait_us.exchange(0);
      const uint64_t gpu_wait_us = g_gpu_wait_us.exchange(0);
      const uint64_t image_wait_us = g_output_image_wait_us.exchange(0);
      const uint64_t record_commands_us = g_record_commands_us.exchange(0);
      const uint64_t output_callback_us = g_output_callback_us.exchange(0);
      const uint64_t slot_wait_us = g_title_slot_wait_us.exchange(0), pacer_us = g_pacer_wait_us.exchange(0);
      const uint64_t guest_wait_us = uint64_t(double(g_title_guest_wait_ticks.exchange(0)) * 1e6 /
                                              double(rex::chrono::Clock::QueryHostTickFrequency()));
      const uint64_t main_wait_us = uint64_t(double(g_main_guest_wait_ticks.exchange(0)) * 1e6 /
                                             double(rex::chrono::Clock::QueryHostTickFrequency()));
      if (last_ns) {
        const double real = double(now_ns - last_ns) / 1e9;
        const double guest_s = double(guest - last_guest) / double(rex::chrono::Clock::guest_tick_frequency());
        const uint64_t frames = presents - last_presents;
        auto per_frame = [frames](uint64_t us) { return frames ? double(us) / 1000.0 / double(frames) : 0.0; };
        const double frame_ms = frames ? real * 1000.0 / double(frames) : 0.0;
        // The game's own work per frame is its frame time less its waits for
        // the renderer; the recorder's is its time less the frame limit's hold.
        REXLOG_INFO("ps5 timing: real {:.2f}s, guest clock {:.2f}s, game step {:.1f} ms, frame {:.1f} ms "
                    "(TV {:.1f} fps); "
                    "game {:.1f} ms of work (+{:.1f} waiting for the renderer, {:.1f} waiting on other "
                    "threads), game's main thread {:.1f} ms of work (+{:.1f} waiting), recorder {:.1f} ms (worst {:.1f}, "
                    "waiting for the GPU {:.1f}, for its output image {:.1f}; recording {:.1f}, the rest "
                    "of the output step {:.1f}), held for the frame limit "
                    "{:.1f} ms, worker waiting on the recorder {:.1f} ms",
                    real, guest_s, step * 1000.0, frame_ms, double(shown - last_shown) / real,
                    std::max(0.0, frame_ms - per_frame(slot_wait_us) - per_frame(guest_wait_us) -
                                      per_frame(pacer_us)),
                    per_frame(slot_wait_us), per_frame(guest_wait_us),
                    std::max(0.0, frame_ms - per_frame(main_wait_us)), per_frame(main_wait_us),
                    rec_n ? double(rec_us) / 1000.0 / double(rec_n) : 0.0, double(rec_max) / 1000.0,
                    rec_n ? double(gpu_wait_us) / 1000.0 / double(rec_n) : 0.0,
                    rec_n ? double(image_wait_us) / 1000.0 / double(rec_n) : 0.0,
                    rec_n ? double(record_commands_us) / 1000.0 / double(rec_n) : 0.0,
                    rec_n ? double(output_callback_us > record_commands_us ? output_callback_us - record_commands_us : 0) /
                                1000.0 / double(rec_n)
                          : 0.0,
                    per_frame(pacer_us),
                    per_frame(wait_us));
        const uint64_t kept = g_renderer_cpu_mask.load();
        const char* layout = kept == kOwnCoresLayout        ? "own cores, recycling near"
                             : kept == kOwnCoresApartLayout ? "own cores, recycling anywhere"
                             : kept == kFirstClusterCpus    ? "together"
                                                            : "anywhere";
        const bool lean = g_lean_capture.load();
        const bool prefetch = g_capture_prefetch.load();
        const bool main_core = IsOwnCoresLayout(kept) && g_main_core.load();
        REXLOG_INFO("ps5 cpus: game {:#x}, worker {:#x}, recorder {:#x} ({}{}{}; {} capture{}{})",
                    g_cpus_title.exchange(0), g_cpus_worker.exchange(0), g_cpus_recorder.exchange(0),
                    layout, main_core ? ", main thread on its own core" : "",
                    g_renderer_cpu_compare.load() ? ", comparing" : "",
                    lean ? "lean" : "classic", lean && !prefetch ? " without prefetch" : "",
                    g_lean_capture_compare.load() ? ", comparing" : "");
        // Game Thread Capture on Compare: lean's prefetching the other way for
        // the next 10 s.
        if (g_lean_capture_compare.load()) g_capture_prefetch.store(!prefetch);
        // Renderer Threads on Compare: the other layout for the next 10 s.
        uint64_t next = kept;
        if (g_renderer_cpu_compare.load()) {
          next = kept == kOwnCoresLayout ? kOwnCoresApartLayout : kOwnCoresLayout;
          g_renderer_cpu_mask.store(next);
        }
        // The game's other threads leave the renderer's cores (or get them
        // back), every 10 s so threads started since are moved too (a thread
        // already on its CPUs is left alone).
        static bool others_moved = false;
        if (IsOwnCoresLayout(next) || others_moved) {
          others_moved = IsOwnCoresLayout(next);
          rex::ps5diag::KeepOtherThreadsOn(RendererRoleMask(next, RendererRole::kOther),
                                           g_title_thread.load(), g_game_main_thread.load(),
                                           RendererRoleMask(next, RendererRole::kMain));
        }
      }
      last_guest = guest;
      last_presents = presents;
      last_shown = shown;
      last_ns = now_ns;
    }
    REXLOG_INFO(
        "ps5 diag {}s: faults {} (mmio {}, watch {}, unhandled {}), vblanks {}, interrupts {}, "
        "ring writes {}, ring batches {}",
        tick * 10, counters[kAccessViolations].load(), counters[kMmioAccesses].load(),
        counters[kWatchFaults].load(), counters[kUnhandledFaults].load(), counters[kVblanks].load(),
        counters[kInterrupts].load(), counters[kWritePointer].load(),
        counters[kPrimaryBuffers].load());
    // The game stopped presenting frames (the native renderer doesn't use the
    // GPU ring, so frames are what show it): guest threads stuck in one kernel
    // wait for over 5 s, and where every thread is. In play, threads waiting
    // on idle job queues are normal and not listed.
    static uint64_t last_presents_seen = 0, stuck_ticks = 0, samples = 0;
    const uint64_t presents_now = rex::frame_stats::g_presents.load();
    stuck_ticks = presents_now == last_presents_seen ? stuck_ticks + 1 : 0;
    last_presents_seen = presents_now;
    const uint64_t now = NowMs();
    for (WaitSlot& w : wait_slots) {
      if (!stuck_ticks) break;
      uint64_t since = w.since_ms.load(std::memory_order_acquire);
      if (since && since < now && now - since > 5000) {
        REXLOG_INFO("ps5 diag:   guest thread {:X} waiting {}s on {} {} handle {:08X}{} from game code {:08X}",
                    w.thread_id, (now - since) / 1000, w.count > 1 ? w.count : 1,
                    ObjectTypeName(w.object_type), w.handle, w.count > 1 ? " (first of several)" : "",
                    w.guest_lr);
        // its callers: each frame's back chain at 0(r1), the caller's LR
        // saved at -8 from the caller's frame (mflr r12; stw r12,-8(r1);
        // stwu ...) - read only where the guest memory is committed
        if (auto* kernel = rex::system::kernel_state(); kernel && w.guest_sp && w.guest_stack_lo) {
          auto* memory = kernel->memory();
          auto readable = [&](uint32_t a) {
            uint32_t protect = 0;
            auto* heap = memory->LookupHeap(a);
            return heap && heap->QueryProtect(a, &protect) && (protect & rex::memory::kMemoryProtectRead);
          };
          std::string callers;
          uint32_t sp = w.guest_sp;
          for (int i = 0; i < 8; ++i) {
            if (sp < w.guest_stack_lo || sp + 4 > w.guest_stack_hi || (sp & 3) || !readable(sp)) break;
            const uint32_t back = rex::memory::load_and_swap<uint32_t>(memory->TranslateVirtual(sp));
            if (back <= sp || back < w.guest_stack_lo + 8 || back > w.guest_stack_hi || !readable(back - 8)) break;
            callers += fmt::format(" < {:08X}",
                                   rex::memory::load_and_swap<uint32_t>(memory->TranslateVirtual(back - 8)));
            sp = back;
          }
          if (!callers.empty()) REXLOG_INFO("ps5 diag:     called from{}", callers);
        }
        if (const auto* cs = static_cast<const uint8_t*>(w.critical_section)) {
          auto be32 = [cs](int off) {
            return uint32_t(cs[off]) << 24 | uint32_t(cs[off + 1]) << 16 |
                   uint32_t(cs[off + 2]) << 8 | uint32_t(cs[off + 3]);
          };
          auto le32 = [cs](int off) {
            return uint32_t(cs[off]) | uint32_t(cs[off + 1]) << 8 | uint32_t(cs[off + 2]) << 16 |
                   uint32_t(cs[off + 3]) << 24;
          };
          std::string raw;
          for (int b = 0; b < 28; ++b) raw += fmt::format("{:02X}{}", cs[b], b % 4 == 3 ? " " : "");
          REXLOG_INFO("ps5 diag:     critical section {:08X} entered from {:08X}: lock count {}, recursion {}, "
                      "held by kthread {:08X}; initialized {}; bytes {}",
                      w.critical_section_guest, w.critical_section_lr, int32_t(le32(0x10)),
                      int32_t(be32(0x14)), be32(0x18),
                      CriticalSectionInitBy(w.critical_section_guest)
                          ? fmt::format("by game code {:08X}", CriticalSectionInitBy(w.critical_section_guest))
                          : std::string("never (by RtlInitializeCriticalSection)"),
                      raw);
        }
      }
    }
    if ((stuck_ticks == 3 || stuck_ticks == 6) && samples < 2 && REXCVAR_GET(ps5_hang_reports)) {
      ++samples;
      SampleAllThreads();
    }
  }
}

int main(int argc, char* argv[]) {
  chdir("/app0");
  rex::ps5diag::RegisterThread("main");
  // A thread that crashed (it would retry its faulting instruction forever,
  // behind a frozen loading screen): say so and close the game.
  // (It runs in the fault handler, maybe inside the allocator: no logging,
  // which allocates. The crash line is already at the end of the log file.)
  rex::ps5diag::crash_hook = [](const char*) {
    Ps5Notify("The game crashed - send /app0/logs to the developer");
    spdlog::apply_all([](const std::shared_ptr<spdlog::logger>& l) { l->flush(); });
    sleep(2);
    _exit(1);
  };
  // EXIT in the game's main menu: start the app again, into its hub.
  rex::ps5diag::title_exit_hook = [] {
    REXLOG_INFO("back to the hub (restarting the app)");
    spdlog::apply_all([](const std::shared_ptr<spdlog::logger>& l) { l->flush(); });
    char* args[] = {nullptr};
    const int rc = sceSystemServiceLoadExec("/app0/eboot.bin", args);
    REXLOG_ERROR("restarting failed ({:#x}) - closing", uint32_t(rc));
    spdlog::apply_all([](const std::shared_ptr<spdlog::logger>& l) { l->flush(); });
    _exit(0);
  };
  std::set_terminate(Ps5Terminate);
  std::thread(Ps5DiagMonitor).detach();
  std::thread(Ps5Profiler).detach();
  std::thread(Ps5HitchWatch).detach();
  int result = RunWindowedApp(argc, argv);
  if (result != 0) {
    Ps5Notify("Stopped with an error - see /app0/logs");
    sleep(2);  // (let the notification show)
  }
  // Leave without the C runtime's exit handlers (with the game's threads
  // still around, they end in a crash report).
  _exit(result);
}

#else

#if REX_PLATFORM_PS4
#include <chrono>
#include <cstring>
#include <thread>
#include <rex/frame_stats.h>
#include <rex/ps5_diag.h>
namespace rex::ui::vulkan {
uint32_t Ps4VulkanQueueOwner(int64_t* since_ns, uintptr_t* caller);  // (vulkan_device.cpp)
}
REXCVAR_DEFINE_BOOL(ps4_cpu_sampler, true, "PS4",
                    "Sample where each thread spends its time (100 times a second) and log the "
                    "busiest code every 30 s");
// [ps4 slim] The freezes (logs 011/012: 200+ frames over 100 ms, most of them
// the main thread waiting on the game's other threads) are spikes the 30 s
// profile averages away: while one lasts, where every thread is.
namespace rex::ps5diag {
extern std::atomic<uint32_t> g_benchmark_toggles;
extern std::atomic<bool> g_auto_bench_active;
extern std::atomic<int32_t> g_auto_bench_stick;
extern std::atomic<uint64_t> g_audio_gaps_total, g_audio_silent_frames_total;
}  // namespace rex::ps5diag
REXCVAR_DEFINE_BOOL(ps4_main_stack_on_freeze, false, "PS4",
                    "When no frame came for 300 ms, the main thread's stack (twice, 150 ms apart; "
                    "30 at most, 5 s apart)");
REXCVAR_DEFINE_BOOL(ps4_slow_frame_report, false, "PS4",
                    "Per slow frame (150 ms or more between presents): where every thread was "
                    "during it, from the CPU sampler (ps4_cpu_sampler); 80 at most, 2 s apart");
REXCVAR_DEFINE_INT32(ps4_freeze_snapshot_ms, 150, "PS4",
                     "ps4_freeze_snapshots: how long without a frame before the first snapshot (ms)")
    .range(100, 5000);
REXCVAR_DEFINE_BOOL(ps4_auto_bench, true, "PS4",
                    "Slim test 18b: L3 + R3 starts an automatic benchmark: the camera turns by "
                    "itself and test 18's rewrites alternate on (A) and off (B) every minute");
REXCVAR_DEFINE_INT32(ps4_auto_bench_minutes, 8, "PS4",
                     "Slim test 18b: length of the automatic benchmark in one-minute windows");
REXCVAR_DEFINE_INT32(ps4_auto_bench_stick, 12000, "PS4",
                     "Slim test 18b: right stick X the automatic benchmark turns the camera with "
                     "(0-32767; negative turns the other way)");
REXCVAR_DEFINE_BOOL(ps4_ab_test, false, "PS4",
                    "Slim test 18: each game start alternates variant A (odd starts: test 18's "
                    "rewrites on) and B (even: all of them off); the count is kept in "
                    "/data/LibertyRecomp/ps4_ab_count18.txt");
REXCVAR_DEFINE_BOOL(ps4_global_lock_spin, false, "PS4",
                    "The global critical region's lock spins, yields, naps (the PS5 way) instead "
                    "of libkernel's pthread mutex");
REXCVAR_DEFINE_BOOL(ps4_short_waits, false, "PS4",
                    "Lock waiters (global lock, malloc) yield instead of a ~1 ms PS4 nap "
                    "(with ps4_ab_test: variant B only)");
REXCVAR_DEFINE_BOOL(ps4_freeze_snapshots, false, "PS4",
                    "When no frame came for 150 ms, log every thread's stack (twice per freeze "
                    "at most, at most every 10 s)");
// The PS5 port's sampling profiler (rex/ps5_diag.h): from 30 s in, signal each
// registered thread every 10 ms, and log what they were doing every 30 s.
// Every 10 s it also logs the fault and GPU counters' growth (a write-watch or
// MMIO fault costs a signal round trip here). Breadcrumbs go to klog too.
namespace rex::system {
void Ps4ReportGuestWaits(double seconds);
}

static void Ps4Profiler() {
  using namespace rex::ps5diag;
  sceKernelDebugOutText(0, "[PS4 prof] thread started\n");
  std::this_thread::sleep_for(std::chrono::seconds(30));
  sceKernelDebugOutText(0, "[PS4 prof] sampling\n");
  auto now = std::chrono::steady_clock::now();
  auto report_at = now + std::chrono::seconds(30);
  auto counters_at = now + std::chrono::seconds(10);
  uint64_t last[kCount] = {};
  bool first_tick = true;
  // (The loop also runs the 10 s reports and the audio core layout, so it
  // keeps going with the sampler off; only the sampling stops.)
  while (true) {
    const bool sampling = REXCVAR_GET(ps4_cpu_sampler);
    std::this_thread::sleep_for(std::chrono::milliseconds(sampling ? 10 : 100));
    if (sampling) ProfileTick();
    if (sampling && REXCVAR_GET(ps4_slow_frame_report)) {
      // [ps4 slim] Per slow frame (>= 150 ms between presents): where every
      // thread was during it, from the profiler's samples.
      static uint64_t seen_frames = 0, last_present_ms = 0, last_report_ms = 0;
      static uint32_t reports = 0;
      const uint64_t frames = rex::frame_stats::g_presents.load(std::memory_order_acquire);
      const uint64_t now = rex::ps5diag::NowMs();
      if (frames != seen_frames) {
        if (seen_frames > 900 && last_present_ms && now - last_present_ms >= 150 && reports < 80 &&
            now - last_report_ms >= 2000) {
          ++reports;
          last_report_ms = now;
          rex::ps5diag::ProfileSlowFrame(last_present_ms, now, frames);
        }
        seen_frames = frames;
        last_present_ms = now;
      }
    }
    {
      // [ps4 slim] Benchmark: L3 + R3 held a second starts a measurement,
      // again stops it; then one summary line ("ps4 benchmark") for exactly
      // that stretch, so tests can be compared on the same route.
      static uint32_t seen_toggles = 0;
      static bool running = false;
      static uint32_t number = 0;
      static uint64_t start_frames = 0, last_frames = 0, second_frames = 0;
      static int64_t start_ns = 0, last_change_ns = 0, second_start_ns = 0;
      static uint32_t over100 = 0, over300 = 0;
      static int64_t max_gap_ns = 0;
      static double worst_second_fps = 1e9;
      static uint64_t start_gaps = 0, start_silent = 0;
      // [ps4 slim 18b] Automatic benchmark state.
      static bool auto_mode = false;
      static int auto_window = 0;
      static int64_t auto_window_start_ns = 0, auto_count_start_ns = 0;
      static uint64_t auto_count_start_frames = 0;
      static uint32_t auto_count_start_over100 = 0;
      static uint64_t auto_count_start_silent = 0;
      static double auto_silence[2] = {0, 0};
      static double auto_fps_sum[2] = {0, 0};
      static int auto_windows[2] = {0, 0};
      static uint32_t auto_hitches[2] = {0, 0};
      bool auto_stop_now = false;
      // [ps4 slim 17] A/B per game start (the route is ridden once per start).
      static int variant = -1;  // -1: not chosen, 0: A, 1: B
      if (variant < 0) {
        variant = 0;
        if (REXCVAR_GET(ps4_ab_test)) {
          const char* path = "/data/LibertyRecomp/ps4_ab_count18.txt";
          unsigned count = 0;
          if (FILE* f = std::fopen(path, "r")) {
            if (std::fscanf(f, "%u", &count) != 1) count = 0;
            std::fclose(f);
          }
          ++count;
          if (FILE* f = std::fopen(path, "w")) {
            std::fprintf(f, "%u\n", count);
            std::fclose(f);
          }
          variant = (count % 2) == 0 ? 1 : 0;
          REXLOG_WARN("ps4 A/B: game start {} -> variant {}", count, variant ? "B" : "A");
        }
        // [ps4 slim 19] Test 18's rewrites stay on (each has its own cvar); the
        // A/B variant now switches test 19: the game's Sleep(0) yields (A) or naps (B).
        rex::frame_stats::g_ps4_t18.store(true, std::memory_order_relaxed);
        rex::frame_stats::g_ps4_ab_a.store(variant == 0, std::memory_order_relaxed);
        REXLOG_WARN("ps4 test 26 Sleep(0): {}", variant == 0 ? "audio wake-up, polling time A (variant A)"
                                                             : "always yield (variant B)");
        const bool short_waits = REXCVAR_GET(ps4_short_waits);
        rex::thread::g_ps4_short_waits.store(short_waits, std::memory_order_relaxed);
        REXLOG_WARN("ps4 short waits: {}", short_waits ? "yield" : "1 ms naps");
      }
      {
        const bool want = REXCVAR_GET(ps4_global_lock_spin);
        static int applied = -1;
        if (applied != int(want)) {
          applied = int(want);
          rex::thread::SetPs4GlobalLockMode(want ? 1 : 0);
          REXLOG_WARN("ps4 global lock: {}", want ? "spin (PS5 way)" : "pthread mutex");
        }
      }
      const uint32_t toggles = rex::ps5diag::g_benchmark_toggles.load(std::memory_order_acquire);
      const uint64_t frames = rex::frame_stats::g_presents.load(std::memory_order_acquire);
      const int64_t now_ns = rex::frame_stats::NowNs();
      if (running && auto_mode) {
        // [ps4 slim 18b] Windows of 60 s; the first 10 s of each settle (the
        // core layout follows the switch within 10 s).
        const int64_t in_window = now_ns - auto_window_start_ns;
        if (!auto_count_start_ns && in_window >= 10000000000ll) {
          auto_count_start_ns = now_ns;
          auto_count_start_frames = frames;
          auto_count_start_over100 = over100;
          auto_count_start_silent =
              rex::ps5diag::g_audio_silent_frames_total.load(std::memory_order_relaxed);
        }
        if (in_window >= 60000000000ll) {
          const int v = auto_window % 2;  // 0: A, 1: B
          const double secs = auto_count_start_ns ? double(now_ns - auto_count_start_ns) / 1e9 : 0;
          const double wfps = secs > 0 ? double(frames - auto_count_start_frames) / secs : 0.0;
          const uint32_t whitches = over100 - auto_count_start_over100;
          auto_fps_sum[v] += wfps;
          auto_windows[v] += 1;
          auto_hitches[v] += whitches;
          const double wsilence =
              auto_count_start_ns
                  ? double(rex::ps5diag::g_audio_silent_frames_total.load(std::memory_order_relaxed) -
                           auto_count_start_silent) * 256.0 / 48000.0
                  : 0.0;
          auto_silence[v] += wsilence;
          REXLOG_WARN("ps4 auto bench window {} ({}): {:.1f} FPS over {:.0f} s, {} hitches over "
                      "100 ms, {:.1f} s of audio silence",
                      auto_window + 1, v ? "B" : "A", wfps, secs, whitches, wsilence);
          ++auto_window;
          auto_window_start_ns = now_ns;
          auto_count_start_ns = 0;
          if (auto_window >= std::max(2, int(REXCVAR_GET(ps4_auto_bench_minutes)))) {
            auto_stop_now = true;
          } else {
            rex::frame_stats::g_ps4_ab_a.store(auto_window % 2 == 0, std::memory_order_relaxed);
          }
        }
      }
      if (toggles != seen_toggles || auto_stop_now) {
        seen_toggles = toggles;
        if (!running) {
          running = true;
          ++number;
          start_frames = last_frames = second_frames = frames;
          start_ns = last_change_ns = second_start_ns = now_ns;
          over100 = over300 = 0;
          max_gap_ns = 0;
          worst_second_fps = 1e9;
          start_gaps = rex::ps5diag::g_audio_gaps_total.load(std::memory_order_relaxed);
          start_silent = rex::ps5diag::g_audio_silent_frames_total.load(std::memory_order_relaxed);
          if (REXCVAR_GET(ps4_auto_bench)) {
            auto_mode = true;
            auto_window = 0;
            auto_window_start_ns = now_ns;
            auto_count_start_ns = 0;
            for (auto& sum : auto_fps_sum) sum = 0.0;
            for (auto& n : auto_windows) n = 0;
            for (auto& h : auto_hitches) h = 0;
            for (auto& a : auto_silence) a = 0.0;
            rex::frame_stats::g_ps4_ab_a.store(true, std::memory_order_relaxed);
            rex::ps5diag::g_auto_bench_stick.store(REXCVAR_GET(ps4_auto_bench_stick),
                                                   std::memory_order_relaxed);
            rex::ps5diag::g_auto_bench_active.store(true, std::memory_order_relaxed);
            REXLOG_WARN("ps4 auto bench: start, {} one-minute windows, A first (the first 10 s of "
                        "each window are not counted)",
                        REXCVAR_GET(ps4_auto_bench_minutes));
          }
          REXLOG_WARN("ps4 benchmark {}: started at frame {}; variant {} (global lock: {})", number,
                      frames,
                      REXCVAR_GET(ps4_ab_test) ? (variant == 1 ? "B" : "A") : "-",
                      rex::thread::global_critical_region::mutex().mode.load() ? "spin" : "pthread mutex");
        } else {
          running = false;
          const double seconds = double(now_ns - start_ns) / 1e9;
          const double fps = seconds > 0 ? double(frames - start_frames) / seconds : 0.0;
          const uint64_t gaps =
              rex::ps5diag::g_audio_gaps_total.load(std::memory_order_relaxed) - start_gaps;
          const uint64_t silent =
              rex::ps5diag::g_audio_silent_frames_total.load(std::memory_order_relaxed) - start_silent;
          REXLOG_WARN(
              "ps4 benchmark {}{}: {:.0f} s, {} frames, {:.1f} FPS average, worst second {:.0f} FPS; "
              "hitches {} over 100 ms ({:.1f} per minute), {} over 300 ms, longest {:.0f} ms; "
              "audio {} gaps, {:.1f} s of silence",
              number, REXCVAR_GET(ps4_ab_test) ? (variant == 1 ? " (variant B)" : " (variant A)") : "", seconds, frames - start_frames, fps,
              worst_second_fps > 1e8 ? fps : worst_second_fps, over100,
              seconds > 0 ? over100 * 60.0 / seconds : 0.0, over300, max_gap_ns / 1e6, gaps,
              double(silent) * 256.0 / 48000.0);
          if (auto_mode) {
            auto_mode = false;
            rex::ps5diag::g_auto_bench_active.store(false, std::memory_order_relaxed);
            rex::frame_stats::g_ps4_ab_a.store(variant == 0, std::memory_order_relaxed);
            const double a = auto_windows[0] ? auto_fps_sum[0] / auto_windows[0] : 0.0;
            const double b = auto_windows[1] ? auto_fps_sum[1] / auto_windows[1] : 0.0;
            REXLOG_WARN("ps4 auto bench result: A (audio wake-up, ps4_audio_kick_hot_us) {:.1f} FPS over {} windows, {} "
                        "hitches, {:.1f} s silence; B (ps4_audio_kick_hot_us_b, 0 = all yield) {:.1f} FPS over {} windows, {} "
                        "hitches, {:.1f} s silence; A - B = {:+.1f} FPS ({}){}",
                        a, auto_windows[0], auto_hitches[0], auto_silence[0], b, auto_windows[1],
                        auto_hitches[1], auto_silence[1],
                        a - b, b > 0 ? fmt::format("{:+.0f}%", (a / b - 1.0) * 100.0) : "-",
                        auto_stop_now ? "" : " (stopped early by L3 + R3)");
          }
        }
      }
      if (running) {
        // An interim line every 30 s, so a stop that never comes loses nothing.
        static int64_t last_interim_ns = 0;
        if (now_ns - std::max(start_ns, last_interim_ns) >= 30000000000ll) {
          last_interim_ns = now_ns;
          const double seconds = double(now_ns - start_ns) / 1e9;
          REXLOG_WARN(
              "ps4 benchmark {} (so far): {:.0f} s, {:.1f} FPS average, worst second {:.0f} FPS; "
              "hitches {} over 100 ms, {} over 300 ms, longest {:.0f} ms; audio {:.1f} s of silence",
              number, seconds, double(frames - start_frames) / seconds,
              worst_second_fps > 1e8 ? 0.0 : worst_second_fps, over100, over300, max_gap_ns / 1e6,
              double(rex::ps5diag::g_audio_silent_frames_total.load(std::memory_order_relaxed) -
                     start_silent) * 256.0 / 48000.0);
        }
        if (frames != last_frames) {
          const int64_t gap = now_ns - last_change_ns;
          if (frames - last_frames == 1) {
            if (gap >= 100000000) ++over100;
            if (gap >= 300000000) ++over300;
            max_gap_ns = std::max(max_gap_ns, gap);
          }
          last_frames = frames;
          last_change_ns = now_ns;
        }
        if (now_ns - second_start_ns >= 1000000000) {
          const double second_fps =
              double(frames - second_frames) * 1e9 / double(now_ns - second_start_ns);
          worst_second_fps = std::min(worst_second_fps, second_fps);
          second_frames = frames;
          second_start_ns = now_ns;
        }
      }
    }
    if (REXCVAR_GET(ps4_main_stack_on_freeze)) {
      // [ps4 slim] Log 015's 1.8 s freeze: the main thread outside the game
      // code the whole time. Its stack once no frame came for 300 ms.
      static uint64_t sampled_frame = 0;
      static int64_t last_sample_ns = 0;
      static uint32_t samples = 0;
      const uint64_t frames = rex::frame_stats::g_presents.load(std::memory_order_acquire);
      const int64_t last_ns = rex::frame_stats::g_last_present_ns.load(std::memory_order_acquire);
      const int64_t now_ns = rex::frame_stats::NowNs();
      if (frames > 900 && last_ns && now_ns - last_ns >= 300000000 && frames != sampled_frame &&
          samples < 30 && now_ns - last_sample_ns >= 5000000000ll) {
        sampled_frame = frames;
        last_sample_ns = now_ns;
        ++samples;
        REXLOG_WARN("ps4 main stuck: no new frame for {} ms after frame {}",
                    (now_ns - last_ns) / 1000000, frames);
        rex::ps5diag::SampleThreadStacks(
            rex::frame_stats::g_game_main_thread.load(std::memory_order_relaxed), "main-stuck", 2,
            150);
      }
    }
    {
      // [ps4 slim 26] The UI thread stuck in one step of a paint for over a
      // second: which step, once when noticed and once when it ends.
      static const char* stalled_stage = nullptr;
      static int64_t stalled_since_ns = 0;
      const char* stage = rex::frame_stats::g_ps4_ui_stage.load(std::memory_order_relaxed);
      const int64_t stage_ns = rex::frame_stats::g_ps4_ui_stage_ns.load(std::memory_order_relaxed);
      const int64_t now_ns = rex::frame_stats::NowNs();
      if (stalled_stage && stage_ns != stalled_since_ns) {
        REXLOG_WARN("ps4 ui stall: '{}' ended after {} ms; game frames kept coming: {}",
                    stalled_stage, (stage_ns - stalled_since_ns) / 1000000,
                    now_ns - rex::frame_stats::g_last_present_ns.load(std::memory_order_acquire) <
                            300000000 ? "yes" : "no");
        stalled_stage = nullptr;
      }
      if (!stalled_stage && stage && stage_ns && now_ns - stage_ns >= 1000000000) {
        stalled_stage = stage;
        stalled_since_ns = stage_ns;
        int64_t held_ns = 0;
        uintptr_t caller = 0;
        const uint32_t owner = rex::ui::vulkan::Ps4VulkanQueueOwner(&held_ns, &caller);
        REXLOG_WARN("ps4 ui stall: the UI thread has been in '{}' for {} ms; Vulkan queue holder "
                    "tid {} for {} ms (0 = free)",
                    stage, (now_ns - stage_ns) / 1000000, owner, held_ns / 1000000);
      }
    }
    if (REXCVAR_GET(ps4_freeze_snapshots)) {
      using namespace rex::frame_stats;
      static uint64_t frozen_frame = 0;
      static int snapshots_this_freeze = 0;
      static int64_t last_snapshot_ns = 0;
      static uint32_t freezes_logged = 0;
      const uint64_t frames = g_presents.load(std::memory_order_acquire);
      const int64_t last_ns = g_last_present_ns.load(std::memory_order_acquire), now_ns = NowNs();
      const int64_t gap_ms = last_ns ? (now_ns - last_ns) / 1000000 : 0;
      if (frames != frozen_frame) snapshots_this_freeze = 0;
      // first at 150 ms, a second one if it still lasts at 450 ms
      const int64_t first_ms = REXCVAR_GET(ps4_freeze_snapshot_ms);
      const int64_t due_ms = snapshots_this_freeze == 0 ? first_ms : first_ms + 300;
      if (frames > 900 && gap_ms >= due_ms && snapshots_this_freeze < 2 && freezes_logged < 24 &&
          (snapshots_this_freeze == 1 || now_ns - last_snapshot_ns > 10000000000ll)) {
        if (snapshots_this_freeze == 0) ++freezes_logged;
        frozen_frame = frames;
        ++snapshots_this_freeze;
        last_snapshot_ns = now_ns;
        REXLOG_WARN("ps4 freeze: no new frame for {} ms after frame {} (freeze {}, snapshot {}):",
                    gap_ms, frames, freezes_logged, snapshots_this_freeze);
        {
          // [ps4 slim 19] Who holds the Vulkan queue (log 030: the recorder
          // waited for it, and the holder was not among the sampled threads).
          int64_t held_ns = 0;
          uintptr_t caller = 0;
          const uint32_t owner = rex::ui::vulkan::Ps4VulkanQueueOwner(&held_ns, &caller);
          REXLOG_WARN("ps4 freeze: Vulkan queue {} (this reporting thread is tid {})",
                      owner ? fmt::format("held by tid {} for {} ms, taken at {:X}", owner,
                                          held_ns / 1000000, uint64_t(caller))
                            : std::string("free"),
                      scePthreadGetthreadid());
        }
        SampleAllThreads();
        REXLOG_WARN("ps4 freeze: snapshot done after {} ms", (NowNs() - now_ns) / 1000000);
      }
    }
    if (first_tick) {
      first_tick = false;
      sceKernelDebugOutText(0, "[PS4 prof] first tick done\n");
    }
    now = std::chrono::steady_clock::now();
    if (now >= counters_at) {
      counters_at += std::chrono::seconds(10);
      uint64_t value[kCount];
      for (int i = 0; i < kCount; ++i) value[i] = counters[i].load(std::memory_order_relaxed);
      char line[256];
      std::snprintf(line, sizeof(line),
                    "ps4 counters (10 s): faults=%llu mmio=%llu watch=%llu unhandled=%llu "
                    "vblanks=%llu interrupts=%llu write-pointer=%llu batches=%llu",
                    (unsigned long long)(value[kAccessViolations] - last[kAccessViolations]),
                    (unsigned long long)(value[kMmioAccesses] - last[kMmioAccesses]),
                    (unsigned long long)(value[kWatchFaults] - last[kWatchFaults]),
                    (unsigned long long)(value[kUnhandledFaults] - last[kUnhandledFaults]),
                    (unsigned long long)(value[kVblanks] - last[kVblanks]),
                    (unsigned long long)(value[kInterrupts] - last[kInterrupts]),
                    (unsigned long long)(value[kWritePointer] - last[kWritePointer]),
                    (unsigned long long)(value[kPrimaryBuffers] - last[kPrimaryBuffers]));
      std::memcpy(last, value, sizeof(last));
      REXLOG_WARN("{}", line);
      rex::system::Ps4ReportGuestWaits(10.0);
      rex::ps5diag::ApplyPs4AudioCoreLayout();
      std::strncat(line, "\n", sizeof(line) - std::strlen(line) - 1);
      sceKernelDebugOutText(0, line);
    }
    if (now >= report_at && sampling) {
      sceKernelDebugOutText(0, "[PS4 prof] report begin\n");
      ProfileReport();
      // [ps4 slim] Where the game's mixing thread is when it is in no game code
      // (10-15% of it on the Slim while the sound falls behind): full stacks.
      rex::ps5diag::SampleThreadStacks(
          rex::frame_stats::g_audio_mix_thread.load(std::memory_order_relaxed), "audio-mix", 16, 3);
      sceKernelDebugOutText(0, "[PS4 prof] report end\n");
      report_at += std::chrono::seconds(30);
    }
  }
}
#endif

int main(int argc, char* argv[]) {
#if REX_PLATFORM_PS4
  sceKernelDebugOutText(0, "[GTA4 PS4] main entered\n");
  orbis_set_log_fatal(Ps4OrbisFatalLog);
  std::set_terminate(Ps4TerminateWithLog);
  std::thread(Ps4Profiler).detach();
  rex::ps5diag::RegisterThreadForSnapshots("ui");
#endif
  const int result = RunWindowedApp(argc, argv);
#if REX_PLATFORM_PS4
  rex::diagnostics::gpu_flight::Dump("ps4-app-main-exit");
  Ps4StartupLog("main returning %d", result);
#endif
  return result;
}
#endif  // REX_PLATFORM_PS5

#endif
