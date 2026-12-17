#include "cru/base/concurrent/StopToken.h"

#include <catch2/catch_test_macros.hpp>

#include <utility>
#include <vector>

using cru::concurrent::StopToken;
using cru::concurrent::StopTokenCleanupRevoker;
using cru::concurrent::StopTokenSource;

TEST_CASE("StopTokenSource tracks stop requests", "[concurrent][stop-token]") {
  StopTokenSource source;
  REQUIRE(source.IsValid());
  REQUIRE_FALSE(source.IsStopRequested());

  REQUIRE(source.RequestStop());
  REQUIRE_FALSE(source.RequestStop());
  REQUIRE(source.IsStopRequested());
}

TEST_CASE("StopToken observes the state of its source",
          "[concurrent][stop-token]") {
  StopTokenSource source;
  StopToken token = source.CreateToken();
  REQUIRE(token.IsValid());
  REQUIRE_FALSE(token.IsStopRequested());

  source.RequestStop();
  REQUIRE(token.IsStopRequested());
}

TEST_CASE("StopTokenSource copies share the same state",
          "[concurrent][stop-token]") {
  StopTokenSource source;
  StopTokenSource copy = source;
  REQUIRE(copy.IsValid());
  REQUIRE(copy.CreateToken().IsValid());

  REQUIRE(copy.RequestStop());
  REQUIRE(source.IsStopRequested());

  StopTokenSource moved = std::move(source);
  REQUIRE_FALSE(source.IsValid());
  REQUIRE(moved.IsValid());
  REQUIRE(moved.IsStopRequested());
}

TEST_CASE("StopToken can be copied and moved", "[concurrent][stop-token]") {
  StopTokenSource source;
  StopToken token = source.CreateToken();

  StopToken copy = token;
  REQUIRE(copy.IsValid());
  REQUIRE_FALSE(copy.IsStopRequested());

  StopToken moved = std::move(copy);
  REQUIRE_FALSE(copy.IsValid());
  REQUIRE(moved.IsValid());

  source.RequestStop();
  REQUIRE(token.IsStopRequested());
  REQUIRE(moved.IsStopRequested());
}

TEST_CASE("StopToken cleanups can be added from tokens and sources",
          "[concurrent][stop-token]") {
  StopTokenSource source;
  StopToken token = source.CreateToken();
  std::vector<int> order;

  auto first = token.AddCleanup([&] { order.push_back(1); });
  auto second = source.AddCleanup([&] { order.push_back(2); });
  auto third = token.AddCleanup([&] { order.push_back(3); });

  second();
  source.RunCleanup();
  REQUIRE(order == std::vector<int>{1, 3});

  source.RunCleanup();
  REQUIRE(order == std::vector<int>{1, 3});
}

TEST_CASE("Cleanup added during RunCleanup runs in the same drain",
          "[concurrent][stop-token]") {
  StopTokenSource source;
  std::vector<int> order;

  source.AddCleanup([&] {
    order.push_back(1);
    source.AddCleanup([&] { order.push_back(2); });
  });

  source.RunCleanup();
  REQUIRE(order == std::vector<int>{1, 2});
}

TEST_CASE("StopTokenCleanupRevoker is safe after state destruction",
          "[concurrent][stop-token]") {
  StopTokenCleanupRevoker revoker = [] {
    StopTokenSource source;
    return source.AddCleanup([] {});
  }();

  REQUIRE_NOTHROW(revoker());
}
