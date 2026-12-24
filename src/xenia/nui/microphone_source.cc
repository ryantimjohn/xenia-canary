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

#include "xenia/nui/microphone_source.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iterator>
#include <mutex>
#include <utility>

#include "xenia/base/filesystem.h"
#include "xenia/base/jitter_queue.h"
#include "xenia/base/logging.h"
#include "xenia/base/string.h"
#include "xenia/nui/nui_flags.h"

namespace xe {
namespace nui {

namespace {

constexpr uint32_t kSamples = MicrophoneWindow::kSamples;
constexpr uint32_t kMicrophones = MicrophoneWindow::kMicrophones;

uint32_t LoadLe16(const uint8_t* p) {
  return uint32_t(p[0]) | uint32_t(p[1]) << 8;
}

uint32_t LoadLe32(const uint8_t* p) {
  return LoadLe16(p) | LoadLe16(p + 2) << 16;
}

bool ReadHostFile(const std::filesystem::path& path,
                  std::vector<uint8_t>* data) {
  FILE* file = xe::filesystem::OpenFile(path, "rb");
  if (!file) {
    return false;
  }
  uint8_t buffer[0x4000];
  size_t read;
  while ((read = fread(buffer, 1, sizeof(buffer), file)) > 0) {
    data->insert(data->end(), buffer, buffer + read);
  }
  fclose(file);
  return true;
}

class FileMicrophones : public MicrophoneSource {
 public:
  FileMicrophones(std::vector<int32_t> samples, uint32_t channels, int32_t gain)
      : samples_(std::move(samples)), channels_(channels), level_(gain) {
    const size_t window = size_t(kSamples) * channels_;
    samples_.resize((samples_.size() + window - 1) / window * window);
  }

  std::string name() const override { return "sound file"; }

  // The title reads a window every 16 ms, so the file runs at its own speed.
  bool ReadWindow(MicrophoneWindow* window) override {
    if (next_ >= samples_.size()) {
      return false;
    }
    level_.FillWindow(samples_.data() + next_, channels_, window);
    next_ += size_t(kSamples) * channels_;
    return true;
  }

 private:
  std::vector<int32_t> samples_;
  uint32_t channels_;
  MicrophoneLevel level_;
  size_t next_ = 0;
};

// After HostMicrophones by dcwestra.
class DeviceMicrophones : public MicrophoneSource {
 public:
  DeviceMicrophones(std::unique_ptr<RecordingDevice> device, int32_t gain)
      : device_(std::move(device)),
        channels_(device_->channels()),
        level_(gain) {}

  std::string name() const override {
    return "recording device \"" + device_->name() + "\"";
  }

  bool ReadWindow(MicrophoneWindow* window) override {
    // Whatever has arrived goes through the queue, so that its head start and
    // its limit on the backlog apply.
    while (true) {
      filled_ +=
          device_->Read(pending_ + filled_ * channels_, kSamples - filled_);
      if (filled_ < kSamples) {
        break;
      }
      filled_ = 0;
      MicrophoneWindow recorded;
      level_.FillWindow(pending_, channels_, &recorded);
      queue_.Push(recorded);
    }
    const MicrophoneWindow* next = queue_.Pop();
    if (!next) {
      return false;
    }
    *window = *next;
    return true;
  }

