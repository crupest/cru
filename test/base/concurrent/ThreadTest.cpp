#include "cru/base/concurrent/Thread.h"

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <memory>
#include <thread>
#include <utility>

using cru::concurrent::StoppableThread;
using cru::concurrent::StopToken;

namespace {
void WaitFor(const std::atomic<bool>& flag) {
  while (!flag.load(std::memory_order_acquire)) {
    std::this_thread::yield();
  }
}
}  // namespace

TEST_CASE("StoppableThread passes stop token in the form accepted by callable",
          "[concurrent][thread]") {
  SECTION("lvalue reference") {
    std::atomic<bool> ok{false};
    StoppableThread thread([&](StopToken& token) {
      ok.store(token.IsValid() && !token.IsStopRequested());
    });
    thread.join();
    REQUIRE(ok.load());
  }

  SECTION("rvalue reference") {
    std::atomic<bool> ok{false};
    StoppableThread thread([&](StopToken&& token) {
      ok.store(token.IsValid() && !token.IsStopRequested());
    });
    thread.join();
    REQUIRE(ok.load());
  }

  SECTION("by value") {
    std::atomic<bool> ok{false};
    StoppableThread thread([&](StopToken token) {
      ok.store(token.IsValid() && !token.IsStopRequested());
    });
    thread.join();
    REQUIRE(ok.load());
  }

  SECTION("no token") {
    std::atomic<bool> called{false};
    StoppableThread thread([&] { called.store(true); });
    thread.join();
    REQUIRE(called.load());
  }
}

TEST_CASE("StoppableThread forwards arguments to the callable",
          "[concurrent][thread]") {
  std::atomic<int> result{0};
  auto value = std::make_unique<int>(42);

  StoppableThread thread(
      [&](StopToken token, std::unique_ptr<int> input) {
        result.store(token.IsValid() ? *input : -1);
      },
      std::move(value));

  REQUIRE(value == nullptr);
  thread.join();
  REQUIRE(result.load() == 42);
}

TEST_CASE("StoppableThread can request stop and observe the stop state",
          "[concurrent][thread]") {
  std::atomic<bool> started{false};
  std::atomic<bool> exited{false};

  StoppableThread thread([&](StopToken token) {
    started.store(true);
    while (!token.IsStopRequested()) std::this_thread::yield();
    exited.store(true);
  });

  WaitFor(started);
  REQUIRE_FALSE(thread.IsStopRequested());

  thread.RequestStop();
  REQUIRE(thread.IsStopRequested());

  thread.join();
  REQUIRE(exited.load());
  REQUIRE_FALSE(thread.joinable());
}

TEST_CASE("StoppableThread::GetStopToken shares the stop state",
          "[concurrent][thread]") {
  StoppableThread thread([](StopToken token) {
    while (!token.IsStopRequested()) std::this_thread::yield();
  });

  StopToken token = thread.GetStopToken();
  REQUIRE(token.IsValid());
  REQUIRE_FALSE(token.IsStopRequested());

  thread.RequestStop();
  REQUIRE(token.IsStopRequested());
  thread.join();
}

TEST_CASE("StoppableThread cleanups run when the worker exits",
          "[concurrent][thread]") {
  std::atomic<bool> registered{false};
  std::atomic<bool> release{false};
  std::atomic<int> cleaned{0};

  StoppableThread thread([&](StopToken token) {
    auto revoker = token.AddCleanup([&] { cleaned.fetch_add(1); });
    revoker();
    token.AddCleanup([&] { cleaned.fetch_add(10); });
    registered.store(true);
    while (!release.load(std::memory_order_acquire)) std::this_thread::yield();
  });

  WaitFor(registered);
  REQUIRE(cleaned.load() == 0);

  release.store(true, std::memory_order_release);
  thread.join();
  REQUIRE(cleaned.load() == 10);
}

TEST_CASE("StoppableThread cleanups can be registered and revoked externally",
          "[concurrent][thread]") {
  std::atomic<int> cleaned{0};

  StoppableThread thread([&](StopToken token) {
    while (!token.IsStopRequested()) std::this_thread::yield();
  });

  thread.AddCleanup([&] { cleaned.fetch_add(100); });
  StopToken token = thread.GetStopToken();
  auto first = token.AddCleanup([&] { cleaned.fetch_add(1); });
  auto second = token.AddCleanup([&] { cleaned.fetch_add(2); });
  first();
  (void)second;

  thread.RequestStop();
  thread.join();
  REQUIRE(cleaned.load() == 102);
}

TEST_CASE("StoppableThread destructor stops and joins by default",
          "[concurrent][thread]") {
  std::atomic<bool> stopped{false};
  {
    StoppableThread thread([&](StopToken token) {
      while (!token.IsStopRequested()) std::this_thread::yield();
      stopped.store(true);
    });
  }
  REQUIRE(stopped.load());
}

TEST_CASE("StoppableThread honors auto stop and auto join flags",
          "[concurrent][thread]") {
  SECTION("auto stop disabled") {
    std::atomic<bool> release{false};
    std::atomic<bool> did_work{false};
    std::atomic<bool> saw_stop_request{true};

    {
      StoppableThread thread([&](StopToken token) {
        while (!release.load(std::memory_order_acquire)) {
          std::this_thread::yield();
        }
        saw_stop_request.store(token.IsStopRequested());
        did_work.store(true);
      });
      thread.SetAutoStop(false);
      REQUIRE_FALSE(thread.IsAutoStop());
      release.store(true);
    }

    REQUIRE(did_work.load());
    REQUIRE_FALSE(saw_stop_request.load());
  }

  SECTION("auto join disabled") {
    StoppableThread thread([](StopToken token) {
      while (!token.IsStopRequested()) std::this_thread::yield();
    });
    thread.SetAutoJoin(false);
    REQUIRE_FALSE(thread.IsAutoJoin());

    thread.RequestStop();
    thread.join();
    REQUIRE_FALSE(thread.joinable());
  }
}

