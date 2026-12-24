/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/nui/sdl/sdl_recording_device.h"

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

#include "xenia/base/logging.h"
#include "xenia/helper/sdl/sdl_helper.h"

namespace xe {
namespace nui {
namespace sdl {

namespace {

// Holds one reference on SDL's audio subsystem.
class SdlRecordingDevice : public RecordingDevice {
 public:
  SdlRecordingDevice(SDL_AudioStream* stream, std::string name,
                     uint32_t channels)
      : stream_(stream), name_(std::move(name)), channels_(channels) {}

  ~SdlRecordingDevice() override {
    // Closes the device too, which the stream was opened with.
    SDL_DestroyAudioStream(stream_);
    SDL_QuitSubSystem(SDL_INIT_AUDIO);
  }

  std::string name() const override { return name_; }
  uint32_t channels() const override { return channels_; }

  size_t Read(int32_t* samples, size_t frames) override {
    const size_t frame_size = sizeof(int32_t) * channels_;
    const int read =
        SDL_GetAudioStreamData(stream_, samples, int(frames * frame_size));
    return read > 0 ? size_t(read) / frame_size : 0;
  }

 private:
  SDL_AudioStream* stream_;
  std::string name_;
  uint32_t channels_;
};

}  // namespace

std::unique_ptr<RecordingDevice> OpenRecordingDevice(std::string_view name) {
  if (!xe::helper::sdl::SDLHelper::Prepare()) {
    return nullptr;
  }
  if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
    XELOGE("NUI: SDL_InitSubSystem(SDL_INIT_AUDIO) failed: {}", SDL_GetError());
    return nullptr;
  }

  int count = 0;
  SDL_AudioDeviceID* ids = SDL_GetAudioRecordingDevices(&count);
  std::vector<std::string> names;
  for (int i = 0; ids && i < count; ++i) {
    const char* device_name = SDL_GetAudioDeviceName(ids[i]);
    names.emplace_back(device_name ? device_name : "");
  }
  const int index = FindRecordingDevice(names, name);
  const SDL_AudioDeviceID id = index >= 0 ? ids[index] : 0;
  SDL_free(ids);
  if (index < 0) {
    XELOGE(
        "NUI: no recording device, or more than one, is called \"{}\"; "
        "there are {}:",
        name, names.size());
    for (const std::string& device_name : names) {
      XELOGE("NUI:   \"{}\"", device_name);
    }
    SDL_QuitSubSystem(SDL_INIT_AUDIO);
    return nullptr;
  }

  // The Kinect's array records its four microphones as four channels. Anything
  // else is mixed down to one by SDL, which also converts the sample rate.
  SDL_AudioSpec native = {};
  const uint32_t channels =
      SDL_GetAudioDeviceFormat(id, &native, nullptr) &&
              native.channels == int(MicrophoneWindow::kMicrophones)
          ? MicrophoneWindow::kMicrophones
          : 1;
  SDL_AudioSpec spec = {};
  spec.format = SDL_AUDIO_S32;
  spec.channels = int(channels);
  spec.freq = int(MicrophoneWindow::kSampleRate);
  SDL_AudioStream* stream =
      SDL_OpenAudioDeviceStream(id, &spec, nullptr, nullptr);
  if (!stream) {
    // Also what Windows answers when its privacy settings keep desktop apps
    // from the microphones.
    XELOGE("NUI: can't record from \"{}\": {}", names[index], SDL_GetError());
    SDL_QuitSubSystem(SDL_INIT_AUDIO);
    return nullptr;
  }
  if (!SDL_ResumeAudioStreamDevice(stream)) {
    XELOGE("NUI: can't start \"{}\": {}", names[index], SDL_GetError());
    SDL_DestroyAudioStream(stream);
    SDL_QuitSubSystem(SDL_INIT_AUDIO);
    return nullptr;
  }
  XELOGI("NUI: \"{}\" is open, {} Hz with {} channels, read as {}",
         names[index], native.freq, native.channels, channels);
  return std::make_unique<SdlRecordingDevice>(stream, names[index], channels);
}

}  // namespace sdl
}  // namespace nui
}  // namespace xe
