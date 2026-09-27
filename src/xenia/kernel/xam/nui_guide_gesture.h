/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_KERNEL_XAM_NUI_GUIDE_GESTURE_H_
#define XENIA_KERNEL_XAM_NUI_GUIDE_GESTURE_H_

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace xe {
namespace kernel {
namespace xam {

// The number of joints in a NUI skeleton, in the public layout: hip centre 0,
// spine 1, shoulder centre 2, head 3, then shoulder, elbow, wrist and hand for
// the left arm (4 to 7) and the right arm (8 to 11), then hip, knee, ankle and
// foot for the left leg (12 to 15) and the right leg (16 to 19).
constexpr size_t kNuiGuideJointCount = 20;

// A point or a direction in the sensor's camera space: x right, y up, z away
// from the sensor.
struct NuiGuideVector {
  float x;
  float y;
  float z;
};

// Which arm made the gesture.
enum class NuiGuideArm : uint8_t {
  kNone,
  kLeft,
  kRight,
};

// The thresholds of the gesture. The defaults are those of the cvars that set
// them (nui_guide_angle_min, nui_guide_angle_max, nui_guide_hold_ms and
// nui_guide_gap_ms).
struct NuiGuideGestureSettings {
  // The band the arm's angle from straight down must lie in, inclusive.
  float angle_min_degrees = 30.0f;
  float angle_max_degrees = 60.0f;
  // How long the pose must be held.
  uint64_t hold_us = 1000000;
  // The longest stretch of missing or non-qualifying frames a hold survives.
  uint64_t gap_us = 200000;
};

// Builds the settings from values in the cvars' units: angles in whole degrees
// and times in milliseconds. A negative time counts as zero.
NuiGuideGestureSettings MakeNuiGuideGestureSettings(int32_t angle_min_degrees,
                                                    int32_t angle_max_degrees,
                                                    int32_t hold_ms,
                                                    int32_t gap_ms);

// Builds the settings from the cvars. It is defined in
// nui_guide_gesture_cvars.cc, which only the kernel library compiles: the
// kernel test suite does not link the cvar definitions.
NuiGuideGestureSettings NuiGuideGestureSettingsFromCvars();

// Recognises the Kinect Guide gesture, the console's system gesture that opens
// the guide over a Kinect title: one arm held straight out to the side and down
// at about 45 degrees, the other hand lowered, for about a second.
//
// The recogniser is fed one skeleton per call, in the order the frames arrive,
// and keeps its state per tracking id so that two players cannot complete each
// other's hold. It is pure and deterministic: it reads no clock or cvar and
// logs nothing; the caller passes the time and the thresholds. The rules are
// angles and ratios, so the positions may be in any unit as long as one
// skeleton uses one. A joint counts as tracked only in state 2; state 1 is
// inferred and state 0 not tracked.
//
// An arm is in the gesture's band on a frame when:
// - its shoulder, elbow and hand are tracked;
// - the shoulder-to-hand vector's angle from the gravity axis, that is from
//   straight down, lies within [angle_min_degrees, angle_max_degrees];
// - the hand is at least kMinimumExtension of the arm's length (shoulder to
//   elbow plus elbow to hand) away from the shoulder, so the arm is straight;
// - the arm is out to its own side rather than in front: the shoulder-to-hand
//   vector's component along the body's left-right axis (from the left
//   shoulder to the right one for the right arm, the reverse for the left arm)
//   is at least kMinimumSidewaysFraction of the vector's length, so a hand
//   pointed at the sensor does not count. This side rule is the one addition
//   to the gesture as Task 9D's brief specifies it. It needs the other
//   shoulder tracked or inferred.
// A frame qualifies for an arm when the arm is in the band and the other hand
// is lower than the hip centre along the gravity axis, both of them tracked or
// inferred, so that a hand raised to steer a cursor is not taken for the
// gesture.
//
// An arm completes the gesture once its frames have qualified for hold_us with
// no stretch longer than gap_us of missing or non-qualifying frames; a longer
// stretch starts the hold again. After completing, the arm cannot complete
// again until it has been out of the band, or unseen, for longer than gap_us:
// holding the pose on or raising the other hand does not re-arm it.
//
// Not thread-safe; the caller serialises the calls.
class NuiGuideGesture {
 public:
  // The fraction of the arm's length the hand must be from the shoulder.
  static constexpr float kMinimumExtension = 0.9f;
  // The fraction of the shoulder-to-hand vector that must point sideways.
  static constexpr float kMinimumSidewaysFraction = 0.5f;
  // How many tracking ids the recogniser keeps state for: as many as a NUI
  // frame has skeleton slots. When a new id finds the table full, the id seen
  // least recently is forgotten.
  static constexpr size_t kSkeletonCapacity = 6;

  explicit NuiGuideGesture(const NuiGuideGestureSettings& settings);

  // Feeds one skeleton of a frame. joints are the skeleton's positions and
  // tracking_states their NUI tracking states (0 not tracked, 1 inferred,
  // 2 tracked), both in the public joint order. gravity_axis points down in the
  // same space; it need not be of unit length, and a zero vector makes no frame
  // qualify. Returns true when the gesture completed on this call;
  // last_fired_arm() then says which arm made it. If both arms complete on the
  // same call, which takes a contrived pose, the left arm is reported.
  bool Update(uint32_t tracking_id,
              std::span<const NuiGuideVector, kNuiGuideJointCount> joints,
              std::span<const uint32_t, kNuiGuideJointCount> tracking_states,
              const NuiGuideVector& gravity_axis, uint64_t timestamp_us);

  // The arm of the most recent completion, or kNone before the first one and
  // after Reset.
  NuiGuideArm last_fired_arm() const { return last_fired_arm_; }

  // Forgets every tracking id's hold and re-arms both arms.
  void Reset();

 private:
  // One arm's hold and whether it may complete.
  struct ArmState {
    // Whether a hold has started; hold_start_us and last_qualified_us are only
    // meaningful once it has.
    bool holding = false;
    uint64_t hold_start_us = 0;
    uint64_t last_qualified_us = 0;
    // False from a completion until the arm has left the band for longer than
    // the gap tolerance; last_in_band_us is when it was last seen in it.
    bool armed = true;
    uint64_t last_in_band_us = 0;
  };

  struct SkeletonState {
    bool in_use = false;
    uint32_t tracking_id = 0;
    // The Update call that last fed this tracking id, for forgetting the one
    // seen least recently.
    uint64_t last_update = 0;
    std::array<ArmState, 2> arms;
  };

  // Returns the state kept for tracking_id, claiming a free entry or the one
  // seen least recently for an id the table does not hold.
  SkeletonState& StateFor(uint32_t tracking_id);

  // Advances one arm's hold by a frame; returns true when it completes.
  bool AdvanceArm(ArmState& arm, bool in_band, bool qualifies,
                  uint64_t timestamp_us) const;

  // Whether more than the gap tolerance separates earlier_us from now_us. A
  // clock that went backwards counts as a gap.
  bool GapExceeded(uint64_t earlier_us, uint64_t now_us) const;

  NuiGuideGestureSettings settings_;
  std::array<SkeletonState, kSkeletonCapacity> skeletons_;
  uint64_t update_count_ = 0;
  NuiGuideArm last_fired_arm_ = NuiGuideArm::kNone;
};

}  // namespace xam
}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_XAM_NUI_GUIDE_GESTURE_H_
