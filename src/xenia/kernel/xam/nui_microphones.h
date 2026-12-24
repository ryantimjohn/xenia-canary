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

#ifndef XENIA_KERNEL_XAM_NUI_MICROPHONES_H_
#define XENIA_KERNEL_XAM_NUI_MICROPHONES_H_

#include <atomic>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

#include "xenia/nui/microphone_source.h"
#include "xenia/xbox.h"

namespace xe {
class Memory;
namespace kernel {
class KernelState;
}  // namespace kernel
}  // namespace xe

namespace xe {
namespace kernel {
namespace xam {

// Fills the buffers of a title's window request, and writes the tic and the
// time into it if its size says that it has room for them. Null for silence.
void CompleteNuiMicrophoneRequest(Memory* memory, uint32_t request_ptr,
                                  const xe::nui::MicrophoneWindow* window,
                                  uint16_t tic, uint64_t time);

// What is due at each tic. The console's audio render driver plays a frame of
// 256 samples at 48 kHz every 5.33 ms, a tic; a microphone window spans three.
class NuiMicrophoneSchedule {
 public:
  static constexpr uint32_t kTicsPerWindow = 3;

  struct Request {
    uint32_t request_ptr;
    uint32_t event_ptr;
  };

  void Queue(const Request& request) { requests_.push_back(request); }
  void Clear() { requests_.clear(); }
  uint16_t tic() const { return tic_; }

  // Goes on to the next tic. Every third one completes the oldest request.
  std::optional<Request> Advance() {
    ++tic_;
    if (++tic_of_window_ < kTicsPerWindow) {
      return std::nullopt;
    }
    tic_of_window_ = 0;
    if (requests_.empty()) {
      return std::nullopt;
    }
    const Request request = requests_.front();
    requests_.pop_front();
    return request;
  }

 private:
  std::deque<Request> requests_;
  uint16_t tic_ = 0;
  uint32_t tic_of_window_ = 0;
};

// The running thread that keeps the tic. The kernel's own threads need a whole
// emulator, which the unit tests do without.
class NuiMicrophoneThread {
 public:
  virtual ~NuiMicrophoneThread() = default;
  virtual bool IsCurrent() const = 0;
  // Waits for its end. Not to be called on the thread itself.
  virtual void Join() = 0;
};

// The Kinect's microphone array as a title's NUI runtime reads it. The title
// asks for 16 ms windows with XamVoiceGetMicArrayAudioEx, and takes its own
// sound out of them in an echo cancellation (MEC) client that the console's
// audio render driver calls every tic. A host thread keeps the tic, completes
// a request every third one (with silence if no window has come) and calls the
// client. It has nothing to do with the thread that paces the sound.
//
// The microphones are open only while the title asks for windows: they are
// opened at its first request and closed when it has asked for none for
// kIdleTics, or ends.
class NuiMicrophones {
 public:
  using SourceOpener =
      std::function<std::unique_ptr<xe::nui::MicrophoneSource>()>;
  // Null if the thread could not be started.
  using ThreadStarter = std::function<std::unique_ptr<NuiMicrophoneThread>(
      std::function<void()> main)>;

  static constexpr uint32_t kMecClientHandle = 0x4D454301;
  static constexpr uint32_t kIdleTics = 5 * 48000 / 256;

  explicit NuiMicrophones(
      KernelState* kernel_state,
      SourceOpener open_source = xe::nui::OpenMicrophoneSource,
      ThreadStarter start_thread = nullptr);
  ~NuiMicrophones();

  // Queues a window request, completed by setting the X_KEVENT at event_ptr.
  X_STATUS ReadWindow(uint32_t request_ptr, uint32_t event_ptr);

  X_STATUS RegisterMecClient(uint32_t callback, uint32_t callback_arg,
                             uint32_t* out_handle);
  // The client is not running any more when this returns.
  X_STATUS UnregisterMecClient(uint32_t handle);

  uint16_t render_tic() const {
    return render_tic_.load(std::memory_order_relaxed);
  }

  // Stops the thread, which runs title code, and closes the microphones. Until
  // OnTitleTerminated nothing starts again.
  void OnTitleTerminating();
  void OnTitleTerminated();
  // The same for good.
  void Shutdown();

 private:
  // One start of the thread. A thread that ends its own title can't be waited
  // for, so each has a flag of its own rather than one that a next title sets
  // again.
  struct Worker {
    std::atomic<bool> running = {true};
    std::unique_ptr<NuiMicrophoneThread> thread;
  };

  bool EnsureThread();
  void Stop();
  void ThreadMain(Worker* worker);
  void Tick();
  void OpenSource();
  void CloseSource();
  void SetPlayedFrameCapture(bool enabled);

  KernelState* kernel_state_;
  SourceOpener open_source_;
  ThreadStarter start_thread_;

  // Guards everything below up to the next comment.
  std::mutex mutex_;
  NuiMicrophoneSchedule schedule_;
  bool stopping_ = false;
  bool shut_down_ = false;
  // Set from the request that opens the source until it is closed.
  bool reading_ = false;
  bool opening_ = false;
  uint32_t tics_since_request_ = 0;
  std::unique_ptr<xe::nui::MicrophoneSource> source_;
  // Opens the source off the title's and the tic's thread: it can take long.
  std::thread opener_;
  std::unique_ptr<Worker> worker_;
  std::vector<std::unique_ptr<Worker>> retired_workers_;

  // Held while the client runs, so taken before mutex_. Recursive, as the
  // client may unregister itself.
  std::recursive_mutex mec_mutex_;
  uint32_t mec_callback_ = 0;
  uint32_t mec_callback_arg_ = 0;

  std::atomic<uint16_t> render_tic_ = {0};

  // On the tic's thread only: what the open source has given.
  uint32_t windows_asked_ = 0;
  uint32_t windows_given_ = 0;
  bool heard_something_ = false;
};

}  // namespace xam
}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_XAM_NUI_MICROPHONES_H_
