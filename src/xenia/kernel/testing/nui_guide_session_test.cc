/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/kernel/xam/nui_guide_session.h"

#include <cstdint>
#include <cstring>
#include <memory>

#include "third_party/catch/include/catch.hpp"

namespace xe {
namespace kernel {
namespace xam {
namespace test {
namespace {

constexpr uint32_t kTracked = 2;
constexpr uint32_t kPlayerId = 66;
constexpr uint32_t kOtherPlayerId = 67;

// Returns a frame on the heap with the given ids tracked in its first slots.
std::unique_ptr<NuiMsg2B002> FrameWith(uint32_t first_id,
                                       uint32_t second_id = 0) {
  auto frame = std::make_unique<NuiMsg2B002>();
  std::memset(frame.get(), 0, sizeof(NuiMsg2B002));
  if (first_id) {
    frame->skeletons[0].tracking_state = kTracked;
    frame->skeletons[0].tracking_id = first_id;
  }
  if (second_id) {
    frame->skeletons[1].tracking_state = kTracked;
    frame->skeletons[1].tracking_id = second_id;
  }
  return frame;
}

}  // namespace

TEST_CASE("A fresh guide session is closed", "[nui][guide_session]") {
  NuiGuideSession session;
  CHECK_FALSE(session.open());
  CHECK(session.tracking_id() == 0);
  CHECK_FALSE(session.TakesFrame(*FrameWith(kPlayerId)));
}

TEST_CASE("A gesture opens the guide for the player who made it",
          "[nui][guide_session]") {
  NuiGuideSession session;
  CHECK(session.OnGestureCompleted(kPlayerId) ==
        NuiGuideSession::Change::kOpened);
  CHECK(session.open());
  CHECK(session.tracking_id() == kPlayerId);
}

TEST_CASE("Only the engaged player's gesture closes the guide",
          "[nui][guide_session]") {
  NuiGuideSession session;
  REQUIRE(session.OnGestureCompleted(kPlayerId) ==
          NuiGuideSession::Change::kOpened);

  // Anybody else's gesture, a re-acquired player's new id included, is
  // ignored while the guide is up.
  CHECK(session.OnGestureCompleted(kOtherPlayerId) ==
        NuiGuideSession::Change::kNone);
  CHECK(session.open());
  CHECK(session.tracking_id() == kPlayerId);

  CHECK(session.OnGestureCompleted(kPlayerId) ==
        NuiGuideSession::Change::kClosed);
  CHECK_FALSE(session.open());
  CHECK(session.tracking_id() == 0);

  // Closed, the next gesture opens it again, for whoever made it.
  CHECK(session.OnGestureCompleted(kOtherPlayerId) ==
        NuiGuideSession::Change::kOpened);
  CHECK(session.tracking_id() == kOtherPlayerId);
}

TEST_CASE("A gesture without a tracking id does nothing",
          "[nui][guide_session]") {
  NuiGuideSession session;
  CHECK(session.OnGestureCompleted(0) == NuiGuideSession::Change::kNone);
  CHECK_FALSE(session.open());
}

TEST_CASE("Closing the guide reports whether it was open",
          "[nui][guide_session]") {
  NuiGuideSession session;
  CHECK_FALSE(session.Close());
  REQUIRE(session.OnGestureCompleted(kPlayerId) ==
          NuiGuideSession::Change::kOpened);
  CHECK(session.Close());
  CHECK_FALSE(session.open());
  CHECK(session.tracking_id() == 0);
  CHECK_FALSE(session.Close());
}

TEST_CASE("The open guide takes the frames that hold the engaged player",
          "[nui][guide_session]") {
  NuiGuideSession session;
  REQUIRE(session.OnGestureCompleted(kPlayerId) ==
          NuiGuideSession::Change::kOpened);

  CHECK(session.TakesFrame(*FrameWith(kPlayerId)));
  CHECK(session.TakesFrame(*FrameWith(kOtherPlayerId, kPlayerId)));
  // A frame without the engaged player is left to the title.
  CHECK_FALSE(session.TakesFrame(*FrameWith(kOtherPlayerId)));
  CHECK_FALSE(session.TakesFrame(*FrameWith(0)));

  // Closed, no frame is taken.
  REQUIRE(session.Close());
  CHECK_FALSE(session.TakesFrame(*FrameWith(kPlayerId)));
}

}  // namespace test
}  // namespace xam
}  // namespace kernel
}  // namespace xe
