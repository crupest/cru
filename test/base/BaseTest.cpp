#include "cru/base/Base.h"

#include <catch2/catch_test_macros.hpp>

#include <string_view>

using cru::Exception;
using cru::Index;

namespace {
template <typename Action>
void RequireThrowsWithArgumentName(Action action,
                                   std::string_view argument_name) {
  try {
    action();
    FAIL("Expected argument check to throw");
  } catch (const Exception& exception) {
    REQUIRE(std::string_view(exception.what()).find(argument_name) !=
            std::string_view::npos);
  }
}
}  // namespace

TEST_CASE("CRU_CHECK_ARG_NONNULL validates null arguments", "[base]") {
  int value = 0;
  int* argument = &value;

  REQUIRE_NOTHROW([&] { CRU_CHECK_ARG_NONNULL(argument); }());

  argument = nullptr;
  RequireThrowsWithArgumentName([&] { CRU_CHECK_ARG_NONNULL(argument); },
                                "argument");
}

TEST_CASE("CRU_CHECK_ARG_NO_LESS_THAN validates minimum value", "[base]") {
  Index argument = 5;
  Index min = 5;

  REQUIRE_NOTHROW([&] { CRU_CHECK_ARG_NO_LESS_THAN(argument, min); }());

  argument = 4;
  RequireThrowsWithArgumentName(
      [&] { CRU_CHECK_ARG_NO_LESS_THAN(argument, min); }, "argument");
}

TEST_CASE("CRU_CHECK_ARG_NO_GREATER_THAN validates maximum value", "[base]") {
  Index argument = 5;
  Index max = 5;

  REQUIRE_NOTHROW([&] { CRU_CHECK_ARG_NO_GREATER_THAN(argument, max); }());

  argument = 6;
  RequireThrowsWithArgumentName(
      [&] { CRU_CHECK_ARG_NO_GREATER_THAN(argument, max); }, "argument");
}

TEST_CASE("CRU_CHECK_ARG_RANGE validates range", "[base]") {
  Index argument = 2;
  Index min = 2;
  Index max = 5;

  REQUIRE_NOTHROW([&] { CRU_CHECK_ARG_RANGE(argument, min, max); }());

  argument = 4;
  REQUIRE_NOTHROW([&] { CRU_CHECK_ARG_RANGE(argument, min, max); }());

  argument = 1;
  RequireThrowsWithArgumentName(
      [&] { CRU_CHECK_ARG_RANGE(argument, min, max); }, "argument");

  argument = 5;
  RequireThrowsWithArgumentName(
      [&] { CRU_CHECK_ARG_RANGE(argument, min, max); }, "argument");
}
