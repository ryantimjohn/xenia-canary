/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

// After NuiMicrophones by dcwestra (https://github.com/dcwestra/xenia-edge) and
// MMagTech (https://github.com/MMagTech/xenia-edge), which follow KinectAudio
// in davicarlos's Kixenia (https://github.com/davicarlos/kixenia, BSD) and its
// notes on xam (CC BY 4.0).

#include "xenia/kernel/xam/nui_microphones.h"

#include <algorithm>
#include <chrono>
#include <iterator>
#include <utility>

#include "xenia/apu/audio_system.h"
#include "xenia/base/clock.h"
#include "xenia/base/logging.h"
#include "xenia/base/math.h"
#include "xenia/base/memory.h"
#include "xenia/base/threading.h"
#include "xenia/cpu/processor.h"
#include "xenia/emulator.h"
#include "xenia/kernel/kernel_state.h"
#include "xenia/kernel/xboxkrnl/xboxkrnl_threading.h"
#include "xenia/kernel/xthread.h"
#include "xenia/memory.h"

namespace xe {
namespace kernel {
namespace xam {

using xe::nui::MicrophoneWindow;

namespace {

// A window request, big-endian: its size; the buffers for the processed mix
// (16-bit) and the four microphones (32-bit); their sizes in bytes; and, only
// if the request's size says so, the tic at which the window ends and the time.
// A title may keep requests without that room back to back (Sonic Free Riders,
// by the notes of the projects named above).
constexpr uint32_t kRequestSize = 0x00;
constexpr uint32_t kRequestBuffers = 0x04;
constexpr uint32_t kRequestBufferSizes = 0x18;
constexpr uint32_t kRequestTic = 0x40;
constexpr uint32_t kRequestTimeHigh = 0x44;
constexpr uint32_t kRequestTimeLow = 0x48;
constexpr uint32_t kRequestSizeWithoutTic = 0x40;
constexpr uint32_t kRequestSizeWithoutTime = 0x64;

// 256 samples at 48 kHz.
constexpr std::chrono::nanoseconds kTicPeriod(5333333);
// As many as the microphones keep windows for.
constexpr int kMaxTicsBehind = 18;
constexpr uint32_t kWindowsToReport = 625;  // 10 s

class KernelMicrophoneThread : public NuiMicrophoneThread {
 public:
  static std::unique_ptr<NuiMicrophoneThread> Start(
      KernelState* kernel_state, std::function<void()> main) {
    auto thread = object_ref<XHostThread>(new XHostThread(
        kernel_state, 128 * 1024, 0,
        [main = std::move(main)]() {
          main();
          return 0;
        },
        kernel_state->GetSystemProcess()));
    // It runs the title's echo cancellation client, so the debugger has to be
    // able to stop it.
    thread->set_can_debugger_suspend(true);
    thread->set_name("NUI Microphones");
    if (XFAILED(thread->Create())) {
      return nullptr;
    }
    return std::make_unique<KernelMicrophoneThread>(std::move(thread));
  }

  explicit KernelMicrophoneThread(object_ref<XHostThread> thread)
      : thread_(std::move(thread)) {}
  bool IsCurrent() const override { return XThread::IsInThread(thread_.get()); }
  void Join() override { xe::threading::Wait(thread_->thread(), false); }

