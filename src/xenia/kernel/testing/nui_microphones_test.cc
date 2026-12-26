/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/kernel/xam/nui_microphones.h"

#include <atomic>
#include <chrono>
#include <cstring>
#include <functional>
#include <memory>
#include <thread>
#include <utility>
#include <vector>

#include "third_party/catch/include/catch.hpp"
#include "xenia/base/memory.h"
#include "xenia/kernel/testing/kernel_state_test.h"

namespace xe {
namespace kernel {
namespace xam {
namespace test {

using namespace std::chrono_literals;
using xe::nui::MicrophoneSource;
using xe::nui::MicrophoneWindow;

namespace {

// A request in guest memory with its buffers, all filled with 0xCC.
class GuestRequest {
 public:
  GuestRequest(Memory* memory, uint32_t size) : memory_(memory) {
    base_ = memory->SystemHeapAlloc(kBytes);
    REQUIRE(base_);
    std::memset(host(), 0xCC, kBytes);
    Put(0x00, size);
    for (uint32_t i = 0; i < 5; ++i) {
      Put(0x04 + i * 4, buffer(i));
      Put(0x18 + i * 4, i ? 1024 : 512);
    }
  }
  ~GuestRequest() { memory_->SystemHeapFree(base_); }

  uint32_t address() const { return base_; }
  uint8_t* host() const { return memory_->TranslateVirtual<uint8_t*>(base_); }
  uint32_t buffer(uint32_t i) const { return base_ + 0x100 + i * 0x500; }
  void Put(uint32_t offset, uint32_t value) {
    xe::store_and_swap<uint32_t>(host() + offset, value);
  }
  template <typename T>
  T Get(uint32_t offset) const {
    return xe::load_and_swap<T>(host() + offset);
  }
  int16_t processed(uint32_t s) const { return Get<int16_t>(0x100 + s * 2); }
  int32_t microphone(uint32_t m, uint32_t s) const {
    return Get<int32_t>(0x600 + m * 0x500 + s * 4);
  }

 private:
  static constexpr uint32_t kBytes = 0x100 + 5 * 0x500;
  Memory* memory_;
  uint32_t base_;
};

MicrophoneWindow TestWindow() {
  MicrophoneWindow window;
  for (uint32_t s = 0; s < MicrophoneWindow::kSamples; ++s) {
    window.processed[s] = int16_t(s) - 100;
    for (uint32_t m = 0; m < MicrophoneWindow::kMicrophones; ++m) {
      window.microphones[m][s] = int32_t(0x01020300 + (m << 28) + s);
    }
  }
  return window;
}

struct SourceState {
  std::atomic<int> opened = {0};
  std::atomic<int> closed = {0};
  std::atomic<int> read = {0};
};

class FakeSource : public MicrophoneSource {
 public:
  explicit FakeSource(SourceState* state) : state_(state) { ++state_->opened; }
  ~FakeSource() override { ++state_->closed; }
  std::string name() const override { return "test"; }
  bool ReadWindow(MicrophoneWindow* window) override {
    ++state_->read;
    *window = TestWindow();
    return true;
  }

 private:
  SourceState* state_;
};

class StdThread : public NuiMicrophoneThread {
 public:
  explicit StdThread(std::function<void()> main) : thread_(std::move(main)) {}
  ~StdThread() override { Join(); }
  bool IsCurrent() const override {
    return thread_.get_id() == std::this_thread::get_id();
  }
  void Join() override {
    if (thread_.joinable()) {
      thread_.join();
    }
  }

