/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/nui/kinect/kinect_nui_system.h"

#include <cstdint>

#include "third_party/catch/include/catch.hpp"

namespace xe {
namespace nui {
namespace kinect {
namespace test {

// A Kinect backend that is never set up, so it loads no runtime and starts no
// pump: nothing here needs Kinect10.dll or a sensor. Starting the tilt thread
// takes both, so what can be seen here is only whether a call asks for it.
class UnsetKinectNuiSystem : public KinectNuiSystem {
 public:
  using KinectNuiSystem::tilt_wanted;
};

TEST_CASE("The Kinect backend wants no tilt thread before a tilt call",
          "[nui][kinect][tilt]") {
  UnsetKinectNuiSystem system;
  CHECK_FALSE(system.tilt_wanted());
  // The depth side is no tilt call: a title that only takes depth frames never
  // has the motor or the accelerometer touched.
  CHECK_FALSE(system.IsDevicePresent());
  CHECK(system.latest_sequence() == 0);
  CHECK(system.AcquireLatestDepthFrame() == nullptr);
  CHECK_FALSE(system.tilt_wanted());
}

TEST_CASE("Every tilt call asks the Kinect backend for its tilt thread",
          "[nui][kinect][tilt]") {
  // With no sensor ready each call answers what it always has, nothing, and
  // asks all the same: the pump starts the thread once the sensor is ready.
  UnsetKinectNuiSystem system;
  SECTION("GetTiltDegrees") {
    int32_t degrees = 0;
    CHECK_FALSE(system.GetTiltDegrees(&degrees));
  }
  SECTION("SetTiltDegrees") { CHECK_FALSE(system.SetTiltDegrees(-25)); }
  SECTION("GetGravityVector") {
    float xyz[3] = {};
    CHECK_FALSE(system.GetGravityVector(xyz));
  }
  SECTION("IsTiltMotorMoving") { CHECK_FALSE(system.IsTiltMotorMoving()); }
  CHECK(system.tilt_wanted());
}

}  // namespace test
}  // namespace kinect
}  // namespace nui
}  // namespace xe