 private:
  object_ref<XHostThread> thread_;
};

}  // namespace

void CompleteNuiMicrophoneRequest(Memory* memory, uint32_t request_ptr,
                                  const MicrophoneWindow* window, uint16_t tic,
                                  uint64_t time) {
  auto* request = memory->TranslateVirtual<uint8_t*>(request_ptr);
  for (uint32_t i = 0; i < 1 + MicrophoneWindow::kMicrophones; ++i) {
    const uint32_t buffer_ptr =
        xe::load_and_swap<uint32_t>(request + kRequestBuffers + i * 4);
    const uint32_t buffer_size =
        xe::load_and_swap<uint32_t>(request + kRequestBufferSizes + i * 4);
    if (!buffer_ptr) {
      continue;
    }
    auto* buffer = memory->TranslateVirtual<uint8_t*>(buffer_ptr);
    const uint32_t sample_size = i ? sizeof(int32_t) : sizeof(int16_t);
    const uint32_t count =
        std::min(buffer_size / sample_size, MicrophoneWindow::kSamples);
    for (uint32_t s = 0; s < count; ++s) {
      if (i) {
        xe::store_and_swap<int32_t>(buffer + s * sample_size,
                                    window ? window->microphones[i - 1][s] : 0);
      } else {
        xe::store_and_swap<int16_t>(buffer + s * sample_size,
                                    window ? window->processed[s] : 0);
      }
    }
  }
  const uint32_t request_size =
      xe::load_and_swap<uint32_t>(request + kRequestSize);
  if (request_size > kRequestSizeWithoutTic) {
    xe::store_and_swap<uint16_t>(request + kRequestTic, tic);
  }
  if (request_size > kRequestSizeWithoutTime) {
    xe::store_and_swap<uint32_t>(request + kRequestTimeHigh,
                                 uint32_t(time >> 32));
    xe::store_and_swap<uint32_t>(request + kRequestTimeLow, uint32_t(time));
  }
}

NuiMicrophones::NuiMicrophones(KernelState* kernel_state,
                               SourceOpener open_source,
                               ThreadStarter start_thread)
    : kernel_state_(kernel_state),
      open_source_(std::move(open_source)),
      start_thread_(std::move(start_thread)) {
  if (!start_thread_) {
    start_thread_ = [kernel_state](std::function<void()> main) {
      return KernelMicrophoneThread::Start(kernel_state, std::move(main));
    };
  }
}

NuiMicrophones::~NuiMicrophones() { Shutdown(); }

X_STATUS NuiMicrophones::ReadWindow(uint32_t request_ptr, uint32_t event_ptr) {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (stopping_) {
      return X_STATUS_DEVICE_NOT_CONNECTED;
    }
    schedule_.Queue({request_ptr, event_ptr});
    tics_since_request_ = 0;
    if (!reading_) {
      reading_ = true;
      opening_ = true;
      XELOGI("NUI: the title listens, opening the microphones");
      if (opener_.joinable()) {
        // Has finished: reading_ is reset only once it has.
        opener_.join();
      }
      opener_ = std::thread([this]() { OpenSource(); });
    }
  }
  return EnsureThread() ? X_STATUS_SUCCESS : X_STATUS_DEVICE_NOT_CONNECTED;
}

X_STATUS NuiMicrophones::RegisterMecClient(uint32_t callback,
                                           uint32_t callback_arg,
                                           uint32_t* out_handle) {
  {
    std::lock_guard<std::recursive_mutex> lock(mec_mutex_);
    mec_callback_ = callback;
    mec_callback_arg_ = callback_arg;
  }
  if (!EnsureThread()) {
    UnregisterMecClient(kMecClientHandle);
    return X_STATUS_DEVICE_NOT_CONNECTED;
  }
  SetPlayedFrameCapture(true);
  XELOGI("NUI: echo cancellation client {:08X} registered", callback);
  *out_handle = kMecClientHandle;
  return X_STATUS_SUCCESS;
}

X_STATUS NuiMicrophones::UnregisterMecClient(uint32_t handle) {
  if (handle != kMecClientHandle) {
    return X_STATUS_INVALID_HANDLE;
  }
  std::lock_guard<std::recursive_mutex> lock(mec_mutex_);
  mec_callback_ = 0;
  mec_callback_arg_ = 0;
  SetPlayedFrameCapture(false);
  return X_STATUS_SUCCESS;
}

void NuiMicrophones::SetPlayedFrameCapture(bool enabled) {
  // The unit tests have no emulator.
  auto* emulator = kernel_state_->emulator();
  if (emulator && emulator->audio_system()) {
    emulator->audio_system()->SetPlayedFrameCapture(enabled);
  }
}

bool NuiMicrophones::EnsureThread() {
  std::lock_guard<std::mutex> lock(mutex_);
  if (stopping_) {
    return false;
  }
  if (worker_) {
    return true;
  }
  auto worker = std::make_unique<Worker>();
  worker->thread =
      start_thread_([this, worker = worker.get()]() { ThreadMain(worker); });
  if (!worker->thread) {
    XELOGE("NUI: could not create the microphone thread");
    return false;
  }
  worker_ = std::move(worker);
  return true;
}

void NuiMicrophones::Stop() {
  Worker* worker;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    stopping_ = true;
    worker = worker_.get();
  }
  if (worker) {
    worker->running = false;
    if (worker->thread->IsCurrent()) {
      // The client ended its own title. The thread leaves its loop when the
      // client returns; what it uses has to stay until then.
      std::lock_guard<std::mutex> lock(mutex_);
      retired_workers_.push_back(std::move(worker_));
    } else {
      worker->thread->Join();
      std::lock_guard<std::mutex> lock(mutex_);
      worker_.reset();
    }
  }
  if (opener_.joinable()) {
    opener_.join();
  }
  CloseSource();
  {
    std::lock_guard<std::mutex> lock(mutex_);
    schedule_.Clear();
  }
  UnregisterMecClient(kMecClientHandle);
}

void NuiMicrophones::OnTitleTerminating() { Stop(); }

void NuiMicrophones::OnTitleTerminated() {
  std::lock_guard<std::mutex> lock(mutex_);
  stopping_ = shut_down_;
}

void NuiMicrophones::Shutdown() {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    shut_down_ = true;
  }
  Stop();
}

