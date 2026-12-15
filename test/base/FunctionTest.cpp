#include "cru/base/Function.h"

#include <catch2/catch_test_macros.hpp>

#include <functional>
#include <memory>
#include <type_traits>
#include <utility>

namespace {

int AddOne(int x) { return x + 1; }

int AddOneNoexcept(int x) noexcept { return x + 1; }

struct Sample {
  int value = 0;

  int Increment(int delta) {
    value += delta;
    return value;
  }

  int Get() const { return value; }
};

struct MoveOnlyCallable {
  std::unique_ptr<int> value;

  int operator()() const { return *value; }
};

struct LvalueQualifiedCallable {
  int* count;

  void operator()() & { (*count)++; }
};

struct RvalueQualifiedCallable {
  void operator()() && {}
};

}  // namespace

static_assert(!std::is_copy_constructible_v<cru::Function<void()>>);
static_assert(!std::is_copy_assignable_v<cru::Function<void()>>);
static_assert(std::is_move_constructible_v<cru::Function<void()>>);
static_assert(std::is_move_assignable_v<cru::Function<void()>>);
static_assert(std::is_default_constructible_v<cru::Function<void()>>);
static_assert(std::is_constructible_v<cru::Function<void()>, std::nullptr_t>);
static_assert(!std::is_constructible_v<cru::Function<void()>, int>);
static_assert(
    !std::is_constructible_v<cru::Function<int()>, MoveOnlyCallable&>);
static_assert(std::is_constructible_v<cru::Function<int()>, MoveOnlyCallable>);
static_assert(
    !std::is_constructible_v<cru::Function<void()>, RvalueQualifiedCallable>);
static_assert(std::is_same_v<cru::CallableSignature<int(int)>, int(int)>);
static_assert(std::is_same_v<cru::CallableSignature<int (*)(int)>, int(int)>);
static_assert(
    std::is_same_v<cru::CallableSignature<int (*)(int) noexcept>, int(int)>);
static_assert(
    std::is_same_v<cru::CallableSignature<LvalueQualifiedCallable>, void()>);
static_assert(std::is_same_v<cru::CallableSignature<int (Sample::*)(int)>,
                             int(Sample&, int)>);

TEST_CASE("Function should be empty by default.", "[function]") {
  cru::Function<void()> function;

  REQUIRE_FALSE(function);
  REQUIRE(function == nullptr);
  REQUIRE_THROWS_AS(function(), std::bad_function_call);
}

TEST_CASE("Function should be empty when constructed from nullptr.",
          "[function]") {
  cru::Function<void()> function = nullptr;

  REQUIRE_FALSE(function);
  REQUIRE(function == nullptr);
}

TEST_CASE("Function should accept lvalue callable.", "[function]") {
  auto callable = [offset = 10](int x) { return offset + x; };
  cru::Function<int(int)> function(callable);

  REQUIRE(function);
  REQUIRE(function != nullptr);
  REQUIRE(function(5) == 15);
}

TEST_CASE("Function should accept function pointer.", "[function]") {
  cru::Function<int(int)> function(AddOne);

  REQUIRE(function(5) == 6);
}

TEST_CASE("Function should accept and move move-only callable.", "[function]") {
  cru::Function<int()> function(MoveOnlyCallable{std::make_unique<int>(42)});

  REQUIRE(function() == 42);

  cru::Function<int()> moved(std::move(function));
  REQUIRE(!function);
  REQUIRE(moved() == 42);

  cru::Function<int()> assigned;
  assigned = std::move(moved);
  REQUIRE(!moved);
  REQUIRE(assigned() == 42);
}

TEST_CASE("Function should invoke mutable callable through const call.",
          "[function]") {
  cru::Function<int()> function([x = 0]() mutable { return ++x; });
  const auto& const_function = function;

  REQUIRE(const_function() == 1);
  REQUIRE(const_function() == 2);
}

TEST_CASE("Function should support lvalue-qualified callable.", "[function]") {
  int count = 0;
  cru::Function<void()> function(LvalueQualifiedCallable{&count});

  function();
  function();

  REQUIRE(count == 2);
}

TEST_CASE("Function should forward arguments.", "[function]") {
  cru::Function<void(int&)> increment([](int& x) { x++; });
  int value = 0;
  increment(value);
  REQUIRE(value == 1);

  cru::Function<int(std::unique_ptr<int>)> dereference(
      [](std::unique_ptr<int> pointer) { return *pointer; });
  REQUIRE(dereference(std::make_unique<int>(7)) == 7);
}

TEST_CASE("Function should swap.", "[function]") {
  cru::Function<int()> left([] { return 1; });
  cru::Function<int()> right([] { return 2; });

  left.swap(right);
  REQUIRE(left() == 2);
  REQUIRE(right() == 1);

  cru::swap(left, right);
  REQUIRE(left() == 1);
  REQUIRE(right() == 2);
}

TEST_CASE(
    "Function should be empty when constructed from null function pointer.",
    "[function]") {
  void (*null_pointer)() = nullptr;
  cru::Function<void()> function(null_pointer);

  REQUIRE_FALSE(function);
  REQUIRE(function == nullptr);
  REQUIRE_THROWS_AS(function(), std::bad_function_call);

  int (Sample::*null_member)(int) = nullptr;
  cru::Function<int(Sample&, int)> member_function(null_member);
  REQUIRE_FALSE(member_function);
}

TEST_CASE("Function with void return should accept non-void callable.",
          "[function]") {
  cru::Function<void()> function([] { return 42; });
  REQUIRE_NOTHROW(function());

  cru::Function<void(int&)> increment([](int& x) { return ++x; });
  int value = 0;
  increment(value);
  REQUIRE(value == 1);
}

TEST_CASE("Function should deduce type from callable.", "[function]") {
  cru::Function lambda([](int x) { return x + 1; });
  static_assert(std::is_same_v<decltype(lambda), cru::Function<int(int)>>);
  REQUIRE(lambda(1) == 2);

  cru::Function mutable_lambda([x = 0](int y) mutable { return x + y; });
  static_assert(
      std::is_same_v<decltype(mutable_lambda), cru::Function<int(int)>>);
  REQUIRE(mutable_lambda(2) == 2);

  int (*pointer)(int) = AddOne;
  cru::Function from_pointer(pointer);
  static_assert(
      std::is_same_v<decltype(from_pointer), cru::Function<int(int)>>);
  REQUIRE(from_pointer(1) == 2);

  cru::Function from_function(AddOne);
  static_assert(
      std::is_same_v<decltype(from_function), cru::Function<int(int)>>);
  REQUIRE(from_function(1) == 2);

  cru::Function from_noexcept_function(AddOneNoexcept);
  static_assert(std::is_same_v<decltype(from_noexcept_function),
                               cru::Function<int(int)>>);
  REQUIRE(from_noexcept_function(1) == 2);

  int count = 0;
  cru::Function lvalue_qualified(LvalueQualifiedCallable{&count});
  static_assert(
      std::is_same_v<decltype(lvalue_qualified), cru::Function<void()>>);
  lvalue_qualified();
  REQUIRE(count == 1);

  cru::Function member_function(&Sample::Increment);
  static_assert(std::is_same_v<decltype(member_function),
                               cru::Function<int(Sample&, int)>>);
  Sample sample;
  REQUIRE(member_function(sample, 2) == 2);

  cru::Function const_member_function(&Sample::Get);
  static_assert(std::is_same_v<decltype(const_member_function),
                               cru::Function<int(const Sample&)>>);
  REQUIRE(const_member_function(sample) == 2);
}
