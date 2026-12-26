/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/nui/sdl/sdl_recording_device.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

#include "third_party/catch/include/catch.hpp"
#include "xenia/base/filesystem.h"
#include "xenia/helper/sdl/sdl_helper.h"

namespace xe {
namespace nui {
namespace test {

// Goes through SDL as with a real microphone, but with SDL's audio driver that
// reads what it "records" from a file. No test may open a real microphone.
TEST_CASE("A recording device is opened, read and closed through SDL",
          "[nui][microphones]") {
  // What the driver reads: two seconds of a constant, 16-bit mono at 44100 Hz.
  const auto path =
      std::filesystem::temp_directory_path() /
      ("xenia-recording-test-" + std::to_string(std::rand()) + ".raw");
  constexpr int16_t kValue = 4000;
  {
    const std::vector<int16_t> samples(2 * 44100, kValue);
    FILE* file = xe::filesystem::OpenFile(path, "wb");
    REQUIRE(file);
    fwrite(samples.data(), sizeof(int16_t), samples.size(), file);
    fclose(file);
  }
  REQUIRE(xe::helper::sdl::SDLHelper::Prepare());
  SDL_SetHintWithPriority(SDL_HINT_AUDIO_DRIVER, "disk", SDL_HINT_OVERRIDE);
  SDL_SetHintWithPriority(SDL_HINT_AUDIO_DISK_INPUT_FILE,
                          xe::path_to_utf8(path).c_str(), SDL_HINT_OVERRIDE);
  REQUIRE(SDL_InitSubSystem(SDL_INIT_AUDIO));
  REQUIRE(std::string(SDL_GetCurrentAudioDriver()) == "disk");

  CHECK_FALSE(sdl::OpenRecordingDevice("Kinect USB Audio"));
  CHECK_FALSE(sdl::OpenRecordingDevice(""));

  auto device = sdl::OpenRecordingDevice("audio recording device");
  REQUIRE(device);
  CHECK(device->name() == "System audio recording device");
  CHECK(device->channels() == 1);
  // Half a second at 16 kHz. The file is read at the speed of a device.
  std::vector<int32_t> recorded;
  const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(10);
  while (recorded.size() < 8000 && std::chrono::steady_clock::now() < end) {
    int32_t samples[256];
    const size_t count = device->Read(samples, 256);
    recorded.insert(recorded.end(), samples, samples + count);
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  REQUIRE(recorded.size() >= 8000);
  // Past the resampler's start the constant comes out as it went in.
  CHECK(std::abs(recorded[4000] / 65536 - kValue) <= 2);
  CHECK(std::abs(recorded[7999] / 65536 - kValue) <= 2);

  // Once closed, the file can be removed, and SDL's audio is left as it was.
  device.reset();
  CHECK(std::filesystem::remove(path));
  CHECK(SDL_WasInit(SDL_INIT_AUDIO));
  SDL_QuitSubSystem(SDL_INIT_AUDIO);
  CHECK_FALSE(SDL_WasInit(SDL_INIT_AUDIO));
  SDL_ResetHint(SDL_HINT_AUDIO_DRIVER);
  SDL_ResetHint(SDL_HINT_AUDIO_DISK_INPUT_FILE);
}

}  // namespace test
}  // namespace nui
}  // namespace xe
