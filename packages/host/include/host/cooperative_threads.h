// SPDX-License-Identifier: Apache-2.0
#pragma once

// Threads for a target whose C++ library has none (no gthreads: bare-metal
// newlib). The target implements them as cooperative threads on the program's
// core: each has its own stack and its own thread_local block, and runs only
// when the thread it switched from waits or yields. `host/worker.cpp` builds
// its dedicated workers on these when GEA_HOST_COOPERATIVE_THREADS is set.
//
// A thread switches only inside `yield` and `ConditionVariable` waits, so code
// between those points runs alone: no lock is held across a switch, and the
// runtime's single-threaded refcounts stay correct.

#include <chrono>
#include <cstdint>
#include <functional>
#include <mutex>

namespace gea::host::cooperative {

// Starts `body` on a new thread. False when its stack cannot be allocated.
bool start(std::function<void()> body, std::size_t stackBytes);
// Lets every other ready thread run before the caller continues.
void yield();

class ConditionVariable {
 public:
  ConditionVariable() = default;
  ConditionVariable(const ConditionVariable &) = delete;
  ConditionVariable &operator=(const ConditionVariable &) = delete;
  // Waiters re-check their predicate, so one wake serves both.
  void notify_one() noexcept { generation_ = generation_ + 1; }
  void notify_all() noexcept { generation_ = generation_ + 1; }
  void wait(std::unique_lock<std::mutex> &lock) { waitFor(lock, -1); }
  template <typename Predicate> void wait(std::unique_lock<std::mutex> &lock, Predicate predicate) {
    while (!predicate()) wait(lock);
  }
  template <typename Clock, typename Duration>
  void wait_until(std::unique_lock<std::mutex> &lock, const std::chrono::time_point<Clock, Duration> &deadline) {
    const auto remaining = std::chrono::duration_cast<std::chrono::microseconds>(deadline - Clock::now()).count();
    waitFor(lock, remaining > 0 ? remaining : 0);
  }
  template <typename Clock, typename Duration, typename Predicate>
  bool wait_until(std::unique_lock<std::mutex> &lock, const std::chrono::time_point<Clock, Duration> &deadline,
      Predicate predicate) {
    while (!predicate()) {
      if (Clock::now() >= deadline) return predicate();
      wait_until(lock, deadline);
    }
    return true;
  }

 private:
  // Releases `lock`, lets other threads run until a notify or `timeoutUs`
  // passes (negative: no timeout), and re-acquires it. May wake spuriously.
  void waitFor(std::unique_lock<std::mutex> &lock, std::int64_t timeoutUs);
  volatile std::uint32_t generation_ = 0;
};

}  // namespace gea::host::cooperative
