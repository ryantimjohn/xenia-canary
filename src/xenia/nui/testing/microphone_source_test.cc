/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/nui/microphone_source.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <vector>

#include "third_party/catch/include/catch.hpp"
#include "xenia/base/filesystem.h"
#include "xenia/base/jitter_queue.h"
#include "xenia/nui/nui_flags.h"

namespace xe {
namespace nui {
namespace test {

namespace {

constexpr uint32_t kSamples = MicrophoneWindow::kSamples;

struct TemporaryFile {
  std::filesystem::path path;
  explicit TemporaryFile(const std::vector<uint8_t>& bytes) {
    static int number = 0;
    path = std::filesystem::temp_directory_path() /
           ("xenia-microphone-test-" + std::to_string(std::rand()) + "-" +
            std::to_string(number++) + ".wav");
    FILE* file = xe::filesystem::OpenFile(path, "wb");
    REQUIRE(file);
    fwrite(bytes.data(), 1, bytes.size(), file);
    fclose(file);
  }
  ~TemporaryFile() {
    std::error_code ec;
    std::filesystem::remove(path, ec);
  }
};

void Put(std::vector<uint8_t>* out, uint32_t value, int bytes) {
  for (int i = 0; i < bytes; ++i) {
    out->push_back(uint8_t(value >> (i * 8)));
  }
}

void PutTag(std::vector<uint8_t>* out, const char* tag) {
  out->insert(out->end(), tag, tag + 4);
}

std::vector<uint8_t> Wav(uint32_t rate, uint32_t channels, uint32_t bits,
                         const std::vector<int32_t>& samples) {
  std::vector<uint8_t> out;
  PutTag(&out, "RIFF");
  Put(&out, 0, 4);
  PutTag(&out, "WAVE");
  // A chunk to skip, of odd size.
  PutTag(&out, "LIST");
  Put(&out, 3, 4);
  Put(&out, 0, 4);
  PutTag(&out, "fmt ");
  Put(&out, 16, 4);
  Put(&out, 1, 2);
  Put(&out, channels, 2);
  Put(&out, rate, 4);
  Put(&out, rate * channels * bits / 8, 4);
  Put(&out, channels * bits / 8, 2);
  Put(&out, bits, 2);
  PutTag(&out, "data");
  Put(&out, uint32_t(samples.size() * bits / 8), 4);
  for (int32_t sample : samples) {
    Put(&out, uint32_t(sample), bits / 8);
  }
  return out;
}

class FakeDevice : public RecordingDevice {
 public:
  FakeDevice(uint32_t channels, bool* closed = nullptr)
      : channels_(channels), closed_(closed) {}
  ~FakeDevice() override {
    if (closed_) {
      *closed_ = true;
    }
  }
  std::string name() const override { return "fake"; }
  uint32_t channels() const override { return channels_; }
  size_t Read(int32_t* samples, size_t frames) override {
    frames = std::min(frames, arrived);
    for (size_t i = 0; i < frames * channels_; ++i) {
      samples[i] = next_++ << 16;
    }
    arrived -= frames;
    return frames;
  }
  size_t arrived = 0;

