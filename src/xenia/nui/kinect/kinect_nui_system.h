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
#include <mutex>
#include <string>

#include "xenia/base/threading.h"
#include "xenia/nui/depth_frame_pool.h"
#include "xenia/nui/nui_system.h"
#include "xenia/nui/nui_tilt_call_watch.h"
#include "xenia/nui/nui_tilt_gate.h"

namespace xe {
namespace nui {
namespace kinect {

namespace api {
struct Exports;
struct ISensor;
}  // namespace api

// A NUI system backed by a real Kinect sensor through the Kinect for Windows
// runtime. The runtime is loaded by name at startup, so a host without it - or
// without a sensor plugged in - simply reports that no device is present.
//
// Everything that talks to the runtime happens on one worker thread, the
// pump: opening the sensor takes seconds, reading a frame blocks, and moving
// the tilt motor blocks for up to a second and is rate limited by the driver,
// none of which the guest's threads can afford to wait for. The one exception
// is the accelerometer, which is read on a thread of its own, the tilt
// thread, so that a read stuck in the motor's driver cannot stop the depth
// frames: the pump starts it once the sensor is ready, never waits on it,
// and leaves it behind if a call into the sensor stops returning.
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

  // False once the pump or the tilt thread has been abandoned: that thread is
  // still inside the driver and will come back to touch this object if the
  // call ever returns.
  bool IsSafeToDestroy() const override {
    return !worker_abandoned_.load(std::memory_order_acquire) &&
           !tilt_abandoned_.load(std::memory_order_acquire);
  }

  // The angle the accelerometer measures once it has been read, and the angle
  // last asked of the motor (or read back when the sensor opened) until then.
  bool GetTiltDegrees(int32_t* out_degrees) override;
  bool SetTiltDegrees(int32_t degrees) override;
  bool GetGravityVector(float* xyz) override;
  bool IsTiltMotorMoving() override;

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

  // Hands the title's latest tilt request to the motor, unless it repeats the
  // target the motor was just given (TiltRequestGate).
  void ApplyPendingTilt();
  void ReadTiltAngle();

  // Pump side of the accelerometer. StartAccelerometer starts the tilt thread
  // once the sensor is ready, unless nui_accelerometer is off, the path is
  // off for the session, or a stop has been asked for. StopAccelerometer
  // stops it before the sensor closes, waiting no longer than one call may
  // take. WatchAccelerometer gives up on a tilt thread whose call into the
  // sensor has not returned in time; it never waits. Both give up only
  // through a take-over they win (TiltCallWatch), and then through
  // AbandonTiltThread, which also settles what happens to the sensor.
  void StartAccelerometer();
  void StopAccelerometer();
  void WatchAccelerometer();
  void AbandonTiltThread();

  // Tilt thread side. TiltThreadMain gets hold of the sensor's interface,
  // checks it, and reads the accelerometer every interval until it is asked
  // to stop. Every call it makes into the sensor sits between BeginTiltCall
  // and EndTiltCall, which is what the pump watches. BeginTiltCall returns
  // false, and the call is not made, once the pump has taken the thread
  // over; EndTiltCall returns false when that happened during the call. In
  // both cases the thread leaves at once without touching anything else, and
  // ReadAccelerometer returns false.
  void TiltThreadMain();
  bool ReadAccelerometer(api::ISensor* sensor);
  void ReleaseSensorInterface(api::ISensor* sensor);
  bool BeginTiltCall();
  bool EndTiltCall();

  // The last plausible reading and the whole-degree angle held for it, under
  // gravity_mutex_. LoadGravity returns false when there is none; either
  // pointer may be null.
  bool LoadGravity(float* xyz, int32_t* held_degrees) const;
  void StoreGravity(const float* xyz, int32_t held_degrees);
  void ClearGravity();
  // Forgets the reading and stops any later one from being stored, for the
  // rest of the session.
  void TurnAccelerometerOff();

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

  // Which of the title's tilt requests reach the motor, and whether a move
  // is in the motor's hands right now. The gate is the pump's alone; the
  // busy flag is read by the guest's threads through IsTiltMotorMoving.
  TiltRequestGate tilt_gate_;
  std::atomic<bool> tilt_motor_busy_ = {false};

  // The tilt thread, and the event that gets it out of its wait between
  // readings. The thread object is the pump's alone.
  std::unique_ptr<threading::Thread> tilt_thread_;
  void* tilt_stop_event_ = nullptr;
  // The hand-off between the tilt thread's calls into the sensor and the
  // pump that watches them.
  TiltCallWatch tilt_call_watch_;
  // Set, for the rest of the session, once the accelerometer failed to open
  // or its check, or a call into it hung; it is never read again after that.
  std::atomic<bool> accelerometer_off_ = {false};
  // Set when the tilt thread was left inside a call that never returned.
  // Like worker_abandoned_, it keeps the library, the events and this object
  // alive, and the sensor is then never shut down or opened again in this
  // process (AbandonTiltThread).
  std::atomic<bool> tilt_abandoned_ = {false};
  // Whether "nui_accelerometer is off" has been said. The pump's alone.
  bool accelerometer_cvar_reported_ = false;
  // Touched by the tilt thread only. Only one tilt thread runs at a time, and
  // one that has been given up on never touches them again.
  bool accelerometer_failure_reported_ = false;
  bool implausible_reading_reported_ = false;
  bool tilt_first_reading_logged_ = false;
  double tilt_logged_elevation_ = 0.0;
  bool tilt_has_held_degrees_ = false;
  int32_t tilt_held_degrees_ = 0;

  // The last plausible accelerometer reading, in g on the runtime's axes, and
  // the whole-degree angle reported for it, written by the tilt thread and
  // read by the guest's threads.
  mutable std::mutex gravity_mutex_;
  float gravity_[3] = {};
  int32_t held_degrees_ = 0;
  bool has_gravity_ = false;

  // The angle the worker last asked the motor for, or read back from the
  // sensor when it opened.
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
