#include "cru/base/concurrent/Rcu.h"

#include <catch2/benchmark/catch_benchmark.hpp>
#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <mutex>
#include <shared_mutex>
#include <stdexcept>
#include <thread>
#include <vector>

namespace {

using cru::concurrent::RcuDomain;
using cru::concurrent::RcuObject;
using namespace std::chrono_literals;

struct CountingDeleter {
  std::atomic<int>* count = nullptr;

  void operator()(int* value) const {
    if (value != nullptr) {
      count->fetch_add(1, std::memory_order_relaxed);
      delete value;
    }
  }
};

void WaitFor(const std::atomic<bool>& flag) {
  while (!flag.load(std::memory_order_acquire)) {
    std::this_thread::yield();
  }
}

}  // namespace

TEST_CASE("RcuDomain::Synchronize waits for an active reader", "[rcu]") {
  RcuDomain domain;

  std::atomic<bool> reader_inside{false};
  std::atomic<bool> release_reader{false};
  std::atomic<bool> cleaned{false};
  std::atomic<bool> synchronized{false};

  std::thread reader([&] {
    domain.BeginRead();
    reader_inside.store(true, std::memory_order_release);
    while (!release_reader.load(std::memory_order_acquire)) {
      std::this_thread::yield();
    }
    domain.EndRead();
  });

  WaitFor(reader_inside);
  domain.Retire([&] { cleaned.store(true, std::memory_order_release); });

  std::thread synchronizer([&] {
    domain.Synchronize();
    synchronized.store(true, std::memory_order_release);
  });

  std::this_thread::sleep_for(50ms);
  REQUIRE_FALSE(synchronized.load(std::memory_order_acquire));
  REQUIRE_FALSE(cleaned.load(std::memory_order_acquire));

  release_reader.store(true, std::memory_order_release);
  reader.join();
  synchronizer.join();

  REQUIRE(synchronized.load(std::memory_order_acquire));
  REQUIRE(cleaned.load(std::memory_order_acquire));
}

TEST_CASE("RcuDomain::Synchronize waits for the outermost read", "[rcu]") {
  RcuDomain domain;

  std::atomic<bool> inner_ended{false};
  std::atomic<bool> release_outer{false};
  std::atomic<bool> cleaned{false};
  std::atomic<bool> synchronized{false};

  std::thread reader([&] {
    domain.BeginRead();
    domain.BeginRead();
    domain.EndRead();
    inner_ended.store(true, std::memory_order_release);
    while (!release_outer.load(std::memory_order_acquire)) {
      std::this_thread::yield();
    }
    domain.EndRead();
  });

  WaitFor(inner_ended);
  domain.Retire([&] { cleaned.store(true, std::memory_order_release); });

  std::thread synchronizer([&] {
    domain.Synchronize();
    synchronized.store(true, std::memory_order_release);
  });

  std::this_thread::sleep_for(50ms);
  REQUIRE_FALSE(synchronized.load(std::memory_order_acquire));

  release_outer.store(true, std::memory_order_release);
  reader.join();
  synchronizer.join();

  REQUIRE(synchronized.load(std::memory_order_acquire));
  REQUIRE(cleaned.load(std::memory_order_acquire));
}

TEST_CASE("RcuDomain::Synchronize waits for readers of both epoch parities",
          "[rcu]") {
  RcuDomain domain;

  // The grace period is two half syncs. Each half sync only waits for readers
  // whose packed epoch parity matches, so the parity of the reader's entry must
  // not matter.
  for (int i = 0; i < 4; ++i) {
    std::atomic<bool> reader_inside{false};
    std::atomic<bool> release_reader{false};
    std::atomic<bool> cleaned{false};
    std::atomic<bool> synchronized{false};

    std::thread reader([&] {
      domain.BeginRead();
      reader_inside.store(true, std::memory_order_release);
      while (!release_reader.load(std::memory_order_acquire)) {
        std::this_thread::yield();
      }
      domain.EndRead();
    });

    WaitFor(reader_inside);
    domain.Retire([&] { cleaned.store(true, std::memory_order_release); });

    std::thread synchronizer([&] {
      domain.Synchronize();
      synchronized.store(true, std::memory_order_release);
    });

    std::this_thread::sleep_for(30ms);
    REQUIRE_FALSE(synchronized.load(std::memory_order_acquire));
    REQUIRE_FALSE(cleaned.load(std::memory_order_acquire));

    release_reader.store(true, std::memory_order_release);
    reader.join();
    synchronizer.join();

    REQUIRE(synchronized.load(std::memory_order_acquire));
    REQUIRE(cleaned.load(std::memory_order_acquire));

    // Move the epoch so the next iteration enters at the opposite parity.
    domain.Synchronize();
  }
}