TEST_CASE("StoppableThread can be moved while the worker is running",
          "[concurrent][thread]") {
  std::atomic<bool> started{false};
  std::atomic<bool> finished{false};

  auto original = std::make_unique<StoppableThread>([&](StopToken token) {
    started.store(true);
    while (!token.IsStopRequested()) std::this_thread::yield();
    finished.store(true);
  });
  WaitFor(started);

  StoppableThread moved(std::move(*original));
  original.reset();

  moved.RequestStop();
  moved.join();
  REQUIRE(finished.load());
}

TEST_CASE("StoppableThread move assignment releases the old thread",
          "[concurrent][thread]") {
  std::atomic<bool> first_finished{false};
  std::atomic<bool> second_finished{false};

  StoppableThread first([&](StopToken token) {
    while (!token.IsStopRequested()) std::this_thread::yield();
    first_finished.store(true);
  });
  StoppableThread second([&](StopToken token) {
    while (!token.IsStopRequested()) std::this_thread::yield();
    second_finished.store(true);
  });

  first = std::move(second);
  REQUIRE(first_finished.load());
  REQUIRE_FALSE(second.joinable());

  first.RequestStop();
  first.join();
  REQUIRE(second_finished.load());
}

TEST_CASE("StoppableThread can be assigned to after being moved from",
          "[concurrent][thread]") {
  StoppableThread first([](StopToken token) {
    while (!token.IsStopRequested()) std::this_thread::yield();
  });
  StoppableThread second(std::move(first));

  first = std::move(second);
  REQUIRE(first.joinable());

  first.RequestStop();
  first.join();
}

TEST_CASE("Default constructed StoppableThread has no worker",
          "[concurrent][thread]") {
  StoppableThread thread;
  REQUIRE_FALSE(thread.joinable());
}

TEST_CASE("StoppableThread::Start starts a default constructed worker",
          "[concurrent][thread]") {
  StoppableThread thread;
  std::atomic<bool> started{false};
  std::atomic<bool> token_valid{false};

  thread.Start([&](StopToken token) {
    token_valid.store(token.IsValid() && !token.IsStopRequested());
    started.store(true);
    while (!token.IsStopRequested()) std::this_thread::yield();
  });

  REQUIRE(thread.joinable());
  WaitFor(started);
  REQUIRE(started.load());
  REQUIRE(token_valid.load());

  thread.RequestStop();
  thread.join();
  REQUIRE_FALSE(thread.joinable());
}

TEST_CASE("StoppableThread::Start rejects starting twice",
          "[concurrent][thread]") {
  std::atomic<bool> started{false};
  std::atomic<bool> finished{false};
  std::atomic<bool> second_started{false};

  StoppableThread thread([&](StopToken token) {
    started.store(true);
    while (!token.IsStopRequested()) std::this_thread::yield();
    finished.store(true);
  });
  WaitFor(started);

  REQUIRE_THROWS_AS(thread.Start([&] { second_started.store(true); }),
                    cru::Exception);

  thread.RequestStop();
  thread.join();
  REQUIRE(finished.load());
  REQUIRE_FALSE(second_started.load());
}

TEST_CASE("StoppableThread::Start runs cleanups registered before start",
          "[concurrent][thread]") {
  StoppableThread thread;
  std::atomic<int> cleaned{0};
  std::atomic<bool> finished{false};

  thread.AddCleanup([&] { cleaned.fetch_add(1, std::memory_order_relaxed); });
  thread.Start([&] { finished.store(true); });
  thread.join();

  REQUIRE(finished.load());
  REQUIRE(cleaned.load(std::memory_order_acquire) == 1);
}

TEST_CASE("StoppableThread move assignment updates started state",
          "[concurrent][thread]") {
  SECTION("moving a started thread into an unstarted one keeps it started") {
    StoppableThread unstarted;
    std::atomic<bool> started{false};
    StoppableThread running([&](StopToken token) {
      started.store(true);
      while (!token.IsStopRequested()) std::this_thread::yield();
    });
    WaitFor(started);

    unstarted = std::move(running);
    REQUIRE(unstarted.joinable());
    REQUIRE_FALSE(running.joinable());
    REQUIRE_THROWS_AS(unstarted.Start([] {}), cru::Exception);

    unstarted.RequestStop();
    unstarted.join();
  }

  SECTION("moving an unstarted thread into a started one allows starting it") {
    std::atomic<bool> old_finished{false};
    StoppableThread running([&](StopToken token) {
      while (!token.IsStopRequested()) std::this_thread::yield();
      old_finished.store(true);
    });
    StoppableThread unstarted;

    running = std::move(unstarted);
    REQUIRE(old_finished.load());
    REQUIRE_FALSE(running.joinable());

    std::atomic<bool> new_finished{false};
    running.Start([&] { new_finished.store(true); });
    running.join();
    REQUIRE(new_finished.load());
  }
}

TEST_CASE("StoppableThread move construction preserves started state",
          "[concurrent][thread]") {
  std::atomic<bool> started{false};
  StoppableThread original([&](StopToken token) {
    started.store(true);
    while (!token.IsStopRequested()) std::this_thread::yield();
  });
  WaitFor(started);

  StoppableThread moved(std::move(original));
  REQUIRE(moved.joinable());
  REQUIRE_FALSE(original.joinable());
  REQUIRE_THROWS_AS(moved.Start([] {}), cru::Exception);

  moved.RequestStop();
  moved.join();
}
