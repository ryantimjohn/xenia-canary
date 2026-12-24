/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_NUI_COLOUR_FRAME_H_
#define XENIA_NUI_COLOUR_FRAME_H_

#include <cstddef>
#include <cstdint>
#include <vector>

namespace xe {
namespace nui {

// One picture of a NUI (Kinect) sensor's colour camera, already matched to the
// depth camera: the pixel at a column and row shows what the depth sample at
// the same column and row of a DepthFrame measures, and the rows run the way a
// DepthFrame's do. A frame is immutable once it has been handed to
// NuiSystem::PublishColourFrame.
struct ColourFrame {
  static constexpr uint32_t kWidth = 640;
  static constexpr uint32_t kHeight = 480;
  static constexpr size_t kRowBytes = size_t(kWidth) * 2;
  static constexpr size_t kBytes = kRowBytes * kHeight;

  // Index of this picture in the backend's colour stream. Starts at 1 and
  // increases by exactly 1 per published picture.
  uint64_t sequence = 0;
  // When it was published, from std::chrono::steady_clock, in microseconds.
  uint64_t timestamp_us = 0;
  // kBytes of YUV 4:2:2, two pixels in four bytes: U Y V Y.
  std::vector<uint8_t> uyvy;
};

}  // namespace nui
}  // namespace xe

#endif  // XENIA_NUI_COLOUR_FRAME_H_
