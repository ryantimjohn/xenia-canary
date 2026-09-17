/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_NUI_KINECT_KINECT_NUI_SYSTEM_H_
#define XENIA_NUI_KINECT_KINECT_NUI_SYSTEM_H_

#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <string>

#include "xenia/base/threading.h"
#include "xenia/nui/depth_frame_pool.h"
#include "xenia/nui/nui_system.h"

namespace xe {
namespace nui {
namespace kinect {

namespace api {
struct Exports;
}  // namespace api

// A NUI system backed by a real Kinect sensor through the Kinect for Windows
// runtime. The runtime is loaded by name at startup, so a host without it - or
// without a sensor plugged in - simply reports that no device is present.
//
// Everything that talks to the runtime happens on one worker thread: opening
// the sensor takes seconds, reading a frame blocks, and moving the tilt motor
// blocks for up to a second and is rate limited by the driver, none of which
// the guest's threads can afford to wait for.
class KinectNuiSystem : public NuiSystem {
 public:
  KinectNuiSystem();
  ~KinectNuiSystem() override;

  // True when the Kinect for Windows runtime is installed. A sensor does not
  // have to be attached: the backend keeps probing for one while it runs.
  static bool IsAvailable();

  static std::unique_ptr<NuiSystem> Create();

  std::string name() const override { return "Kinect for Windows SDK"; }

  X_STATUS Setup(kernel::KernelState* kernel_state) override;
  void Shutdown() override;

  // False once the pump has been abandoned: that thread is still inside the
  // driver and will come back to touch this object if the call ever returns.
  bool IsSafeToDestroy() const override {
    return !worker_abandoned_.load(std::memory_order_acquire);
  }

  bool GetTiltDegrees(int32_t* out_degrees) override;
  bool SetTiltDegrees(int32_t degrees) override;

 private:
  // How often the pump says that it is still alive, in frames.
  static constexpr uint64_t kFrameLogInterval = 300;

  bool ResolveExports();
  void ReleaseRuntime();

  // Reports a failure to bring the sensor up, quietly when it is the same
  // failure we have already reported.
  void LogOpenFailure(const char* call, int32_t result);

  void WorkerThreadMain();
  // Waits for the given duration unless the worker is asked to stop first.
  // Returns false when it is time to leave the worker loop.
  bool SleepWhileRunning(std::chrono::milliseconds duration);

  // Probes for a sensor and opens its depth stream. Returns false when there
  // is nothing to open yet; the device status is updated either way.
  bool OpenSensor();
  // Closes the depth stream and shuts the runtime down. Safe to call when the
  // sensor was never opened.
  void CloseSensor();
  // Reads one frame from the open stream and publishes it. Returns false when
  // the sensor should be torn down and probed for again.
  bool PumpFrame();

  void ApplyPendingTilt();
  void ReadTiltAngle();

  // Kinect10.dll, as an HMODULE. Kept opaque so that this header does not drag
  // <windows.h> into everything that creates a backend.
  void* library_ = nullptr;
  std::unique_ptr<api::Exports> exports_;

  std::unique_ptr<threading::Thread> worker_thread_;
  std::atomic<bool> worker_running_ = {false};
  // Signalled by Shutdown() to get the worker out of its waits at once.
  void* shutdown_event_ = nullptr;
  // Set when the worker would not stop in time and was left running. Nothing
  // it might still be using may be freed after that, this object included.
  // The thread that owns this object is the only one that touches it:
  // Shutdown() writes it, and Shutdown(), the destructor and
  // IsSafeToDestroy() read it. The abandoned worker never looks at it - it is
  // stuck in a driver call, and nothing it does on the way out depends on
  // this. Atomic so that an owner which shuts down on one thread and destroys
  // on another still sees the store.
  std::atomic<bool> worker_abandoned_ = {false};

  // Touched by the worker thread only.
  void* next_frame_event_ = nullptr;
  void* stream_handle_ = nullptr;
  bool runtime_initialized_ = false;
  uint64_t published_frame_count_ = 0;
  // The last failure to open the sensor and how many times it has repeated
  // since, so that a sensor that stays broken is not reported over and over.
  int32_t last_open_failure_ = 0;
  uint32_t repeated_open_failures_ = 0;
  DepthFramePool frame_pool_;

  // The angle the worker last read back from the sensor.
  std::atomic<int32_t> tilt_degrees_ = {0};
  std::atomic<bool> has_tilt_degrees_ = {false};
  // The angle a title asked for, waiting to be handed to the motor by the
  // worker.
  std::atomic<int32_t> requested_tilt_degrees_ = {0};
  std::atomic<bool> has_requested_tilt_ = {false};
};

}  // namespace kinect
}  // namespace nui
}  // namespace xe

#endif  // XENIA_NUI_KINECT_KINECT_NUI_SYSTEM_H_
