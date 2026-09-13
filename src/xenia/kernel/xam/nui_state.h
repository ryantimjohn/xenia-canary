/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_KERNEL_XAM_NUI_STATE_H_
#define XENIA_KERNEL_XAM_NUI_STATE_H_

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>

#include "xenia/base/logging.h"
#include "xenia/kernel/xam/nui_keepalive.h"
#include "xenia/nui/nui_flags.h"
#include "xenia/nui/nui_system.h"
#include "xenia/xbox.h"

// <windows.h> defines DispatchMessage as DispatchMessageW, which would rename
// the method below in any translation unit that pulls the Win32 headers in.
#ifdef DispatchMessage
#undef DispatchMessage
#endif

namespace xe {
namespace kernel {
class KernelState;
}  // namespace kernel
}  // namespace xe

namespace xe {
namespace kernel {
namespace xam {

// Logs a NUI export call and its arguments, but only while nui_log_messages is
// set. Every NUI entry point uses it so that a Kinect trace shows the whole
// conversation between the title and xam.
template <typename... Args>
void LogNuiCall(std::string_view format, const Args&... args) {
  if (cvars::nui_log_messages) {
    XELOGI(format, args...);
  }
}

// Filled in by XamNuiGetDeviceStatus.
/* Notes:
   - for one side func of XamNuiGetDeviceStatus
     - if some data addressis less than zero then unk1 = it
     - else another func is called and its return can set unk1 = c0051200 or
   some value involving DetroitDeviceRequest
     - next PsCamDeviceRequest is called and if its return is less than zero
   then X_NUI_DEVICE_STATUS = return of PsCamDeviceRequest
     - else it equals an unknown local_1c
     - finally McaDeviceRequest is called and if its return is less than zero
   then unk2 = return of McaDeviceRequest
     - else it equals an unknown local_14
   - status can be set to X_NUI_DEVICE_STATUS[3] | 0x44 or | 0x40
*/
struct X_NUI_DEVICE_STATUS {
  xe::be<uint32_t> unk0;
  xe::be<uint32_t> unk1;
  xe::be<uint32_t> unk2;
  xe::be<uint32_t> status;
  xe::be<uint32_t> unk4;
  xe::be<uint32_t> unk5;
};
static_assert(sizeof(X_NUI_DEVICE_STATUS) == 24, "Size matters");

// Guest-visible state of the NUI (Kinect) device. The host side of the sensor
// lives in xe::nui::NuiSystem; this class holds everything that only makes
// sense to the guest, such as the HUD state a title hands over and how long it
// wants the camera kept awake, and translates the app 0xFE messages in the
// 0x0002Bxxx and 0x0002Cxxx ranges into calls on the host system.
class NuiState {
 public:
  explicit NuiState(KernelState* kernel_state);
  ~NuiState();

  // Handles an app 0xFE message in the 0x0002Bxxx or 0x0002Cxxx range.
  X_HRESULT DispatchMessage(uint32_t message, uint32_t buffer_ptr,
                            uint32_t buffer_length);

  // True when a sensor is attached, ready, and not hidden by the user.
  bool IsDevicePresent() const;

  void FillDeviceStatus(X_NUI_DEVICE_STATUS* out) const;

  X_RESULT GetTiltDegrees(int32_t* out_degrees);
  X_RESULT SetTiltDegrees(int32_t degrees);

  // Hides an attached sensor from the guest for as long as it is set.
  void SetForceDeviceOff(bool off);

  uint32_t hud_init_flags() const {
    return hud_init_flags_.load(std::memory_order_relaxed);
  }
  uint64_t st_version_major() const {
    return st_version_major_.load(std::memory_order_relaxed);
  }
  uint64_t st_version_build() const {
    return st_version_build_.load(std::memory_order_relaxed);
  }

  uint32_t engaged_tracking_id() const {
    return engaged_tracking_id_.load(std::memory_order_relaxed);
  }
  void set_engaged_tracking_id(uint32_t id) {
    engaged_tracking_id_.store(id, std::memory_order_relaxed);
  }

  // The HUD is only usable once a title has initialized it (message 0x2B003)
  // and a device is actually present. The pair of file-static gates this
  // replaces behaved the same way.
  bool hud_enabled() const;
  void set_hud_enabled(bool enabled);

  // True while an unexpired 0x2B001 camera keep-alive request is outstanding.
  bool IsCameraKeepAliveActive() const;

 private:
  // The host NUI system, or null when the emulator was created without one.
  xe::nui::NuiSystem* nui_system() const;

  // Invoked by the backend on its own thread whenever the sensor's status
  // changes. Only does work that is safe from a foreign thread.
  void OnDeviceStatusChanged(xe::nui::NuiSystem::DeviceStatus status);

  // Sets the xconfig retail flag that marks Kinect as set up, if it is clear.
  void MarkKinectInitialized();

  X_HRESULT HandleCameraKeepAlive(uint32_t buffer_ptr, uint32_t buffer_length);
  X_HRESULT HandleHudInitialize(uint32_t buffer_ptr, uint32_t buffer_length);
  X_HRESULT HandleCameraRelease();
  X_HRESULT HandleTiltStatusReport(uint32_t message, uint32_t buffer_ptr,
                                   uint32_t buffer_length);

  // Logs a message and the code it returned. Known messages are only logged
  // when nui_log_messages is set; unknown ones are always logged as warnings,
  // because they are what Kinect support is still missing.
  void LogMessage(uint32_t message, uint32_t buffer_ptr, uint32_t buffer_length,
                  X_HRESULT result, bool known) const;

  // Hex dump of the message buffer, at least 32 bytes long.
  std::string DumpMessageBuffer(uint32_t buffer_ptr,
                                uint32_t buffer_length) const;

  KernelState* kernel_state_;

  std::atomic<bool> force_off_ = {false};

  std::atomic<uint32_t> hud_init_flags_ = {0};
  std::atomic<uint64_t> st_version_major_ = {0};
  std::atomic<uint64_t> st_version_build_ = {0};
  std::atomic<uint32_t> engaged_tracking_id_ = {0};
  std::atomic<bool> hud_initialized_ = {false};

  // Guards keep_alive_, which guest threads both read and write.
  mutable std::mutex keep_alive_mutex_;
  NuiKeepAlive keep_alive_;
};

}  // namespace xam
}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_XAM_NUI_STATE_H_