 private:
  std::unique_ptr<RecordingDevice> device_;
  uint32_t channels_;
  MicrophoneLevel level_;
  int32_t pending_[kSamples * kMicrophones] = {};
  size_t filled_ = 0;
  // A title about 100 ms behind skips to the newest sound.
  JitterQueue<MicrophoneWindow, 8, 2, 6> queue_;
};

std::mutex opener_mutex;
RecordingDeviceOpener recording_device_opener;

}  // namespace

void MicrophoneLevel::FillWindow(const int32_t* samples, uint32_t channels,
                                 MicrophoneWindow* window) {
  float peak = 0.0f;
  for (uint32_t i = 0; i < kSamples * channels; ++i) {
    peak = std::max(peak, std::abs(float(samples[i])));
  }
  // Back to the full gain in steps of 1/128 of what is missing, 2 s.
  const float before = current_;
  current_ += (gain_ - current_) / 128.0f;
  if (peak * current_ > kLimit) {
    current_ = kLimit / peak;
  }
  // The gain changes over the first 2 ms, so that it makes no click.
  constexpr uint32_t kRamp = 32;
  for (uint32_t i = 0; i < kSamples; ++i) {
    const float gain = i < kRamp
                           ? before + (current_ - before) * float(i + 1) / kRamp
                           : current_;
    int64_t sum = 0;
    for (uint32_t m = 0; m < kMicrophones; ++m) {
      const double sample =
          double(samples[i * channels + (m < channels ? m : 0)]) * gain;
      const int32_t clamped =
          int32_t(std::clamp(sample, double(INT32_MIN), double(INT32_MAX)));
      window->microphones[m][i] = clamped;
      sum += clamped;
    }
    window->processed[i] = int16_t(sum / kMicrophones / 65536);
  }
}

std::unique_ptr<MicrophoneSource> OpenMicrophoneFile(
    const std::filesystem::path& path, int32_t gain) {
  std::vector<uint8_t> file;
  if (!ReadHostFile(path, &file) || file.size() < 12 ||
      std::memcmp(file.data(), "RIFF", 4) ||
      std::memcmp(file.data() + 8, "WAVE", 4)) {
    return nullptr;
  }
  uint32_t channels = 0, bits = 0;
  size_t offset = 12;
  while (offset + 8 <= file.size()) {
    const uint8_t* chunk = file.data() + offset;
    const uint8_t* body = chunk + 8;
    const size_t size =
        std::min<size_t>(LoadLe32(chunk + 4), file.size() - offset - 8);
    if (!std::memcmp(chunk, "fmt ", 4) && size >= 16) {
      constexpr uint32_t kFormatPcm = 1;
      channels = LoadLe16(body + 2);
      bits = LoadLe16(body + 14);
      if (LoadLe16(body) != kFormatPcm ||
          LoadLe32(body + 4) != MicrophoneWindow::kSampleRate ||
          (channels != 1 && channels != kMicrophones) ||
          (bits != 16 && bits != 32)) {
        return nullptr;
      }
    } else if (!std::memcmp(chunk, "data", 4)) {
      if (!channels) {
        return nullptr;
      }
      std::vector<int32_t> samples(size / (bits / 8));
      for (size_t i = 0; i < samples.size(); ++i) {
        samples[i] = bits == 16 ? int32_t(LoadLe16(body + i * 2) << 16)
                                : int32_t(LoadLe32(body + i * 4));
      }
      return std::make_unique<FileMicrophones>(std::move(samples), channels,
                                               gain);
    }
    offset += 8 + size + (size & 1);
  }
  return nullptr;
}

std::unique_ptr<MicrophoneSource> CreateDeviceMicrophones(
    std::unique_ptr<RecordingDevice> device, int32_t gain) {
  return std::make_unique<DeviceMicrophones>(std::move(device), gain);
}

int FindRecordingDevice(const std::vector<std::string>& names,
                        std::string_view wanted) {
  if (wanted.empty()) {
    return -1;
  }
  const std::string wanted_lower = xe::utf8::lower_ascii(wanted);
  int partial = -1;
  bool several = false;
  for (size_t i = 0; i < names.size(); ++i) {
    const std::string name = xe::utf8::lower_ascii(names[i]);
    if (name == wanted_lower) {
      return int(i);
    }
    if (name.find(wanted_lower) != std::string::npos) {
      several = partial >= 0;
      partial = int(i);
    }
  }
  return several ? -1 : partial;
}

void SetRecordingDeviceOpener(RecordingDeviceOpener opener) {
  std::lock_guard<std::mutex> lock(opener_mutex);
  recording_device_opener = std::move(opener);
}

std::unique_ptr<MicrophoneSource> OpenMicrophoneSource() {
  const int32_t gain = std::max(cvars::nui_microphone_gain, 1);
  if (!cvars::nui_microphone_file.empty()) {
    auto source =
        OpenMicrophoneFile(xe::to_path(cvars::nui_microphone_file), gain);
    if (!source) {
      XELOGE(
          "NUI: nui_microphone_file can't be played: it must be a WAV file, "
          "16 kHz PCM, 16 or 32 bits, 1 or 4 channels. The title hears "
          "silence.");
    }
    return source;
  }
  RecordingDeviceOpener opener;
  {
    std::lock_guard<std::mutex> lock(opener_mutex);
    opener = recording_device_opener;
  }
  auto device = opener ? opener(cvars::nui_microphone_device) : nullptr;
  if (!device) {
    XELOGE(
        "NUI: the microphone \"{}\" (nui_microphone_device) can't be opened. "
        "No other one is used; the title hears silence.",
        cvars::nui_microphone_device);
    return nullptr;
  }
  return CreateDeviceMicrophones(std::move(device), gain);
}

}  // namespace nui
}  // namespace xe
