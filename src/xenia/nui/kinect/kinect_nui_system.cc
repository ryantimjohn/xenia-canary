/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/nui/kinect/kinect_nui_system.h"

#include <algorithm>
#include <iterator>

#include "xenia/base/logging.h"
#include "xenia/nui/kinect/kinect_api.h"
#include "xenia/nui/nui_flags.h"

namespace xe {
namespace nui {
namespace kinect {

// Name of the runtime that carries the flat NUI API.
static const wchar_t* const kRuntimeLibraryName = L"Kinect10.dll";

// How long the pump waits for a frame before it looks at its other work.
static constexpr DWORD kFrameWaitMilliseconds = 100;
// How long to wait before probing again for a sensor that was not there.
static constexpr std::chrono::milliseconds kProbeInterval{1000};
// How long to wait before picking a broken sensor back up.
static constexpr std::chrono::milliseconds kErrorInterval{2000};
// How long Shutdown() waits for the pump before it gives up on it.
static constexpr std::chrono::milliseconds kWorkerJoinTimeout{5000};
// How many identical failures to open the sensor to swallow between reports.
static constexpr uint32_t kOpenFailureLogInterval = 30;

std::unique_ptr<NuiSystem> KinectNuiSystem::Create() {
  return std::make_unique<KinectNuiSystem>();
}

bool KinectNuiSystem::IsAvailable() {
  HMODULE library = LoadLibraryW(kRuntimeLibraryName);
  if (!library) {
    return false;
  }
  FreeLibrary(library);
  return true;
}

KinectNuiSystem::KinectNuiSystem() = default;

KinectNuiSystem::~KinectNuiSystem() {
  if (worker_abandoned_.load(std::memory_order_acquire)) {
    // A pump that is stuck in the driver still owns the events and the
    // library, so they are deliberately left behind rather than pulled out
    // from under it.
    return;
  }
  // Shutdown() is what tears the sensor down. This only catches an instance
  // that was dropped without one, such as a Setup() that failed early.
  ReleaseRuntime();
}

X_STATUS KinectNuiSystem::Setup(kernel::KernelState* kernel_state) {
  X_STATUS result = NuiSystem::Setup(kernel_state);
  if (result != X_STATUS_SUCCESS) {
    return result;
  }

  library_ = LoadLibraryW(kRuntimeLibraryName);
  if (!library_) {
    XELOGE(
        "NUI: Kinect10.dll could not be loaded. Install the Kinect for "
        "Windows runtime, or pick another backend with --nui.");
    return X_STATUS_UNSUCCESSFUL;
  }
  exports_ = std::make_unique<api::Exports>();
  if (!ResolveExports()) {
    ReleaseRuntime();
    return X_STATUS_UNSUCCESSFUL;
  }

  // The runtime signals this event whenever a depth frame is waiting for us.
  // It has to be manual reset; the pump resets it once the frame is read.
  next_frame_event_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  shutdown_event_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  if (!next_frame_event_ || !shutdown_event_) {
    XELOGE("NUI: failed to create the Kinect pump's events.");
    ReleaseRuntime();
    return X_STATUS_UNSUCCESSFUL;
  }

  worker_running_.store(true, std::memory_order_release);
  worker_thread_ =
      threading::Thread::Create({}, [this]() { WorkerThreadMain(); });
  if (!worker_thread_) {
    XELOGE("NUI: failed to start the Kinect pump thread.");
    worker_running_.store(false, std::memory_order_release);
    ReleaseRuntime();
    return X_STATUS_UNSUCCESSFUL;
  }
  worker_thread_->set_name("NUI Kinect Pump");
  return X_STATUS_SUCCESS;
}

void KinectNuiSystem::Shutdown() {
  // Stop the worker before anything else: once it has been joined it can no
  // longer publish a frame or fire a device status callback into a base class
  // that is halfway through its own teardown.
  worker_running_.store(false, std::memory_order_release);
  if (worker_thread_) {
    if (shutdown_event_) {
      SetEvent(static_cast<HANDLE>(shutdown_event_));
    }
    // The join is bounded because the sensor's driver can block a call for
    // good. Closing the emulator has to work even then, so a pump that will
    // not come back is abandoned rather than waited on forever.
    if (threading::Wait(worker_thread_.get(), false, kWorkerJoinTimeout) !=
        threading::WaitResult::kSuccess) {
      worker_abandoned_.store(true, std::memory_order_release);
      XELOGE(
          "NUI: the Kinect pump did not stop within {} ms and is stuck in the "
          "sensor's driver. Leaving Kinect10.dll loaded so that it cannot "
          "fault on its way out.",
          kWorkerJoinTimeout.count());
    }
    worker_thread_.reset();
  }
  if (!worker_abandoned_.load(std::memory_order_acquire)) {
    // The worker closes the sensor on its way out, so this only has work to do
    // when the thread never ran.
    CloseSensor();
    ReleaseRuntime();
  }
  NuiSystem::Shutdown();
}

bool KinectNuiSystem::ResolveExports() {
  bool resolved = true;
  auto resolve = [this, &resolved](const char* symbol) -> FARPROC {
    FARPROC address = GetProcAddress(static_cast<HMODULE>(library_), symbol);
    if (!address) {
      XELOGE("NUI: Kinect10.dll does not export {}.", symbol);
      resolved = false;
    }
    return address;
  };
  exports_->NuiInitialize =
      reinterpret_cast<api::PFNNuiInitialize>(resolve("NuiInitialize"));
  exports_->NuiShutdown =
      reinterpret_cast<api::PFNNuiShutdown>(resolve("NuiShutdown"));
  exports_->NuiGetSensorCount =
      reinterpret_cast<api::PFNNuiGetSensorCount>(resolve("NuiGetSensorCount"));
  exports_->NuiImageStreamOpen = reinterpret_cast<api::PFNNuiImageStreamOpen>(
      resolve("NuiImageStreamOpen"));
  exports_->NuiImageStreamGetNextFrame =
      reinterpret_cast<api::PFNNuiImageStreamGetNextFrame>(
          resolve("NuiImageStreamGetNextFrame"));
  exports_->NuiImageStreamReleaseFrame =
      reinterpret_cast<api::PFNNuiImageStreamReleaseFrame>(
          resolve("NuiImageStreamReleaseFrame"));
  exports_->NuiCameraElevationGetAngle =
      reinterpret_cast<api::PFNNuiCameraElevationGetAngle>(
          resolve("NuiCameraElevationGetAngle"));
  exports_->NuiCameraElevationSetAngle =
      reinterpret_cast<api::PFNNuiCameraElevationSetAngle>(
          resolve("NuiCameraElevationSetAngle"));
  return resolved;
}

void KinectNuiSystem::ReleaseRuntime() {
  if (next_frame_event_) {
    CloseHandle(static_cast<HANDLE>(next_frame_event_));
    next_frame_event_ = nullptr;
  }
  if (shutdown_event_) {
    CloseHandle(static_cast<HANDLE>(shutdown_event_));
    shutdown_event_ = nullptr;
  }
  exports_.reset();
  if (library_) {
    FreeLibrary(static_cast<HMODULE>(library_));
    library_ = nullptr;
  }
}

void KinectNuiSystem::WorkerThreadMain() {
  while (worker_running_.load(std::memory_order_acquire)) {
    if (!stream_handle_) {
      if (!OpenSensor()) {
        continue;
      }
    }

    // The motor is slow and rate limited, so it is driven here, between
    // frames, rather than on whichever guest thread asked for the move.
    ApplyPendingTilt();

    HANDLE wait_handles[] = {static_cast<HANDLE>(next_frame_event_),
                             static_cast<HANDLE>(shutdown_event_)};
    const DWORD wait_result =
        WaitForMultipleObjects(static_cast<DWORD>(std::size(wait_handles)),
                               wait_handles, FALSE, kFrameWaitMilliseconds);
    if (wait_result == WAIT_TIMEOUT) {
      continue;
    }
    if (wait_result == WAIT_OBJECT_0 + 1) {
      break;
    }
    if (wait_result != WAIT_OBJECT_0) {
      XELOGE("NUI: waiting for a depth frame failed with {:08X}.",
             GetLastError());
      CloseSensor();
      SetDeviceStatus(DeviceStatus::kError);
      if (!SleepWhileRunning(kErrorInterval)) {
        break;
      }
      continue;
    }

    ResetEvent(static_cast<HANDLE>(next_frame_event_));
    if (!PumpFrame()) {
      // The sensor was most likely unplugged. Drop everything and go back to
      // probing for one.
      CloseSensor();
      SetDeviceStatus(DeviceStatus::kError);
      if (!SleepWhileRunning(kErrorInterval)) {
        break;
      }
    }
  }
  CloseSensor();
}

bool KinectNuiSystem::SleepWhileRunning(std::chrono::milliseconds duration) {
  if (!worker_running_.load(std::memory_order_acquire)) {
    return false;
  }
  const DWORD wait_result =
      WaitForSingleObject(static_cast<HANDLE>(shutdown_event_),
                          static_cast<DWORD>(duration.count()));
  return wait_result == WAIT_TIMEOUT &&
         worker_running_.load(std::memory_order_acquire);
}

void KinectNuiSystem::LogOpenFailure(const char* call, int32_t result) {
  // A sensor that another process has claimed, or that is simply broken, fails
  // the same way every couple of seconds for as long as the emulator runs, so
  // saying so once is worth more than saying so hundreds of times.
  if (result == last_open_failure_ &&
      ++repeated_open_failures_ % kOpenFailureLogInterval != 0) {
    return;
  }
  if (result != last_open_failure_) {
    last_open_failure_ = result;
    repeated_open_failures_ = 0;
  }
  XELOGE("NUI: {} failed with {:08X}.", call, static_cast<uint32_t>(result));
}

bool KinectNuiSystem::OpenSensor() {
  int sensor_count = 0;
  HRESULT result = exports_->NuiGetSensorCount(&sensor_count);
  if (FAILED(result) || sensor_count <= 0) {
    if (FAILED(result)) {
      LogOpenFailure("NuiGetSensorCount", result);
    }
    SetDeviceStatus(DeviceStatus::kNotPresent);
    SleepWhileRunning(kProbeInterval);
    return false;
  }

  SetDeviceStatus(DeviceStatus::kInitializing);
  result = exports_->NuiInitialize(api::kInitializeUsesDepth);
  if (FAILED(result)) {
    LogOpenFailure("NuiInitialize", result);
    SetDeviceStatus(DeviceStatus::kError);
    SleepWhileRunning(kErrorInterval);
    return false;
  }
  runtime_initialized_ = true;

  HANDLE stream_handle = nullptr;
  result = exports_->NuiImageStreamOpen(
      api::kImageTypeDepth, api::kResolution640x480, 0, api::kDepthFrameLimit,
      static_cast<HANDLE>(next_frame_event_), &stream_handle);
  if (FAILED(result) || !stream_handle) {
    LogOpenFailure("NuiImageStreamOpen", result);
    CloseSensor();
    SetDeviceStatus(DeviceStatus::kError);
    SleepWhileRunning(kErrorInterval);
    return false;
  }
  stream_handle_ = stream_handle;
  // The sensor is up, so the next thing to go wrong deserves to be heard.
  last_open_failure_ = 0;
  repeated_open_failures_ = 0;

  // Read the angle so that a title asking for it before the motor has been
  // touched gets the sensor's real position. This is the only
  // NuiCameraElevationGetAngle call the backend makes: the second and later
  // calls of a session have been seen to block inside the motor driver and
  // never return, so every angle after this one is the angle we asked the
  // motor for rather than one read back from it.
  ReadTiltAngle();

  SetDeviceStatus(DeviceStatus::kReady);
  XELOGI("NUI: Kinect sensor ready");
  return true;
}

void KinectNuiSystem::CloseSensor() {
  // The runtime owns the stream handle; shutting it down closes the stream.
  stream_handle_ = nullptr;
  if (runtime_initialized_) {
    exports_->NuiShutdown();
    runtime_initialized_ = false;
  }
  if (next_frame_event_) {
    ResetEvent(static_cast<HANDLE>(next_frame_event_));
  }
  has_tilt_degrees_.store(false, std::memory_order_release);
}

bool KinectNuiSystem::PumpFrame() {
  const api::ImageFrame* image_frame = nullptr;
  // The frame event says that the stream wants servicing, not that a frame has
  // already landed: asking for one with no patience at all only ever gets
  // "nothing yet" out of the 1.8 runtime. Giving the read the same budget as
  // the event wait is what actually hands over a frame, and it costs nothing
  // when one is already queued.
  HRESULT result = exports_->NuiImageStreamGetNextFrame(
      static_cast<HANDLE>(stream_handle_), kFrameWaitMilliseconds,
      &image_frame);
  if (result == api::kErrorFrameNoData) {
    // The sensor is fine, it just has not finished a frame yet. Go back to
    // waiting for the event instead of tearing the stream down.
    return true;
  }
  if (FAILED(result)) {
    XELOGE("NUI: NuiImageStreamGetNextFrame failed with {:08X}.",
           static_cast<uint32_t>(result));
    return false;
  }
  if (!image_frame) {
    XELOGE("NUI: the runtime announced a depth frame but handed us nothing.");
    return false;
  }
  if (!image_frame->texture) {
    XELOGE("NUI: the runtime handed us a depth frame without a texture.");
    exports_->NuiImageStreamReleaseFrame(static_cast<HANDLE>(stream_handle_),
                                         image_frame);
    return false;
  }

  api::LockedRect locked_rect = {};
  result = image_frame->texture->LockRect(0, &locked_rect, nullptr, 0);
  std::shared_ptr<DepthFrame> frame;
  if (FAILED(result)) {
    XELOGE("NUI: locking a depth frame failed with {:08X}.",
           static_cast<uint32_t>(result));
  } else {
    // The copy below reads pitch bytes from each of 480 rows, so a frame whose
    // geometry is not what we asked for is dropped rather than read past the
    // end of the mapping and published half filled.
    const size_t row_bytes = size_t(DepthFrame::kWidth) * sizeof(uint16_t);
    const size_t mapped_bytes = size_t(locked_rect.pitch) * DepthFrame::kHeight;
    if (image_frame->resolution != api::kResolution640x480) {
      XELOGE("NUI: a depth frame arrived at resolution {}, not 640x480.",
             image_frame->resolution);
    } else if (!locked_rect.bits ||
               locked_rect.pitch < static_cast<INT>(row_bytes) ||
               locked_rect.size < 0 ||
               static_cast<size_t>(locked_rect.size) < mapped_bytes) {
      XELOGE(
          "NUI: a depth frame arrived with an unusable pitch of {} and size of "
          "{}.",
          locked_rect.pitch, locked_rect.size);
    } else {
      frame = AcquirePoolFrame();
      const auto* source = static_cast<const uint8_t*>(locked_rect.bits);
      uint16_t* target = frame->depth_mm.data();
      for (uint32_t y = 0; y < DepthFrame::kHeight; ++y) {
        const auto* source_row = reinterpret_cast<const uint16_t*>(
            source + size_t(y) * size_t(locked_rect.pitch));
        for (uint32_t x = 0; x < DepthFrame::kWidth; ++x) {
          uint16_t millimetres = static_cast<uint16_t>(
              source_row[x] >> api::kDepthPixelDistanceShift);
          if (millimetres >= api::kDepthDistanceUnknown) {
            // Too far away, too close, or in shadow: no reading at all.
            millimetres = 0;
          }
          target[x] = millimetres;
        }
        target += DepthFrame::kWidth;
      }
    }
    const HRESULT unlock_result = image_frame->texture->UnlockRect(0);
    if (FAILED(unlock_result)) {
      XELOGW("NUI: unlocking a depth frame failed with {:08X}.",
             static_cast<uint32_t>(unlock_result));
    }
  }

  const HRESULT release_result = exports_->NuiImageStreamReleaseFrame(
      static_cast<HANDLE>(stream_handle_), image_frame);
  if (FAILED(release_result)) {
    XELOGE("NUI: NuiImageStreamReleaseFrame failed with {:08X}.",
           static_cast<uint32_t>(release_result));
    return false;
  }
  if (!frame) {
    return false;
  }

  PublishFrame(frame);
  ++published_frame_count_;
  if ((published_frame_count_ % kFrameLogInterval) == 0) {
    XELOGI("NUI: {} depth frames published", published_frame_count_);
  }
  return true;
}

void KinectNuiSystem::ApplyPendingTilt() {
  if (!has_requested_tilt_.exchange(false, std::memory_order_acq_rel)) {
    return;
  }
  const int32_t degrees =
      requested_tilt_degrees_.load(std::memory_order_acquire);
  const HRESULT result = exports_->NuiCameraElevationSetAngle(degrees);
  if (FAILED(result)) {
    // The driver rate limits the motor, so a refused move is expected now and
    // then and is not a reason to tear the sensor down.
    XELOGW("NUI: NuiCameraElevationSetAngle({}) failed with {:08X}.", degrees,
           static_cast<uint32_t>(result));
    return;
  }
  // Report the angle we asked for instead of reading it back. Do not put a
  // NuiCameraElevationGetAngle call here: the second and later calls of a
  // session have been seen to block inside the motor driver and never return,
  // which would stop the pump dead and hang shutdown behind it.
  tilt_degrees_.store(degrees, std::memory_order_release);
  has_tilt_degrees_.store(true, std::memory_order_release);
}

void KinectNuiSystem::ReadTiltAngle() {
  LONG degrees = 0;
  const HRESULT result = exports_->NuiCameraElevationGetAngle(&degrees);
  if (FAILED(result)) {
    XELOGW("NUI: NuiCameraElevationGetAngle failed with {:08X}.",
           static_cast<uint32_t>(result));
    return;
  }
  tilt_degrees_.store(static_cast<int32_t>(degrees), std::memory_order_release);
  has_tilt_degrees_.store(true, std::memory_order_release);
}

std::shared_ptr<DepthFrame> KinectNuiSystem::AcquirePoolFrame() {
  const size_t sample_count = size_t(DepthFrame::kWidth) * DepthFrame::kHeight;
  for (auto& slot : frame_pool_) {
    if (!slot) {
      slot = std::make_shared<DepthFrame>();
      slot->depth_mm.resize(sample_count);
      return slot;
    }
    // Only the pool is holding this one, so nobody can see us rewrite it.
    if (slot.use_count() == 1) {
      return slot;
    }
  }
  // Every pooled frame is still being read somewhere. Give this one its own
  // storage rather than stalling the sensor.
  auto frame = std::make_shared<DepthFrame>();
  frame->depth_mm.resize(sample_count);
  return frame;
}

bool KinectNuiSystem::GetTiltDegrees(int32_t* out_degrees) {
  if (!out_degrees) {
    return false;
  }
  const int32_t override_degrees = cvars::nui_tilt_override;
  if (override_degrees >= api::kElevationMinimumDegrees &&
      override_degrees <= api::kElevationMaximumDegrees) {
    *out_degrees = override_degrees;
    return true;
  }
  if (!IsDevicePresent() ||
      !has_tilt_degrees_.load(std::memory_order_acquire)) {
    return false;
  }
  *out_degrees = tilt_degrees_.load(std::memory_order_acquire);
  return true;
}

bool KinectNuiSystem::SetTiltDegrees(int32_t degrees) {
  if (!IsDevicePresent() || !cvars::nui_allow_tilt) {
    return false;
  }
  degrees = std::clamp(degrees, api::kElevationMinimumDegrees,
                       api::kElevationMaximumDegrees);
  requested_tilt_degrees_.store(degrees, std::memory_order_release);
  has_requested_tilt_.store(true, std::memory_order_release);
  return true;
}

}  // namespace kinect
}  // namespace nui
}  // namespace xe