TEST_CASE("RcuDomain supports out-of-order per-thread domain usage", "[rcu]") {
  RcuDomain first;
  RcuDomain second;
  RcuDomain third;
  std::atomic<int> cleaned{0};

  std::thread reader([&] {
    third.BeginRead();
    third.EndRead();
    first.BeginRead();
    first.EndRead();
    second.BeginRead();
    second.EndRead();
  });
  reader.join();

  first.Retire([&] { cleaned.fetch_add(1, std::memory_order_relaxed); });
  first.Synchronize();
  second.Retire([&] { cleaned.fetch_add(1, std::memory_order_relaxed); });
  second.Synchronize();
  third.Retire([&] { cleaned.fetch_add(1, std::memory_order_relaxed); });
  third.Synchronize();

  REQUIRE(cleaned.load(std::memory_order_acquire) == 3);
}

TEST_CASE(
    "RcuDomain keeps tracking a reader after the thread entry vector grows",
    "[rcu]") {
  RcuDomain first;
  std::atomic<bool> reader_inside{false};
  std::atomic<bool> release_reader{false};
  std::atomic<bool> cleaned{false};
  std::atomic<bool> synchronized{false};

  std::thread reader([&] {
    first.BeginRead();
    {
      // A second domain grows the thread local vector, which relocates the
      // first entry. Handing it over as the vector moves would mark an entry
      // that is still in use as dead.
      RcuDomain second;
      second.BeginRead();
      second.EndRead();
    }
    reader_inside.store(true, std::memory_order_release);
    while (!release_reader.load(std::memory_order_acquire)) {
      std::this_thread::yield();
    }
    first.EndRead();
  });

  WaitFor(reader_inside);
  first.Retire([&] { cleaned.store(true, std::memory_order_release); });
  std::thread synchronizer([&] {
    first.Synchronize();
    synchronized.store(true, std::memory_order_release);
  });

  std::this_thread::sleep_for(50ms);
  REQUIRE_FALSE(synchronized.load(std::memory_order_acquire));
  REQUIRE_FALSE(cleaned.load(std::memory_order_acquire));

  release_reader.store(true, std::memory_order_release);
  reader.join();
  synchronizer.join();
  REQUIRE(cleaned.load(std::memory_order_acquire));
}

TEST_CASE("RcuDomain destroys entries of threads that exited before it",
          "[rcu]") {
  std::atomic<bool> exited{false};
  {
    RcuDomain domain;
    std::thread reader([&] {
      domain.BeginRead();
      domain.EndRead();
      exited.store(true, std::memory_order_release);
    });
    reader.join();
    REQUIRE(exited.load(std::memory_order_acquire));
  }
}

TEST_CASE("RcuDomain hands entries back to threads that outlive it", "[rcu]") {
  std::atomic<bool> used{false};
  std::thread reader([&] {
    {
      RcuDomain domain;
      domain.BeginRead();
      domain.EndRead();
    }
    used.store(true, std::memory_order_release);
  });
  reader.join();
  REQUIRE(used.load(std::memory_order_acquire));
}

TEST_CASE("RcuDomain reaps the state of an exited thread", "[rcu]") {
  RcuDomain domain;

  std::thread reader([&] {
    domain.BeginRead();
    domain.EndRead();
  });
  reader.join();

  std::atomic<bool> cleaned{false};
  domain.Retire([&] { cleaned.store(true, std::memory_order_release); });
  domain.Synchronize();

  REQUIRE(cleaned.load(std::memory_order_acquire));
}

TEST_CASE("RcuDomain can synchronize on destruction", "[rcu]") {
  std::atomic<bool> cleaned{false};
  {
    RcuDomain domain(true);
    REQUIRE(domain.IsSyncOnDestroy());
    domain.Retire([&] { cleaned.store(true, std::memory_order_release); });
  }
  REQUIRE(cleaned.load(std::memory_order_acquire));
}

