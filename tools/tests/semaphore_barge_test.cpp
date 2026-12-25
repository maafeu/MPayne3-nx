// MPayne3-nx (2026-12-15): thread_semaphore_barge's release and wait (PosixCondition<Semaphore>, sdk/src/core/
// threading_posix.cpp) on the PC, over the same address_event_core.h with WaitOnAddress for the console's arbiter. The
// statements of Release and Wait are the SDK's, copied; what it checks: one thread at a time in the lock, every unit kept,
// no thread left asleep (with the 100 ms net off: its releases are counted and must be 0), the switch between handing over
// and barging at any moment, timed waits, and a semaphore of several units.
//   clang++ -std=c++20 -O2 tools/tests/semaphore_barge_test.cpp -o out/semaphore_barge_test.exe -lsynchronization
#define NOMINMAX
#include <windows.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <random>
#include <thread>
#include <vector>

#include "../../sdk/src/core/address_event_core.h"

static int32_t g_barge = 0;

struct PcArbiter {
  static bool WaitIfEqual(std::atomic<uint32_t>* word, uint32_t value, int64_t ns) {
    return WaitOnAddress(word, &value, sizeof(value), ns <= 0 ? 0 : DWORD((ns + 999999) / 1000000)) != FALSE;
  }
  static void Wake(std::atomic<uint32_t>* word, int32_t count) {
    if (count < 0) {
      WakeByAddressAll(word);
      return;
    }
    for (int32_t i = 0; i < count; ++i) WakeByAddressSingle(word);
  }
};

namespace rex::thread {
struct Sem {};
template <typename T>
class PosixCondition {};
template <>
class PosixCondition<Sem> {
 public:
  PosixCondition(uint32_t initial, uint32_t maximum, bool lock_like)
      : has_count_(initial > 0), lock_like_(lock_like), count_(initial), maximum_count_(maximum) {}

  bool Release(uint32_t release_count) {
    int32_t wake = 0;
    {
      auto lock = std::unique_lock<std::mutex>(mutex_);
      if (release_count > maximum_count_ - count_) return false;
      if (lock_like_ && __atomic_load_n(&g_barge, __ATOMIC_RELAXED) != 0) {
        count_ += release_count;
        if (address_.blocked_ > address_.grants_) {
          address_.gen_.fetch_add(1, std::memory_order_relaxed);
          const uint32_t sleeping = address_.blocked_ - address_.grants_;
          wake = int32_t(release_count < sleeping ? release_count : sleeping);
        }
      } else {
        for (uint32_t i = 0; i < release_count; ++i) {
          bool to_count = false;
          wake += address_.SetLocked(false, to_count);
          if (to_count) ++count_;
        }
      }
      has_count_ = count_ > 0;
    }
    if (wake) address_.Wake(wake);
    return true;
  }

  // false: timed out
  bool Wait(std::chrono::milliseconds timeout) {
    const bool infinite = timeout == std::chrono::milliseconds::max();
    if (lock_like_ && timeout.count() != 0) {
      const int32_t spin = __atomic_load_n(&g_barge, __ATOMIC_RELAXED);
      for (int32_t i = 1; i < spin && __atomic_load_n(&count_, __ATOMIC_RELAXED) == 0; ++i) YieldProcessor();
    }
    const auto deadline = infinite ? std::chrono::steady_clock::time_point::max()
                                   : std::chrono::steady_clock::now() + timeout;
    std::unique_lock<std::mutex> lock(mutex_);
    if (count_ > 0) {
      Take();
      return true;
    }
    if (!infinite && std::chrono::steady_clock::now() >= deadline) return false;
    switch (address_.Block(lock, has_count_, nullptr, infinite, deadline, 1'000'000'000)) {
      case detail::AddressWaitResult::kSignaled:
        Take();
        return true;
      case detail::AddressWaitResult::kGranted:
        return true;
      default:
        return false;
    }
  }
  uint32_t count() {
    std::lock_guard<std::mutex> lock(mutex_);
    return count_;
  }
  static uint64_t nets() { return detail::AddressEventCore<PcArbiter>::safety_releases(); }

 private:
  void Take() {
    count_--;
    has_count_ = count_ > 0;
  }
  std::mutex mutex_;
  detail::AddressEventCore<PcArbiter> address_;
  bool has_count_;
  bool lock_like_;
  uint32_t count_;
  const uint32_t maximum_count_;
};
}  // namespace rex::thread

using Semaphore = rex::thread::PosixCondition<rex::thread::Sem>;

static void Work(std::mt19937& r, int most) {
  for (int n = int(r() % unsigned(most)); n > 0; --n) YieldProcessor();
}

int main() {
  int failures = 0;
  for (int mode = 0; mode < 4; ++mode) {  // 0 handed over, 1 barging without the watch, 2 with it, 3 switched at random
    for (uint32_t units : {1u, 3u}) {
      for (int threads : {2, 4, 24}) {
        Semaphore sem(units, 32767, true);
        std::atomic<int> inside{0}, worst{0}, timeouts{0};
        std::atomic<uint64_t> taken{0};
        std::atomic<bool> stop{false};
        g_barge = mode == 0 ? 0 : mode == 1 ? 1 : 301;
        const uint64_t nets = Semaphore::nets();
        std::vector<std::thread> all;
        for (int t = 0; t < threads; ++t) {
          all.emplace_back([&, t] {
            std::mt19937 r{uint32_t(t * 77 + mode)};
            for (int i = 0; i < 40000; ++i) {
              const bool timed = (r() & 63) == 0;
              if (!sem.Wait(timed ? std::chrono::milliseconds(r() % 3) : std::chrono::milliseconds::max())) {
                timeouts.fetch_add(1);
                continue;
              }
              const int now = inside.fetch_add(1) + 1;
              int seen = worst.load();
              while (now > seen && !worst.compare_exchange_weak(seen, now)) {
              }
              Work(r, 60);
              if ((r() & 1023) == 0) std::this_thread::yield();
              inside.fetch_sub(1);
              taken.fetch_add(1);
              sem.Release(1);
              Work(r, 200);
            }
          });
        }
        std::thread flip([&] {
          std::mt19937 r{5};
          while (!stop.load()) {
            if (mode == 3) __atomic_store_n(&g_barge, (r() & 1) ? 301 : 0, __ATOMIC_RELAXED);
            std::this_thread::sleep_for(std::chrono::microseconds(300));
          }
        });
        const auto t0 = std::chrono::steady_clock::now();
        for (auto& t : all) t.join();
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        stop = true;
        flip.join();
        const bool ok = worst.load() <= int(units) && sem.count() == units && Semaphore::nets() == nets;
        failures += !ok;
        printf("mode %d units %u threads %2d: %7llu taken, %4d timed out, most inside %d, units left %u, nets %llu, %.0f ms  %s\n",
               mode, units, threads, (unsigned long long)taken.load(), timeouts.load(), worst.load(), sem.count(),
               (unsigned long long)(Semaphore::nets() - nets), ms, ok ? "ok" : "FAILED");
      }
    }
  }
  printf(failures ? "%d FAILED\n" : "all ok\n", failures);
  return failures != 0;
}
