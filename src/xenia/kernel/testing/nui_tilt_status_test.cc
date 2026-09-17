/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/kernel/xam/nui_tilt_status.h"

#include <cstdint>

#include "third_party/catch/include/catch.hpp"

namespace xe {
namespace kernel {
namespace xam {
namespace test {

TEST_CASE("A settled sensor reports no tilt status bits", "[nui][tilt]") {
  CHECK(kNuiTiltStatusOk == 0u);
  CHECK(NuiTiltStatusWord(false, false) == kNuiTiltStatusOk);
}

TEST_CASE("The two tilt status bits the title tests are distinct",
          "[nui][tilt]") {
  // Kinect Adventures tests bit 0x2 at 0x82a5f864 and bit 0x1 at 0x82a596bc,
  // so the two have to be separate flags rather than two names for one.
  CHECK(kNuiTiltStatusBusy == 0x1u);
  CHECK(kNuiTiltStatusNeedsAttention == 0x2u);
  CHECK((kNuiTiltStatusBusy & kNuiTiltStatusNeedsAttention) == 0u);

  CHECK(NuiTiltStatusWord(true, false) == kNuiTiltStatusBusy);
  CHECK(NuiTiltStatusWord(false, true) == kNuiTiltStatusNeedsAttention);
  CHECK(NuiTiltStatusWord(true, true) ==
        (kNuiTiltStatusBusy | kNuiTiltStatusNeedsAttention));
}

TEST_CASE("A tilt angle survives the trip through the guest dword",
          "[nui][tilt]") {
  // The export hands the guest a DWORD, and the title reads it back as a LONG
  // and compares its magnitude against a threshold, so every angle the sensor
  // can hold has to come back out unchanged.
  CHECK(NuiTiltAngleWord(-25) == 0xFFFFFFE7u);
  CHECK(static_cast<int32_t>(NuiTiltAngleWord(-25)) == -25);
  CHECK(static_cast<int32_t>(NuiTiltAngleWord(0)) == 0);

  for (int32_t degrees = -27; degrees <= 27; ++degrees) {
    REQUIRE(static_cast<int32_t>(NuiTiltAngleWord(degrees)) == degrees);
  }
}

TEST_CASE("The angle of a settled sensor is not a status word", "[nui][tilt]") {
  // The regression this pair of helpers exists to stop: writing the angle
  // where the status belongs. The title sets the sensor to -25 degrees during
  // start-up, and 0xFFFFFFE7 has both of the bits it tests set, which pinned
  // its engagement state machine in "check the sensor" for the whole run.
  CHECK((NuiTiltAngleWord(-25) & kNuiTiltStatusNeedsAttention) != 0u);
  CHECK((NuiTiltAngleWord(-25) & kNuiTiltStatusBusy) != 0u);

  CHECK((NuiTiltStatusWord(false, false) & kNuiTiltStatusNeedsAttention) == 0u);
  CHECK((NuiTiltStatusWord(false, false) & kNuiTiltStatusBusy) == 0u);

  // Only the thirteen multiples of four among the fifty-five angles a Kinect
  // can hold would read as "nothing is wrong" if they were mistaken for a
  // status word, which is why the swap could never have been harmless.
  uint32_t angles_with_a_status_bit = 0;
  for (int32_t degrees = -27; degrees <= 27; ++degrees) {
    if (NuiTiltAngleWord(degrees) &
        (kNuiTiltStatusBusy | kNuiTiltStatusNeedsAttention)) {
      ++angles_with_a_status_bit;
    }
  }
  CHECK(angles_with_a_status_bit == 42u);
}

}  // namespace test
}  // namespace xam
}  // namespace kernel
}  // namespace xe