TEST_CASE("RcuDomain::SetSyncOnDestroy controls destruction behavior",
          "[rcu]") {
  std::atomic<bool> cleaned{false};
  {
    RcuDomain domain;
    REQUIRE_FALSE(domain.IsSyncOnDestroy());
    domain.SetSyncOnDestroy(true);
    REQUIRE(domain.IsSyncOnDestroy());
    domain.Retire([&] { cleaned.store(true, std::memory_order_release); });
  }
  REQUIRE(cleaned.load(std::memory_order_acquire));
}

TEST_CASE("RcuObject supports read, update and clear", "[rcu]") {
  RcuDomain domain;
  RcuObject<int> object(&domain, true);

  int observed = 0;
  object.Read([&](int* value) { observed = value == nullptr ? -1 : *value; });
  REQUIRE(observed == -1);

  object.EmplaceUpdate(42);
  object.Read([&](int* value) { observed = value == nullptr ? -1 : *value; });
  REQUIRE(observed == 42);

  object.Clear();
  object.Read([&](int* value) { observed = value == nullptr ? -1 : *value; });
  REQUIRE(observed == -1);
}

TEST_CASE("RcuObject::Update with the current pointer is a no-op", "[rcu]") {
  RcuDomain domain;
  std::atomic<int> deleted{0};
  RcuObject<int, CountingDeleter> object(&domain, true,
                                         CountingDeleter{&deleted});

  auto* value = new int(5);
  object.Update(value);
  object.Update(value);

  int observed = 0;
  object.Read(
      [&](int* current) { observed = current == nullptr ? -1 : *current; });
  REQUIRE(observed == 5);
  REQUIRE(deleted.load(std::memory_order_acquire) == 0);

  object.Clear();
  REQUIRE(deleted.load(std::memory_order_acquire) == 1);
}

TEST_CASE("RcuObject::Read releases the read lock when the callback throws",
          "[rcu]") {
  RcuDomain domain;
  RcuObject<int> object(&domain, true);
  object.EmplaceUpdate(1);

  REQUIRE_THROWS_AS(object.Read([](int*) { throw std::runtime_error("boom"); }),
                    std::runtime_error);

  object.EmplaceUpdate(2);
  int observed = 0;
  object.Read([&](int* value) { observed = value == nullptr ? -1 : *value; });
  REQUIRE(observed == 2);
}

TEST_CASE("RcuObject clears the value on destruction when requested", "[rcu]") {
  RcuDomain domain;
  std::atomic<int> deleted{0};
  {
    RcuObject<int, CountingDeleter> object(&domain, true,
                                           CountingDeleter{&deleted});
    object.EmplaceUpdate(7);
    REQUIRE(deleted.load(std::memory_order_acquire) == 0);
  }
  REQUIRE(deleted.load(std::memory_order_acquire) == 1);
}

TEST_CASE("RcuObject defaults to the process wide domain", "[rcu]") {
  REQUIRE(RcuDomain::Default() == RcuDomain::Default());

  {
    RcuObject<int> object;
    object.EmplaceUpdate(41);
    object.Read([](int* value) { REQUIRE(*value == 41); });
    object.Clear();
  }
  {
    RcuObject<int> object(true);
    object.EmplaceUpdate(42);
  }

  // The default domain does not synchronize on destruction, so whoever retired
  // into it drains it.
  RcuDomain::Default()->Synchronize();
}
TEST_CASE("RcuObject::SetClearOnDestroy controls destruction behavior",
          "[rcu]") {
  RcuDomain domain;
  std::atomic<int> deleted{0};
  {
    RcuObject<int, CountingDeleter> object(&domain, CountingDeleter{&deleted});
    REQUIRE_FALSE(object.IsClearOnDestroy());
    object.SetClearOnDestroy(true);
    REQUIRE(object.IsClearOnDestroy());
    object.EmplaceUpdate(3);
  }
  REQUIRE(deleted.load(std::memory_order_acquire) == 1);
}

TEST_CASE("RcuObject::Update can defer the grace period", "[rcu]") {
  RcuDomain domain;
  std::atomic<int> deleted{0};
  RcuObject<int, CountingDeleter> object(&domain, true,
                                         CountingDeleter{&deleted});

  object.Update(new int(1), false);
  object.Update(new int(2), false);
  REQUIRE(deleted.load(std::memory_order_acquire) == 0);

  domain.Synchronize();
  REQUIRE(deleted.load(std::memory_order_acquire) == 1);

  object.Clear();
  REQUIRE(deleted.load(std::memory_order_acquire) == 2);
}

