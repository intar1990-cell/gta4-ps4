/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2015 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 *
 * @modified    Tom Clay, 2026 - Adapted for ReXGlue runtime
 */

#include <rex/thread/mutex.h>

#if defined(__PROSPERO__)
#include <sched.h>
#include <time.h>
#endif

namespace rex::thread {

global_mutex& global_critical_region::mutex() {
  static global_mutex the_mutex;
  return the_mutex;
}

#if defined(__PROSPERO__)
// Contended: spin (the holder is usually out within a few microseconds),
// then yield, then nap 50 us at a time.
void global_recursive_mutex::LockSlow(uintptr_t self) {
  for (uint32_t tries = 0;; ++tries) {
    if (owner_.load(std::memory_order_relaxed) == 0) {
      uintptr_t expected = 0;
      if (owner_.compare_exchange_strong(expected, self, std::memory_order_acquire,
                                         std::memory_order_relaxed)) {
        return;
      }
    }
    if (tries < 2000) {
      __builtin_ia32_pause();
    } else if (tries < 2200) {
      sched_yield();
    } else {
      const timespec nap{0, 50000};
      nanosleep(&nap, nullptr);
    }
  }
}
#endif

}  // namespace rex::thread

#if defined(__ORBIS__)
#include <sched.h>
#include <time.h>
#include <chrono>

namespace rex::thread {
namespace {
inline uint64_t Ps4LockNowUs() {
  return uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(
                      std::chrono::steady_clock::now().time_since_epoch())
                      .count());
}
}  // namespace

bool ps4_global_mutex::InnerTry(int m) {
  if (m == 0) return std_mutex_.try_lock();
  uint32_t expected = 0;
  return spin_word_.compare_exchange_strong(expected, 1, std::memory_order_acquire,
                                            std::memory_order_relaxed);
}

void ps4_global_mutex::InnerLock(int m) {
  if (InnerTry(m)) return;
  contended[m].fetch_add(1, std::memory_order_relaxed);
  const uint64_t begin = Ps4LockNowUs();
  if (m == 0) {
    std_mutex_.lock();
  } else {
    // (the PS5's LockSlow: the holder is usually out within microseconds)
    for (uint32_t tries = 0;; ++tries) {
      if (spin_word_.load(std::memory_order_relaxed) == 0 && InnerTry(1)) break;
      if (tries < 2000) {
        __builtin_ia32_pause();
      } else if (tries < 2200) {
        sched_yield();
      } else if (g_ps4_short_waits.load(std::memory_order_relaxed)) {
        sched_yield();
      } else {
        const timespec nap{0, 50000};
        nanosleep(&nap, nullptr);
      }
    }
  }
  contended_us[m].fetch_add(Ps4LockNowUs() - begin, std::memory_order_relaxed);
}

void ps4_global_mutex::InnerUnlock(int m) {
  if (m == 0) {
    std_mutex_.unlock();
  } else {
    spin_word_.store(0, std::memory_order_release);
  }
}

void ps4_global_mutex::lock() {
  const uintptr_t self = Self();
  if (owner_.load(std::memory_order_relaxed) == self) {
    ++depth_;
    return;
  }
  for (;;) {
    const int m = mode.load(std::memory_order_acquire);
    InnerLock(m);
    if (mode.load(std::memory_order_acquire) == m) {
      held_mode_ = m;
      owner_.store(self, std::memory_order_relaxed);
      depth_ = 1;
      return;
    }
    InnerUnlock(m);  // (the mode was switched while this thread waited)
  }
}

bool ps4_global_mutex::try_lock() {
  const uintptr_t self = Self();
  if (owner_.load(std::memory_order_relaxed) == self) {
    ++depth_;
    return true;
  }
  const int m = mode.load(std::memory_order_acquire);
  if (!InnerTry(m)) return false;
  if (mode.load(std::memory_order_acquire) != m) {
    InnerUnlock(m);
    return false;
  }
  held_mode_ = m;
  owner_.store(self, std::memory_order_relaxed);
  depth_ = 1;
  return true;
}

void ps4_global_mutex::unlock() {
  if (owner_.load(std::memory_order_relaxed) != Self()) return;
  if (--depth_ == 0) {
    owner_.store(0, std::memory_order_relaxed);
    InnerUnlock(held_mode_);
  }
}

void SetPs4GlobalLockMode(int new_mode) {
  new_mode = new_mode ? 1 : 0;
  auto& m = global_critical_region::mutex();
  if (m.mode.load(std::memory_order_relaxed) == new_mode) return;
  m.lock();  // exclusive: nobody else is inside under the old mode
  m.mode.store(new_mode, std::memory_order_release);
  m.unlock();  // releases the old mode's lock; its waiters see the switch
}
}  // namespace rex::thread
#endif
