#include "cru/base/concurrent/ThreadPool.h"

#include <catch2/benchmark/catch_benchmark.hpp>
#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <thread>

namespace {

using cru::concurrent::ThreadPool;
using cru::concurrent::ThreadPoolOptions;
using namespace std::chrono_literals;

template <typename Predicate>
bool WaitUntil(Predicate&& predicate, std::chrono::milliseconds timeout = 5s) {
  const auto deadline = std::chrono::steady_clock::now() + timeout;
  while (!predicate()) {
    if (std::chrono::steady_clock::now() >= deadline) return false;
    std::this_thread::sleep_for(1ms);
  }
  return true;
}

ThreadPoolOptions MakeOptions(int min_thread, int max_thread) {
  ThreadPoolOptions options;
  options.min_thread = min_thread;
  options.max_thread = max_thread;
  return options;
}

ThreadPoolOptions MakeOptions(int min_thread, int max_thread,
                              std::chrono::milliseconds thread_idle_timeout) {
  auto options = MakeOptions(min_thread, max_thread);
  options.thread_idle_timeout = thread_idle_timeout;
  return options;
}

}  // namespace

TEST_CASE("ThreadPool executes queued tasks", "[concurrent][thread_pool]") {
  ThreadPool pool;
  std::atomic<int> executed{0};
  constexpr int kTaskCount = 100;

  for (int i = 0; i < kTaskCount; ++i) {
    REQUIRE(pool.QueueTask([&executed] {
                  executed.fetch_add(1, std::memory_order_relaxed);
                })
                .has_value());
  }

  REQUIRE(WaitUntil(
      [&] { return executed.load(std::memory_order_acquire) == kTaskCount; }));
  REQUIRE(executed.load(std::memory_order_acquire) == kTaskCount);
}

TEST_CASE("ThreadPool destructor stops idle core threads",
          "[concurrent][thread_pool]") {
  std::atomic<bool> executed{false};
  {
    ThreadPool pool;
    REQUIRE(pool.QueueTask([&executed] {
                  executed.store(true, std::memory_order_release);
                })
                .has_value());
    REQUIRE(
        WaitUntil([&] { return executed.load(std::memory_order_acquire); }));
  }
  SUCCEED("destructor returned without hanging");
}

TEST_CASE("ThreadPool expands up to max_thread for burst tasks",
          "[concurrent][thread_pool]") {
  ThreadPool pool(MakeOptions(1, 4));
  constexpr int kThreadCount = 4;
  std::atomic<int> started{0};
  std::atomic<int> finished{0};
  std::atomic<bool> release{false};

  for (int i = 0; i < kThreadCount; ++i) {
    REQUIRE(pool.QueueTask([&] {
                  started.fetch_add(1, std::memory_order_acq_rel);
                  while (!release.load(std::memory_order_acquire)) {
                    std::this_thread::yield();
                  }
                  finished.fetch_add(1, std::memory_order_acq_rel);
                })
                .has_value());
  }

  const bool all_started = WaitUntil(
      [&] { return started.load(std::memory_order_acquire) == kThreadCount; });
  release.store(true, std::memory_order_release);
  REQUIRE(all_started);
  REQUIRE(WaitUntil([&] {
    return finished.load(std::memory_order_acquire) == kThreadCount;
  }));
}

TEST_CASE("ThreadPool does not exceed max_thread",
          "[concurrent][thread_pool]") {
  ThreadPool pool(MakeOptions(0, 2));
  constexpr int kTaskCount = 32;
  std::atomic<int> active{0};
  std::atomic<int> max_active{0};
  std::atomic<int> executed{0};

  for (int i = 0; i < kTaskCount; ++i) {
    REQUIRE(pool.QueueTask([&] {
                  const int current =
                      active.fetch_add(1, std::memory_order_acq_rel) + 1;
                  int observed = max_active.load(std::memory_order_relaxed);
                  while (current > observed &&
                         !max_active.compare_exchange_weak(
                             observed, current, std::memory_order_acq_rel,
                             std::memory_order_relaxed)) {
                  }
                  std::this_thread::sleep_for(1ms);
                  active.fetch_sub(1, std::memory_order_acq_rel);
                  executed.fetch_add(1, std::memory_order_acq_rel);
                })
                .has_value());
  }

  REQUIRE(WaitUntil(
      [&] { return executed.load(std::memory_order_acquire) == kTaskCount; },
      10s));
  REQUIRE(max_active.load(std::memory_order_acquire) <= 2);
}

