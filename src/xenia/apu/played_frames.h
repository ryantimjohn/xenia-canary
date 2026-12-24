/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_APU_PLAYED_FRAMES_H_
#define XENIA_APU_PLAYED_FRAMES_H_

#include <array>
#include <atomic>
#include <cstring>
#include <memory>
#include <mutex>

#include "xenia/apu/audio_driver.h"
#include "xenia/base/jitter_queue.h"
#include "xenia/base/memory.h"

namespace xe {
namespace apu {

// The sound a title plays, kept for its echo cancellation, which takes it out
// of what the microphones hear (XAudioCaptureRenderDriverFrame). The frames
// are copied on their way to the driver and handed out in order, one a call,
// so none is missed or repeated when the reader's clock wavers. While nobody
// has asked for them, a submitted frame costs one atomic load.
class PlayedFrames {
 public:
  static constexpr size_t kMaximumClientCount = 8;

  void SetEnabled(bool enabled) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (enabled && !clients_) {
      clients_ = std::make_unique<Clients>();
    } else if (!enabled) {
      clients_.reset();
    }
    enabled_.store(enabled, std::memory_order_release);
  }

  void Submit(size_t client, const float* samples) {
    if (!enabled_.load(std::memory_order_acquire) ||
        client >= kMaximumClientCount) {
      return;
    }
    Frame frame;
    std::memcpy(frame.data(), samples, AudioDriver::kFrameSizeMax);
    std::lock_guard<std::mutex> lock(mutex_);
    if (clients_) {
      (*clients_)[client].Push(frame);
    }
  }

  // Writes the next frame of all clients together as the title lays them out:
  // 6 channels, one after the other, of 256 big-endian floats. Silence for a
  // client that has played nothing.
  void Capture(float* out) {
    std::array<float, AudioDriver::kFrameSamplesMax> mix = {};
    {
      std::lock_guard<std::mutex> lock(mutex_);
      for (size_t c = 0; clients_ && c < kMaximumClientCount; ++c) {
        const Frame* frame = (*clients_)[c].Pop();
        for (size_t i = 0; frame && i < mix.size(); ++i) {
          mix[i] += xe::load_and_swap<float>(&(*frame)[i]);
        }
      }
    }
    for (size_t i = 0; i < mix.size(); ++i) {
      xe::store_and_swap<float>(&out[i], mix[i]);
    }
  }

 private:
  // As submitted, big-endian.
  using Frame = std::array<uint32_t, AudioDriver::kFrameSamplesMax>;
  // Two frames, 11 ms, of head start: less than the way from here through the
  // host's mixer, the speakers and the microphones takes, so the reference
  // still comes before its echo.
  using Clients = std::array<JitterQueue<Frame, 16, 2, 8>, kMaximumClientCount>;

  std::atomic<bool> enabled_ = {false};
  std::mutex mutex_;
  std::unique_ptr<Clients> clients_;
};

}  // namespace apu
}  // namespace xe

#endif  // XENIA_APU_PLAYED_FRAMES_H_
