/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/nui/nui_tilt_call_watch.h"

#include <cstdint>

#include "third_party/catch/include/catch.hpp"

namespace xe {
namespace nui {
namespace test {

namespace {

// The pump's patience with one call into the sensor, as the backend uses it.
constexpr int64_t kTimeoutMs = 2000;

}  // namespace

TEST_CASE("A call that returns in time is never taken over", "[nui][tilt]") {
  TiltCallWatch watch;
  REQUIRE(watch.BeginCall(1000));
  CHECK(watch.CallStartedAt() == 1000);
  CHECK_FALSE(watch.TakeOverIfStuck(2999, kTimeoutMs));
  CHECK(watch.EndCall());
  CHECK(watch.CallStartedAt() == TiltCallWatch::kIdle);
  // Idle is never stuck, however long it lasts.
  CHECK_FALSE(watch.TakeOverIfStuck(100000, kTimeoutMs));
  CHECK_FALSE(watch.IsTakenOver());
  CHECK(watch.BeginCall(100001));
}

TEST_CASE("A call still in flight past the timeout is taken over",
          "[nui][tilt]") {
  TiltCallWatch watch;
  REQUIRE(watch.BeginCall(1000));
  CHECK(watch.TakeOverIfStuck(3000, kTimeoutMs));
  CHECK(watch.IsTakenOver());
  // When the stuck call does return, the thread learns it has been given up
  // on, and may make no other call.
  CHECK_FALSE(watch.EndCall());
  CHECK_FALSE(watch.BeginCall(3500));
  CHECK(watch.IsTakenOver());
}

TEST_CASE("A call that returns as the pump gives up keeps its thread",
          "[nui][tilt]") {
  // The pump reads the stamp of a call that is two seconds old...
  TiltCallWatch watch;
  REQUIRE(watch.BeginCall(1000));
  const int64_t observed = watch.CallStartedAt();
  REQUIRE(observed == 1000);
  // ...the call returns before the pump acts on what it read...
  REQUIRE(watch.EndCall());
  // ...so the take-over fails, and the thread goes on as if nothing had
  // happened. This is the race a bare flag set after the fact lost.
  CHECK_FALSE(watch.TryTakeOver(observed));
  CHECK_FALSE(watch.IsTakenOver());
  CHECK(watch.BeginCall(3250));
}

TEST_CASE("A stale observation cannot take over the thread's next call",
          "[nui][tilt]") {
  TiltCallWatch watch;
  REQUIRE(watch.BeginCall(1000));
  const int64_t observed = watch.CallStartedAt();
  REQUIRE(watch.EndCall());
  // The thread has already started its next call when the pump acts on the
  // stamp of the one before.
  REQUIRE(watch.BeginCall(3250));
  CHECK_FALSE(watch.TryTakeOver(observed));
  CHECK_FALSE(watch.IsTakenOver());
  CHECK(watch.EndCall());
}

TEST_CASE("Taking over a thread between calls stops its next call",
          "[nui][tilt]") {
  TiltCallWatch watch;
  // No call in flight: the take-over says so, and the thread's next call is
  // refused before it reaches the sensor.
  CHECK_FALSE(watch.TakeOver());
  CHECK(watch.IsTakenOver());
  CHECK_FALSE(watch.BeginCall(1000));
}

TEST_CASE("Taking over a thread inside a call reports the call in flight",
          "[nui][tilt]") {
  TiltCallWatch watch;
  REQUIRE(watch.BeginCall(1000));
  CHECK(watch.TakeOver());
  CHECK_FALSE(watch.EndCall());
  CHECK_FALSE(watch.BeginCall(1500));
}

TEST_CASE("A reset watch is ready for a new thread", "[nui][tilt]") {
  TiltCallWatch watch;
  REQUIRE(watch.BeginCall(1000));
  REQUIRE(watch.EndCall());
  watch.Reset();
  CHECK(watch.CallStartedAt() == TiltCallWatch::kIdle);
  CHECK(watch.BeginCall(2000));
  CHECK(watch.EndCall());
}

}  // namespace test
}  // namespace nui
}  // namespace xe
