/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/nui/nui_colour_convert.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace xe {
namespace nui {

namespace {

constexpr uint8_t kBlackLuma = 0x10;
constexpr uint8_t kNoChroma = 0x80;
constexpr uint32_t kPairsPerRow = ColourFrame::kWidth / 2;

static_assert(
    ColourFrame::kWidth == DepthFrame::kWidth &&
        ColourFrame::kHeight == DepthFrame::kHeight,
    "a colour picture is matched to the depth picture pixel by pixel");

struct Yuv {
  uint8_t y, u, v;
};

// The test picture's fields from left to right, in BT.601 studio range: red,
// green, blue, yellow, cyan, magenta, orange, white.
constexpr Yuv kFieldColours[] = {
    {81, 90, 240},  {145, 54, 34},   {41, 240, 110}, {210, 16, 146},
    {170, 166, 16}, {106, 202, 222}, {150, 50, 190}, {200, 128, 128}};
static_assert(ColourFrame::kWidth / kTestPictureFieldSize ==
                  sizeof(kFieldColours) / sizeof(kFieldColours[0]),
              "one colour per column of fields");

// An arrow that points up, with a flag on its left, eight cells to a field.
constexpr const char* kArrow[] = {
    "........",  //
    "....#...",  //
    "...###..",  //
    "..#####.",  //
    "....#...",  //
    ".####...",  //
    ".####...",  //
    "....#...",
};
constexpr uint32_t kArrowCell = kTestPictureFieldSize / 8;

// The depth of each pair of pixels in one row, with the gaps filled from the
// farther of their neighbours.
void FillRowDepths(const uint16_t* row, uint16_t* pair_depths) {
  // A row with no reading at all is as good as far away.
  constexpr uint16_t kNoNeighbourMm = 4000;
  for (uint32_t i = 0; i < kPairsPerRow; ++i) {
    pair_depths[i] = row[2 * i] ? row[2 * i] : row[2 * i + 1];
  }
  uint32_t i = 0;
  while (i < kPairsPerRow) {
    if (pair_depths[i]) {
      ++i;
      continue;
    }
    uint32_t end = i;
    while (end < kPairsPerRow && !pair_depths[end]) {
      ++end;
    }
    uint16_t fill = std::max<uint16_t>(
        i ? pair_depths[i - 1] : 0, end < kPairsPerRow ? pair_depths[end] : 0);
    if (!fill) {
      fill = kNoNeighbourMm;
    }
    std::fill(pair_depths + i, pair_depths + end, fill);
    i = end;
  }
}

}  // namespace

void FillBlackUyvy(uint8_t* target, size_t bytes) {
  for (size_t i = 0; i + 1 < bytes; i += 2) {
    target[i] = kNoChroma;
    target[i + 1] = kBlackLuma;
  }
}

void CopyUyvyPicture(const uint8_t* source, uint8_t* target,
                     bool mirror_columns) {
  if (!mirror_columns) {
    std::memcpy(target, source, ColourFrame::kBytes);
    return;
  }
  for (uint32_t y = 0; y < ColourFrame::kHeight; ++y) {
    const uint8_t* from = source + ColourFrame::kRowBytes - 4;
    for (uint32_t i = 0; i < kPairsPerRow; ++i, from -= 4, target += 4) {
      target[0] = from[0];
      target[1] = from[3];
      target[2] = from[2];
      target[3] = from[1];
    }
    source += ColourFrame::kRowBytes;
  }
}

void DrawTestPicture(const DepthFrame& depth, uint8_t* uyvy) {
  const uint16_t* samples = depth.depth_mm.data();
  for (uint32_t y = 0; y < ColourFrame::kHeight; ++y) {
    const uint32_t in_field_y = y % kTestPictureFieldSize;
    const char* arrow_row = kArrow[in_field_y / kArrowCell];
    for (uint32_t x = 0; x < ColourFrame::kWidth; x += 2, uyvy += 4) {
      const uint16_t left = samples[size_t(y) * ColourFrame::kWidth + x];
      const uint16_t right = samples[size_t(y) * ColourFrame::kWidth + x + 1];
      const uint16_t mm = left ? left : right;
      Yuv colour = {kTestPictureGreyLuma, kNoChroma, kNoChroma};
      if (mm && mm < kTestPictureFarMm) {
        const uint32_t in_field_x = x % kTestPictureFieldSize;
        if (in_field_x < 2 || in_field_y < 2) {
          colour = {235, kNoChroma, kNoChroma};
        } else if (arrow_row[in_field_x / kArrowCell] == '#') {
          colour = {kBlackLuma, kNoChroma, kNoChroma};
        } else {
          colour = kFieldColours[x / kTestPictureFieldSize];
        }
      }
      uyvy[0] = colour.u;
      uyvy[1] = colour.y;
      uyvy[2] = colour.v;
      uyvy[3] = colour.y;
    }
  }
}

YuvOrder YuvOrderDetector::Look(const uint8_t* source, size_t pitch) {
  if (order_ != YuvOrder::kUnknown) {
    return order_;
  }
  // Every eighth row says enough.
  for (uint32_t y = 0; y < ColourFrame::kHeight; y += 8) {
    const uint8_t* row = source + size_t(y) * pitch;
    for (size_t i = 0; i < ColourFrame::kRowBytes; i += 2) {
      distance_even_ += std::abs(int(row[i]) - kNoChroma);
      distance_odd_ += std::abs(int(row[i + 1]) - kNoChroma);
    }
  }
  ++pictures_;
  // Twice as far, and by at least four steps a sample on average, so that two
  // halves that are both next to nothing decide nothing.
  const uint64_t margin = uint64_t(pictures_) * (ColourFrame::kHeight / 8) *
                          ColourFrame::kWidth * 4;
  if (distance_odd_ > 2 * distance_even_ + margin) {
    order_ = YuvOrder::kUyvy;
  } else if (distance_even_ > 2 * distance_odd_ + margin) {
    order_ = YuvOrder::kYuyv;
  } else if (pictures_ >= kMaximumPictures) {
    order_ = YuvOrder::kUyvy;
    assumed_ = true;
  }
  return order_;
}

ColourRegistration::ColourRegistration()
    : offsets_(size_t(kPairsPerRow) * ColourFrame::kHeight) {}

bool ColourRegistration::Build(const MapFunction& map) {
  constexpr uint32_t kStep = 32;
  constexpr uint32_t kColumns = ColourFrame::kWidth / kStep + 1;
  constexpr uint32_t kRows = ColourFrame::kHeight / kStep + 1;
  constexpr uint16_t kDepthsMm[] = {800, 1000, 1400, 2000, 2800, 4000};
  // The two pictures cover nearly the same view. An answer farther off than
  // this is not a mapping.
  constexpr int32_t kMaximumOffset = 160;

  std::array<Offset, size_t(kColumns) * kRows> nodes;
  for (uint32_t row = 0; row < kRows; ++row) {
    for (uint32_t column = 0; column < kColumns; ++column) {
      const auto x = static_cast<int32_t>(
          std::min(column * kStep, ColourFrame::kWidth - 1));
      const auto y =
          static_cast<int32_t>(std::min(row * kStep, ColourFrame::kHeight - 1));
      // Least squares of offset = fixed + per_mm / depth. The answers are
      // whole pixels, so more than two of them are worth having.
      double n = 0, s = 0, ss = 0, dx = 0, dy = 0, sdx = 0, sdy = 0;
      for (const uint16_t depth_mm : kDepthsMm) {
        int32_t colour_x = 0;
        int32_t colour_y = 0;
        if (!map(x, y, depth_mm, &colour_x, &colour_y)) {
          return false;
        }
        const int32_t offset_x = colour_x - x;
        const int32_t offset_y = colour_y - y;
        if (std::abs(offset_x) > kMaximumOffset ||
            std::abs(offset_y) > kMaximumOffset) {
          return false;
        }
        const double inverse = 1.0 / depth_mm;
        n += 1;
        s += inverse;
        ss += inverse * inverse;
        dx += offset_x;
        dy += offset_y;
        sdx += inverse * offset_x;
        sdy += inverse * offset_y;
      }
      const double determinant = n * ss - s * s;
      Offset& node = nodes[size_t(row) * kColumns + column];
      node.x_per_mm = static_cast<float>((n * sdx - s * dx) / determinant);
      node.x_fixed = static_cast<float>((dx - node.x_per_mm * s) / n);
      node.y_per_mm = static_cast<float>((n * sdy - s * dy) / determinant);
      node.y_fixed = static_cast<float>((dy - node.y_per_mm * s) / n);
    }
  }

  const auto mix = [](float a, float b, float t) { return a + (b - a) * t; };
  const auto mix_offsets = [&mix](const Offset& a, const Offset& b, float t) {
    return Offset{mix(a.x_fixed, b.x_fixed, t), mix(a.x_per_mm, b.x_per_mm, t),
                  mix(a.y_fixed, b.y_fixed, t), mix(a.y_per_mm, b.y_per_mm, t)};
  };
  for (uint32_t y = 0; y < ColourFrame::kHeight; ++y) {
    const uint32_t row = y / kStep;
    const float ty = float(y % kStep) / kStep;
    for (uint32_t i = 0; i < kPairsPerRow; ++i) {
      const uint32_t column = 2 * i / kStep;
      const float tx = float(2 * i % kStep) / kStep;
      const Offset* top = &nodes[size_t(row) * kColumns + column];
      const Offset* bottom = top + kColumns;
      offsets_[size_t(y) * kPairsPerRow + i] =
          mix_offsets(mix_offsets(top[0], top[1], tx),
                      mix_offsets(bottom[0], bottom[1], tx), ty);
    }
  }
  return true;
}

void ColourRegistration::Apply(const DepthFrame& depth, const uint8_t* source,
                               size_t pitch, YuvOrder order,
                               uint8_t* target) const {
  const size_t luma = order == YuvOrder::kYuyv ? 0 : 1;
  const size_t chroma = 1 - luma;
  std::array<uint16_t, kPairsPerRow> pair_depths;
  const Offset* offset = offsets_.data();
  for (uint32_t y = 0; y < ColourFrame::kHeight; ++y) {
    FillRowDepths(depth.depth_mm.data() + size_t(y) * DepthFrame::kWidth,
                  pair_depths.data());
    for (uint32_t i = 0; i < kPairsPerRow; ++i, ++offset, target += 4) {
      const float inverse = 1.0f / pair_depths[i];
      const auto x = static_cast<int32_t>(std::floor(
          float(2 * i) + offset->x_fixed + offset->x_per_mm * inverse + 0.5f));
      const auto row = static_cast<int32_t>(std::floor(
          float(y) + offset->y_fixed + offset->y_per_mm * inverse + 0.5f));
      if (x < 0 || x + 1 >= int32_t(ColourFrame::kWidth) || row < 0 ||
          row >= int32_t(ColourFrame::kHeight)) {
        FillBlackUyvy(target, 4);
        continue;
      }
      const uint8_t* line = source + size_t(row) * pitch;
      const uint8_t* pair = line + size_t(x / 2) * 4;
      target[0] = pair[chroma];
      target[1] = line[size_t(x) * 2 + luma];
      target[2] = pair[chroma + 2];
      target[3] = line[size_t(x + 1) * 2 + luma];
    }
  }
}

uint32_t AverageLuma(const uint8_t* uyvy, size_t bytes) {
  uint64_t sum = 0;
  for (size_t i = 1; i < bytes; i += 2) {
    sum += uyvy[i];
  }
  return bytes >= 2 ? static_cast<uint32_t>(sum / (bytes / 2)) : 0;
}

}  // namespace nui
}  // namespace xe
