/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

// After KinectMicrophones by dcwestra (https://github.com/dcwestra/xenia-edge)
// and MMagTech (https://github.com/MMagTech/xenia-edge), which follow
// davicarlos's Kixenia (https://github.com/davicarlos/kixenia).

#ifndef XENIA_NUI_MICROPHONE_SOURCE_H_
#define XENIA_NUI_MICROPHONE_SOURCE_H_

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace xe {
namespace nui {

// 16 ms of the Kinect's microphone array at 16 kHz, as xam hands it to titles:
// the array's processed mix, and each of its four microphones.
struct MicrophoneWindow {
  static constexpr uint32_t kSampleRate = 16000;
  static constexpr uint32_t kSamples = 256;
  static constexpr uint32_t kMicrophones = 4;
  int16_t processed[kSamples];
  int32_t microphones[kMicrophones][kSamples];
};

// Where the microphone windows come from.
class MicrophoneSource {
 public:
  virtual ~MicrophoneSource() = default;
  virtual std::string name() const = 0;
  // Fills in the next window. Returns false, leaving the window alone, when
  // none is ready.
  virtual bool ReadWindow(MicrophoneWindow* window) = 0;
};

// An open recording device of the host. It records from its construction to
// its destruction.
class RecordingDevice {
 public:
  virtual ~RecordingDevice() = default;
  virtual std::string name() const = 0;
  // 1, or MicrophoneWindow::kMicrophones.
  virtual uint32_t channels() const = 0;
  // Takes up to `frames` frames of interleaved samples at
  // MicrophoneWindow::kSampleRate that have arrived. Returns how many it took,
  // without waiting for more.
  virtual size_t Read(int32_t* samples, size_t frames) = 0;
};

// Makes the sound of the microphones as loud as titles expect, but not louder.
// The Kinect's own are quiet, so it is multiplied by the gain. What would then
// have peaks above kLimit gets less, all four microphones the same, and the
// gain comes back over a few seconds. Dance Central 3 needs both: it misses
// quiet words, and it stops taking the noise out of the sound, for good, once
// it has heard loud speech for a few seconds or a word at full scale.
class MicrophoneLevel {
 public:
  // -18 dB of full scale.
  static constexpr float kLimit = 0.126f * 2147483648.0f;

  explicit MicrophoneLevel(int32_t gain)
      : gain_(float(gain)), current_(float(gain)) {}

  // Fills a window from interleaved samples. One channel stands for all four
  // microphones; the processed mix is the microphones' average.
  void FillWindow(const int32_t* samples, uint32_t channels,
                  MicrophoneWindow* window);

 private:
  float gain_;
  float current_;
};

// Plays a WAV file once, from its start, and silence after its end. It has to
// be 16 kHz PCM with 16 or 32 bits and 1 or 4 channels; null otherwise.
std::unique_ptr<MicrophoneSource> OpenMicrophoneFile(
    const std::filesystem::path& path, int32_t gain);

std::unique_ptr<MicrophoneSource> CreateDeviceMicrophones(
    std::unique_ptr<RecordingDevice> device, int32_t gain);

// The index of the device `wanted` names: the one with exactly that name, or
// else the only one with it as a part of its name, ignoring case. -1 when there
// is none, or no telling which: another microphone than the one asked for is
// never opened.
int FindRecordingDevice(const std::vector<std::string>& names,
                        std::string_view wanted);

// What opens a recording device by name. The emulator app sets it, as this
// library knows no audio API. Returns null when it could not open the device.
using RecordingDeviceOpener =
    std::function<std::unique_ptr<RecordingDevice>(std::string_view name)>;
void SetRecordingDeviceOpener(RecordingDeviceOpener opener);

// Opens what the nui_microphone_* cvars ask for: the file if one is named,
// otherwise the recording device. Null, after a line in the log, when that is
// not possible; nothing else is tried then.
std::unique_ptr<MicrophoneSource> OpenMicrophoneSource();

}  // namespace nui
}  // namespace xe

#endif  // XENIA_NUI_MICROPHONE_SOURCE_H_
