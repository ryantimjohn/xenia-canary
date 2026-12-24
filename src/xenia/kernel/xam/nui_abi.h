/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_KERNEL_XAM_NUI_ABI_H_
#define XENIA_KERNEL_XAM_NUI_ABI_H_

#include <cstddef>
#include <cstdint>
#include <cstring>

#include "xenia/base/byte_order.h"
#include "xenia/kernel/xam/nui_messages.h"

namespace xe {
namespace kernel {
namespace xam {

struct X_NUI_DEVICE_STATUS {
  xe::be<uint32_t> camera_status;
  xe::be<uint32_t> tilt_status;
  xe::be<uint32_t> mic_status;
  xe::be<uint32_t> status_bits;
};
static_assert(sizeof(X_NUI_DEVICE_STATUS) == 0x10);
static_assert(offsetof(X_NUI_DEVICE_STATUS, status_bits) == 0xC);

struct X_NUI_DEPTH_CALIBRATION {
  uint8_t data[0x30];
};
static_assert(sizeof(X_NUI_DEPTH_CALIBRATION) == 0x30);

struct X_NUI_PLAYER_ENGAGEMENT_UPDATE {
  uint8_t data[0x1C];
};
static_assert(sizeof(X_NUI_PLAYER_ENGAGEMENT_UPDATE) == 0x1C);

// How far a Kinect is: not there, starting or ready.
enum class NuiDeviceState : uint8_t {
  kAbsent,
  kStarting,
  kReady,
};

// The bits of X_NUI_DEVICE_STATUS::status_bits that titles test: the sensor is
// there, and it is ready. A title takes the sensor as connected only with both.
constexpr uint32_t kNuiDeviceFlagPresent = 0x1;
constexpr uint32_t kNuiDeviceFlagReady = 0x2;

// What the status of the camera, the motor and the microphones is for a part
// that is not there.
constexpr uint32_t kNuiDevicePartAbsent = 0xC000009D;

// Returns the status bits of a state: 3 when ready, 1 while starting and 0 when
// absent, according to MMagTech's notes on the console's own software
// (xenia-edge, from xam 17559: 0x817FC990, 0x817FC750 and 0x817F9988). Before
// this, ready was reported as 1, which the console's flags give for a sensor
// that is still starting. Notice 0x60019 carries the same value.
constexpr uint32_t NuiDeviceStatusBits(NuiDeviceState state) {
  switch (state) {
    case NuiDeviceState::kReady:
      return kNuiDeviceFlagPresent | kNuiDeviceFlagReady;
    case NuiDeviceState::kStarting:
      return kNuiDeviceFlagPresent;
    case NuiDeviceState::kAbsent:
      break;
  }
  return 0;
}

// Fills the caller's four words: each part's status, 0 for a part that is
// there and 0xC000009D for one that is not, then the status bits.
inline void FillNuiDeviceStatus(X_NUI_DEVICE_STATUS* status,
                                NuiDeviceState state) {
  std::memset(status, 0, sizeof(*status));
  if (state == NuiDeviceState::kAbsent) {
    status->camera_status = kNuiDevicePartAbsent;
    status->tilt_status = kNuiDevicePartAbsent;
    status->mic_status = kNuiDevicePartAbsent;
  }
  status->status_bits = NuiDeviceStatusBits(state);
}

// The sensor's serial number as XamNuiGetDeviceSerialNumber gives it: twelve
// zero characters and the end mark, whatever the sensor's own number is. The
// real one would let a title tell one person's sensor from another's; the
// console gives the same, according to MMagTech's notes (xenia-edge, from xam
// 17559, 0x817F99A0). Writes the string into buffer when its size holds all
// thirteen bytes; a smaller buffer gets an empty string, and no error. Returns
// the answer the notes name: 0x10000000 for a serial number, 0 for the empty
// string and 0xD000009D when there is no sensor, in which case nothing is
// written.
inline constexpr char kNuiSerialNumber[] = "000000000000";
inline constexpr uint32_t kNuiSerialNumberSuccess = 0x10000000;
inline constexpr uint32_t kNuiSerialNumberNoSensor = 0xD000009D;
inline uint32_t FillNuiSerialNumber(char* buffer, uint32_t buffer_size,
                                    bool has_sensor) {
  if (!has_sensor) {
    return kNuiSerialNumberNoSensor;
  }
  if (buffer_size < sizeof(kNuiSerialNumber)) {
    if (buffer_size) {
      buffer[0] = 0;
    }
    return 0;
  }
  std::memcpy(buffer, kNuiSerialNumber, sizeof(kNuiSerialNumber));
  return kNuiSerialNumberSuccess;
}

inline void ClearNuiDepthCalibration(X_NUI_DEPTH_CALIBRATION* calibration) {
  std::memset(calibration, 0, sizeof(*calibration));
}

inline void ClearNuiPlayerEngagement(
    X_NUI_PLAYER_ENGAGEMENT_UPDATE* engagement) {
  std::memset(engagement, 0, sizeof(*engagement));
}

// The caller supplies the size and tag before the export can write 0x50 bytes.
inline bool IsValidNuiTiltStatus(const X_NUI_TILT_STATUS* status) {
  return status && status->cb_size >= kNuiTiltStatusSize &&
         status->signature == kNuiTiltStatusSignature;
}

}  // namespace xam
}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_XAM_NUI_ABI_H_