TEST_CASE("RcuObject supports concurrent readers and writers", "[rcu]") {
  RcuDomain domain;
  RcuObject<int> object(&domain, true);
  object.EmplaceUpdate(0);

  std::atomic<bool> stop{false};
  std::atomic<bool> saw_null{false};

  std::vector<std::thread> readers;
  for (int i = 0; i < 2; ++i) {
    readers.emplace_back([&] {
      while (!stop.load(std::memory_order_acquire)) {
        object.Read([&](int* value) {
          if (value == nullptr) {
            saw_null.store(true, std::memory_order_release);
          }
        });
      }
    });
  }

  std::vector<std::thread> writers;
  for (int i = 0; i < 2; ++i) {
    writers.emplace_back([&] {
      for (int j = 0; j < 200; ++j) {
        object.EmplaceUpdate(j);
      }
    });
  }
  for (auto& writer : writers) {
    writer.join();
  }
  stop.store(true, std::memory_order_release);
  for (auto& reader : readers) {
    reader.join();
  }

  REQUIRE_FALSE(saw_null.load(std::memory_order_acquire));
  int observed = -1;
  object.Read([&](int* value) { observed = value == nullptr ? -1 : *value; });
  REQUIRE(observed >= 0);
}

TEST_CASE("RcuDomain reclaims retired objects after all readers finish",
          "[rcu]") {
  RcuDomain domain;
  std::atomic<bool> stop{false};
  std::atomic<int> cleaned{0};

  std::vector<std::thread> readers;
  for (int i = 0; i < 4; ++i) {
    readers.emplace_back([&] {
      while (!stop.load(std::memory_order_acquire)) {
        domain.BeginRead();
        domain.EndRead();
      }
    });
  }

  constexpr int kIterations = 200;
  for (int i = 0; i < kIterations; ++i) {
    domain.Retire([&] { cleaned.fetch_add(1, std::memory_order_relaxed); });
    domain.Synchronize();
  }

  stop.store(true, std::memory_order_release);
  for (auto& reader : readers) {
    reader.join();
  }

  domain.Retire([&] { cleaned.fetch_add(1, std::memory_order_relaxed); });
  domain.Synchronize();

  REQUIRE(cleaned.load(std::memory_order_acquire) == kIterations + 1);
}

TEST_CASE("RcuDomain read path benchmark", "[!benchmark]") {
  RcuDomain domain;

  BENCHMARK("BeginRead/EndRead") {
    domain.BeginRead();
    domain.EndRead();
  };

  BENCHMARK("nested BeginRead/EndRead x4") {
    domain.BeginRead();
    domain.BeginRead();
    domain.BeginRead();
    domain.BeginRead();
    domain.EndRead();
    domain.EndRead();
    domain.EndRead();
    domain.EndRead();
  };
}

TEST_CASE("RcuDomain retire benchmark", "[!benchmark]") {
  RcuDomain domain;

  BENCHMARK("Retire + Synchronize") {
    domain.Retire([] {});
    domain.Synchronize();
  };
}

TEST_CASE("RcuObject benchmark", "[!benchmark]") {
  RcuDomain domain;
  RcuObject<int> object(&domain, true);
  object.EmplaceUpdate(42);

  BENCHMARK("Read") {
    int value = 0;
    object.Read(
        [&](int* current) { value = current == nullptr ? -1 : *current; });
    return value;
  };

  BENCHMARK("EmplaceUpdate (with synchronization)") {
    object.EmplaceUpdate(42);
  };
}

TEST_CASE("Mutex baseline benchmark", "[!benchmark]") {
  std::mutex mutex;
  BENCHMARK("std::mutex lock/unlock") {
    std::lock_guard<std::mutex> lock(mutex);
  };

  std::shared_mutex shared_mutex;
  BENCHMARK("std::shared_mutex lock_shared/unlock_shared") {
    std::shared_lock<std::shared_mutex> lock(shared_mutex);
  };

  BENCHMARK("std::shared_mutex lock/unlock") {
    std::lock_guard<std::shared_mutex> lock(shared_mutex);
  };

  int value = 42;
  std::atomic<int*> pointer{&value};
  BENCHMARK("std::shared_mutex read + load") {
    std::shared_lock<std::shared_mutex> lock(shared_mutex);
    return *pointer.load(std::memory_order_acquire);
  };
}
