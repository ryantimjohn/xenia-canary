/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/kernel/xam/nui_tilt_status.h"

#include <cmath>
#include <cstdint>
#include <cstring>

#include "third_party/catch/include/catch.hpp"

namespace xe {
namespace kernel {
namespace xam {
namespace test {

namespace {

// What the NUI runtime's auto-tilt driver makes of the block, instruction for
// instruction: atan2 of the two accelerometer legs (0x82d2dd40 reads +0x28 and
// 0x82d2dd44 reads +0x24, 0x82d2dd6c calls atan2) scaled by the
// 57.2957763671875 it keeps at 0x82018068. The driver stops moving the motor
// when this is within two degrees of the angle it asked for.
double DriverMeasuredAngle(const X_NUI_TILT_STATUS& block) {
  return std::atan2(static_cast<double>(block.accel_z.get()),
                    static_cast<double>(block.accel_y.get())) *
         (180.0 / 3.14159265358979323846);
}

// What the host runtime's accelerometer reads for a head pitched up by the
// given angle: a vector toward the floor, in g, with y up and z the way the
// sensor looks, so a level sensor reads (0, -1, 0).
void ReadingForElevation(double degrees, float* xyz) {
  const double radians = degrees * (3.14159265358979323846 / 180.0);
  xyz[0] = 0.0f;
  xyz[1] = static_cast<float>(-std::cos(radians));
  xyz[2] = static_cast<float>(-std::sin(radians));
}

// How many bytes of the block's two reserved regions are not zero.
uint32_t ReservedBytesSet(const X_NUI_TILT_STATUS& block) {
  uint8_t bytes[sizeof(X_NUI_TILT_STATUS)];
  std::memcpy(bytes, &block, sizeof(bytes));
  uint32_t set = 0;
  for (size_t i = 0x08; i < 0x20; ++i) {
    set += bytes[i] ? 1u : 0u;
  }
  for (size_t i = 0x30; i < 0x50; ++i) {
    set += bytes[i] ? 1u : 0u;
  }
  return set;
}

}  // namespace

TEST_CASE("A filled tilt status block reads back as the angle it was given",
          "[nui][tilt]") {
  // The whole point of the block: every angle a Kinect can hold has to come
  // back out of the driver's atan2 as itself, comfortably inside the two
  // degrees its convergence test allows (0x82001168 = 2.0, tested at
  // 0x82d2df7c and 0x82d2e070). Half a degree is the bar here, and with a
  // gravity of 981 the rounding never costs a tenth of one.
  for (int32_t degrees = -27; degrees <= 27; ++degrees) {
    X_NUI_TILT_STATUS block;
    std::memset(&block, 0xCD, sizeof(block));
    FillNuiTiltStatus(&block, degrees);

    REQUIRE(std::fabs(DriverMeasuredAngle(block) - degrees) < 0.5);
    REQUIRE(block.cb_size.get() == kNuiTiltStatusSize);
    REQUIRE(block.signature.get() == kNuiTiltStatusSignature);
    REQUIRE(block.status_flags.get() == 0u);
    REQUIRE(block.accel_x.get() == 0);
  }
}

TEST_CASE("A level sensor puts the whole of gravity on the cosine leg",
          "[nui][tilt]") {
  X_NUI_TILT_STATUS block;
  std::memset(&block, 0xCD, sizeof(block));
  FillNuiTiltStatus(&block, 0);

  CHECK(kNuiTiltGravity == 981);
  CHECK(block.accel_x.get() == 0);
  CHECK(block.accel_y.get() == 981);
  CHECK(block.accel_z.get() == 0);
  CHECK(DriverMeasuredAngle(block) == Approx(0.0));
}

TEST_CASE("Tilting the sensor moves the sine leg the way the driver expects",
          "[nui][tilt]") {
  // Only the ratio of the two legs matters, but the sign of the sine leg has
  // to follow the angle or the driver would settle at the wrong end of its
  // travel.
  X_NUI_TILT_STATUS up;
  X_NUI_TILT_STATUS down;
  FillNuiTiltStatus(&up, 27);
  FillNuiTiltStatus(&down, -27);

  CHECK(up.accel_z.get() > 0);
  CHECK(down.accel_z.get() < 0);
  CHECK(up.accel_y.get() > 0);
  CHECK(down.accel_y.get() > 0);
  CHECK(up.accel_y.get() == down.accel_y.get());
  CHECK(up.accel_z.get() == -down.accel_z.get());
}

TEST_CASE("The tilt status block reaches the guest big-endian", "[nui][tilt]") {
  // The title reads the block out of its own memory, so every field has to sit
  // in guest byte order, and the two reserved regions have to be clean: the
  // block is a stack buffer the title only partly initializes.
  X_NUI_TILT_STATUS block;
  std::memset(&block, 0xCD, sizeof(block));
  FillNuiTiltStatus(&block, 0);

  uint8_t bytes[sizeof(X_NUI_TILT_STATUS)];
  std::memcpy(bytes, &block, sizeof(bytes));

  // cb_size = 0x50 and the signature the title itself wrote in, kept rather
  // than wiped.
  CHECK(bytes[0x00] == 0x00);
  CHECK(bytes[0x01] == 0x00);
  CHECK(bytes[0x02] == 0x00);
  CHECK(bytes[0x03] == 0x50);
  CHECK(bytes[0x04] == 0x58);  // 'X'
  CHECK(bytes[0x05] == 0x74);  // 't'
  CHECK(bytes[0x06] == 0x53);  // 'S'
  CHECK(bytes[0x07] == 0x73);  // 's'

  // accel_y = 981 = 0x000003D5, most significant byte first.
  CHECK(bytes[0x24] == 0x00);
  CHECK(bytes[0x25] == 0x00);
  CHECK(bytes[0x26] == 0x03);
  CHECK(bytes[0x27] == 0xD5);

  CHECK(ReservedBytesSet(block) == 0u);
}

TEST_CASE("A block filled from a measured reading reads back as its elevation",
          "[nui][tilt]") {
  // The block and the angle XamNuiCameraElevationGetAngle reports have to
  // tell the title the same thing, or its auto-tilt driver would keep
  // commanding the motor toward a target it believes it never reaches.
  for (int32_t degrees = -27; degrees <= 27; ++degrees) {
    float reading[3];
    ReadingForElevation(degrees, reading);
    X_NUI_TILT_STATUS block;
    std::memset(&block, 0xCD, sizeof(block));
    FillNuiTiltStatusFromGravity(&block, reading);

    REQUIRE(std::fabs(DriverMeasuredAngle(block) - degrees) < 0.5);
    REQUIRE(std::fabs(DriverMeasuredAngle(block) -
                      xe::nui::AccelerometerElevationDegrees(reading)) < 0.1);
    REQUIRE(block.cb_size.get() == kNuiTiltStatusSize);
    REQUIRE(block.signature.get() == kNuiTiltStatusSignature);
    REQUIRE(block.status_flags.get() == 0u);
    REQUIRE(block.accel_x.get() == 0);
    REQUIRE(ReservedBytesSet(block) == 0u);
  }
}

TEST_CASE("A level reading fills the block exactly as a level angle does",
          "[nui][tilt]") {
  const float level[3] = {0.0f, -1.0f, 0.0f};
  X_NUI_TILT_STATUS measured;
  X_NUI_TILT_STATUS synthesised;
  std::memset(&measured, 0xCD, sizeof(measured));
  std::memset(&synthesised, 0x5A, sizeof(synthesised));
  FillNuiTiltStatusFromGravity(&measured, level);
  FillNuiTiltStatus(&synthesised, 0);

  CHECK(measured.accel_y.get() == kNuiTiltGravity);
  CHECK(measured.accel_z.get() == 0);
  CHECK(std::memcmp(&measured, &synthesised, sizeof(measured)) == 0);
}

TEST_CASE("The block follows where the sensor is, not where it was asked to go",
          "[nui][tilt]") {
  // The live sessions' case: the title asked for +27 degrees, the sensor sat
  // at about 8.5 degrees down, and the block said +27. Made from the reading,
  // the block says where the sensor really points, to a fraction of a degree.
  float reading[3];
  ReadingForElevation(-8.5, reading);
  X_NUI_TILT_STATUS block;
  FillNuiTiltStatusFromGravity(&block, reading);

  CHECK(DriverMeasuredAngle(block) == Approx(-8.5).margin(0.1));
  CHECK(block.accel_z.get() < 0);
  CHECK(block.accel_y.get() > 0);
}

TEST_CASE("A block for a motor on the move says so, and only that",
          "[nui][tilt]") {
  // The driver reads & 3 of the flags word as "the motor is still moving"
  // (0x82d2dd90, and the accessor 0x82d2c6d8) and waits instead of judging
  // an angle the head has not finished reaching. The & 4 and & 8 bits make it
  // return codes whose meaning is unknown, so they are never set.
  CHECK(kNuiTiltBlockMoving == 0x3u);
  CHECK((kNuiTiltBlockMoving & 0xCu) == 0u);

  X_NUI_TILT_STATUS still;
  X_NUI_TILT_STATUS moving;
  FillNuiTiltStatus(&still, 10);
  std::memset(&moving, 0xCD, sizeof(moving));
  FillNuiTiltStatus(&moving, 10, true);
  CHECK(still.status_flags.get() == 0u);
  CHECK(moving.status_flags.get() == kNuiTiltBlockMoving);
  CHECK(moving.accel_y.get() == still.accel_y.get());
  CHECK(moving.accel_z.get() == still.accel_z.get());
  CHECK(moving.cb_size.get() == kNuiTiltStatusSize);
  CHECK(moving.signature.get() == kNuiTiltStatusSignature);
  CHECK(ReservedBytesSet(moving) == 0u);

  float reading[3];
  ReadingForElevation(-25.0, reading);
  X_NUI_TILT_STATUS measured_still;
  X_NUI_TILT_STATUS measured_moving;
  FillNuiTiltStatusFromGravity(&measured_still, reading);
  FillNuiTiltStatusFromGravity(&measured_moving, reading, true);
  CHECK(measured_still.status_flags.get() == 0u);
  CHECK(measured_moving.status_flags.get() == kNuiTiltBlockMoving);
  CHECK(measured_moving.accel_y.get() == measured_still.accel_y.get());
  CHECK(measured_moving.accel_z.get() == measured_still.accel_z.get());
}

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