TEST_CASE("ThreadPool deduplicates queued tasks by type",
          "[concurrent][thread_pool]") {
  ThreadPool pool(MakeOptions(1, 1));
  std::atomic<bool> blocker_started{false};
  std::atomic<bool> release_blocker{false};
  std::atomic<int> executed{0};
  std::atomic<int> should_not_run{0};

  REQUIRE(pool.QueueTask([&] {
                blocker_started.store(true, std::memory_order_release);
                while (!release_blocker.load(std::memory_order_acquire)) {
                  std::this_thread::yield();
                }
              })
              .has_value());
  REQUIRE(WaitUntil(
      [&] { return blocker_started.load(std::memory_order_acquire); }));

  const auto type_a = ThreadPool::RegisterTaskType();
  const auto type_b = ThreadPool::RegisterTaskType();

  REQUIRE(
      pool.QueueTask(
              [&executed] { executed.fetch_add(1, std::memory_order_relaxed); },
              {.type = type_a, .deduplicate_for_type = true})
          .has_value());
  REQUIRE_FALSE(pool.QueueTask(
                        [&should_not_run] {
                          should_not_run.fetch_add(1,
                                                   std::memory_order_relaxed);
                        },
                        {.type = type_a, .deduplicate_for_type = true})
                    .has_value());
  REQUIRE(
      pool.QueueTask(
              [&executed] { executed.fetch_add(1, std::memory_order_relaxed); },
              {.type = type_b, .deduplicate_for_type = true})
          .has_value());
  REQUIRE(
      pool.QueueTask(
              [&executed] { executed.fetch_add(1, std::memory_order_relaxed); },
              {.type = type_a, .deduplicate_for_type = false})
          .has_value());
  REQUIRE(
      pool.QueueTask(
              [&executed] { executed.fetch_add(1, std::memory_order_relaxed); },
              {.type = -1, .deduplicate_for_type = true})
          .has_value());
  REQUIRE(
      pool.QueueTask(
              [&executed] { executed.fetch_add(1, std::memory_order_relaxed); },
              {.type = -1, .deduplicate_for_type = true})
          .has_value());

  release_blocker.store(true, std::memory_order_release);
  REQUIRE(
      WaitUntil([&] { return executed.load(std::memory_order_acquire) == 5; }));
  REQUIRE(should_not_run.load(std::memory_order_acquire) == 0);
}

TEST_CASE("ThreadPool cancels queued tasks", "[concurrent][thread_pool]") {
  ThreadPool pool(MakeOptions(1, 1));
  std::atomic<bool> blocker_started{false};
  std::atomic<bool> release_blocker{false};
  std::atomic<int> executed{0};

  REQUIRE(pool.QueueTask([&] {
                blocker_started.store(true, std::memory_order_release);
                while (!release_blocker.load(std::memory_order_acquire)) {
                  std::this_thread::yield();
                }
              })
              .has_value());
  REQUIRE(WaitUntil(
      [&] { return blocker_started.load(std::memory_order_acquire); }));

  auto cancelled = pool.QueueTask(
      [&executed] { executed.fetch_add(1, std::memory_order_relaxed); });
  REQUIRE(cancelled.has_value());
  REQUIRE(pool.CancelTask(*cancelled));
  REQUIRE_FALSE(pool.CancelTask(*cancelled));
  REQUIRE_FALSE(pool.CancelTask(999999));

  REQUIRE(pool.QueueTask([&executed] {
                executed.fetch_add(1, std::memory_order_relaxed);
              })
              .has_value());

  release_blocker.store(true, std::memory_order_release);
  REQUIRE(
      WaitUntil([&] { return executed.load(std::memory_order_acquire) == 1; }));
  REQUIRE(executed.load(std::memory_order_acquire) == 1);
}

TEST_CASE("ThreadPool default thread idle timeout is configurable",
          "[concurrent][thread_pool]") {
  const auto original = ThreadPool::GetDefaultThreadIdleTimeout();
  struct Restore {
    std::chrono::milliseconds value;
    ~Restore() { ThreadPool::SetDefaultThreadIdleTimeout(value); }
  } restore{original};

  ThreadPool::SetDefaultThreadIdleTimeout(1234ms);
  REQUIRE(ThreadPool::GetDefaultThreadIdleTimeout() == 1234ms);
  REQUIRE_THROWS_AS(ThreadPool::SetDefaultThreadIdleTimeout(-1ms),
                    cru::Exception);
  REQUIRE(ThreadPool::GetDefaultThreadIdleTimeout() == 1234ms);
}

