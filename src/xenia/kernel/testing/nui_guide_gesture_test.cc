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
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <numbers>
#include <vector>

#include "third_party/catch/include/catch.hpp"

namespace xe {
namespace kernel {
namespace xam {
namespace test {
namespace {

// The public NUI skeleton layout, written out here rather than taken from the
// recogniser so that a wrong index there shows up as a failing test.
enum Joint : size_t {
  kHipCenter = 0,
  kSpine = 1,
  kShoulderCenter = 2,
  kHead = 3,
  kShoulderLeft = 4,
  kElbowLeft = 5,
  kWristLeft = 6,
  kHandLeft = 7,
  kShoulderRight = 8,
  kElbowRight = 9,
  kWristRight = 10,
  kHandRight = 11,
  kHipLeft = 12,
  kKneeLeft = 13,
  kAnkleLeft = 14,
  kFootLeft = 15,
  kHipRight = 16,
  kKneeRight = 17,
  kAnkleRight = 18,
  kFootRight = 19,
};

constexpr uint32_t kNotTracked = 0;
constexpr uint32_t kInferred = 1;
constexpr uint32_t kTracked = 2;

// The brief's defaults for the gesture's cvars.
constexpr float kAngleMinDegrees = 30.0f;
constexpr float kAngleMaxDegrees = 60.0f;
constexpr uint64_t kHoldUs = 1000000;
constexpr uint64_t kGapUs = 200000;

// The sensor delivers 30 frames a second.
constexpr uint64_t kFrameUs = 33333;

constexpr uint32_t kPlayerId = 1;
constexpr uint32_t kOtherPlayerId = 2;

// Straight down in the sensor's camera space: y grows upwards.
constexpr NuiGuideVector kCameraDown = {0.0f, -1.0f, 0.0f};

// The player's body, in metres. Both arm segments are the same length so that
// a bent arm can be built from an isosceles triangle.
constexpr float kBodyDepth = 2.5f;
constexpr float kShoulderHeight = 0.45f;
constexpr float kShoulderHalfWidth = 0.2f;
constexpr float kArmSegmentLength = 0.275f;
constexpr float kArmLength = 2.0f * kArmSegmentLength;
// Where the wrist sits between the elbow and the hand.
constexpr float kWristAlongForearm = 0.8f;

enum class Side { kLeft, kRight };

struct TestSkeleton {
  std::array<NuiGuideVector, kNuiGuideJointCount> joints;
  std::array<uint32_t, kNuiGuideJointCount> states;
};

NuiGuideVector Add(const NuiGuideVector& a, const NuiGuideVector& b) {
  return {a.x + b.x, a.y + b.y, a.z + b.z};
}

NuiGuideVector Scale(const NuiGuideVector& v, float factor) {
  return {v.x * factor, v.y * factor, v.z * factor};
}

float Dot(const NuiGuideVector& a, const NuiGuideVector& b) {
  return a.x * b.x + a.y * b.y + a.z * b.z;
}

float Radians(float degrees) {
  return degrees * std::numbers::pi_v<float> / 180.0f;
}

NuiGuideGestureSettings BriefSettings() {
  NuiGuideGestureSettings settings;
  settings.angle_min_degrees = kAngleMinDegrees;
  settings.angle_max_degrees = kAngleMaxDegrees;
  settings.hold_us = kHoldUs;
  settings.gap_us = kGapUs;
  return settings;
}

// Puts one arm at angle_degrees from straight down, swung forward_degrees from
// the body's side towards the sensor, with the hand reach times the arm's full
// length from the shoulder. When the reach is short of 1 the elbow bends
// towards the sensor, keeping both segments their length.
void PlaceArm(TestSkeleton& skeleton, Side side, float angle_degrees,
              float forward_degrees = 0.0f, float reach = 1.0f) {
  const bool left = side == Side::kLeft;
  const size_t shoulder = left ? kShoulderLeft : kShoulderRight;
  const size_t elbow = left ? kElbowLeft : kElbowRight;
  const size_t wrist = left ? kWristLeft : kWristRight;
  const size_t hand = left ? kHandLeft : kHandRight;

  // The player faces the sensor, so their front is towards -z, and their
  // right is towards +x.
  const float outward = left ? -1.0f : 1.0f;
  const float angle = Radians(angle_degrees);
  const float forward = Radians(forward_degrees);
  const NuiGuideVector direction = {
      outward * std::sin(angle) * std::cos(forward), -std::cos(angle),
      -std::sin(angle) * std::sin(forward)};

  // The unit vector perpendicular to the arm that points most towards the
  // sensor, for the elbow to bend along.
  const NuiGuideVector towards_sensor = {0.0f, 0.0f, -1.0f};
  NuiGuideVector bend =
      Add(towards_sensor, Scale(direction, -Dot(towards_sensor, direction)));
  const float bend_length = std::sqrt(Dot(bend, bend));
  bend = bend_length > 1e-6f ? Scale(bend, 1.0f / bend_length)
                             : NuiGuideVector{0.0f, 1.0f, 0.0f};

  const float half_reach = reach * kArmLength / 2.0f;
  const float bend_depth = std::sqrt(std::max(
      0.0f, kArmSegmentLength * kArmSegmentLength - half_reach * half_reach));

  const NuiGuideVector shoulder_position = skeleton.joints[shoulder];
  const NuiGuideVector elbow_position =
      Add(Add(shoulder_position, Scale(direction, half_reach)),
          Scale(bend, bend_depth));
  const NuiGuideVector hand_position =
      Add(shoulder_position, Scale(direction, 2.0f * half_reach));
  skeleton.joints[elbow] = elbow_position;
  skeleton.joints[hand] = hand_position;
  skeleton.joints[wrist] = Add(
      elbow_position, Scale(Add(hand_position, Scale(elbow_position, -1.0f)),
                            kWristAlongForearm));
}

// A player standing 2.5 m in front of the sensor, facing it, every joint
// tracked, with both arms hanging straight down. The hanging hands are below
// the hip centre.
TestSkeleton StandingSkeleton() {
  TestSkeleton skeleton;
  auto place = [&skeleton](size_t joint, float x, float y) {
    skeleton.joints[joint] = {x, y, kBodyDepth};
  };
  place(kHipCenter, 0.0f, 0.0f);
  place(kSpine, 0.0f, 0.2f);
  place(kShoulderCenter, 0.0f, kShoulderHeight);
  place(kHead, 0.0f, 0.65f);
  place(kShoulderLeft, -kShoulderHalfWidth, kShoulderHeight);
  place(kShoulderRight, kShoulderHalfWidth, kShoulderHeight);
  place(kHipLeft, -0.1f, -0.05f);
  place(kKneeLeft, -0.1f, -0.45f);
  place(kAnkleLeft, -0.1f, -0.85f);
  place(kFootLeft, -0.1f, -0.9f);
  place(kHipRight, 0.1f, -0.05f);
  place(kKneeRight, 0.1f, -0.45f);
  place(kAnkleRight, 0.1f, -0.85f);
  place(kFootRight, 0.1f, -0.9f);
  skeleton.states.fill(kTracked);
  PlaceArm(skeleton, Side::kLeft, 0.0f);
  PlaceArm(skeleton, Side::kRight, 0.0f);
  return skeleton;
}

// The standing player with one arm held out and down at angle_degrees.
TestSkeleton ArmOut(Side side, float angle_degrees,
                    float forward_degrees = 0.0f, float reach = 1.0f) {
  TestSkeleton skeleton = StandingSkeleton();
  PlaceArm(skeleton, side, angle_degrees, forward_degrees, reach);
  return skeleton;
}

// Turns a vector by degrees about the camera's z axis.
NuiGuideVector Roll(const NuiGuideVector& v, float degrees) {
  const float c = std::cos(Radians(degrees));
  const float s = std::sin(Radians(degrees));
  return {v.x * c - v.y * s, v.x * s + v.y * c, v.z};
}

// Turns the whole skeleton by degrees about the camera's z axis through its hip
// centre, the way a sensor rolled on its base sees an upright player.
TestSkeleton Rolled(const TestSkeleton& skeleton, float degrees) {
  TestSkeleton rolled = skeleton;
  const NuiGuideVector hip = skeleton.joints[kHipCenter];
  for (size_t i = 0; i < kNuiGuideJointCount; ++i) {
    rolled.joints[i] =
        Add(hip, Roll(Add(skeleton.joints[i], Scale(hip, -1.0f)), degrees));
  }
  return rolled;
}

bool Feed(NuiGuideGesture& gesture, const TestSkeleton& skeleton,
          uint64_t timestamp_us, uint32_t tracking_id = kPlayerId,
          const NuiGuideVector& gravity_axis = kCameraDown) {
  return gesture.Update(tracking_id, skeleton.joints, skeleton.states,
                        gravity_axis, timestamp_us);
}

// Feeds the skeleton on every frame from start_us up to but not including
// end_us and returns the timestamps of the frames that completed the gesture.
std::vector<uint64_t> FireTimes(
    NuiGuideGesture& gesture, const TestSkeleton& skeleton, uint64_t start_us,
    uint64_t end_us, uint32_t tracking_id = kPlayerId,
    const NuiGuideVector& gravity_axis = kCameraDown) {
  std::vector<uint64_t> fire_times;
  for (uint64_t t = start_us; t < end_us; t += kFrameUs) {
    if (Feed(gesture, skeleton, t, tracking_id, gravity_axis)) {
      fire_times.push_back(t);
    }
  }
  return fire_times;
}

// Whether a fresh recogniser with the brief's settings completes the gesture
// on the skeleton held for three hold times.
bool Fires(const TestSkeleton& skeleton,
           const NuiGuideVector& gravity_axis = kCameraDown) {
  NuiGuideGesture gesture(BriefSettings());
  return !FireTimes(gesture, skeleton, 0, 3 * kHoldUs, kPlayerId, gravity_axis)
              .empty();
}

// Whether the gesture completed on the first frame at or after the hold time
// counted from hold_start_us.
bool FiredOnTime(uint64_t fire_time_us, uint64_t hold_start_us) {
  return fire_time_us >= hold_start_us + kHoldUs &&
         fire_time_us < hold_start_us + kHoldUs + kFrameUs;
}

}  // namespace

TEST_CASE("An arm held out and down at 45 degrees fires after the hold time",
          "[nui][guide_gesture]") {
  NuiGuideGesture gesture(BriefSettings());
  CHECK(gesture.last_fired_arm() == NuiGuideArm::kNone);

  const std::vector<uint64_t> fire_times =
      FireTimes(gesture, ArmOut(Side::kLeft, 45.0f), 0, 3 * kHoldUs);

  REQUIRE(fire_times.size() == 1);
  CHECK(FiredOnTime(fire_times[0], 0));
  CHECK(gesture.last_fired_arm() == NuiGuideArm::kLeft);
}

TEST_CASE("The hold completes on the first frame at or after the hold time",
          "[nui][guide_gesture]") {
  NuiGuideGesture gesture(BriefSettings());
  const TestSkeleton skeleton = ArmOut(Side::kLeft, 45.0f);
  constexpr uint64_t kStepUs = 100000;
  for (uint64_t t = 0; t < kHoldUs; t += kStepUs) {
    INFO("t = " << t);
    CHECK_FALSE(Feed(gesture, skeleton, t));
  }
  CHECK_FALSE(Feed(gesture, skeleton, kHoldUs - 1));
  CHECK(Feed(gesture, skeleton, kHoldUs));
}

TEST_CASE("A straight-down arm does not fire", "[nui][guide_gesture]") {
  CHECK_FALSE(Fires(StandingSkeleton()));
  CHECK_FALSE(Fires(ArmOut(Side::kLeft, 0.0f)));
  CHECK(Fires(ArmOut(Side::kLeft, 45.0f)));
}

TEST_CASE("Only arms inside the angle band fire", "[nui][guide_gesture]") {
  for (float angle : {15.0f, 65.0f, 80.0f, 90.0f}) {
    INFO("angle " << angle);
    CHECK_FALSE(Fires(ArmOut(Side::kLeft, angle)));
  }
  for (float angle : {35.0f, 45.0f, 55.0f}) {
    INFO("angle " << angle);
    CHECK(Fires(ArmOut(Side::kLeft, angle)));
  }
}

TEST_CASE("The angle band comes from the settings", "[nui][guide_gesture]") {
  NuiGuideGestureSettings settings = BriefSettings();
  settings.angle_min_degrees = 40.0f;
  settings.angle_max_degrees = 50.0f;
  auto fires_at = [&settings](float angle) {
    NuiGuideGesture gesture(settings);
    return !FireTimes(gesture, ArmOut(Side::kLeft, angle), 0, 3 * kHoldUs)
                .empty();
  };
  CHECK_FALSE(fires_at(35.0f));
  CHECK(fires_at(45.0f));
  CHECK_FALSE(fires_at(55.0f));
}

TEST_CASE("The hold time comes from the settings", "[nui][guide_gesture]") {
  NuiGuideGestureSettings settings = BriefSettings();
  settings.hold_us = 2 * kHoldUs;
  NuiGuideGesture gesture(settings);
  const std::vector<uint64_t> fire_times =
      FireTimes(gesture, ArmOut(Side::kLeft, 45.0f), 0, 4 * kHoldUs);
  REQUIRE(fire_times.size() == 1);
  CHECK(fire_times[0] >= 2 * kHoldUs);
  CHECK(fire_times[0] < 2 * kHoldUs + kFrameUs);
}

TEST_CASE("An arm pointed at the sensor does not fire",
          "[nui][guide_gesture]") {
  // Swung fully forward the arm points at the sensor; swung 60 degrees its
  // sideways part is about a third of its length.
  CHECK_FALSE(Fires(ArmOut(Side::kLeft, 45.0f, 90.0f)));
  CHECK_FALSE(Fires(ArmOut(Side::kLeft, 45.0f, 60.0f)));
  CHECK_FALSE(Fires(ArmOut(Side::kRight, 45.0f, 90.0f)));
  // Swung 30 degrees forward the arm is still more out to the side than not.
  CHECK(Fires(ArmOut(Side::kLeft, 45.0f, 30.0f)));
  CHECK(Fires(ArmOut(Side::kRight, 45.0f, 30.0f)));
}

TEST_CASE("A bent arm does not fire", "[nui][guide_gesture]") {
  CHECK_FALSE(Fires(ArmOut(Side::kLeft, 45.0f, 0.0f, 0.8f)));
  CHECK(Fires(ArmOut(Side::kLeft, 45.0f, 0.0f, 0.95f)));
}

TEST_CASE("A gap longer than the tolerance resets the hold",
          "[nui][guide_gesture]") {
  NuiGuideGesture gesture(BriefSettings());
  const TestSkeleton held = ArmOut(Side::kLeft, 45.0f);
  constexpr uint64_t kGapStartUs = 600000;
  // The last frame before the gap is at 566661 us, so resuming at 900000 us
  // leaves a gap of about 333 ms.
  constexpr uint64_t kResumeUs = 900000;

  SECTION("Missing frames") {
    CHECK(FireTimes(gesture, held, 0, kGapStartUs).empty());
    const std::vector<uint64_t> fire_times =
        FireTimes(gesture, held, kResumeUs, kResumeUs + 2 * kHoldUs);
    REQUIRE(fire_times.size() == 1);
    CHECK(FiredOnTime(fire_times[0], kResumeUs));
  }

  SECTION("Frames outside the band") {
    CHECK(FireTimes(gesture, held, 0, kGapStartUs).empty());
    CHECK(
        FireTimes(gesture, StandingSkeleton(), kGapStartUs, kResumeUs).empty());
    const std::vector<uint64_t> fire_times =
        FireTimes(gesture, held, kResumeUs, kResumeUs + 2 * kHoldUs);
    REQUIRE(fire_times.size() == 1);
    CHECK(FiredOnTime(fire_times[0], kResumeUs));
  }
}

TEST_CASE("A gap within the tolerance keeps the hold", "[nui][guide_gesture]") {
  NuiGuideGesture gesture(BriefSettings());
  const TestSkeleton held = ArmOut(Side::kLeft, 45.0f);
  constexpr uint64_t kGapStartUs = 600000;
  // The last frame before the gap is at 566661 us, so resuming at 750000 us
  // leaves a gap of about 183 ms.
  constexpr uint64_t kResumeUs = 750000;

  SECTION("Missing frames") {
    CHECK(FireTimes(gesture, held, 0, kGapStartUs).empty());
    const std::vector<uint64_t> fire_times =
        FireTimes(gesture, held, kResumeUs, 3 * kHoldUs);
    REQUIRE(fire_times.size() == 1);
    CHECK(FiredOnTime(fire_times[0], 0));
  }

  SECTION("Frames outside the band") {
    CHECK(FireTimes(gesture, held, 0, kGapStartUs).empty());
    CHECK(
        FireTimes(gesture, StandingSkeleton(), kGapStartUs, kResumeUs).empty());
    const std::vector<uint64_t> fire_times =
        FireTimes(gesture, held, kResumeUs, 3 * kHoldUs);
    REQUIRE(fire_times.size() == 1);
    CHECK(FiredOnTime(fire_times[0], 0));
  }
}

TEST_CASE("An arm joint that is not tracked does not count",
          "[nui][guide_gesture]") {
  for (size_t joint : {kShoulderLeft, kElbowLeft, kHandLeft}) {
    for (uint32_t state : {kNotTracked, kInferred}) {
      INFO("joint " << joint << " state " << state);
      TestSkeleton skeleton = ArmOut(Side::kLeft, 45.0f);
      skeleton.states[joint] = state;
      CHECK_FALSE(Fires(skeleton));
    }
  }
  CHECK(Fires(ArmOut(Side::kLeft, 45.0f)));
}

TEST_CASE(
    "The other hand, the other shoulder and the hip centre may be inferred "
    "but not missing",
    "[nui][guide_gesture]") {
  for (size_t joint : {kHandRight, kShoulderRight, kHipCenter}) {
    INFO("joint " << joint);
    TestSkeleton skeleton = ArmOut(Side::kLeft, 45.0f);
    skeleton.states[joint] = kInferred;
    CHECK(Fires(skeleton));
    skeleton.states[joint] = kNotTracked;
    CHECK_FALSE(Fires(skeleton));
  }
}

TEST_CASE("After firing, the pose does not fire again until the arm leaves",
          "[nui][guide_gesture]") {
  NuiGuideGesture gesture(BriefSettings());
  const TestSkeleton held = ArmOut(Side::kLeft, 45.0f);
  const TestSkeleton lowered = StandingSkeleton();

  REQUIRE(FireTimes(gesture, held, 0, 3 * kHoldUs).size() == 1);
  // Holding on does not fire again.
  CHECK(FireTimes(gesture, held, 3 * kHoldUs, 6 * kHoldUs).empty());
  // Nor does dropping the arm for less than the gap tolerance.
  constexpr uint64_t kShortDropEndUs = 6 * kHoldUs + 100000;
  CHECK(FireTimes(gesture, lowered, 6 * kHoldUs, kShortDropEndUs).empty());
  CHECK(FireTimes(gesture, held, kShortDropEndUs, 9 * kHoldUs).empty());
  // Dropping it for longer re-arms it, and the next hold fires.
  constexpr uint64_t kLongDropEndUs = 9 * kHoldUs + 400000;
  CHECK(FireTimes(gesture, lowered, 9 * kHoldUs, kLongDropEndUs).empty());
  const std::vector<uint64_t> fire_times =
      FireTimes(gesture, held, kLongDropEndUs, kLongDropEndUs + 3 * kHoldUs);
  REQUIRE(fire_times.size() == 1);
  CHECK(FiredOnTime(fire_times[0], kLongDropEndUs));
}

TEST_CASE("Raising the other hand does not re-arm a fired arm",
          "[nui][guide_gesture]") {
  NuiGuideGesture gesture(BriefSettings());
  const TestSkeleton held = ArmOut(Side::kLeft, 45.0f);
  TestSkeleton other_hand_raised = held;
  PlaceArm(other_hand_raised, Side::kRight, 90.0f, 90.0f);

  REQUIRE(FireTimes(gesture, held, 0, 3 * kHoldUs).size() == 1);
  CHECK(
      FireTimes(gesture, other_hand_raised, 3 * kHoldUs, 4 * kHoldUs).empty());
  CHECK(FireTimes(gesture, held, 4 * kHoldUs, 7 * kHoldUs).empty());
}

TEST_CASE("The right arm works like the left", "[nui][guide_gesture]") {
  NuiGuideGesture gesture(BriefSettings());
  const std::vector<uint64_t> fire_times =
      FireTimes(gesture, ArmOut(Side::kRight, 45.0f), 0, 3 * kHoldUs);
  REQUIRE(fire_times.size() == 1);
  CHECK(FiredOnTime(fire_times[0], 0));
  CHECK(gesture.last_fired_arm() == NuiGuideArm::kRight);

  CHECK_FALSE(Fires(ArmOut(Side::kRight, 0.0f)));
  CHECK_FALSE(Fires(ArmOut(Side::kRight, 15.0f)));
  CHECK_FALSE(Fires(ArmOut(Side::kRight, 80.0f)));
  CHECK(Fires(ArmOut(Side::kRight, 35.0f)));
  CHECK(Fires(ArmOut(Side::kRight, 55.0f)));
}

TEST_CASE("A raised other hand blocks the gesture", "[nui][guide_gesture]") {
  NuiGuideGesture gesture(BriefSettings());
  const TestSkeleton held = ArmOut(Side::kLeft, 45.0f);
  // The other hand raised in front of the shoulder, the way a player steers
  // the cursor.
  TestSkeleton other_hand_raised = held;
  PlaceArm(other_hand_raised, Side::kRight, 90.0f, 90.0f);

  CHECK(FireTimes(gesture, other_hand_raised, 0, 3 * kHoldUs).empty());
  const std::vector<uint64_t> fire_times =
      FireTimes(gesture, held, 3 * kHoldUs, 6 * kHoldUs);
  REQUIRE(fire_times.size() == 1);
  CHECK(FiredOnTime(fire_times[0], 3 * kHoldUs));
}

TEST_CASE("Skeletons keep separate holds", "[nui][guide_gesture]") {
  NuiGuideGesture gesture(BriefSettings());
  const TestSkeleton held = ArmOut(Side::kLeft, 45.0f);
  const TestSkeleton lowered = StandingSkeleton();
  // The first player holds the pose until 600 ms; the second starts at
  // 500 ms. Sharing one hold, the second would fire at about 1 s.
  constexpr uint64_t kFirstStopsUs = 600000;
  constexpr uint64_t kSecondStartsUs = 500000;

  std::vector<uint64_t> first_fires;
  std::vector<uint64_t> second_fires;
  for (uint64_t t = 0; t < 3 * kHoldUs; t += kFrameUs) {
    if (Feed(gesture, t < kFirstStopsUs ? held : lowered, t, kPlayerId)) {
      first_fires.push_back(t);
    }
    if (Feed(gesture, t < kSecondStartsUs ? lowered : held, t,
             kOtherPlayerId)) {
      second_fires.push_back(t);
    }
  }

  CHECK(first_fires.empty());
  REQUIRE(second_fires.size() == 1);
  // The second player's first frame in the pose is the first frame at or
  // after 500 ms.
  const uint64_t second_start =
      (kSecondStartsUs + kFrameUs - 1) / kFrameUs * kFrameUs;
  CHECK(FiredOnTime(second_fires[0], second_start));
}

TEST_CASE("A skeleton keeps its hold while others come and go",
          "[nui][guide_gesture]") {
  NuiGuideGesture gesture(BriefSettings());
  const TestSkeleton held = ArmOut(Side::kLeft, 45.0f);
  const TestSkeleton lowered = StandingSkeleton();

  std::vector<uint64_t> fire_times;
  uint32_t passer_by = 100;
  for (uint64_t t = 0; t < 3 * kHoldUs; t += kFrameUs) {
    if (Feed(gesture, held, t, kPlayerId)) {
      fire_times.push_back(t);
    }
    // A new tracking id every frame, more than the recogniser has room for.
    CHECK_FALSE(Feed(gesture, lowered, t, passer_by++));
  }

  REQUIRE(fire_times.size() == 1);
  CHECK(FiredOnTime(fire_times[0], 0));
}

TEST_CASE("Reset forgets holds and re-arms", "[nui][guide_gesture]") {
  NuiGuideGesture gesture(BriefSettings());
  const TestSkeleton held = ArmOut(Side::kLeft, 45.0f);

  SECTION("A hold in progress starts again") {
    constexpr uint64_t kResetUs = 600000;
    CHECK(FireTimes(gesture, held, 0, kResetUs).empty());
    gesture.Reset();
    const std::vector<uint64_t> fire_times =
        FireTimes(gesture, held, kResetUs, kResetUs + 2 * kHoldUs);
    REQUIRE(fire_times.size() == 1);
    CHECK(FiredOnTime(fire_times[0], kResetUs));
  }

  SECTION("A fired arm fires again after a full hold") {
    REQUIRE(FireTimes(gesture, held, 0, 3 * kHoldUs).size() == 1);
    REQUIRE(gesture.last_fired_arm() == NuiGuideArm::kLeft);
    gesture.Reset();
    CHECK(gesture.last_fired_arm() == NuiGuideArm::kNone);
    const std::vector<uint64_t> fire_times =
        FireTimes(gesture, held, 3 * kHoldUs, 6 * kHoldUs);
    REQUIRE(fire_times.size() == 1);
    CHECK(FiredOnTime(fire_times[0], 3 * kHoldUs));
  }
}

TEST_CASE("The angle is measured from the gravity axis the caller passes",
          "[nui][guide_gesture]") {
  // Seen by a sensor rolled 25 degrees, the arm is 20 degrees from the
  // camera's down axis but still 45 degrees from gravity.
  constexpr float kRollDegrees = 25.0f;
  const TestSkeleton rolled = Rolled(ArmOut(Side::kLeft, 45.0f), kRollDegrees);
  const NuiGuideVector rolled_down = Roll(kCameraDown, kRollDegrees);

  CHECK(Fires(rolled, rolled_down));
  CHECK_FALSE(Fires(rolled, kCameraDown));
}

TEST_CASE("The gravity axis need not be of unit length",
          "[nui][guide_gesture]") {
  CHECK(Fires(ArmOut(Side::kLeft, 45.0f), NuiGuideVector{0.0f, -9.8f, 0.0f}));
}

TEST_CASE("A zero gravity axis never fires", "[nui][guide_gesture]") {
  CHECK_FALSE(
      Fires(ArmOut(Side::kLeft, 45.0f), NuiGuideVector{0.0f, 0.0f, 0.0f}));
}

TEST_CASE("A position that is not a number does not count",
          "[nui][guide_gesture]") {
  const float nan = std::numeric_limits<float>::quiet_NaN();
  for (size_t joint : {kShoulderLeft, kElbowLeft, kHandLeft, kShoulderRight,
                       kHandRight, kHipCenter}) {
    INFO("joint " << joint);
    TestSkeleton skeleton = ArmOut(Side::kLeft, 45.0f);
    skeleton.joints[joint] = {nan, nan, nan};
    CHECK_FALSE(Fires(skeleton));
  }
  CHECK_FALSE(Fires(ArmOut(Side::kLeft, 45.0f), NuiGuideVector{nan, nan, nan}));
  CHECK(Fires(ArmOut(Side::kLeft, 45.0f)));
}

TEST_CASE("The settings are built from the cvars' degrees and milliseconds",
          "[nui][guide_gesture]") {
  const NuiGuideGestureSettings settings =
      MakeNuiGuideGestureSettings(30, 60, 1000, 200);
  CHECK(settings.angle_min_degrees == kAngleMinDegrees);
  CHECK(settings.angle_max_degrees == kAngleMaxDegrees);
  CHECK(settings.hold_us == kHoldUs);
  CHECK(settings.gap_us == kGapUs);

  // The defaults are the cvars' defaults.
  const NuiGuideGestureSettings defaults;
  CHECK(defaults.angle_min_degrees == settings.angle_min_degrees);
  CHECK(defaults.angle_max_degrees == settings.angle_max_degrees);
  CHECK(defaults.hold_us == settings.hold_us);
  CHECK(defaults.gap_us == settings.gap_us);

  // A negative time counts as none.
  const NuiGuideGestureSettings negative =
      MakeNuiGuideGestureSettings(30, 60, -1, -200);
  CHECK(negative.hold_us == 0);
  CHECK(negative.gap_us == 0);
}

TEST_CASE("A timestamp that goes backwards starts a new hold",
          "[nui][guide_gesture]") {
  NuiGuideGesture gesture(BriefSettings());
  const TestSkeleton held = ArmOut(Side::kLeft, 45.0f);
  constexpr uint64_t kRestartUs = 100000;

  CHECK(FireTimes(gesture, held, 0, 900000).empty());
  const std::vector<uint64_t> fire_times =
      FireTimes(gesture, held, kRestartUs, kRestartUs + 2 * kHoldUs);
  REQUIRE(fire_times.size() == 1);
  CHECK(FiredOnTime(fire_times[0], kRestartUs));
}

}  // namespace test
}  // namespace xam
}  // namespace kernel
}  // namespace xe
