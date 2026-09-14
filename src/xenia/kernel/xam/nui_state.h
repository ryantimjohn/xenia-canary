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

#include "xenia/base/byte_order.h"
#include "xenia/kernel/xam/nui_keepalive.h"
#include "xenia/nui/nui_system.h"
#include "xenia/xbox.h"

namespace xe {
namespace kernel {
class KernelState;
}  // namespace kernel
}  // namespace xe

namespace xe {
namespace kernel {
namespace xam {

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

  // Handles an app 0xFE message in the 0x0002Bxxx or 0x0002Cxxx range, or one
  // of the two identity I/O requests in the 0x0002Axxx range.
  X_HRESULT DispatchNuiMessage(uint32_t message, uint32_t buffer_ptr,
                               uint32_t buffer_length);

  // Handles a depth camera request from the xboxkrnl export
  // PsCamDeviceRequest; request_ptr points at a NuiCameraRequest. Until a
  // frame feed exists the camera is reported as not present, which keeps the
  // NUI runtime polling quietly instead of streaming.
  X_STATUS HandleCameraRequest(uint32_t request_ptr);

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

  // The routine the title registered with message 0x2C009 for identity
  // events. Nothing calls it yet: no identity event has a sender.
  uint32_t identity_callback() const {
    return identity_callback_.load(std::memory_order_relaxed);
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
  X_HRESULT HandleIdentityIoRequest(uint32_t message, uint32_t buffer_length);
  X_HRESULT HandleIdentityRegisterCallback(uint32_t buffer_ptr,
                                           uint32_t buffer_length);
  X_HRESULT HandleIdentityRegisterFeature(uint32_t buffer_ptr,
                                          uint32_t buffer_length);

  // Logs a message and the code it returned. Known messages are only logged
  // when nui_log_messages is set; unknown ones are always logged as warnings,
  // because they are what Kinect support is still missing.
  void LogMessage(uint32_t message, uint32_t buffer_ptr, uint32_t buffer_length,
                  X_HRESULT result, bool known) const;

  // Reads a string of the given length out of guest memory, cut short at a
  // sane maximum. Empty when the range cannot be read.
  std::string ReadGuestString(uint32_t address, uint32_t length) const;

  // Hex dump of the message buffer, at least 32 bytes long.
  std::string DumpMessageBuffer(uint32_t buffer_ptr,
                                uint32_t buffer_length) const;

  // Hex dump of length bytes of guest memory, cut short at the end of the
  // page or heap they start in.
  std::string DumpGuestBytes(uint32_t address, uint32_t length) const;

  // True when length bytes can really be read from the guest at address. A
  // message pointer comes from the title unvetted, and an address inside a
  // heap can still sit on pages that are not committed or not readable.
  bool IsGuestRangeReadable(uint32_t address, uint32_t length) const;

  // True when length bytes at address can be written as well as read.
  bool IsGuestRangeWritable(uint32_t address, uint32_t length) const;

  KernelState* kernel_state_;

  std::atomic<bool> force_off_ = {false};

  std::atomic<uint32_t> hud_init_flags_ = {0};
  std::atomic<uint64_t> st_version_major_ = {0};
  std::atomic<uint64_t> st_version_build_ = {0};
  std::atomic<uint32_t> engaged_tracking_id_ = {0};
  std::atomic<uint32_t> identity_callback_ = {0};
  std::atomic<bool> hud_initialized_ = {false};

  // Guards keep_alive_, which guest threads both read and write.
  mutable std::mutex keep_alive_mutex_;
  NuiKeepAlive keep_alive_;

  // The device state last logged for a query-state camera request. The NUI
  // runtime polls that request every 30 ms while no camera is present, so it
  // is only logged when the answer changes.
  std::atomic<uint32_t> last_logged_camera_state_ = {0};
};

}  // namespace xam
}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_XAM_NUI_STATE_H_
