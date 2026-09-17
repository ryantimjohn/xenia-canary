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

#include <cmath>
#include <cstdint>
#include <cstring>

#include "xenia/kernel/xam/nui_messages.h"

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

// The length of the accelerometer vector the tilt-status block reports. A real
// sensor reports gravity in its own units; the driver only ever divides one
// leg by another, so the scale cancels and any magnitude large enough to keep
// the rounding small will do. 981 is a milli-g reading of one gravity, and at
// that length a whole degree is seventeen counts.
constexpr int32_t kNuiTiltGravity = 981;

// Radians per degree, for the sine and cosine below.
constexpr double kNuiTiltRadiansPerDegree = 3.14159265358979323846 / 180.0;

// Fills the block XamNuiCameraTiltGetStatus hands back, for a sensor sitting
// still at the given angle.
//
// The NUI runtime's auto-tilt driver does not believe the angle it is told:
// it works out where the camera is pointing from the block's accelerometer,
// as atan2(accel_z, accel_y) * 180/pi (0x82d2dd40-0x82d2dd94), and keeps
// commanding the motor until that is within two degrees of the angle it asked
// for (0x82d2df54-0x82d2df84 and 0x82d2e048-0x82d2e078, with the 2.0 at
// 0x82001168 and the 57.2957763671875 at 0x82018068). Only the ratio of the
// two legs decides that answer, which is why the magnitude below is arbitrary
// and why this cannot be got wrong by a scale factor - only by a sign.
//
// The flags word is left at zero: the motor is not moving, has not failed and
// has not run out of travel, so the driver settles one poll after each
// XamNuiCameraElevationSetAngle instead of commanding the motor again forever.
// Both reserved regions are cleared, because the caller's block is a stack
// buffer it only fills the first two fields of.
//
// The whole 0x50 bytes are written; the caller's cb_size is not consulted and
// nothing is left as the caller wrote it. The block must not be null - every
// caller checks that before it calls, because a null there is a caller that
// has nothing to fill.
inline void FillNuiTiltStatus(X_NUI_TILT_STATUS* block, int32_t degrees) {
  std::memset(block, 0, sizeof(*block));
  // Re-stamped rather than left at the zero the memset just wrote: these are
  // the two constants every observed caller puts in the block before the call
  // (0x82d2dd24 builds them, 0x82d2dd34 stores them), so writing them back is
  // what makes the block the caller reads the block it handed over.
  block->cb_size = kNuiTiltStatusSize;
  block->signature = kNuiTiltStatusSignature;

  const double radians =
      static_cast<double>(degrees) * kNuiTiltRadiansPerDegree;
  block->accel_x = 0;
  block->accel_y = static_cast<int32_t>(
      std::lround(static_cast<double>(kNuiTiltGravity) * std::cos(radians)));
  block->accel_z = static_cast<int32_t>(
      std::lround(static_cast<double>(kNuiTiltGravity) * std::sin(radians)));
  // Zero rather than kNuiTiltStatusOk: this is the block's own flags word,
  // whose bits are not the ones XamNuiCameraElevationGetAngle reports (the
  // driver tests & 3 at 0x82d2dd90 for "moving", & 4 at 0x82d2dee4 and & 8 at
  // 0x82d2ddc8 for two conditions it gives up on), and what the rest of them
  // mean is not known.
  block->status_flags = 0;
}

}  // namespace xam
}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_XAM_NUI_TILT_STATUS_H_
