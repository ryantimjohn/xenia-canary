/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_NUI_NUI_COLOUR_CONVERT_H_
#define XENIA_NUI_NUI_COLOUR_CONVERT_H_

#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

#include "xenia/nui/colour_frame.h"
#include "xenia/nui/depth_frame.h"

namespace xe {
namespace nui {

// Fills a YUV 4:2:2 buffer in U Y V Y order with black: a luma of 16 with both
// chroma channels at 128.
void FillBlackUyvy(uint8_t* target, size_t bytes);

// Copies one 640x480 U Y V Y picture. With mirror_columns every row comes out
// the other way round: the pixel pairs are reversed and the two lumas of each
// pair change places, while each pair keeps its chroma.
void CopyUyvyPicture(const uint8_t* source, uint8_t* target,
                     bool mirror_columns);

// A picture made in code, for a replay, which has no camera behind it. Wherever
// the depth frame has something nearer than kTestPictureFarMm - a dancer - it
// shows coloured fields (left to right: red, green, blue, yellow, cyan,
// magenta, orange, white) with a white grid and in each field an arrow that
// points up and has a flag on its left; everywhere else it is a flat dark grey.
// So a title's cut-out of the dancer shows at a glance whether the picture is
// the right way up and round, has its colours in order, and lies on the depth
// picture: grey inside the cut-out means that it does not.
constexpr uint16_t kTestPictureFarMm = 3000;
constexpr uint32_t kTestPictureFieldSize = 80;
constexpr uint8_t kTestPictureGreyLuma = 60;
void DrawTestPicture(const DepthFrame& depth, uint8_t* uyvy);

// The order of the bytes in a camera's YUV 4:2:2 picture.
enum class YuvOrder {
  kUnknown,
  kUyvy,
  kYuyv,
};

// Tells which bytes of a camera's 4:2:2 picture are chroma. The Kinect runtime
// calls its raw order "YUY2" without saying which byte comes first, and a
// wrong guess turns every picture green and pink. Chroma stays close to 128 in
// nearly any scene and luma does not, so whichever half of the bytes lies
// clearly closer to it is the chroma. Which of the two chroma bytes is U
// cannot be told; both orders put it first.
class YuvOrderDetector {
 public:
  // Pictures without a clear answer after which kUyvy, the order of the
  // sensor itself, is assumed.
  static constexpr uint32_t kMaximumPictures = 30;

  // Looks at one picture of ColourFrame::kHeight rows, unless the order is
  // known already, and returns what is known now.
  YuvOrder Look(const uint8_t* source, size_t pitch);
  YuvOrder order() const { return order_; }
  bool was_assumed() const { return assumed_; }

 private:
  YuvOrder order_ = YuvOrder::kUnknown;
  bool assumed_ = false;
  uint32_t pictures_ = 0;
  uint64_t distance_even_ = 0;
  uint64_t distance_odd_ = 0;
};

// Matches a sensor's colour picture to its depth picture. The two cameras sit
// about 2.5 cm apart, so where a depth pixel lands in the colour picture
// depends on its distance z: at each place it is a fixed offset plus a part
// that goes with 1/z. The runtime's own mapping is asked once, on a coarse grid
// at a few distances, and applied from then on without another call into it.
class ColourRegistration {
 public:
  // Where the runtime puts the depth pixel (x, y) at depth_mm in the colour
  // picture. Returns false when it cannot say.
  using MapFunction =
      std::function<bool(int32_t x, int32_t y, uint16_t depth_mm,
                         int32_t* colour_x, int32_t* colour_y)>;

  // Starts out as "every colour pixel lies on the depth pixel".
  ColourRegistration();

  // Asks map for the mapping. Returns false, and leaves the registration as it
  // was, when map fails anywhere or answers something no sensor does.
  bool Build(const MapFunction& map);

  // Writes the colour picture as the depth camera would see it, in U Y V Y
  // order. source has ColourFrame::kHeight rows of pitch bytes in the given
  // order; kUnknown is taken as kUyvy. A place without a depth reading is
  // taken to belong to the farther of its neighbours in the row, because the
  // gaps beside a person are the person's shadow on the background. Places
  // outside the colour picture come out black.
  void Apply(const DepthFrame& depth, const uint8_t* source, size_t pitch,
             YuvOrder order, uint8_t* target) const;

 private:
  // For each pair of pixels: colour position = depth position + fixed +
  // per_mm / depth.
  struct Offset {
    float x_fixed = 0.0f;
    float x_per_mm = 0.0f;
    float y_fixed = 0.0f;
    float y_per_mm = 0.0f;
  };
  std::vector<Offset> offsets_;
};

// The average luma of a U Y V Y picture, for the log.
uint32_t AverageLuma(const uint8_t* uyvy, size_t bytes);

}  // namespace nui
}  // namespace xe

#endif  // XENIA_NUI_NUI_COLOUR_CONVERT_H_
