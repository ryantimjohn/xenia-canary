/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/nui/nui_tilt_request_slot.h"

#include <cstdint>

#include "third_party/catch/include/catch.hpp"

namespace xe {
namespace nui {
namespace test {

TEST_CASE("An empty tilt request slot has nothing to apply", "[nui][tilt]") {
  TiltRequestSlot slot;
  int32_t degrees = 99;
  CHECK_FALSE(slot.IsMoving());
  CHECK_FALSE(slot.Take(&degrees));
  CHECK(degrees == 99);
  // Looking for work must not make the motor look busy, even for a moment.
  CHECK_FALSE(slot.IsMoving());
}

TEST_CASE("A tilt request counts as moving from post to finish",
          "[nui][tilt]") {
  // The guest's driver reads "moving" out of the block the whole time a
  // request is on its way: waiting to be taken, then being applied. There is
  // no step at which it could read "stopped short".
  TiltRequestSlot slot;
  slot.Post(-25);
  CHECK(slot.IsMoving());
  int32_t degrees = 0;
  REQUIRE(slot.Take(&degrees));
  CHECK(degrees == -25);
  CHECK(slot.IsMoving());
  slot.Finish();
  CHECK_FALSE(slot.IsMoving());
  CHECK_FALSE(slot.Take(&degrees));
}

TEST_CASE("Only the latest tilt request is applied", "[nui][tilt]") {
  TiltRequestSlot slot;
  slot.Post(-25);
  slot.Post(0);
  slot.Post(27);
  int32_t degrees = 0;
  REQUIRE(slot.Take(&degrees));
  CHECK(degrees == 27);
  slot.Finish();
  CHECK_FALSE(slot.Take(&degrees));
}

TEST_CASE("A tilt request posted while another is applied waits its turn",
          "[nui][tilt]") {
  TiltRequestSlot slot;
  slot.Post(-25);
  int32_t degrees = 0;
  REQUIRE(slot.Take(&degrees));
  slot.Post(13);
  slot.Finish();
  // Still moving: the second request has not been applied yet.
  CHECK(slot.IsMoving());
  REQUIRE(slot.Take(&degrees));
  CHECK(degrees == 13);
  slot.Finish();
  CHECK_FALSE(slot.IsMoving());
}

TEST_CASE("A cleared tilt request slot drops what it held", "[nui][tilt]") {
  // What the backend does once the thread that applies requests is gone:
  // nothing waiting is applied, and nothing is reported as moving.
  TiltRequestSlot slot;
  slot.Post(-25);
  int32_t degrees = 0;
  REQUIRE(slot.Take(&degrees));
  slot.Post(4);
  slot.Clear();
  CHECK_FALSE(slot.IsMoving());
  CHECK_FALSE(slot.Take(&degrees));
}

}  // namespace test
}  // namespace nui
}  // namespace xe