TEST_CASE("ThreadPool::Default returns shared singleton",
          "[concurrent][thread_pool]") {
  ThreadPool* default_pool = ThreadPool::Default();
  REQUIRE(default_pool != nullptr);
  REQUIRE(ThreadPool::Default() == default_pool);

  std::atomic<int> executed{0};
  REQUIRE(default_pool->QueueTask([&executed] {
                  executed.fetch_add(1, std::memory_order_relaxed);
                })
              .has_value());
  REQUIRE(WaitUntil(
      [&] { return executed.load(std::memory_order_acquire) == 1; }));
}

TEST_CASE("ThreadPool non-core threads use idle timeout",
          "[concurrent][thread_pool]") {
  SECTION("thread exits after timeout and pool still works") {
    ThreadPool pool(MakeOptions(0, 1, 10ms));
    std::atomic<int> executed{0};

    REQUIRE(pool.QueueTask([&executed] {
                  executed.fetch_add(1, std::memory_order_relaxed);
                })
                .has_value());
    REQUIRE(WaitUntil(
        [&] { return executed.load(std::memory_order_acquire) == 1; }));

    std::this_thread::sleep_for(100ms);

    REQUIRE(pool.QueueTask([&executed] {
                  executed.fetch_add(1, std::memory_order_relaxed);
                })
                .has_value());
    REQUIRE(WaitUntil(
        [&] { return executed.load(std::memory_order_acquire) == 2; }));
  }

  SECTION("thread handles tasks arriving within timeout") {
    ThreadPool pool(MakeOptions(0, 1, 1000ms));
    std::atomic<int> executed{0};

    for (int i = 0; i < 3; ++i) {
      REQUIRE(pool.QueueTask([&executed] {
                    executed.fetch_add(1, std::memory_order_relaxed);
                  })
                  .has_value());
      REQUIRE(WaitUntil(
          [&] { return executed.load(std::memory_order_acquire) == i + 1; }));
    }
  }
}

TEST_CASE("ThreadPool validates options", "[concurrent][thread_pool]") {
  ThreadPoolOptions negative_min;
  negative_min.min_thread = -1;
  REQUIRE_THROWS_AS(ThreadPool(negative_min), cru::Exception);

  ThreadPoolOptions zero_max;
  zero_max.max_thread = 0;
  REQUIRE_THROWS_AS(ThreadPool(zero_max), cru::Exception);

  ThreadPoolOptions negative_timeout;
  negative_timeout.thread_idle_timeout = -1ms;
  REQUIRE_THROWS_AS(ThreadPool(negative_timeout), cru::Exception);

  REQUIRE_THROWS_AS(ThreadPool(MakeOptions(4, 2)), cru::Exception);
}

TEST_CASE("ThreadPool benchmark", "[!benchmark]") {
  constexpr int kBatch = 64;

  ThreadPool single_pool(MakeOptions(1, 1));
  std::atomic<int> single_completed{0};
  BENCHMARK("QueueTask + execute, 1 thread, 64 tasks") {
    const int before = single_completed.load(std::memory_order_acquire);
    for (int i = 0; i < kBatch; ++i) {
      single_pool.QueueTask([&single_completed] {
        single_completed.fetch_add(1, std::memory_order_release);
      });
    }
    while (single_completed.load(std::memory_order_acquire) < before + kBatch) {
      std::this_thread::yield();
    }
    return single_completed.load(std::memory_order_relaxed);
  };

  ThreadPool multi_pool(MakeOptions(1, 4));
  std::atomic<int> multi_completed{0};
  BENCHMARK("QueueTask + execute, 4 threads, 64 tasks") {
    const int before = multi_completed.load(std::memory_order_acquire);
    for (int i = 0; i < kBatch; ++i) {
      multi_pool.QueueTask([&multi_completed] {
        multi_completed.fetch_add(1, std::memory_order_release);
      });
    }
    while (multi_completed.load(std::memory_order_acquire) < before + kBatch) {
      std::this_thread::yield();
    }
    return multi_completed.load(std::memory_order_relaxed);
  };
}
