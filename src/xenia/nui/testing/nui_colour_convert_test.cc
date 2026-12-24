/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/nui/nui_colour_convert.h"

#include <cstdint>
#include <vector>

#include "third_party/catch/include/catch.hpp"

namespace xe {
namespace nui {
namespace test {

namespace {

DepthFrame MakeDepth(uint16_t mm) {
  DepthFrame frame;
  frame.depth_mm.assign(size_t(DepthFrame::kWidth) * DepthFrame::kHeight, mm);
  return frame;
}

// A picture whose luma tells the column (even columns hold 2 * (x / 4 % 100),
// the pixel after it one more) and whose U and V tell the row and the pair.
std::vector<uint8_t> MakePicture() {
  std::vector<uint8_t> picture(ColourFrame::kBytes);
  for (uint32_t y = 0; y < ColourFrame::kHeight; ++y) {
    for (uint32_t x = 0; x < ColourFrame::kWidth; x += 2) {
      uint8_t* pair =
          &picture[size_t(y) * ColourFrame::kRowBytes + size_t(x) * 2];
      pair[0] = uint8_t(y);
      pair[1] = uint8_t(x);
      pair[2] = uint8_t(x / 2);
      pair[3] = uint8_t(x + 1);
    }
  }
  return picture;
}

const uint8_t* PairAt(const std::vector<uint8_t>& picture, uint32_t x,
                      uint32_t y) {
  return &picture[size_t(y) * ColourFrame::kRowBytes + size_t(x / 2) * 4];
}

}  // namespace

TEST_CASE("No picture is black in U Y V Y order", "[nui][colour]") {
  std::vector<uint8_t> bytes(9, 0xAA);
  FillBlackUyvy(bytes.data(), 8);
  CHECK(bytes == std::vector<uint8_t>{0x80, 0x10, 0x80, 0x10, 0x80, 0x10, 0x80,
                                      0x10, 0xAA});
}

TEST_CASE("Mirroring a picture swaps lumas and keeps each pair's chroma",
          "[nui][colour]") {
  const auto source = MakePicture();
  std::vector<uint8_t> target(ColourFrame::kBytes);
  CopyUyvyPicture(source.data(), target.data(), false);
  CHECK(target == source);

  CopyUyvyPicture(source.data(), target.data(), true);
  const uint8_t* first = PairAt(target, 0, 7);
  const uint8_t* last = PairAt(source, 638, 7);
  CHECK(first[0] == last[0]);
  CHECK(first[1] == last[3]);
  CHECK(first[2] == last[2]);
  CHECK(first[3] == last[1]);
  std::vector<uint8_t> back(ColourFrame::kBytes);
  CopyUyvyPicture(target.data(), back.data(), true);
  CHECK(back == source);
}

TEST_CASE("The test picture is coloured on the dancer and grey elsewhere",
          "[nui][colour]") {
  DepthFrame depth = MakeDepth(3500);
  // The left half of the upper part is somebody at 2 m; one row has no reading.
  for (uint32_t y = 0; y < 100; ++y) {
    for (uint32_t x = 0; x < 320; ++x) {
      depth.depth_mm[size_t(y) * DepthFrame::kWidth + x] = y == 50 ? 0 : 2000;
    }
  }
  std::vector<uint8_t> picture(ColourFrame::kBytes);
  DrawTestPicture(depth, picture.data());

  const uint8_t* red = PairAt(picture, 6, 6);
  CHECK(red[0] == 90);
  CHECK(red[1] == 81);
  CHECK(red[2] == 240);
  CHECK(red[3] == 81);
  const uint8_t* blue = PairAt(picture, 166, 6);
  CHECK(blue[0] == 240);
  CHECK(blue[2] == 110);
  // The grid, and the arrow: its flag is on the left of its shaft only.
  CHECK(PairAt(picture, 80, 6)[1] == 235);
  CHECK(PairAt(picture, 14, 55)[1] == 16);
  CHECK(PairAt(picture, 64, 55)[1] == 81);
  for (const auto [x, y] :
       {std::pair<uint32_t, uint32_t>{330, 6}, {6, 50}, {6, 200}}) {
    const uint8_t* grey = PairAt(picture, x, y);
    CHECK(grey[0] == 128);
    CHECK(grey[1] == kTestPictureGreyLuma);
    CHECK(grey[2] == 128);
  }
}

TEST_CASE("The byte order of a camera picture is told from its chroma",
          "[nui][colour]") {
  // A dull scene: luma from 40 to 200, chroma within 10 of the middle.
  std::vector<uint8_t> uyvy(ColourFrame::kBytes);
  for (size_t i = 0; i < uyvy.size(); i += 2) {
    uyvy[i] = uint8_t(118 + i / 2 % 21);
    uyvy[i + 1] = uint8_t(40 + i / 2 % 161);
  }
  std::vector<uint8_t> yuyv(uyvy.size());
  for (size_t i = 0; i < uyvy.size(); i += 2) {
    yuyv[i] = uyvy[i + 1];
    yuyv[i + 1] = uyvy[i];
  }
  YuvOrderDetector first;
  CHECK(first.Look(uyvy.data(), ColourFrame::kRowBytes) == YuvOrder::kUyvy);
  CHECK_FALSE(first.was_assumed());
  // Once told, it does not change its mind.
  CHECK(first.Look(yuyv.data(), ColourFrame::kRowBytes) == YuvOrder::kUyvy);
  YuvOrderDetector second;
  CHECK(second.Look(yuyv.data(), ColourFrame::kRowBytes) == YuvOrder::kYuyv);

  // A covered lens still tells, because black is far from 128.
  std::vector<uint8_t> dark(ColourFrame::kBytes);
  FillBlackUyvy(dark.data(), dark.size());
  YuvOrderDetector covered;
  CHECK(covered.Look(dark.data(), ColourFrame::kRowBytes) == YuvOrder::kUyvy);

  // A picture that is 128 throughout tells nothing.
  const std::vector<uint8_t> flat(ColourFrame::kBytes, 128);
  YuvOrderDetector blind;
  for (uint32_t i = 1; i < YuvOrderDetector::kMaximumPictures; ++i) {
    REQUIRE(blind.Look(flat.data(), ColourFrame::kRowBytes) ==
            YuvOrder::kUnknown);
  }
  CHECK(blind.Look(flat.data(), ColourFrame::kRowBytes) == YuvOrder::kUyvy);
  CHECK(blind.was_assumed());
}

TEST_CASE("Without a mapping a colour picture is passed on as it is",
          "[nui][colour]") {
  const auto source = MakePicture();
  std::vector<uint8_t> target(ColourFrame::kBytes);
  ColourRegistration registration;
  registration.Apply(MakeDepth(2000), source.data(), ColourFrame::kRowBytes,
                     YuvOrder::kUyvy, target.data());
  CHECK(target == source);

  std::vector<uint8_t> yuyv(source.size());
  for (size_t i = 0; i < source.size(); i += 2) {
    yuyv[i] = source[i + 1];
    yuyv[i + 1] = source[i];
  }
  registration.Apply(MakeDepth(0), yuyv.data(), ColourFrame::kRowBytes,
                     YuvOrder::kYuyv, target.data());
  CHECK(target == source);
}

TEST_CASE("A colour picture is moved by what the mapping says for the depth",
          "[nui][colour]") {
  // A shift of 24 pixels at 1 m, 12 at 2 m and 6 at 4 m, and two rows down.
  const auto map = [](int32_t x, int32_t y, uint16_t mm, int32_t* colour_x,
                      int32_t* colour_y) {
    *colour_x = x + int32_t(24000.0 / mm + 0.5);
    *colour_y = y + 2;
    return true;
  };
  ColourRegistration registration;
  REQUIRE(registration.Build(map));
  const auto source = MakePicture();
  DepthFrame depth = MakeDepth(4000);
  // Somebody at 2 m from column 200 to 299, with a shadow of no reading beside
  // them that belongs to the wall at 4 m.
  for (uint32_t x = 200; x < 340; ++x) {
    depth.depth_mm[size_t(100) * DepthFrame::kWidth + x] = x < 300 ? 2000 : 0;
  }
  std::vector<uint8_t> target(ColourFrame::kBytes);
  registration.Apply(depth, source.data(), ColourFrame::kRowBytes,
                     YuvOrder::kUyvy, target.data());
  const auto check_at = [&](uint32_t x, uint32_t shift) {
    INFO("column " << x);
    const uint8_t* pair = PairAt(target, x, 100);
    CHECK(pair[0] == 102);
    CHECK(std::abs(int(pair[1]) - int(uint8_t(x + shift))) <= 1);
    CHECK(pair[3] == uint8_t(pair[1] + 1));
  };
  check_at(100, 6);
  check_at(250, 12);
  check_at(320, 6);
  check_at(500, 6);
  // Past the edges of the colour picture there is nothing to show.
  CHECK(PairAt(target, 638, 100)[1] == 16);
  CHECK(PairAt(target, 100, 479)[1] == 16);
}

TEST_CASE("A mapping that fails or makes no sense is refused",
          "[nui][colour]") {
  ColourRegistration registration;
  CHECK_FALSE(registration.Build(
      [](int32_t, int32_t, uint16_t, int32_t*, int32_t*) { return false; }));
  CHECK_FALSE(registration.Build(
      [](int32_t, int32_t, uint16_t, int32_t* colour_x, int32_t* colour_y) {
        *colour_x = *colour_y = 0;
        return true;
      }));
  const auto source = MakePicture();
  std::vector<uint8_t> target(ColourFrame::kBytes);
  registration.Apply(MakeDepth(2000), source.data(), ColourFrame::kRowBytes,
                     YuvOrder::kUyvy, target.data());
  CHECK(target == source);
}

}  // namespace test
}  // namespace nui
}  // namespace xe
