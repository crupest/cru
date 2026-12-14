#include "cru/base/Guard.h"

#include <catch2/catch_test_macros.hpp>

#include <memory>
#include <type_traits>
#include <utility>

namespace {

// Guard is templated on the callable, so the traits need a concrete one.
struct Callable {
  void operator()() const {}
};

using TestGuard = cru::Guard<Callable>;

}  // namespace

static_assert(!std::is_copy_constructible_v<TestGuard>);
static_assert(!std::is_copy_assignable_v<TestGuard>);
static_assert(std::is_move_constructible_v<TestGuard>);
static_assert(std::is_move_assignable_v<TestGuard>);

TEST_CASE("Guard should run exit function on destruction.", "[guard]") {
  int calls = 0;

  {
    cru::Guard guard([&calls] { calls++; });
    REQUIRE(calls == 0);
  }

  REQUIRE(calls == 1);
}

TEST_CASE("Guard drop should cancel exit function.", "[guard]") {
  int calls = 0;

  {
    cru::Guard guard([&calls] { calls++; });
    guard.Drop();
  }

  REQUIRE(calls == 0);
}

TEST_CASE("Guard move construction should transfer exit function.", "[guard]") {
  int calls = 0;

  {
    cru::Guard original_guard([&calls] { calls++; });

    {
      cru::Guard moved_guard(std::move(original_guard));
      REQUIRE(calls == 0);
    }

    REQUIRE(calls == 1);
  }

  REQUIRE(calls == 1);
}

TEST_CASE("Guard move assignment should transfer exit function.", "[guard]") {
  int calls = 0;
  auto action = [&calls] { calls++; };
  using Guard = cru::Guard<decltype(action)>;

  {
    // Deduction needs an argument, so a default constructed guard spells the
    // callable type out.
    Guard moved_guard;

    {
      Guard original_guard(action);
      moved_guard = std::move(original_guard);
    }

    REQUIRE(calls == 0);
  }

  REQUIRE(calls == 1);
}

TEST_CASE("AnyGuard should run exit function on destruction.", "[guard]") {
  int calls = 0;

  {
    cru::AnyGuard guard([&calls] { calls++; });
    REQUIRE(calls == 0);
  }

  REQUIRE(calls == 1);
}

TEST_CASE("AnyGuard drop should cancel exit function.", "[guard]") {
  int calls = 0;

  {
    cru::AnyGuard guard([&calls] { calls++; });
    guard.Drop();
  }

  REQUIRE(calls == 0);
}

TEST_CASE("AnyGuard move construction should transfer exit function.",
          "[guard]") {
  int calls = 0;

  {
    cru::AnyGuard original_guard([&calls] { calls++; });

    {
      cru::AnyGuard moved_guard(std::move(original_guard));
      REQUIRE(calls == 0);
    }

    REQUIRE(calls == 1);
  }

  REQUIRE(calls == 1);
}

TEST_CASE("AnyGuard move assignment should transfer exit function.",
          "[guard]") {
  int calls = 0;

  {
    cru::AnyGuard moved_guard;

    {
      cru::AnyGuard original_guard([&calls] { calls++; });
      moved_guard = std::move(original_guard);
    }

    REQUIRE(calls == 0);
  }

  REQUIRE(calls == 1);
}

TEST_CASE("Guard takes a move only callable, unlike AnyGuard.", "[guard]") {
  int calls = 0;
  auto action = [&calls, token = std::make_unique<int>(1)] { calls += *token; };
  static_assert(!std::is_copy_constructible_v<decltype(action)>);

  {
    cru::Guard guard(std::move(action));
    REQUIRE(calls == 0);
  }

  REQUIRE(calls == 1);
}

TEST_CASE("AnyGuard type erases the callable, unlike Guard.", "[guard]") {
  int calls = 0;

  {
    cru::AnyGuard guard([&calls] { calls++; });
    // A different closure type, which under Guard would be a different
    // specialization and could not be assigned here. Assigning also drops the
    // action being replaced, the same as calling Drop() on it.
    guard = cru::AnyGuard([&calls] { calls += 2; });
    REQUIRE(calls == 0);
  }

  REQUIRE(calls == 2);
}
