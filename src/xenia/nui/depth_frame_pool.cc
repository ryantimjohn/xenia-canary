/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/nui/depth_frame_pool.h"

namespace xe {
namespace nui {

namespace {

std::shared_ptr<DepthFrame> MakeFrame() {
  auto frame = std::make_shared<DepthFrame>();
  frame->depth_mm.resize(static_cast<size_t>(DepthFrame::kWidth) *
                         DepthFrame::kHeight);
  return frame;
}

std::shared_ptr<ColourFrame> MakeColourFrame() {
  auto frame = std::make_shared<ColourFrame>();
  frame->uyvy.resize(ColourFrame::kBytes);
  return frame;
}

// Hands out a frame of the pool that nobody else is reading, or a fresh one.
template <typename Frames, typename MakeFunction>
auto AcquireFrom(Frames& frames, MakeFunction make) {
  for (auto& slot : frames) {
    if (!slot) {
      slot = make();
      return slot;
    }
    // Only the pool is holding this one, so nobody can see us rewrite it.
    if (slot.use_count() == 1) {
      return slot;
    }
  }
  // Every pooled frame is still being read somewhere. Give this one its own
  // storage rather than stalling the backend.
  return make();
}

}  // namespace

std::shared_ptr<DepthFrame> DepthFramePool::Acquire() {
  return AcquireFrom(frames_, MakeFrame);
}

std::shared_ptr<ColourFrame> ColourFramePool::Acquire() {
  return AcquireFrom(frames_, MakeColourFrame);
}

}  // namespace nui
}  // namespace xe
