/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/kernel/xam/nui_guide_gesture.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace xe {
namespace kernel {
namespace xam {

namespace {

// These are the joints the gesture reads, in the public NUI skeleton layout.
constexpr size_t kHipCenter = 0;
constexpr size_t kShoulderLeft = 4;
constexpr size_t kElbowLeft = 5;
constexpr size_t kHandLeft = 7;
constexpr size_t kShoulderRight = 8;
constexpr size_t kElbowRight = 9;
constexpr size_t kHandRight = 11;

// These are the NUI_SKELETON_POSITION_TRACKING_STATE values the rules test for.
constexpr uint32_t kJointNotTracked = 0;
constexpr uint32_t kJointTracked = 2;

// A vector shorter than this has no direction to read.
constexpr float kMinimumLength = 1e-6f;

constexpr float kDegreesPerRadian = 180.0f / std::numbers::pi_v<float>;

constexpr uint64_t kMicrosecondsPerMillisecond = 1000;

// A gap tolerance shorter than this would be broken by the ordinary interval
// between two frames, 33 ms at 30 frames a second, and no hold could complete.
constexpr int32_t kMinimumGapMs = 50;

// An ArmJoints names one arm's joints and the joints of the other side that the
// gesture checks the arm against.
struct ArmJoints {
  NuiGuideArm arm;
  size_t shoulder;
  size_t elbow;
  size_t hand;
  size_t other_shoulder;
  size_t other_hand;
};

// The arms are listed in the order SkeletonState keeps their states.
constexpr std::array<ArmJoints, 2> kArms = {{
    {NuiGuideArm::kLeft, kShoulderLeft, kElbowLeft, kHandLeft, kShoulderRight,
     kHandRight},
    {NuiGuideArm::kRight, kShoulderRight, kElbowRight, kHandRight,
     kShoulderLeft, kHandLeft},
}};

using Joints = std::span<const NuiGuideVector, kNuiGuideJointCount>;
using TrackingStates = std::span<const uint32_t, kNuiGuideJointCount>;

NuiGuideVector Subtract(const NuiGuideVector& a, const NuiGuideVector& b) {
  return {a.x - b.x, a.y - b.y, a.z - b.z};
}

NuiGuideVector Scale(const NuiGuideVector& v, float factor) {
  return {v.x * factor, v.y * factor, v.z * factor};
}

float Dot(const NuiGuideVector& a, const NuiGuideVector& b) {
  return a.x * b.x + a.y * b.y + a.z * b.z;
}

float Length(const NuiGuideVector& v) { return std::sqrt(Dot(v, v)); }

bool IsFinite(const NuiGuideVector& v) {
  return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

// Returns the part of v across the unit vector down, the part seen from above.
NuiGuideVector Horizontal(const NuiGuideVector& v, const NuiGuideVector& down) {
  return Subtract(v, Scale(down, Dot(v, down)));
}

// Returns whether the arm's own shoulder, elbow and hand are tracked rather
// than inferred.
bool IsArmTracked(const ArmJoints& arm, TrackingStates tracking_states) {
  return tracking_states[arm.shoulder] == kJointTracked &&
         tracking_states[arm.elbow] == kJointTracked &&
         tracking_states[arm.hand] == kJointTracked;
}

// Returns whether the other hand is lower than the hip centre along the unit
// gravity axis down.
bool IsOtherHandLowered(const ArmJoints& arm, Joints joints,
                        TrackingStates tracking_states,
                        const NuiGuideVector& down) {
  if (tracking_states[arm.other_hand] == kJointNotTracked ||
      tracking_states[kHipCenter] == kJointNotTracked) {
    return false;
  }
  // The comparison fails for a position that is not a number.
  return Dot(Subtract(joints[arm.other_hand], joints[kHipCenter]), down) > 0.0f;
}

uint64_t MillisecondsToMicroseconds(int32_t milliseconds) {
  return static_cast<uint64_t>(std::max<int32_t>(milliseconds, 0)) *
         kMicrosecondsPerMillisecond;
}

}  // namespace

NuiGuideGestureSettings MakeNuiGuideGestureSettings(int32_t angle_min_degrees,
                                                    int32_t angle_max_degrees,
                                                    int32_t hold_ms,
                                                    int32_t gap_ms) {
  NuiGuideGestureSettings settings;
  settings.angle_min_degrees =
      static_cast<float>(std::min(angle_min_degrees, angle_max_degrees));
  settings.angle_max_degrees =
      static_cast<float>(std::max(angle_min_degrees, angle_max_degrees));
  settings.hold_us = MillisecondsToMicroseconds(hold_ms);
  settings.gap_us = MillisecondsToMicroseconds(std::max(gap_ms, kMinimumGapMs));
  return settings;
}

NuiGuideGesture::NuiGuideGesture(const NuiGuideGestureSettings& settings)
    : settings_(settings) {}

bool NuiGuideGesture::Update(
    uint32_t tracking_id,
    std::span<const NuiGuideVector, kNuiGuideJointCount> joints,
    std::span<const uint32_t, kNuiGuideJointCount> tracking_states,
    const NuiGuideVector& gravity_axis, uint64_t timestamp_us) {
  SkeletonState& skeleton = StateFor(tracking_id);

  const float gravity_length = Length(gravity_axis);
  const bool has_gravity =
      std::isfinite(gravity_length) && gravity_length >= kMinimumLength;
  const NuiGuideVector down = has_gravity
                                  ? Scale(gravity_axis, 1.0f / gravity_length)
                                  : NuiGuideVector{};

  std::array<ArmView, kArms.size()> views;
  for (size_t i = 0; i < kArms.size(); ++i) {
    views[i] = has_gravity ? ViewArm(i, joints, tracking_states, down)
                           : ArmView::kUnseen;
  }

  NuiGuideArm fired_arm = NuiGuideArm::kNone;
  for (size_t i = 0; i < kArms.size(); ++i) {
    const ArmJoints& arm = kArms[i];
    const ArmView view = views[i];
    // With both arms in the band the pose is not the gesture, whichever of
    // them the hands' heights would allow.
    const bool other_arm_in_band =
        views[kArms.size() - 1 - i] == ArmView::kInBand;
    const bool qualifies =
        view == ArmView::kInBand && !other_arm_in_band &&
        IsArmTracked(arm, tracking_states) &&
        IsOtherHandLowered(arm, joints, tracking_states, down);
    // Both arms advance on every frame, so a completion of one does not stall
    // the other's hold.
    if (AdvanceArm(skeleton.arms[i], view, qualifies, timestamp_us) &&
        fired_arm == NuiGuideArm::kNone) {
      fired_arm = arm.arm;
    }
  }

  if (fired_arm == NuiGuideArm::kNone) {
    return false;
  }
  last_fired_arm_ = fired_arm;
  return true;
}

void NuiGuideGesture::Reset() {
  skeletons_.fill(SkeletonState());
  last_fired_arm_ = NuiGuideArm::kNone;
}

NuiGuideGesture::SkeletonState& NuiGuideGesture::StateFor(
    uint32_t tracking_id) {
  ++update_count_;
  // A free entry's last_update is 0, and every entry in use has fed a call, so
  // the smallest last_update is a free entry if there is one and otherwise the
  // entry fed least recently.
  SkeletonState* claim = &skeletons_[0];
  for (SkeletonState& skeleton : skeletons_) {
    if (skeleton.in_use && skeleton.tracking_id == tracking_id) {
      skeleton.last_update = update_count_;
      return skeleton;
    }
    if (skeleton.last_update < claim->last_update) {
      claim = &skeleton;
    }
  }
  *claim = SkeletonState();
  claim->in_use = true;
  claim->tracking_id = tracking_id;
  claim->last_update = update_count_;
  return *claim;
}

NuiGuideGesture::ArmView NuiGuideGesture::ViewArm(
    size_t arm_index,
    std::span<const NuiGuideVector, kNuiGuideJointCount> joints,
    std::span<const uint32_t, kNuiGuideJointCount> tracking_states,
    const NuiGuideVector& down) const {
  const ArmJoints& arm = kArms[arm_index];
  if (tracking_states[arm.shoulder] == kJointNotTracked ||
      tracking_states[arm.elbow] == kJointNotTracked ||
      tracking_states[arm.hand] == kJointNotTracked ||
      tracking_states[arm.other_shoulder] == kJointNotTracked) {
    return ArmView::kUnseen;
  }
  const NuiGuideVector& shoulder = joints[arm.shoulder];
  const NuiGuideVector& elbow = joints[arm.elbow];
  const NuiGuideVector& hand = joints[arm.hand];
  const NuiGuideVector& other_shoulder = joints[arm.other_shoulder];
  if (!IsFinite(shoulder) || !IsFinite(elbow) || !IsFinite(hand) ||
      !IsFinite(other_shoulder)) {
    return ArmView::kUnseen;
  }

  // Without a direction for the arm or an axis across the body there is
  // nothing to measure.
  const NuiGuideVector reach = Subtract(hand, shoulder);
  const float reach_length = Length(reach);
  const NuiGuideVector outward =
      Horizontal(Subtract(shoulder, other_shoulder), down);
  const float outward_length = Length(outward);
  if (!(reach_length >= kMinimumLength && outward_length >= kMinimumLength)) {
    return ArmView::kUnseen;
  }

  // Every check below passes only when its condition holds, so a value that is
  // not a number fails the check instead of slipping through it.

  // The arm must point out and down: its angle from straight down must lie in
  // the band.
  const float cosine = std::clamp(Dot(reach, down) / reach_length, -1.0f, 1.0f);
  const float angle_degrees = std::acos(cosine) * kDegreesPerRadian;
  if (!(angle_degrees >= settings_.angle_min_degrees &&
        angle_degrees <= settings_.angle_max_degrees)) {
    return ArmView::kOutOfBand;
  }

  // The arm must be straight, with the hand almost as far from the shoulder
  // as the arm is long.
  const float arm_length =
      Length(Subtract(elbow, shoulder)) + Length(Subtract(hand, elbow));
  if (!(reach_length >= kMinimumExtension * arm_length)) {
    return ArmView::kOutOfBand;
  }

  // The arm must be out to its own side. Seen from above, its heading must lie
  // within 60 degrees of the outward axis; an arm that points straight down
  // has no heading and is not out to the side.
  const NuiGuideVector reach_across = Horizontal(reach, down);
  const float reach_across_length = Length(reach_across);
  if (!(reach_across_length >= kMinimumLength &&
        Dot(reach_across, outward) >=
            kMinimumSidewaysFraction * reach_across_length * outward_length)) {
    return ArmView::kOutOfBand;
  }
  return ArmView::kInBand;
}

bool NuiGuideGesture::AdvanceArm(ArmState& arm, ArmView view, bool qualifies,
                                 uint64_t timestamp_us) const {
  // A completed arm re-arms once it has been seen out of the band for longer
  // than the gap tolerance, counted from the first frame that showed it out.
  // A frame that shows it in the band ends the count; a frame that does not
  // show it, or no frame at all, leaves the count as it is.
  if (!arm.armed) {
    if (view == ArmView::kInBand) {
      arm.leaving = false;
    } else if (view == ArmView::kOutOfBand) {
      if (!arm.leaving || timestamp_us < arm.leaving_since_us) {
        arm.leaving = true;
        arm.leaving_since_us = timestamp_us;
      } else if (timestamp_us - arm.leaving_since_us > settings_.gap_us) {
        arm.armed = true;
        arm.leaving = false;
      }
    }
  }

  if (!qualifies) {
    return false;
  }
  // A qualifying frame carries the hold on unless too long has passed since
  // the last one; then it starts a new hold.
  if (!arm.holding || GapExceeded(arm.last_qualified_us, timestamp_us)) {
    arm.holding = true;
    arm.hold_start_us = timestamp_us;
  }
  arm.last_qualified_us = timestamp_us;

  if (!arm.armed || timestamp_us - arm.hold_start_us < settings_.hold_us) {
    return false;
  }
  arm.armed = false;
  arm.leaving = false;
  return true;
}

bool NuiGuideGesture::GapExceeded(uint64_t earlier_us, uint64_t now_us) const {
  return now_us < earlier_us || now_us - earlier_us > settings_.gap_us;
}

}  // namespace xam
}  // namespace kernel
}  // namespace xe
