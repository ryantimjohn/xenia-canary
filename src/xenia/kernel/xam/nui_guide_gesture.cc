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

// The joints the gesture reads, in the public NUI skeleton layout.
constexpr size_t kHipCenter = 0;
constexpr size_t kShoulderLeft = 4;
constexpr size_t kElbowLeft = 5;
constexpr size_t kHandLeft = 7;
constexpr size_t kShoulderRight = 8;
constexpr size_t kElbowRight = 9;
constexpr size_t kHandRight = 11;

// NUI_SKELETON_POSITION_TRACKING_STATE values.
constexpr uint32_t kJointNotTracked = 0;
constexpr uint32_t kJointTracked = 2;

// A vector shorter than this has no direction to read.
constexpr float kMinimumLength = 1e-6f;

constexpr float kDegreesPerRadian = 180.0f / std::numbers::pi_v<float>;

constexpr uint64_t kMicrosecondsPerMillisecond = 1000;

// One arm's joints, and the joints of the other side that the gesture checks
// it against.
struct ArmJoints {
  NuiGuideArm arm;
  size_t shoulder;
  size_t elbow;
  size_t hand;
  size_t other_shoulder;
  size_t other_hand;
};

// In the order of NuiGuideGesture's per-skeleton arm states.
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

float Dot(const NuiGuideVector& a, const NuiGuideVector& b) {
  return a.x * b.x + a.y * b.y + a.z * b.z;
}

float Length(const NuiGuideVector& v) { return std::sqrt(Dot(v, v)); }

// Every check below passes only when its condition holds, so a position that is
// not a number fails the check instead of slipping through it.

// Whether the arm is in the gesture's band. down is the gravity axis of unit
// length.
bool IsArmInBand(const ArmJoints& arm, Joints joints,
                 TrackingStates tracking_states, const NuiGuideVector& down,
                 const NuiGuideGestureSettings& settings) {
  if (tracking_states[arm.shoulder] != kJointTracked ||
      tracking_states[arm.elbow] != kJointTracked ||
      tracking_states[arm.hand] != kJointTracked ||
      tracking_states[arm.other_shoulder] == kJointNotTracked) {
    return false;
  }
  const NuiGuideVector& shoulder = joints[arm.shoulder];
  const NuiGuideVector& elbow = joints[arm.elbow];
  const NuiGuideVector& hand = joints[arm.hand];

  const NuiGuideVector reach = Subtract(hand, shoulder);
  const float reach_length = Length(reach);
  if (!(reach_length >= kMinimumLength)) {
    return false;
  }

  // Out and down: the angle from straight down.
  const float cosine = std::clamp(Dot(reach, down) / reach_length, -1.0f, 1.0f);
  const float angle_degrees = std::acos(cosine) * kDegreesPerRadian;
  if (!(angle_degrees >= settings.angle_min_degrees &&
        angle_degrees <= settings.angle_max_degrees)) {
    return false;
  }

  // Straight: the hand almost as far from the shoulder as the arm is long.
  const float arm_length =
      Length(Subtract(elbow, shoulder)) + Length(Subtract(hand, elbow));
  if (!(reach_length >= NuiGuideGesture::kMinimumExtension * arm_length)) {
    return false;
  }

  // Out to the arm's own side: from the other shoulder to this one is the
  // body's left-right axis pointing this arm's way.
  const NuiGuideVector outward = Subtract(shoulder, joints[arm.other_shoulder]);
  const float outward_length = Length(outward);
  if (!(outward_length >= kMinimumLength)) {
    return false;
  }
  const float sideways_length = Dot(reach, outward) / outward_length;
  return sideways_length >=
         NuiGuideGesture::kMinimumSidewaysFraction * reach_length;
}

// Whether the other hand is lower than the hip centre along the gravity axis.
bool IsOtherHandLowered(const ArmJoints& arm, Joints joints,
                        TrackingStates tracking_states,
                        const NuiGuideVector& down) {
  if (tracking_states[arm.other_hand] == kJointNotTracked ||
      tracking_states[kHipCenter] == kJointNotTracked) {
    return false;
  }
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
  settings.angle_min_degrees = static_cast<float>(angle_min_degrees);
  settings.angle_max_degrees = static_cast<float>(angle_max_degrees);
  settings.hold_us = MillisecondsToMicroseconds(hold_ms);
  settings.gap_us = MillisecondsToMicroseconds(gap_ms);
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
  const bool has_gravity = gravity_length >= kMinimumLength;
  NuiGuideVector down = {};
  if (has_gravity) {
    down = {gravity_axis.x / gravity_length, gravity_axis.y / gravity_length,
            gravity_axis.z / gravity_length};
  }

  NuiGuideArm fired_arm = NuiGuideArm::kNone;
  for (size_t i = 0; i < kArms.size(); ++i) {
    const ArmJoints& arm = kArms[i];
    const bool in_band =
        has_gravity &&
        IsArmInBand(arm, joints, tracking_states, down, settings_);
    const bool qualifies =
        in_band && IsOtherHandLowered(arm, joints, tracking_states, down);
    // Both arms advance on every frame, so a completion of one does not stall
    // the other's hold.
    if (AdvanceArm(skeleton.arms[i], in_band, qualifies, timestamp_us) &&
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

bool NuiGuideGesture::AdvanceArm(ArmState& arm, bool in_band, bool qualifies,
                                 uint64_t timestamp_us) const {
  // A completed arm re-arms once it has been out of the band, or unseen, for
  // longer than the gap tolerance. The other hand plays no part in this.
  if (!arm.armed && GapExceeded(arm.last_in_band_us, timestamp_us)) {
    arm.armed = true;
  }
  if (in_band) {
    arm.last_in_band_us = timestamp_us;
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
  return true;
}

bool NuiGuideGesture::GapExceeded(uint64_t earlier_us, uint64_t now_us) const {
  return now_us < earlier_us || now_us - earlier_us > settings_.gap_us;
}

}  // namespace xam
}  // namespace kernel
}  // namespace xe
