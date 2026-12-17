#include "cru/base/Event.h"

#include <catch2/catch_test_macros.hpp>

#include <memory>

TEST_CASE("Event should work.", "[event]") {
  using cru::Event;

  Event<int&> event;

  int count = 0;
  bool triggered = false;

  auto revoker = event.AddHandler([](int& count) { count++; });
  event.AddHandler([](int& count) { count++; });
  event.AddSpyOnlyHandler([&triggered] { triggered = true; });

  event.Raise(count);
  REQUIRE(count == 2);
  REQUIRE(triggered);

  revoker();

  event.Raise(count);
  REQUIRE(count == 3);
}

TEST_CASE("Event handler state should be preserved.", "[event]") {
  using cru::Event;

  int counter1 = 0;
  Event<int&>* event = new Event<int&>();
  event->AddHandler([counter2 = 0](int& counter1) mutable {
    counter1++;
    counter2++;
    REQUIRE(counter1 == counter2);
  });

  event->Raise(counter1);
  REQUIRE(counter1 == 1);
  event->Raise(counter1);
  REQUIRE(counter1 == 2);
}

TEST_CASE("Event should support move-only handlers.", "[event]") {
  using cru::Event;

  Event<int&> event;

  int count = 0;
  int spy_count = 0;

  event.AddHandler([increment = std::make_unique<int>(2)](int& value) {
    value += *increment;
  });
  event.AddSpyOnlyHandler(
      [increment = std::make_unique<int>(1), &spy_count]() {
        spy_count += *increment;
      });

  event.Raise(count);
  REQUIRE(count == 2);
  REQUIRE(spy_count == 1);

  event.Raise(count);
  REQUIRE(count == 4);
  REQUIRE(spy_count == 2);
}

TEST_CASE("Event should support zero arguments.", "[event]") {
  cru::Event<> event;

  bool triggered = false;
  event.AddHandler([&triggered] { triggered = true; });

  event.Raise();
  REQUIRE(triggered);
}

TEST_CASE("Event should support multiple arguments.", "[event]") {
  cru::Event<int, int&> event;

  event.AddHandler([](int delta, int& value) { value += delta; });

  int value = 0;
  event.Raise(2, value);
  REQUIRE(value == 2);
  event.Raise(3, value);
  REQUIRE(value == 5);
}
