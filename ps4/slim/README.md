# PS4 Slim experiments (branch `slim-audio`)

Work on running this port on a base PS4 / PS4 Slim (Jaguar at 1.6 GHz instead
of the Pro's 2.13 GHz), November 2026. Built from `ps4-port` at `d73f8f5`.

## What is in this branch

| Change | Files | Status |
|---|---|---|
| `native-slim.toml` read before `native.toml` (a separate test install can sit next to the official one) | `src/gta4_app.h` | in use |
| `gta4_frame_limit` accepts 20 | `src/gta4_app.cpp` | in use |
| Native reverb, `sub_82935BD0` (8 combs + 4 allpasses per channel) | `src/gta4_audio_reverb.*` | in use, ~2x faster on the Slim |
| Native per-channel biquad, `sub_82936CE0` (4 channels at a time, SSE2) | `src/gta4_audio_biquad.cpp` | in use, ~1.3x faster on the Slim |
| Native two-filter EQ, `sub_829321A0` (states in registers) | `src/gta4_audio_shelf.cpp` | test 4: no gain on the Slim (latency-bound chain); test 5: plain products and sums in single precision (provably the same results), 1.48x on the host |
| Audio worker off the mixer's core: `ps4_audio_worker_cores` (default 0 = unchanged) | `src/core/ps5_diag.cpp` | test 5, set to 95 (cores 0-4, 6) with `ps4_audio_thread_priority = 448` in `native-slim.toml` |
| Full stacks of the mixing thread (16 samples every 30 s while `ps4_cpu_sampler` is on, `ps4 stack sample: audio-mix`) | `src/ui/windowed_app_main_sdl.cpp` | test 5, diagnostic |
| Resampler gather loop, `sub_821B0310` | `shelved/` | identical but slower on the host: not built |
| Slim settings (draw distance, densities 0.35, 20 FPS cap, 256 ms audio buffer, reflections every 4 frames, sun shadows every 3) | `native-slim.toml` | used on the console |

Every native function does the generated code's floating-point operations in
the same order with the same instructions, checks first that the guest ranges
it writes don't overlap anything it reads (else the generated function runs),
and logs `gta4 native <name>: N calls native, M by the generated code`. In the
Slim session of 30 Nov (5 million EQ calls) the generated code never had to run.

## Comparison harnesses (`tests/`)

Each runs the generated function and the native one on two copies of a 4 GB
guest space with identical random state (denormals, infinities, NaNs, odd
alignments, small lengths, deliberate aliasing) and compares memory, `r1`, `r3`:

- reverb: 5,576 native cases, bit-identical; aliasing cases refused
- biquad, EQ: bit-identical except NaN sign/payload where both sides are NaN

Build on the host (x86-64 Linux, LLVM 19), with the generated functions
extracted by `tests/extract.sh.txt`:

```
R=glue/rexglue-sdk-main
FL="-std=gnu++23 -O3 -march=btver2 -mno-avx -msse4.1 -DREX_FUSED_VMADDFP=1 \
    -DSPDLOG_FMT_EXTERNAL -DFMT_HEADER_ONLY -DSPDLOG_HEADER_ONLY -DGTA4_AUDIO_HARNESS=1 \
    -I<dir with orig*.inc> -I$R/gta4-recomp/src -I$R/gta4-recomp/generated -I$R/include \
    -I<build>/glue/rexglue-sdk/include -I$R/thirdparty/simde \
    -I$R/thirdparty/fmt/include -I$R/thirdparty/spdlog/include"
clang++ $FL tests/harness_biquad.cpp $R/gta4-recomp/src/gta4_audio_biquad.cpp -o hbq && ./hbq 3000
```

Test 5 result (log 007): mixer 5.4-6.7 ms per frame in cutscenes (test 4: 7.5-9.5 in
heavier scenes), EQ 12% -> 10% of the mixer. Stack samples of the mixing thread
(144): 21% in a guest wait for its next request (condition variable, i.e. asleep
and woken), 12% spinning on guest spinlocks shared with the game's audio update
thread, the rest in the mixing code. Test 6: `ps4_audio_mix_wait_spin_us = 6000`
lets the mixer watch for its request instead of sleeping (its own core); `ps4_xma_decoder_pool_ready = 10` (3 ready decoders per format missed 14% of the requests, each miss opening one on the mixing thread).

## Measurements on the Slim (logs of 29-30 Nov 2026)

- Frame rate with the 20 cap: ~19 average, dips to ~17 at 1500-1900 draws per
  frame (busy streets, cutscenes): the render side.
- Audio: the game's mixer needs ~2.5 ms per 5.33 ms sound frame in quiet
  play but 6-10 ms in cutscenes and busy scenes, so the sound runs at 55-85%
  speed (robotic, slow voices; cutscenes skip, since they follow the audio
  clock). A bigger buffer (`ps5_audio_frames = 48`) cannot help a sustained
  deficit.
- Mixer thread profile (cutscenes, before the native filters): ramped mix
  `sub_82199BC8` 20% (already native, its loop is the cost), reverb 13%, EQ 12%,
  `sub_821997F8` 8%, biquad 8%, `sub_82934F00` (compressor, uses vlogefp /
  vexptefp) 6%, resampler `sub_821B0310` 6%, XMA decoding ~4%.
- The mixer thread spends 10-15% of its time outside game code and libraries
  in the slow stretches. Lead: while behind it still waits ~0.75 ms a frame
  in guest waits for its next request (~1 s of 10 s): the worker that sends it
  shares the audio core, so every hand-over is two thread switches plus the
  waiting side's 40 us spin on the core the other needs. Test 5 moves the
  worker off that core.

## Open ideas

1. Find the 10-15% outside game code (`ps5diag::SampleThreadStacks` on the
   mixing thread).
2. EQ: single-precision mul/add where the double rounding is provably
   innocuous, to shorten the chain (~1.3x?).
3. Fewer simultaneous voices on the Slim (changes the sound).
4. GPS route: the radar is not drawn in this port (README "Known gaps").

## Packaging a test build

`tools/build-local.sh.txt` is `ps4/build-clean.sh` with the zlib download
replaced by local headers. The test packages use title ID `LBTY00002` and their
own content ID (edited with `tools/sfo_edit.py`) so they install next to the
official `LBTY00001`.

## Slim test 7

- `ps4_guest_raised_priority = 640`: the game's above-normal threads (job workers) run above the renderer; most hitches in logs 009/010 were the main thread waiting on them (event 82A1300C).
- `gta4_dynamic_draw_distance = true` (min 0.75): the controller now targets the frame limit (20) instead of 30: it drops after two windows under 18 FPS and recovers at ≥19. `gta4_fps_guard = 0`.
- `ps4_radar_trace = true`: light radar/GPS log (radar-phase draws plus the section emitters' calls, bounded, no guest memory reads), to find why the GPS route isn't drawn.

## Slim test 8

Log 011 (test 7): the guest priority boost made hitches 3-4x more frequent and the dynamic draw distance caused pop-in; both off.
Log 012: ~70% of long freezes are the main thread waiting on its own threads; the guest render thread (port command capture) is only ~26% busy on average, so the freezes are spikes.
- `ps4_freeze_snapshots = true`: when no frame came for 150 ms, every thread's stack (twice per freeze, every 10 s at most).
- Pipeline cache load/save now logged as warnings on PS4.
- Flicker test (video: shadows jump, dark patches): `gta4_native_shadow_interval = 1` (was 3), reflections every 2 (was 4).
- `ps4_audio_mix_wait_spin_us = 3000` (was 6000; the mixer busy-wait took ~12% of a core).

## Slim test 9

Log 013 freeze snapshots (24 freezes, ~150 ms each): in 16 the game's render thread was converting draw commands while the main thread waited; recorder and worker idle. Audio: ~1800 of 1875 frames per 10 s (constant ~4% mixer deficit). Remaining mixer hot spots are already native (ramped mix), shelved (resampler) or scalar control code.
- `ps4_renderer_priority = 600`: main, game render thread, worker and recorder above the job threads (opposite of test 7).
- `ps4_other_cores = 94` (0x5E): job threads off core 0.
- `gta4_native_shadow_min_indices = 300` (was 1000). Shadow map size stays 256 (512 ran out of GPU memory).

## Slim test 10 (settings only)

Log 014 (test 9): 290 hitches >100 ms in 8.5 min (013: 234 in 8 min), 14 over 300 ms (013: 6); main waited 2136 ms/10 s on its helpers (013: 786). Job threads off core 0 starved them: `ps4_other_cores = 0`. Renderer priority stays 600. Blurry until close = LOD from draw distance 0.35 (texture memory 175/384 MB, no pressure): `gta4_draw_distance_scale = 0.6`.

Test 10 build: `ps4_slow_frame_report = true` logs, per frame of 150 ms or more, each thread's sampled places during that frame ("ps4 slow frame"); freeze snapshots off (they paused the sampler). Analysis scripts in `ps4/slim/tools` (symbolize with llvm-nm of the package gta4.elf).

## Slim test 11

Log 015 (test 10, 4 min): hitches 23/min (test 9: 34/min), >300 ms 1/min (1.6), audio silence 0.38 s per 10 s (0.73). Slow-frame report: worker, recorder and game render thread idle in slow frames; main thread in pread (585 ms frame) and outside game code for a 1783 ms frame; streaming thread reading/LZX-decompressing in 9 of 33 slow frames.
- `ps4_read_cache_mb = 128`: game data (read-only handles under /game/) read in aligned 256 KiB blocks into an LRU cache keyed by dev/inode; requests >= 1 MiB bypass. Blocks come from direct memory (operator new >= 128 KiB). Host test `tools/read_cache_test.cpp` (4 threads, random reads incl. EOF, ASan/UBSan): identical to pread.
- `ps4_read_stats = true`: per 10 s reads, KB, hits/misses, disk ms, reads over 30 ms, slowest.
- `ps4_main_stack_on_freeze = true`: main thread stack twice when no frame for 300 ms.
- `tools/slow.py`: symbolizes the slow-frame report.

## Slim test 12

Log 016 (test 11, 3.4 min): read cache ~85% hits; disk up to 4.6 s per 10 s entering new areas. At draw distance 0.6 draws per frame ~1550-1700 (0.35: ~1200), recorder work at hitches 75-90 ms (0.35: ~50 ms); main thread waited up to 5.7 s per 10 s on the renderer. Main-thread stack on a 305 ms freeze: blocked on PS4InputDriver's mutex in GetState. Note: draw distance 1.0 = retail console (gta4_draw_distance_policy.h).
- Input driver: RefreshUsers at most once a second; GetState releases the mutex before translating and the kernel debug trace.
- Benchmark: hold L3 + R3 one second to start (light bar green) and again to stop; "ps4 benchmark N:" summary (FPS average, worst second, hitches over 100/300 ms, longest, audio gaps/silence).
- `gta4_draw_distance_scale = 0.45`, `ps4_capture_split = true` (existing recorder/capture split, every 5 s).

## Slim test 13

Measuring build after test 12's first benchmark score (18.2 FPS average, 40 hitches/min over 100 ms, longest 2.6 s).

- **Benchmark feedback**: L3 + R3 (hold 1 s) now rumbles: one pulse at start, two at stop. The log records the light-bar call result. While running, an interim line `ps4 benchmark N (so far)` is written every 30 s, so a missed stop loses nothing.
- **Freeze snapshots back on, only for long freezes**: `ps4_freeze_snapshots = true` with the new `ps4_freeze_snapshot_ms = 500` samples every thread's stack when no frame has come for 0.5 s (then again 0.3 s later), to find who holds the lock in the 2.5 s main/recorder freezes. Short hitches stay untouched.
- **`ps4_frame_ring = false`**: skips the per-frame crash-report copy of all commands (~1% of the recorder) and the one-off frame-2380 dump. Set to true to restore crash frame dumps.

## Slim test 14

Log 018 (test 13) freeze snapshots:

- **Frame ~2372, ~1 s, in every log since test 14**: the recorder sat in `sceKernelDebugOutText` / `snprintf` from the old black-screen investigation's diagnostics for frames 2370-2400. All eight `>= 2370 && <= 2400` checks now go through `Ps4TargetFrameTrace()`, off unless `ps4_frame_2370_trace = true`.
- **1.5 s freeze (2.5 s in log 017)**: main spins on `command_capture_mutex_`, the title's render thread holds it while waiting for queue space, and the recorder spent 1.5 s in its frame outside every split bucket (the recorder split's "outside" jumped to 33 ms/frame). Where exactly is not visible from the stack scan.
- New `ps4_slow_recorder_ms` (300 in the toml): coarse native-profiler operations (fence waits, evictions, pipeline builds, allocations, submits; not the per-draw ones) add up their time per frame with rdtsc; a recorder frame over the threshold logs `ps4 slow recorder frame N: ... op X ms (calls, longest)`.
- Texture eviction was checked: it is already limited to 64 images / 32 MB per frame, so no change there.

## Slim test 15

Log 015 (test 14) read in full. The 0.65 s freeze at 12:52:08 and the 0.53 s one at 12:53:37: the recorder in musl's `__bin_chunk` (free) while the game's main thread, the game's render thread and the audio mixer all sat in `malloc`/`free` too. The 4.9 s one at frame 1088: the recorder in a library call from `radv_amdgpu_cs_finalize`, whose only callees are `radv_amdgpu_winsys_cs_pad` and `realloc`.

Cause: in this libc, `__wait` (what musl's malloc locks call while the lock is taken) is a bare `ret`, so every waiter spins on `xchg` without giving up its core. With more busy threads than cores, the lock holder may not get to run while the spinners hold the cores. `__bin_chunk` also calls `__madvise` with its bin lock held.

Fix: `--wrap=__wait`; `__wrap___wait` (memory_ps4.cpp) spins 2000 pauses, yields 16 times, then sleeps 100 µs per try. `ps4_malloc_lock_spin_only = true` restores the old spin.

## Slim test 16

Log 016 (test 15) read in full: no freeze of 500 ms or more in the whole session; benchmark 13.8 FPS, 112 hitches a minute (none over 300 ms), 8.4 s of silence. The game's main thread waited ~60% of the time (at 82A1A488, a semaphore, and 82A1300C, an event) while the game's workers idled; the audio-mix thread was ~98% busy, ~10% of it in `recursive_mutex_lock`; the main thread's one 308 ms stall sat in it too. On the PS4 the global critical region's lock is `std::recursive_mutex` (libkernel's pthread mutex); the PS5 port had replaced it with a spin lock ("the whole game ran slow").

- `ps4_ab_test = true`: each L3 + R3 benchmark alternates variant A (odd, as test 15) and B (even: this test's changes), so one session compares both on one route; the lines say which variant.
- Variant B: `ps4_global_lock_spin` - the global lock as on the PS5: compare-exchange; contended: 2000 pauses, 200 yields, then 50 µs naps. Switchable while the game runs (the switch holds the lock while it flips). Every 10 s a `ps4 global lock` line counts the contended acquisitions and their wait, per mode.
- `ps4_wait_trace = true`: every 10 s, `ps4 wait-trace` lines for the main and render threads: where they waited, on which object, which thread (profiler tid) and game code last signalled it, and how soon they woke after the signal.

## Slim test 17

Logs 017-020 (test 16): three A rides 13.4 / 14.1 / 14.9 FPS (the spread of one route), B 13.8; hitches unchanged; audio silence 4.4-4.8 s per minute in A, 3.2 in B, and the global lock's waiting ~1.35 s per 10 s in A, ~0.85 in B. The wait trace: the render thread waits for the main thread; the main thread waits ~3 s per 10 s on a semaphore released by one guest thread that spends ~85% of its time in guest sleeps (~16 ms each, ~570 per 10 s) and ~2 s on an event set by the three job workers. Hitch lengths are not quantised to ~17 ms steps, so it is not a vblank-like ticker; it may poll for work. Every log: `nanosleep(1 us)` takes ~1000 us, so the 50 us / 100 us naps of the global lock and the malloc lock waiters last ~1 ms.

- `ps4_global_lock_spin = true` by default now.
- `ps4_ab_test = true`: variant A or B per game start (odd / even; count in `/data/LibertyRecomp/ps4_ab_count.txt`); B = `ps4_short_waits`: lock and malloc waiters yield instead of napping.
- Wait trace: whether the thread that signalled the main thread was asleep when the wait began, and how soon after waking it signalled; `ps4 sleeps per thread` every 10 s; each guest thread's context words (the real routine behind 82849940).

## Slim test 18

Logs 021-025 (test 17): A 14.1 / 14.6 / 15.6 FPS, B 14.7: short waits make no difference (off again). No wait-trace line found the signalling thread asleep when the main thread began waiting: no polling. The recorder's split tracks the draw count (~30 us per draw: ~24 ms at 550 draws, ~75 ms at 2500, where it is the limit); the GPU never waits. The 20 FPS limit holds the game's present thread 5-24% of the time in middling scenes. Function profiles of the main thread: the CRT's qsort (sub_82A01A20) with comparator sub_821C6C60 ~16%, the RPF AES decryption (sub_8286AF60, 16 passes per block) ~7%, scanf's string-to-float (__strgtold12 via _atoflt) ~6%, a pool slot search (sub_82146690) ~4%. Job threads: libm's software `fma` (+`scalbn`) ~6%, called from the hand-derived guest functions (`*_guest.inc`: draw distance scan sub_821D6260 14%, camera), which used `std::fma` while the generated code multiplies then adds on the PS4.

All in variant A of `ps4_ab_test` (odd game starts, count in `/data/LibertyRecomp/ps4_ab_count18.txt`), each with its own cvar; B = test 17's code:

- `gta4_ps4_crt.cpp`: native qsort (the CRT algorithm step for step), AES-256 decryption with AES-NI from the game's expanded round keys, `_atoflt`/`_atodbl` for plain decimals (strtof/strtod; anything else, overflow or denormal goes to the game's code), the pool search. Each verifies its first calls against the game's own result (qsort 200, AES 256 buffers, atof 2000, pool 5000) and turns itself off for good on any difference (logged).
- `gta4_guest_fma.h`: `REX_GUEST_FMA` in the `*_guest.inc` files: multiply then add on the PS4 (variant B: `std::fma`).
- `ps4_renderer_one_module`: the render chain on cores 0-3 (one Jaguar module, one L2).
- Both variants: `gta4_recomp.40.cpp`'s guarded loads check the page inline (same result, no call per read).

## Slim test 18b

Test 18 plus an automatic benchmark (`ps4_auto_bench`): L3 + R3 starts it; while it runs the pad driver turns the camera (right stick X at `ps4_auto_bench_stick` whenever the player leaves the stick in its dead zone), and every 60 s test 18's rewrites switch between on (A) and off (B) through `g_ps4_t18`. Per window one `ps4 auto bench window` line (FPS and hitches over its last 50 s; the first 10 s settle, as the core layout follows within 10 s); after `ps4_auto_bench_minutes` windows it stops itself (two pulses) with a `ps4 auto bench result` line, A against B. One start instead of four.

## Slim test 19

Logs 030-031 (test 18b): the four rewrites verified identical on the console but gave no measurable gain (A - B about -1 ms per frame after correcting for draws per frame, standard error 2.4 ms). The game, not the recorder, sets the frame time: in every window the frame took longer than recording it, and hitches waited ~80 ms on the game's own threads against ~6 ms on the renderer. The main thread waits about half of each frame: ~12 ms on the three job threads, ~11 ms on one helper thread (context 82299490), ~4 ms on the render thread. That helper spends most of its working time in host `Sleep`: the game's `Sleep(0)` reaches `XThread::Delay(0)`, which naps 100 us when `priority_ <= ThreadPriority::kBelowNormal`; `priority_` holds the guest's raw increment (0-2) but `kBelowNormal` is 8 off Windows, so nearly every `Sleep(0)` napped, and a short nanosleep takes ~1 ms on the PS4.

- `ps4_zero_sleep_yield` (default true): in variant A `Sleep(0)` yields (`sched_yield`), as on the 360; variant B keeps the nap.
- The A/B variant (per start or per automatic benchmark minute) now switches test 19 through `g_ps4_ab_a`; test 18's rewrites stay on (`g_ps4_t18` always true).
- `ps4 Sleep(0)` line every 10 s: calls and time per thread (threads with 5 ms or more).
- The Vulkan queue lock records its holder (tid, since when, call site); the freeze snapshot and the GPU-stall exit report it (log 030: the recorder waited on this lock and the holder was not among the sampled threads).
- `ps4_renderer_one_module = false` in the toml since log 030 (38.5 against 37.5 us per draw: no gain).
- `ps4_auto_bench_minutes = 5` (A, B, A, B, A).

## Slim test 20

Log 032 (test 19): Sleep(0) yielding gave 19.5 FPS against 15.8 (+24%), 51.4 against 64.0 ms per frame at a similar draw count (1292 against 1224), 7 hitches over 100 ms against 154; the main thread's wait on helper 82299490 fell from 17.2 ms per frame to near zero. In A frames sat at exactly 50 ms (the 20 FPS limit). Audio got worse in A: mixer callbacks averaged 5.7-6.3 ms against a 5.33 ms budget (5.2-5.5 in B), 16.4 s of silence in 5 minutes. One timed thread (context 82902728) sleeps until its next tick and calls Sleep(0) when under 1 ms remains; yielding turned that into a spin (~100,000 calls, ~4.5 s per 10 s).

- Variant A: back-to-back Sleep(0) calls (gaps under 200 us) yield for `ps4_zero_sleep_spin_us` (default 1000), then nap 100 us; variant B: always yield (test 19).
- `gta4_frame_limit = 30` in the toml, to measure the headroom above 20.
- Each benchmark window logs its audio silence; the result line sums it per variant.

## Slim test 21

Log 033 (test 19 build, test 20 toml): Sleep(0) yielding again ~11 ms per frame faster after correcting for draws. Two freezes (2.9 and 4.6 s): the Vulkan queue was held by tid 131855 (the process's first thread, the UI thread painting) at the `AcquireQueue` before `vkQueuePresentKHR` in `PaintAndPresentImpl`; the recorder waited on that lock in `RefreshGuestOutput`. Past ~6 s this is the GPU-stall exit (CE-34878-0). Log 034 (test 20): "nap after 1 ms" also slowed helper 82299490 (15.5 FPS against 22.3 for always-yield), audio good in A (0.2 s) and gappy in B (2.4 s in 50 s).

- Sleep(0) variant A: threads whose routine (context word 0, read at thread start) is listed in `ps4_zero_sleep_nap_routines` (default `82902728`) nap; all others yield. Variant B: all yield.
- `ps4_present_gpu_wait_unlocked` (default true): before `vkQueuePresentKHR`, wait for the paint submission's fence without the queue lock; a `ps4 slow present` line when the GPU wait or the present takes 100 ms or more.

## Slim test 22

Log 029 (test 21, 5 minutes): variant A (only the audio thread naps) 15.8 FPS with 0.0 s silence, variant B (all yield) 22.0 FPS with 2.1 and 0.8 s silence per minute. In A the helper (routine `82299490`) still spent 1.1 to 4.4 s per 10 s in Sleep(0) and the main thread waited 10.2 ms per frame for it: the helper waits in `sub_8290FD90` (the 3-slot audio position ring is full) for the audio thread's next tick, and every tick came one nap (~1.1 ms on the PS4) late. One freeze of 2.4 s: the UI thread held the Vulkan queue at the paint's `vkQueueSubmit`, not at the present, so test 21's present wait did not cover it; the UI thread was not in the snapshots.

- Sleep(0) variant A: the routines of `ps4_zero_sleep_nap_routines` wait on a host event for at most `ps4_audio_kick_nap_us` (1000). A thread whose Sleep(0) runs inside `sub_8290FD90` (pass-through hook that sets a thread-local flag) or whose routine is in `ps4_zero_sleep_kick_routines` (`82299490`) wakes them and keeps them polling for `ps4_audio_kick_hot_us` (500; 0 = test 21's plain nap). 10 s line: `ps4 audio kick (10 s): ...`.
- The PS4 UI thread is registered for the freeze snapshots only (`RegisterThreadForSnapshots`): not profiled, not moved between cores.
- Package title "GTA IV Slim test 22", content ID `IV0000-LBTY00002_00-GTA4PS4SLIMTEST0`.
- Benchmark: automatic A/B of 5 minutes, A = wake-up, B = all yield; frame limit 30.

## Slim test 23

Log 030 (test 22, 5 minutes): A (wake-up) 19.1 FPS, B (all yield) 19.6 FPS at about 1600 draws per frame; silence per minute A 0.2 / 1.4 / 0.0 s, B 2.2 / 1.0 s. Wake-ups arrive (about 98% of those sent end a nap); the main thread waits about 2 ms per frame for the helper (10.2 in test 21). The audio thread still polls 20,000 to 36,000 times per 10 s during the 500 us hot time. The run ended 1.7 s after the benchmark in the known freeze: UI thread holding the Vulkan queue at the paint's `vkQueueSubmit` for 5.2 s, so `ps4_gpu_stall_exit_ms` (5000) closed the game. The UI thread did not answer the snapshot signal.

- `ps4_audio_kick_hot_us_b` (default 0): above 0, variant B uses the wake-up too with this polling time. Benchmark: A = 150, B = 500.
- `ps4_gpu_stall_exit_ms = 20000` in the toml (was the default 5000).
- `ps4_driver_log` (default false, true in the toml): `MESA_LOG_FILE=/data/LibertyRecomp/logs/radv-driver.log` before Vulkan starts.
- Package title "GTA IV Slim test 23".

## Slim test 24

Log 031 (test 23): A (hot 150 us) 19.1 FPS, 1.3 s silence in 3 minutes; B (500) 19.3 FPS, 3.0 s in 2 minutes; no freeze. Driver log: 0 ms waited for the GPU, ~6.2 cores busy, ~50 presents a second for ~19 game frames. Log 032 (same build, `gta4_native_shadow_min_indices = 2000000000`, so the recorder skipped the sun shadow draws): A 24.4 FPS, B 21.6; recorder work 28 to 35 ms of a 39 to 48 ms frame, so the game's own threads limit then (render thread waits 12 to 16 ms on the main thread, main 8 to 14 ms on its job workers); with the recorder out of the way the shorter polling time is worth 2.8 FPS.

- `ps4_ui_idle_repaint` (default true; false in the toml): the PS4-only "repaint while any dialog exists" request in `ImGuiDrawer::Draw` is made only while something of the UI is visible or interactive. Otherwise the next paint comes with the game's next frame.
- `ps4_ab_b_idle_repaint` (true in the toml): variant B keeps the old repainting. Both variants use hot 150 us.
- Shadows back on (`gta4_native_shadow_min_indices = 300`). Package title "GTA IV Slim test 24".

## Slim test 25

Log 033 (test 24): A 19.6 FPS, B 18.9; the driver log still counted ~50 presents a second in both variants, so the A/B says nothing. `ImGuiDialog::WantsContinuousRepaint()` is true by default and the generic request in `ImGuiDrawer::Draw` kept the UI repainting; test 24 only gated the PS4-only request.

- The generic continuous-repaint request follows the same rule on PS4: with `ps4_ui_idle_repaint` off it is made only while something of the UI is visible or interactive (or in variant B with `ps4_ab_b_idle_repaint`).
- Log line every 10 s: `ps4 ui draws (10 s): N draws; of them ... visible, ... interactive, ... queued input`.
- Package title "GTA IV Slim test 25". The toml is unchanged from test 24.

## Slim test 26

Log 034 (test 25): `ps4 ui draws`: 480 to 510 draws per 10 s in both variants, every one "with something visible" (4 dialogs, 0 interactive), so test 25's rule never applied; A 19.4 FPS, B 18.3 with identical behaviour (the A/B noise is about 1 FPS). Driver log: two 5 s windows with 0 presents while the recorder kept submitting (~20 a second), one around 13:02:15 and one after the benchmark; no freeze report, the game kept making frames.

- Repaint rule without "visible": with `ps4_ui_idle_repaint` off, the UI repaints on the display's clock only while an interactive window is up (or in variant B with `ps4_ab_b_idle_repaint`).
- `rex::frame_stats::Ps4UiStage`: the UI thread marks its step in a paint (ui-tick-wait, paint-setup, acquire-image, submit-queue-lock, submit, after-submit, present-gpu-wait, present-queue-lock, present, after-present). The watchdog logs `ps4 ui stall: the UI thread has been in '<step>' for N ms` after 1 s, with the Vulkan queue holder, and `... ended after N ms`.
- Package title "GTA IV Slim test 26".

## Slim test 27

Log 035 (test 26): the repaint rule works: `ps4 ui draws` ~200 per 10 s in A against ~490 in B, the driver counts 100 to 148 presents per 5 s in A against ~250 in B. No speed gain: 3.43 to 3.48 ms per 100 draws in A, 3.39 to 3.40 in B (A 19.7 FPS, B 18.9: A saw fewer draws); recorder "outside" 2.2 against 2.8 ms. Two freezes, both with `ps4 ui stall: the UI thread has been in 'submit'` (the paint's vkQueueSubmit, queue lock held): 7.1 s at 13:24:47 and 17.8 s at 13:25:28; the recorder waited in publish-frame for the same time; the driver log has no message for either (no fence-slot report).

- `ps4_driver_watchdog_s` (toml 2): `ORBIS_WATCHDOG`. `ps4_driver_trace` (toml true): `ORBIS_DRM_TRACE`.
- toml: `ps4_gpu_stall_exit_ms = 60000`; `ps4_ab_b_idle_repaint = false` (both variants present with the game's frames); benchmark A = hot 150 us, B = 1 us.
- Package title "GTA IV Slim test 27".
