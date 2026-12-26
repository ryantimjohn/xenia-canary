/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/apu/played_frames.h"

#include <algorithm>
#include <vector>

#include "third_party/catch/include/catch.hpp"

namespace xe {
namespace apu {
namespace test {

namespace {

constexpr size_t kCount = AudioDriver::kFrameSamplesMax;

std::vector<float> Frame(float value) {
  std::vector<float> frame(kCount);
  for (float& sample : frame) {
    xe::store_and_swap<float>(&sample, value);
  }
  return frame;
}

// The value of all samples of the captured frame, or -1 if they differ.
float Capture(PlayedFrames& frames) {
  std::vector<float> out(kCount, 1234.0f);
  frames.Capture(out.data());
  const float first = xe::load_and_swap<float>(&out.front());
  return std::all_of(out.begin(), out.end(),
                     [&](const float& sample) {
                       return xe::load_and_swap<float>(&sample) == first;
                     })
             ? first
             : -1.0f;
}

}  // namespace

TEST_CASE("Played frames come back in order, each once", "[apu][played]") {
  PlayedFrames frames;
  frames.SetEnabled(true);
  CHECK(Capture(frames) == 0.0f);
  frames.Submit(0, Frame(0.25f).data());
  CHECK(Capture(frames) == 0.0f);
  frames.Submit(0, Frame(0.5f).data());
  CHECK(Capture(frames) == 0.25f);
  CHECK(Capture(frames) == 0.5f);
  CHECK(Capture(frames) == 0.0f);
}

TEST_CASE("Played frames of several clients are added up", "[apu][played]") {
  PlayedFrames frames;
  frames.SetEnabled(true);
  for (int i = 0; i < 2; ++i) {
    frames.Submit(0, Frame(0.25f).data());
    frames.Submit(7, Frame(0.5f).data());
    frames.Submit(8, Frame(1.0f).data());
  }
  CHECK(Capture(frames) == 0.75f);
}

TEST_CASE("Played frames are kept only while asked for", "[apu][played]") {
  PlayedFrames frames;
  frames.Submit(0, Frame(0.25f).data());
  frames.Submit(0, Frame(0.25f).data());
  CHECK(Capture(frames) == 0.0f);
  frames.SetEnabled(true);
  CHECK(Capture(frames) == 0.0f);
  frames.Submit(0, Frame(0.25f).data());
  frames.Submit(0, Frame(0.25f).data());
  frames.SetEnabled(false);
  CHECK(Capture(frames) == 0.0f);
  frames.SetEnabled(true);
  CHECK(Capture(frames) == 0.0f);
}

}  // namespace test
}  // namespace apu
}  // namespace xe
