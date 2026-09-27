/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/nui/nui_flags.h"

#include <cstdint>

#include "third_party/catch/include/catch.hpp"

namespace xe {
namespace nui {
namespace test {

namespace {

// Puts nui_tilt_override back the way the test found it.
class ScopedTiltOverride {
 public:
  explicit ScopedTiltOverride(int32_t degrees)
      : saved_(cvars::nui_tilt_override) {
    cvars::nui_tilt_override = degrees;
  }
  ~ScopedTiltOverride() { cvars::nui_tilt_override = saved_; }

 private:
  int32_t saved_;
};

}  // namespace

TEST_CASE("The tilt override is off at its default", "[nui][nui_flags]") {
  ScopedTiltOverride scoped(1000);
  int32_t degrees = 99;
  CHECK_FALSE(GetTiltOverrideDegrees(&degrees));
  CHECK(degrees == 99);
}

TEST_CASE("The tilt override holds any angle the motor can reach",
          "[nui][nui_flags]") {
  for (int32_t override_degrees : {-27, -12, 0, 8, 27}) {
    ScopedTiltOverride scoped(override_degrees);
    int32_t degrees = 99;
    REQUIRE(GetTiltOverrideDegrees(&degrees));
    REQUIRE(degrees == override_degrees);
  }
}

TEST_CASE("A tilt override the motor cannot reach counts as off",
          "[nui][nui_flags]") {
  for (int32_t override_degrees : {-1000, -28, 28, 999}) {
    ScopedTiltOverride scoped(override_degrees);
    int32_t degrees = 99;
    REQUIRE_FALSE(GetTiltOverrideDegrees(&degrees));
    REQUIRE(degrees == 99);
  }
}

TEST_CASE("The accelerometer is read unless the user turns it off",
          "[nui][nui_flags]") {
  CHECK(cvars::nui_accelerometer);
}

}  // namespace test
}  // namespace nui
}  // namespace xe
