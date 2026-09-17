/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_KERNEL_XAM_NUI_TILT_STATUS_H_
#define XENIA_KERNEL_XAM_NUI_TILT_STATUS_H_

#include <cstdint>

namespace xe {
namespace kernel {
namespace xam {

// The two words XamNuiCameraElevationGetAngle hands back: the tilt angle in
// its first argument and the tilt status in its second. A title reads the two
// apart. Kinect Adventures compares the angle against a remembered one with a
// magnitude threshold (0x82a5fbd0) and tests single bits of the status
// (0x82a5f864 tests 0x2, 0x82a596bc tests 0x1), so a sensor that is sitting
// where it was asked to sit has to report a status of zero. They are kept in
// their own header because they are the whole of what the guest sees of the
// tilt motor's condition, and because they can then be tested on their own.

// Nothing is wrong with the sensor and nothing is in progress.
constexpr uint32_t kNuiTiltStatusOk = 0x0;

// The tilt motor is on its way somewhere, so the angle just read is not where
// the sensor is going to end up. Kinect Adventures' tilt driver gives up for
// this frame when it sees this bit.
constexpr uint32_t kNuiTiltStatusBusy = 0x1;

// The sensor cannot get to where it was asked to go and wants the user to
// look at it. Kinect Adventures holds its engagement HUD in "check the sensor"
// for as long as this bit is set, and ignores every skeleton it is tracking.
constexpr uint32_t kNuiTiltStatusNeedsAttention = 0x2;

// Builds the status word for a sensor that is or is not mid-move, and does or
// does not want looking at.
constexpr uint32_t NuiTiltStatusWord(bool busy, bool needs_attention) {
  return (busy ? kNuiTiltStatusBusy : kNuiTiltStatusOk) |
         (needs_attention ? kNuiTiltStatusNeedsAttention : kNuiTiltStatusOk);
}

// Packs a tilt angle into the DWORD the guest hands in and reads back as a
// LONG. A Kinect tilts through [-27, 27] degrees, so most of the angles it can
// report are negative and every one of them has to survive the trip.
constexpr uint32_t NuiTiltAngleWord(int32_t degrees) {
  return static_cast<uint32_t>(degrees);
}

}  // namespace xam
}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_XAM_NUI_TILT_STATUS_H_