 private:
  std::thread thread_;
};

std::unique_ptr<NuiMicrophoneThread> StartStdThread(
    std::function<void()> main) {
  return std::make_unique<StdThread>(std::move(main));
}

bool WaitUntil(const std::function<bool()>& condition) {
  for (int i = 0; i < 1000 && !condition(); ++i) {
    std::this_thread::sleep_for(5ms);
  }
  return condition();
}

}  // namespace

TEST_CASE("A microphone request gets big-endian samples, its tic and the time",
          "[nui][microphones]") {
  kernel::test::KernelStateTest kernel;
  GuestRequest request(kernel.memory(), 0x68);
  const MicrophoneWindow window = TestWindow();
  CompleteNuiMicrophoneRequest(kernel.memory(), request.address(), &window,
                               0x1234, 0x0123456789ABCDEFull);
  for (uint32_t s : {0u, 1u, 255u}) {
    CHECK(request.processed(s) == window.processed[s]);
    for (uint32_t m = 0; m < 4; ++m) {
      CHECK(request.microphone(m, s) == window.microphones[m][s]);
    }
  }
  // Nothing behind the buffers.
  CHECK(request.Get<uint32_t>(0x100 + 512) == 0xCCCCCCCC);
  CHECK(request.Get<uint32_t>(0x600 + 1024) == 0xCCCCCCCC);
  CHECK(request.Get<uint16_t>(0x40) == 0x1234);
  CHECK(request.Get<uint32_t>(0x44) == 0x01234567);
  CHECK(request.Get<uint32_t>(0x48) == 0x89ABCDEF);
}

TEST_CASE("A microphone request gets only what its size has room for",
          "[nui][microphones]") {
  kernel::test::KernelStateTest kernel;
  const MicrophoneWindow window = TestWindow();
  {
    GuestRequest request(kernel.memory(), 0x40);
    CompleteNuiMicrophoneRequest(kernel.memory(), request.address(), &window,
                                 0x1234, 1);
    CHECK(request.Get<uint32_t>(0x40) == 0xCCCCCCCC);
    CHECK(request.Get<uint32_t>(0x44) == 0xCCCCCCCC);
  }
  {
    GuestRequest request(kernel.memory(), 0x44);
    CompleteNuiMicrophoneRequest(kernel.memory(), request.address(), &window,
                                 0x1234, 1);
    CHECK(request.Get<uint16_t>(0x40) == 0x1234);
    CHECK(request.Get<uint32_t>(0x44) == 0xCCCCCCCC);
  }
  {
    // A buffer that is not wanted and one that is shorter than a window.
    GuestRequest request(kernel.memory(), 0x40);
    request.Put(0x04, 0);
    request.Put(0x1C, 8);
    CompleteNuiMicrophoneRequest(kernel.memory(), request.address(), &window, 0,
                                 0);
    CHECK(request.Get<uint32_t>(0x100) == 0xCCCCCCCC);
    CHECK(request.microphone(0, 1) == window.microphones[0][1]);
    CHECK(request.Get<uint32_t>(0x600 + 8) == 0xCCCCCCCC);
    CHECK(request.microphone(1, 255) == window.microphones[1][255]);
  }
}

TEST_CASE("Missing sound becomes silence", "[nui][microphones]") {
  kernel::test::KernelStateTest kernel;
  GuestRequest request(kernel.memory(), 0x44);
  CompleteNuiMicrophoneRequest(kernel.memory(), request.address(), nullptr, 3,
                               0);
  bool silent = true;
  for (uint32_t s = 0; s < MicrophoneWindow::kSamples; ++s) {
    silent &= !request.processed(s);
    for (uint32_t m = 0; m < 4; ++m) {
      silent &= !request.microphone(m, s);
    }
  }
  CHECK(silent);
  CHECK(request.Get<uint16_t>(0x40) == 3);
}

TEST_CASE("Every third tic completes one request, oldest first",
          "[nui][microphones]") {
  NuiMicrophoneSchedule schedule;
  schedule.Queue({1, 11});
  schedule.Queue({2, 12});
  std::vector<std::pair<uint32_t, uint32_t>> completed;
  for (uint32_t i = 1; i <= 12; ++i) {
    if (i == 10) {
      schedule.Queue({3, 13});
    }
    if (const auto request = schedule.Advance()) {
      CHECK(request->event_ptr == request->request_ptr + 10);
      completed.emplace_back(schedule.tic(), request->request_ptr);
    }
    CHECK(schedule.tic() == i);
  }
  // Nothing was asked for at tic 9, and that window is not made up for.
  CHECK(completed ==
        std::vector<std::pair<uint32_t, uint32_t>>{{3, 1}, {6, 2}, {12, 3}});

  // The tic is 16 bits wide; windows keep their distance when it starts over.
  uint32_t windows = 0;
  for (uint32_t i = 0; i < 3 * 65536; ++i) {
    schedule.Queue({4, 0});
    windows += schedule.Advance().has_value();
  }
  CHECK(windows == 65536);
  CHECK(schedule.tic() == 12);
}

TEST_CASE("The microphones open for a request and close with the title",
          "[nui][microphones]") {
  kernel::test::KernelStateTest kernel;
  SourceState state;
  NuiMicrophones microphones(
      kernel.kernel_state(),
      [&]() { return std::make_unique<FakeSource>(&state); }, StartStdThread);
  std::this_thread::sleep_for(30ms);
  CHECK(state.opened == 0);

  GuestRequest request(kernel.memory(), 0x44);
  // The first requests may be answered with silence while the source opens.
  for (int i = 0; i < 50 && !state.read; ++i) {
    request.Put(0x40, 0);
    REQUIRE(microphones.ReadWindow(request.address(), 0) == X_STATUS_SUCCESS);
    REQUIRE(WaitUntil([&]() { return request.Get<uint16_t>(0x40) != 0; }));
  }
  CHECK(state.opened == 1);
  CHECK(state.closed == 0);
  CHECK(request.processed(0) == -100);

  microphones.OnTitleTerminating();
  CHECK(state.closed == 1);
  const uint16_t tic = microphones.render_tic();
  CHECK(microphones.ReadWindow(request.address(), 0) ==
        X_STATUS_DEVICE_NOT_CONNECTED);
  uint32_t handle = 0;
  CHECK(microphones.RegisterMecClient(0x82000000, 0, &handle) ==
        X_STATUS_DEVICE_NOT_CONNECTED);
  std::this_thread::sleep_for(30ms);
  CHECK(microphones.render_tic() == tic);
  CHECK(state.opened == 1);

  // The next title starts from the beginning.
  microphones.OnTitleTerminated();
  REQUIRE(microphones.ReadWindow(request.address(), 0) == X_STATUS_SUCCESS);
  REQUIRE(WaitUntil([&]() { return state.opened == 2; }));
  microphones.Shutdown();
  CHECK(state.closed == 2);
  microphones.OnTitleTerminated();
  CHECK(microphones.ReadWindow(request.address(), 0) ==
        X_STATUS_DEVICE_NOT_CONNECTED);
}

TEST_CASE("The microphones close when the title stops listening",
          "[nui][microphones]") {
  kernel::test::KernelStateTest kernel;
  SourceState state;
  NuiMicrophones microphones(
      kernel.kernel_state(),
      [&]() { return std::make_unique<FakeSource>(&state); }, StartStdThread);
  GuestRequest request(kernel.memory(), 0x44);
  REQUIRE(microphones.ReadWindow(request.address(), 0) == X_STATUS_SUCCESS);
  std::this_thread::sleep_for(1s);
  CHECK(state.opened == 1);
  CHECK(state.closed == 0);
  CHECK(WaitUntil([&]() { return state.closed == 1; }));
  // And open again when it goes on.
  REQUIRE(microphones.ReadWindow(request.address(), 0) == X_STATUS_SUCCESS);
  CHECK(WaitUntil([&]() { return state.opened == 2; }));
}

TEST_CASE("A stop while the microphones are opening waits for them",
          "[nui][microphones]") {
  kernel::test::KernelStateTest kernel;
  SourceState state;
  {
    NuiMicrophones microphones(
        kernel.kernel_state(),
        [&]() {
          std::this_thread::sleep_for(200ms);
          return std::make_unique<FakeSource>(&state);
        },
        StartStdThread);
    GuestRequest request(kernel.memory(), 0x44);
    REQUIRE(microphones.ReadWindow(request.address(), 0) == X_STATUS_SUCCESS);
    microphones.Shutdown();
    CHECK(state.opened == 1);
    CHECK(state.closed == 1);
  }
}

}  // namespace test
}  // namespace xam
}  // namespace kernel
}  // namespace xe