 private:
  uint32_t channels_;
  bool* closed_;
  int32_t next_ = 1;
};

}  // namespace

TEST_CASE("A jitter queue keeps a head start and drops a backlog",
          "[nui][microphones]") {
  JitterQueue<int, 8, 2, 4> queue;
  CHECK_FALSE(queue.Pop());
  queue.Push(1);
  CHECK_FALSE(queue.Pop());
  queue.Push(2);
  CHECK(*queue.Pop() == 1);
  CHECK(*queue.Pop() == 2);
  // Empty: the head start is needed again.
  CHECK_FALSE(queue.Pop());
  queue.Push(3);
  CHECK_FALSE(queue.Pop());
  // The fifth waiting block leaves the two newest.
  for (int i = 4; i <= 7; ++i) {
    queue.Push(i);
  }
  CHECK(*queue.Pop() == 6);
  CHECK(*queue.Pop() == 7);
  queue.Push(8);
  queue.Push(9);
  queue.Clear();
  CHECK_FALSE(queue.Pop());
}

TEST_CASE("One channel stands for all four microphones", "[nui][microphones]") {
  std::vector<int32_t> samples(kSamples);
  samples[100] = 1000 << 16;
  samples[200] = -(2000 << 16);
  MicrophoneWindow window;
  MicrophoneLevel(1).FillWindow(samples.data(), 1, &window);
  CHECK(window.processed[100] == 1000);
  CHECK(window.processed[200] == -2000);
  for (const auto& microphone : window.microphones) {
    CHECK(microphone[100] == 1000 << 16);
  }
}

TEST_CASE(
    "Quiet sound is raised by the gain and loud sound is held at the limit",
    "[nui][microphones]") {
  const int32_t limit = int32_t(MicrophoneLevel::kLimit) >> 16;
  auto window_of = [](int32_t value) {
    std::vector<int32_t> samples(kSamples);
    for (uint32_t i = 0; i < kSamples; ++i) {
      samples[i] = (i & 1 ? value : -value) * 65536;
    }
    return samples;
  };
  MicrophoneLevel level(8);
  MicrophoneWindow window;
  level.FillWindow(window_of(100).data(), 1, &window);
  CHECK(window.processed[1] == 800);
  CHECK(window.processed[255] == 800);

  // A shout at full scale: at the limit after the first 2 ms.
  level.FillWindow(window_of(32000).data(), 1, &window);
  CHECK(std::abs(window.processed[255] - limit) <= 1);
  CHECK(std::abs(window.processed[31] - limit) <= 1);
  level.FillWindow(window_of(32000).data(), 1, &window);
  int32_t loudest = 0;
  for (int16_t sample : window.processed) {
    loudest = std::max(loudest, std::abs(int32_t(sample)));
  }
  CHECK(loudest <= limit + limit / 10);

  // Quiet sound right after it is still quiet, and gets its gain back.
  level.FillWindow(window_of(100).data(), 1, &window);
  CHECK(window.processed[255] < 200);
  for (int i = 0; i < 5 * 1000 / 16; ++i) {
    level.FillWindow(window_of(100).data(), 1, &window);
  }
  CHECK(window.processed[255] > 700);
}

TEST_CASE("Four channels stay apart and are averaged for the mix",
          "[nui][microphones]") {
  std::vector<int32_t> samples(kSamples * 4);
  for (int m = 0; m < 4; ++m) {
    samples[4 + m] = (m + 1) * 100 << 16;
  }
  MicrophoneWindow window;
  MicrophoneLevel(1).FillWindow(samples.data(), 4, &window);
  for (int m = 0; m < 4; ++m) {
    CHECK(window.microphones[m][0] == 0);
    CHECK(window.microphones[m][1] == (m + 1) * 100 << 16);
  }
  CHECK(window.processed[1] == 250);
}

TEST_CASE("A sound file is played once and then nothing comes",
          "[nui][microphones]") {
  // A window and a half.
  std::vector<int32_t> samples(kSamples * 3 / 2);
  for (size_t i = 0; i < samples.size(); ++i) {
    samples[i] = -int32_t(i);
  }
  uint32_t bits = 16;
  SECTION("16 bits") {}
  SECTION("32 bits") {
    bits = 32;
    for (int32_t& sample : samples) {
      sample *= 65536;
    }
  }
  TemporaryFile file(Wav(16000, 1, bits, samples));
  auto source = OpenMicrophoneFile(file.path, 1);
  REQUIRE(source);
  MicrophoneWindow window;
  REQUIRE(source->ReadWindow(&window));
  CHECK(window.processed[0] == 0);
  CHECK(window.processed[255] == -255);
  REQUIRE(source->ReadWindow(&window));
  CHECK(window.processed[0] == -256);
  CHECK(window.processed[127] == -383);
  CHECK(window.processed[128] == 0);
  CHECK_FALSE(source->ReadWindow(&window));
  CHECK_FALSE(source->ReadWindow(&window));
}

TEST_CASE("Sound files of another format are refused", "[nui][microphones]") {
  const std::vector<int32_t> samples(kSamples * 4);
  CHECK(OpenMicrophoneFile(TemporaryFile(Wav(16000, 4, 32, samples)).path, 1));
  CHECK_FALSE(
      OpenMicrophoneFile(TemporaryFile(Wav(48000, 1, 16, samples)).path, 1));
  CHECK_FALSE(
      OpenMicrophoneFile(TemporaryFile(Wav(16000, 2, 16, samples)).path, 1));
  CHECK_FALSE(
      OpenMicrophoneFile(TemporaryFile(Wav(16000, 1, 8, samples)).path, 1));
  CHECK_FALSE(OpenMicrophoneFile(TemporaryFile({'R', 'I', 'F', 'F'}).path, 1));
  auto cut_short = Wav(16000, 1, 16, samples);
  cut_short.resize(47);
  CHECK_FALSE(OpenMicrophoneFile(TemporaryFile(cut_short).path, 1));
  CHECK_FALSE(OpenMicrophoneFile("there-is-no-such-file.wav", 1));
}

TEST_CASE("Sound from a device comes out in windows", "[nui][microphones]") {
  bool closed = false;
  auto owned = std::make_unique<FakeDevice>(1, &closed);
  FakeDevice* device = owned.get();
  auto source = CreateDeviceMicrophones(std::move(owned), 1);
  MicrophoneWindow window;
  // Two windows have to be there first, in whatever pieces they arrive.
  device->arrived = 200;
  CHECK_FALSE(source->ReadWindow(&window));
  device->arrived = 200;
  CHECK_FALSE(source->ReadWindow(&window));
  device->arrived = 200;
  REQUIRE(source->ReadWindow(&window));
  CHECK(window.processed[0] == 1);
  CHECK(window.processed[255] == 256);
  REQUIRE(source->ReadWindow(&window));
  CHECK(window.processed[0] == 257);
  CHECK_FALSE(source->ReadWindow(&window));
  CHECK_FALSE(closed);
  source.reset();
  CHECK(closed);
}

TEST_CASE("The gain is for the microphones and for a file in their place",
          "[nui][microphones]") {
  SetRecordingDeviceOpener([](std::string_view) {
    // Samples 1 to 512, which stay below the limit.
    auto device = std::make_unique<FakeDevice>(1);
    device->arrived = 2 * kSamples;
    return device;
  });
  auto source = OpenMicrophoneSource();
  SetRecordingDeviceOpener(nullptr);
  REQUIRE(source);
  MicrophoneWindow window;
  REQUIRE(source->ReadWindow(&window));
  REQUIRE(cvars::nui_microphone_gain == 8);
  CHECK(window.microphones[0][0] == 8 << 16);
  CHECK(window.microphones[3][255] == (8 * 256) << 16);

  TemporaryFile file(Wav(16000, 1, 16, std::vector<int32_t>(kSamples, 5)));
  cvars::nui_microphone_file = xe::path_to_utf8(file.path);
  source = OpenMicrophoneSource();
  cvars::nui_microphone_file = "";
  REQUIRE(source);
  REQUIRE(source->ReadWindow(&window));
  CHECK(window.processed[0] == 40);
}

TEST_CASE("A recording device is only taken by its own name",
          "[nui][microphones]") {
  const std::vector<std::string> names = {"Microphone (Webcam)",
                                          "Microphone Array (Kinect USB Audio)",
                                          "Microphone Array (Realtek)"};
  CHECK(FindRecordingDevice(names, "Kinect USB Audio") == 1);
  CHECK(FindRecordingDevice(names, "microphone array (kinect usb audio)") == 1);
  CHECK(FindRecordingDevice(names, "Microphone (Webcam)") == 0);
  // More than one could be meant.
  CHECK(FindRecordingDevice(names, "Microphone Array") == -1);
  CHECK(FindRecordingDevice(names, "Microphone") == -1);
  CHECK(FindRecordingDevice(names, "Headset") == -1);
  CHECK(FindRecordingDevice(names, "") == -1);
  CHECK(FindRecordingDevice({}, "Kinect USB Audio") == -1);
}

TEST_CASE("A named sound file keeps every microphone closed",
          "[nui][microphones]") {
  int opened = 0;
  std::string asked_for;
  SetRecordingDeviceOpener([&](std::string_view name) {
    ++opened;
    asked_for = name;
    return std::unique_ptr<RecordingDevice>();
  });
  cvars::nui_microphone_file = "there-is-no-such-file.wav";
  CHECK_FALSE(OpenMicrophoneSource());
  CHECK(opened == 0);
  // Without one, the device is asked for, once, and nothing in its place.
  cvars::nui_microphone_file = "";
  CHECK_FALSE(OpenMicrophoneSource());
  CHECK(opened == 1);
  CHECK(asked_for == "Kinect USB Audio");
  SetRecordingDeviceOpener(nullptr);
  CHECK_FALSE(OpenMicrophoneSource());
}

}  // namespace test
}  // namespace nui
}  // namespace xe
