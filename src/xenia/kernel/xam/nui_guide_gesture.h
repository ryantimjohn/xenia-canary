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

#include "xenia/nui/nui_guide_defaults.h"

namespace xe {
namespace kernel {
namespace xam {

// The number of joints in a NUI skeleton, in the public layout: hip centre 0,
// spine 1, shoulder centre 2, head 3, then shoulder, elbow, wrist and hand for
// the left arm (4 to 7) and the right arm (8 to 11), then hip, knee, ankle and
// foot for the left leg (12 to 15) and the right leg (16 to 19).
constexpr size_t kNuiGuideJointCount = 20;

// A NuiGuideVector is a point or a direction in the sensor's camera space, with
// x to the right, y up and z away from the sensor.
struct NuiGuideVector {
  float x;
  float y;
  float z;
};

// NuiGuideArm says which arm made the gesture.
enum class NuiGuideArm : uint8_t {
  kNone,
  kLeft,
  kRight,
};

// The settings hold the gesture's thresholds. Their defaults are those of the
// cvars that set them, nui_guide_angle_min, nui_guide_angle_max,
// nui_guide_hold_ms and nui_guide_gap_ms, taken from the same constants.
struct NuiGuideGestureSettings {
  // The arm's angle from straight down must lie in this band, ends included.
  float angle_min_degrees = static_cast<float>(xe::nui::kGuideAngleMinDefault);
  float angle_max_degrees = static_cast<float>(xe::nui::kGuideAngleMaxDefault);
  // The pose must be held this long.
  uint64_t hold_us = uint64_t(xe::nui::kGuideHoldMsDefault) * 1000;
  // A hold survives a stretch of missing or non-qualifying frames up to this
  // long.
  uint64_t gap_us = uint64_t(xe::nui::kGuideGapMsDefault) * 1000;
};

// Builds the settings from values in the cvars' units: angles in whole degrees
// and times in milliseconds. A band given the wrong way round is turned the
// right way round, a negative hold counts as none, and a gap below 50 ms counts
// as 50 ms, since a shorter one would be broken by the ordinary interval
// between two frames.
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
// An arm is in the gesture's band on a frame when all of these hold:
// - The shoulder-to-hand vector's angle from the gravity axis, that is from
//   straight down, lies within [angle_min_degrees, angle_max_degrees].
// - The hand is at least kMinimumExtension of the arm's length (shoulder to
//   elbow plus elbow to hand) away from the shoulder, so the arm is straight.
// - The arm is out to its own side rather than in front. Seen from above, with
//   both vectors projected onto the plane across the gravity axis, the arm's
//   heading lies within 60 degrees of the body's outward axis, which runs from
//   the other shoulder to this one. So a hand pointed at the sensor does not
//   count, and the angle band alone decides how far down the arm may point.
// The rules read the arm's shoulder, elbow and hand and the other shoulder;
// when any of them is not tracked at all, or the frame has no gravity axis,
// the frame does not show the arm.
//
// A frame qualifies for an arm when the arm is in the band, its shoulder, elbow
// and hand are tracked rather than inferred, the other arm is not in the band
// itself, and the other hand is lower than the hip centre along the gravity
// axis, both of them tracked or inferred. The last rule keeps a hand raised to
// steer a cursor from being taken for the gesture; the one before it keeps
// both arms held out and down together, whose hands can both be below the hip
// centre, from completing it with each arm in turn.
//
// An arm completes the gesture once its frames have qualified for hold_us with
// no stretch longer than gap_us of missing or non-qualifying frames; a longer
// stretch starts the hold again. After completing, the arm cannot complete
// again until it has been seen out of the band for longer than gap_us, counted
// from the first frame that showed it out, with inferred joints good enough to
// see it by. A frame that shows the arm in the band, even on inferred joints,
// ends that count; frames that do not show the arm and frames missing from the
// feed neither end the count nor re-arm the arm. So holding the pose on
// through a tracking flicker or a pause in the feed, or raising the other hand,
// does not re-arm it.
//
// Not thread-safe; the caller serialises the calls.
class NuiGuideGesture {
 public:
  // The hand must be at least this fraction of the arm's length from the
  // shoulder.
  static constexpr float kMinimumExtension = 0.9f;
  // Seen from above, the sideways part of the arm must be at least this
  // fraction of its whole horizontal part: 0.5 is cos 60 degrees.
  static constexpr float kMinimumSidewaysFraction = 0.5f;
  // The recogniser keeps state for this many tracking ids, as many as a NUI
  // frame has skeleton slots. When a new id finds the table full, the id seen
  // least recently is forgotten.
  static constexpr size_t kSkeletonCapacity = 6;

  explicit NuiGuideGesture(const NuiGuideGestureSettings& settings);

  // Feeds one skeleton of a frame. joints are the skeleton's positions and
  // tracking_states their NUI tracking states (0 not tracked, 1 inferred,
  // 2 tracked), both in the public joint order. gravity_axis points down in the
  // same space; it need not be of unit length, and a zero vector means the
  // frame shows neither arm. Returns true when the gesture completed on this
  // call; last_fired_arm() then says which arm made it. If both arms complete
  // on the same call, which takes a contrived pose, the left arm is reported.
  bool Update(uint32_t tracking_id,
              std::span<const NuiGuideVector, kNuiGuideJointCount> joints,
              std::span<const uint32_t, kNuiGuideJointCount> tracking_states,
              const NuiGuideVector& gravity_axis, uint64_t timestamp_us);

  // Returns the arm of the most recent completion, or kNone before the first
  // one and after Reset.
  NuiGuideArm last_fired_arm() const { return last_fired_arm_; }

  // Forgets every tracking id's hold and re-arms both arms.
  void Reset();

 private:
  // A frame's view of one arm, whether its joints are tracked or inferred.
  enum class ArmView {
    // The frame does not show the arm: a joint the rules read is not tracked
    // at all, or there is no gravity axis.
    kUnseen,
    // At least one of the band's rules fails.
    kOutOfBand,
    // Every one of the band's rules holds.
    kInBand,
  };

  // An ArmState follows one arm's hold and whether the arm may complete.
  struct ArmState {
    // Whether a hold has started; hold_start_us and last_qualified_us are only
    // meaningful once it has.
    bool holding = false;
    uint64_t hold_start_us = 0;
    uint64_t last_qualified_us = 0;
    // False from a completion until the arm has been seen out of the band for
    // longer than the gap tolerance.
    bool armed = true;
    // Whether a disarmed arm is being seen out of the band, and when the first
    // frame that showed it out was.
    bool leaving = false;
    uint64_t leaving_since_us = 0;
  };

  // A SkeletonState holds what the recogniser keeps for one tracking id.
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

  // Reads the band's rules for one arm, 0 the left and 1 the right, from a
  // frame whose gravity axis is down, of unit length.
  ArmView ViewArm(
      size_t arm_index,
      std::span<const NuiGuideVector, kNuiGuideJointCount> joints,
      std::span<const uint32_t, kNuiGuideJointCount> tracking_states,
      const NuiGuideVector& down) const;

  // Advances one arm's hold and arming by a frame; returns true when the arm
  // completes the gesture.
  bool AdvanceArm(ArmState& arm, ArmView view, bool qualifies,
                  uint64_t timestamp_us) const;

  // Returns whether more than the gap tolerance separates earlier_us from
  // now_us. A clock that went backwards counts as a gap.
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
