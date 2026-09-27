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
#include "xenia/nui/nui_accelerometer.h"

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

// The bits of the block's own flags word that the driver reads as "the motor
// is still moving" (& 3 at 0x82d2dd90, and the public accessor 0x82d2c6d8).
// While they are set it waits for the move instead of comparing the angle.
// The block's other two known bits, & 4 and & 8, make the driver return 25
// and 31 (0x82d2dee4, 0x82d2ddc8); what those mean is not known, so no bit
// here says "cannot get there, stop asking", and xenia sets neither.
constexpr uint32_t kNuiTiltBlockMoving = 0x3;

// Fills the block XamNuiCameraTiltGetStatus hands back, for a sensor at the
// given angle. FillNuiTiltStatusLegs is the part shared with
// FillNuiTiltStatusFromGravity below: it writes the block for a gravity whose
// legs along the sensor's up axis and line of sight, in g, are given.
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
// The flags word is kNuiTiltBlockMoving while the motor is on its way and
// zero once it is not. The fill from an angle reports the angle the backend
// reports, which without an accelerometer is the one last asked for, so the
// driver settles one poll after each move. The fill from a measured
// accelerometer settles only once the head really is within the two
// degrees; a head that cannot get there - a base at a slant, a motor at the
// end of its travel - leaves the driver asking again, and nothing in the
// block can tell it to stop, because no known flag means that. The Kinect
// backend is what keeps that bounded: it drops a repeat of the target it
// last gave the motor until the motor has had a few seconds to get there.
// Both reserved regions are cleared, because the caller's block is a stack
// buffer it only fills the first two fields of.
//
// The whole 0x50 bytes are written; the caller's cb_size is not consulted and
// nothing is left as the caller wrote it. The block must not be null - every
// caller checks that before it calls, because a null there is a caller that
// has nothing to fill.
inline void FillNuiTiltStatusLegs(X_NUI_TILT_STATUS* block, double cosine_leg,
                                  double sine_leg, bool moving) {
  std::memset(block, 0, sizeof(*block));
  // Re-stamped rather than left at the zero the memset just wrote: these are
  // the two constants every observed caller puts in the block before the call
  // (0x82d2dd24 builds them, 0x82d2dd34 stores them), so writing them back is
  // what makes the block the caller reads the block it handed over.
  block->cb_size = kNuiTiltStatusSize;
  block->signature = kNuiTiltStatusSignature;

  block->accel_x = 0;
  block->accel_y = static_cast<int32_t>(
      std::lround(static_cast<double>(kNuiTiltGravity) * cosine_leg));
  block->accel_z = static_cast<int32_t>(
      std::lround(static_cast<double>(kNuiTiltGravity) * sine_leg));
  // Not kNuiTiltStatusBusy or kNuiTiltStatusOk: this is the block's own flags
  // word, whose bits are not the ones XamNuiCameraElevationGetAngle reports.
  block->status_flags = moving ? kNuiTiltBlockMoving : 0;
}

// The block for a sensor at the given angle, as above; moving says whether
// its motor is still on its way.
inline void FillNuiTiltStatus(X_NUI_TILT_STATUS* block, int32_t degrees,
                              bool moving = false) {
  const double radians =
      static_cast<double>(degrees) * kNuiTiltRadiansPerDegree;
  FillNuiTiltStatusLegs(block, std::cos(radians), std::sin(radians), moving);
}

// Fills the same block from a gravity vector the sensor's accelerometer
// measured (xyz in g on the host runtime's axes; see nui_accelerometer.h),
// for a sensor whose real position is known rather than assumed. The block's
// legs are the up-pointing ones FillNuiTiltStatus writes, so the host's
// down-pointing y leg is negated and its z leg takes the same sign the
// elevation does: the driver's atan2(accel_z, accel_y) is then exactly
// xe::nui::AccelerometerElevationDegrees of the reading, and the block and
// the reported angle agree. The reading's own length is kept, as a real
// sensor's would be; only the ratio of the legs means anything to the driver.
// The x leg stays zero, as FillNuiTiltStatus leaves it. The tilt driver
// ignores it, but the gravity axis the title builds from the block,
// normalize(-x, y, z), does not, and which way the guest counts a sideways
// roll is not known; a wrong guess would lean every skeleton the wrong way,
// where zero leaves the axis upright across the sensor.
inline void FillNuiTiltStatusFromGravity(X_NUI_TILT_STATUS* block,
                                         const float* xyz,
                                         bool moving = false) {
  FillNuiTiltStatusLegs(
      block, -static_cast<double>(xyz[1]),
      static_cast<double>(xe::nui::kAccelerometerElevationSign * xyz[2]),
      moving);
}

}  // namespace xam
}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_XAM_NUI_TILT_STATUS_H_
