/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/nui/nui_flags.h"

DEFINE_bool(nui_allow_tilt, true, "Allow titles to move the Kinect tilt motor.",
            "Kinect");

DEFINE_bool(nui_log_messages, false,
            "Log every NUI (Kinect) xam message and XamNui* call with a hex "
            "dump of its buffer.",
            "Kinect");

DEFINE_int32(nui_tilt_override, 1000,
             "If between -27 and 27, report this tilt angle to titles instead "
             "of the sensor's.",
             "Kinect");

DEFINE_bool(nui_accelerometer, true,
            "Read the Kinect's accelerometer for the real tilt angle. Off "
            "keeps the requested-angle model.",
            "Kinect");

DEFINE_bool(nui_show_depth_preview, false,
            "Show an overlay with the depth frames fed to the guest.",
            "Kinect");

DEFINE_string(nui_record, "",
              "Record every published depth frame to this file (raw .xdepth) "
              "for --nui=replay.",
              "Kinect");

DEFINE_string(nui_replay, "",
              "Depth recording (.xdepth) to publish with --nui=replay; loops "
              "when it ends.",
              "Kinect");

DEFINE_bool(nui_guide_gesture, true,
            "Watch the skeletons a Kinect title hands xam for the Kinect Guide "
            "gesture, one arm held out to the side and down at about 45 "
            "degrees.",
            "Kinect");

DEFINE_int32(nui_guide_angle_min, 30,
             "An arm making the Kinect Guide gesture must be at least this "
             "many degrees from straight down.",
             "Kinect");

DEFINE_int32(nui_guide_angle_max, 60,
             "An arm making the Kinect Guide gesture must be at most this many "
             "degrees from straight down.",
             "Kinect");

DEFINE_int32(nui_guide_hold_ms, 1000,
             "The Kinect Guide gesture must be held for this many "
             "milliseconds.",
             "Kinect");

DEFINE_int32(nui_guide_gap_ms, 200,
             "The Kinect Guide gesture's hold survives this many milliseconds "
             "of missed or off-pose frames; values below 50 count as 50.",
             "Kinect");

namespace xe {
namespace nui {

// The travel of the tilt motor, which is also the range an override may name.
static constexpr int32_t kTiltOverrideMinimumDegrees = -27;
static constexpr int32_t kTiltOverrideMaximumDegrees = 27;

bool GetTiltOverrideDegrees(int32_t* out_degrees) {
  const int32_t override_degrees = cvars::nui_tilt_override;
  if (override_degrees < kTiltOverrideMinimumDegrees ||
      override_degrees > kTiltOverrideMaximumDegrees) {
    return false;
  }
  *out_degrees = override_degrees;
  return true;
}

}  // namespace nui
}  // namespace xe