void NuiMicrophones::OpenSource() {
  auto source = open_source_();
  if (source) {
    XELOGI("NUI: the title hears the {}", source->name());
  }
  std::lock_guard<std::mutex> lock(mutex_);
  source_ = std::move(source);
  opening_ = false;
}

void NuiMicrophones::CloseSource() {
  std::unique_ptr<xe::nui::MicrophoneSource> source;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    source = std::move(source_);
    reading_ = false;
  }
  if (source) {
    source.reset();
    XELOGI("NUI: microphones closed");
  }
}

void NuiMicrophones::ThreadMain(Worker* worker) {
  auto deadline = std::chrono::steady_clock::now();
  while (worker->running) {
    deadline += kTicPeriod;
    const auto now = std::chrono::steady_clock::now();
    if (deadline > now) {
      xe::threading::NanoSleepPrecise(
          std::chrono::duration_cast<std::chrono::nanoseconds>(deadline - now)
              .count());
    } else if (now - deadline > kTicPeriod * kMaxTicsBehind) {
      // Was stopped, by a debugger for example: don't race to catch up.
      deadline = now;
    }
    Tick();
  }
}

void NuiMicrophones::Tick() {
  std::optional<NuiMicrophoneSchedule::Request> request;
  MicrophoneWindow window;
  bool have_source = false;
  bool have_window = false;
  bool idle = false;
  uint16_t tic;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    request = schedule_.Advance();
    tic = schedule_.tic();
    render_tic_.store(tic, std::memory_order_relaxed);
    have_source = source_ != nullptr;
    if (request && have_source) {
      have_window = source_->ReadWindow(&window);
    }
    // Also after a source that could not be opened, so that the next request
    // tries it again.
    idle = ++tics_since_request_ > kIdleTics && reading_ && !opening_;
  }

  if (request) {
    CompleteNuiMicrophoneRequest(kernel_state_->memory(), request->request_ptr,
                                 have_window ? &window : nullptr, tic,
                                 Clock::QueryGuestSystemTime());
    if (request->event_ptr) {
      xboxkrnl::xeKeSetEvent(
          kernel_state_->memory()->TranslateVirtual<X_KEVENT*>(
              request->event_ptr),
          1, 0);
    }
    if (have_source && windows_asked_ < kWindowsToReport) {
      // Enough to find out why a title hears nothing, and no more: nothing
      // about the sound itself goes into the log.
      windows_given_ += have_window;
      heard_something_ =
          heard_something_ ||
          (have_window &&
           std::any_of(std::begin(window.processed), std::end(window.processed),
                       [](int16_t sample) { return sample != 0; }));
      if (++windows_asked_ == kWindowsToReport) {
        XELOGI("NUI: the microphones gave {} of the first {} windows{}",
               windows_given_, windows_asked_,
               heard_something_ ? "" : ", all of them silent");
      }
    }
  }

  {
    std::lock_guard<std::recursive_mutex> lock(mec_mutex_);
    if (mec_callback_) {
      uint64_t args[] = {mec_callback_arg_};
      kernel_state_->processor()->Execute(
          XThread::GetCurrentThread()->thread_state(), mec_callback_, args,
          xe::countof(args));
    }
  }

  if (idle) {
    CloseSource();
    windows_asked_ = 0;
    windows_given_ = 0;
    heard_something_ = false;
  }
}

}  // namespace xam
}  // namespace kernel
}  // namespace xe
